// SPDX-License-Identifier: MIT
#include "media/videocache.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>

#include "discord/cdn.h"
#include "util/util.h"

namespace {
constexpr const char *kDir = "sdmc:/switch/OunceCord/video-cache";
constexpr const char *kIndex = "sdmc:/switch/OunceCord/video-cache/index.txt";

bool endsWith(const std::string &s, const char *suffix)
{
    size_t n = strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}
}  // namespace

std::string VideoCache::nameFor(const std::string &url)
{
    // The URL without its rotating signature, so the same attachment keeps
    // its name (FNV-1a).
    std::string key = discord::cdn::imageCacheKey(url);
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : key) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char name[32];
    snprintf(name, sizeof(name), "%016llx.vid", (unsigned long long)h);
    return name;
}

std::string VideoCache::pathOf(const std::string &name) { return std::string(kDir) + "/" + name; }

void VideoCache::init()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    mkdir(kDir, 0777);
    // The index: "name size last-played" per line.
    std::vector<Entry> listed;
    if (FILE *f = fopen(kIndex, "r")) {
        char name[64];
        unsigned long long size;
        long long used;
        while (fscanf(f, "%63s %llu %lld", name, &size, &used) == 3)
            listed.push_back({name, size, used});
        fclose(f);
    }
    // What is really there.
    std::vector<std::pair<std::string, uint64_t>> files;
    if (DIR *dir = opendir(kDir)) {
        while (struct dirent *e = readdir(dir)) {
            std::string n = e->d_name;
            if (n == "." || n == ".." || n == "index.txt")
                continue;
            struct stat st;
            if (!endsWith(n, ".vid") || stat(pathOf(n).c_str(), &st) != 0) {
                remove(pathOf(n).c_str());  // a partial save, or not ours
                continue;
            }
            files.push_back({n, (uint64_t)st.st_size});
        }
        closedir(dir);
    }
    m_entries.clear();
    for (const auto &[n, size] : files) {
        auto it = std::find_if(listed.begin(), listed.end(), [&](const Entry &e) { return e.name == n; });
        if (it == listed.end() || it->size != size) {
            remove(pathOf(n).c_str());  // not finished, or changed
            continue;
        }
        m_entries.push_back(*it);
    }
    m_ready = true;
    evict();
    saveIndex();
    uint64_t total = 0;
    for (const auto &e : m_entries)
        total += e.size;
    logf("videocache: %zu videos, %llu MB", m_entries.size(), (unsigned long long)(total >> 20));
}

void VideoCache::saveIndex()
{
    std::string tmp = std::string(kIndex) + ".new";
    FILE *f = fopen(tmp.c_str(), "w");
    if (!f)
        return;
    for (const auto &e : m_entries)
        fprintf(f, "%s %llu %lld\n", e.name.c_str(), (unsigned long long)e.size, (long long)e.used);
    bool ok = fclose(f) == 0;
    if (ok) {
        remove(kIndex);
        ok = rename(tmp.c_str(), kIndex) == 0;
    }
    if (!ok)
        logf("videocache: couldn't save the index");
}

void VideoCache::evict()
{
    uint64_t total = 0;
    for (const auto &e : m_entries)
        total += e.size;
    // Oldest first.
    std::sort(m_entries.begin(), m_entries.end(), [](const Entry &a, const Entry &b) { return a.used < b.used; });
    for (size_t i = 0; i < m_entries.size() && total > m_limit;) {
        if (m_entries[i].name == m_inUse) {
            i++;
            continue;
        }
        logf("videocache: deleting %s (%llu MB), played longest ago", m_entries[i].name.c_str(),
             (unsigned long long)(m_entries[i].size >> 20));
        remove(pathOf(m_entries[i].name).c_str());
        total -= m_entries[i].size;
        m_entries.erase(m_entries.begin() + (ptrdiff_t)i);
    }
}

std::string VideoCache::acquire(const std::string &url)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_ready)
        return {};
    std::string name = nameFor(url);
    auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry &e) { return e.name == name; });
    if (it == m_entries.end())
        return {};
    struct stat st;
    if (stat(pathOf(name).c_str(), &st) != 0 || (uint64_t)st.st_size != it->size) {
        // Deleted or damaged outside the app.
        remove(pathOf(name).c_str());
        m_entries.erase(it);
        saveIndex();
        return {};
    }
    it->used = (int64_t)time(nullptr);
    m_inUse = name;
    saveIndex();
    return pathOf(name);
}

void VideoCache::release()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_inUse.clear();
}

void VideoCache::store(const std::string &url, const std::string &data)
{
    if (data.empty() || data.size() > kMaxFileBytes)
        return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (data.size() > m_limit)
            return;  // off, or more than the whole cache
    }
    std::string name = nameFor(url);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_ready)
            return;
        if (std::any_of(m_entries.begin(), m_entries.end(), [&](const Entry &e) { return e.name == name; }))
            return;
    }
    // Written under a temporary name (not ".vid": init() deletes leftovers),
    // then renamed, outside the lock: the SD card is slow.
    std::string path = pathOf(name), tmp = path + ".part";
    uint64_t started = nowMs();
    FILE *f = fopen(tmp.c_str(), "wb");
    bool ok = f != nullptr;
    for (size_t at = 0; ok && at < data.size(); at += 1 << 20) {
        size_t n = std::min<size_t>(1 << 20, data.size() - at);
        ok = fwrite(data.data() + at, 1, n, f) == n;
    }
    if (f && fclose(f) != 0)
        ok = false;
    if (ok) {
        remove(path.c_str());
        ok = rename(tmp.c_str(), path.c_str()) == 0;
    }
    if (!ok) {
        remove(tmp.c_str());
        logf("videocache: couldn't save %s (SD card full?)", name.c_str());
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.push_back({name, (uint64_t)data.size(), (int64_t)time(nullptr)});
    evict();
    saveIndex();
    logf("videocache: saved %s, %llu MB in %llu ms", name.c_str(), (unsigned long long)(data.size() >> 20),
         (unsigned long long)(nowMs() - started));
}

size_t VideoCache::count() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries.size();
}

void VideoCache::setLimit(uint64_t bytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (bytes == m_limit)
        return;
    m_limit = bytes;
    if (!m_ready)
        return;
    evict();
    saveIndex();
}

uint64_t VideoCache::clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    uint64_t freed = 0;
    for (size_t i = 0; i < m_entries.size();) {
        if (m_entries[i].name == m_inUse) {
            i++;
            continue;
        }
        remove(pathOf(m_entries[i].name).c_str());
        freed += m_entries[i].size;
        m_entries.erase(m_entries.begin() + (ptrdiff_t)i);
    }
    saveIndex();
    logf("videocache: cleared, %llu MB freed", (unsigned long long)(freed >> 20));
    return freed;
}

uint64_t VideoCache::totalBytes() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    uint64_t total = 0;
    for (const auto &e : m_entries)
        total += e.size;
    return total;
}
