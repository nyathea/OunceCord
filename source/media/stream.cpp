// SPDX-License-Identifier: MIT
#include "media/stream.h"

#include <algorithm>
#include <cstring>

#include <switch.h>

#include "discord/cdn.h"
#include "discord/rest.h"
#include "net/http.h"
#include "util/util.h"

namespace {

std::string httpProblem(const HttpResponse &res)
{
    switch (res.status) {
    case 0: return "Couldn't download the video (" + (res.error.empty() ? std::string("network error") : res.error) + ").";
    case 403:
    case 404:
    case 410: return "This video's link has expired or the video was deleted.";
    case 429: return "Discord is limiting downloads right now. Try again in a moment.";
    default:
        if (res.status >= 500)
            return "Discord's media server had a problem (HTTP " + std::to_string(res.status) + "). Try again.";
        return "Couldn't download the video (HTTP " + std::to_string(res.status) + ").";
    }
}

HttpHeaders baseHeaders() { return {{"User-Agent", discord::Identity::get().userAgent()}}; }

}  // namespace

StreamSource::~StreamSource()
{
    abort();
    if (m_thread.joinable())
        m_thread.join();
}

void StreamSource::start(const std::string &url)
{
    if (!discord::cdn::splitImageUrl(url, m_host, m_path)) {
        setError("Can't play a video from there.");
        m_finished = true;
        return;
    }
    m_thread = std::thread(&StreamSource::run, this);
}

void StreamSource::setError(const std::string &e)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_error.empty())
            m_error = e;
        m_done = true;
    }
    m_cv.notify_all();
}

std::string StreamSource::error() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_error;
}

bool StreamSource::failed() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_error.empty();
}

void StreamSource::abort()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_aborted = true;
    }
    m_cv.notify_all();
}

void StreamSource::run()
{
    HttpClient http(m_host);
    uint64_t started = nowMs();
    bool sized = false;
    auto sink = [&](const char *p, size_t n) {
        if (m_aborted)
            return false;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!sized) {
            // No Content-Length: grow as it comes.
            if (m_data.size() + n > kMaxBytes)
                return false;
            m_data.append(p, n);
        } else {
            size_t room = m_data.size() - (size_t)m_have;
            n = std::min(n, room);
            memcpy(&m_data[(size_t)m_have], p, n);
        }
        m_have += n;
        m_cv.notify_all();
        return true;
    };
    HttpHeaders headers = baseHeaders();
    HttpResponse res;
    // Find the size first with a 1-byte Range request: cheap, and tells
    // whether ranges work.
    HttpHeaders probe = headers;
    probe.push_back({"Range", "bytes=0-0"});
    HttpResponse head = http.request("GET", m_path, probe);
    uint64_t total = 0;
    if (head.status == 206) {
        if (const std::string *cr = head.header("content-range")) {
            size_t slash = cr->rfind('/');
            if (slash != std::string::npos)
                total = strtoull(cr->c_str() + slash + 1, nullptr, 10);
        }
    } else if (head.status == 200) {
        // The server ignored the range and sent everything: use it.
        if (head.body.size() > kMaxBytes) {
            setError("That video is too big to play here.");
            m_finished = true;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_data = std::move(head.body);
            m_size = m_data.size();
            m_have = m_data.size();
            m_ready = true;
            m_done = true;
        }
        m_cv.notify_all();
        logf("stream: %s: whole file in one go, %llu bytes", m_host.c_str(), (unsigned long long)m_size.load());
        if (m_onComplete)
            m_onComplete(m_data);  // complete: nothing writes m_data now
        m_finished = true;
        return;
    } else {
        setError(httpProblem(head));
        logf("stream: %s: %d %s", m_host.c_str(), head.status, head.error.c_str());
        m_finished = true;
        return;
    }
    if (total == 0) {
        setError("Couldn't tell how big the video is.");
        m_finished = true;
        return;
    }
    if (total > kMaxBytes) {
        setError("That video is too big to play here (" + std::to_string(total >> 20) + " MB).");
        m_finished = true;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_data.resize((size_t)total);
        m_size = total;
        m_ready = true;
        sized = true;
    }
    m_cv.notify_all();
    logf("stream: %s: %llu bytes, downloading", m_host.c_str(), (unsigned long long)total);

    // Download from the start, resuming with a Range after a dropped
    // connection (a few times).
    int retries = 0;
    while (m_have < total && !m_aborted) {
        HttpHeaders h = headers;
        if (m_have > 0)
            h.push_back({"Range", "bytes=" + std::to_string(m_have.load()) + "-"});
        uint64_t before = m_have;
        res = http.stream(m_path, h, sink, [&] { return !m_aborted.load(); });
        if (m_aborted)
            break;
        if (res.status == 200 && before > 0) {
            // Range ignored on the resume: it started again from 0.
            setError("The download was interrupted.");
            break;
        }
        if (m_have >= total)
            break;
        if (m_have > before)
            retries = 0;
        if (res.status != 0 && res.status != 200 && res.status != 206) {
            setError(httpProblem(res));
            break;
        }
        if (++retries > 3) {
            setError(httpProblem(res));
            break;
        }
        logf("stream: connection dropped at %llu bytes (%s), resuming", (unsigned long long)m_have.load(),
             res.error.c_str());
        svcSleepThread(500'000'000LL * retries);
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_done = true;
    }
    m_cv.notify_all();
    uint64_t ms = std::max<uint64_t>(1, nowMs() - started);
    logf("stream: %s after %llu ms (%llu KB/s)", m_have >= total ? "done" : m_aborted ? "stopped" : "failed",
         (unsigned long long)ms, (unsigned long long)(m_have / ms));
    if (m_have >= total && m_onComplete)
        m_onComplete(m_data);  // complete: nothing writes m_data now
    m_finished = true;
}

void StreamSource::interrupt()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_interrupts++;
    }
    m_cv.notify_all();
}

bool StreamSource::waitReady()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_cv.wait(lock, [&] { return m_ready.load() || m_done.load() || m_aborted.load() || !m_error.empty(); });
    return m_ready && !m_aborted;
}

bool StreamSource::fromChunks(uint64_t offset, void *out, size_t size)
{
    for (auto it = m_chunks.rbegin(); it != m_chunks.rend(); ++it)
        if (offset >= it->offset && offset + size <= it->offset + it->data.size()) {
            memcpy(out, it->data.data() + (offset - it->offset), size);
            return true;
        }
    return false;
}

bool StreamSource::fetchRange(uint64_t offset, size_t size, uint32_t gen)
{
    uint64_t len = std::max<uint64_t>(size, kRangeSize);
    len = std::min<uint64_t>(len, m_size - offset);
    HttpClient http(m_host);
    HttpHeaders h = baseHeaders();
    h.push_back({"Range", "bytes=" + std::to_string(offset) + "-" + std::to_string(offset + len - 1)});
    Chunk c;
    c.offset = offset;
    c.data.reserve((size_t)len);
    HttpResponse res = http.stream(
        m_path, h,
        [&](const char *p, size_t n) {
            c.data.append(p, n);
            return !m_aborted && m_interrupts == gen;
        },
        [&] { return !m_aborted && m_interrupts == gen; });
    if (res.status != 206 || c.data.size() < size)
        return false;
    m_chunks.push_back(std::move(c));
    while (m_chunks.size() > kMaxChunks)
        m_chunks.pop_front();
    return true;
}

bool StreamSource::read(uint64_t offset, void *out, size_t size)
{
    const uint64_t total = m_size;
    if (!m_ready || offset > total || size > total - offset)
        return false;
    if (size == 0)
        return true;
    const uint32_t gen = m_interrupts;
    // Far past the download: fetch that part on its own.
    if (offset > m_have + kJump) {
        std::lock_guard<std::mutex> range(m_rangeMutex);
        if (fromChunks(offset, out, size))
            return true;
        if (offset > m_have + kJump && !m_aborted) {
            m_waiting++;
            bool ok = fetchRange(offset, size, gen);
            m_waiting--;
            if (ok && fromChunks(offset, out, size))
                return true;
            if (m_aborted || m_interrupts != gen)
                return false;
            // Range fetch failed: wait for the download instead.
        }
    }
    std::unique_lock<std::mutex> lock(m_mutex);
    if (m_have < offset + size) {
        m_waiting++;
        m_cv.wait(lock, [&] {
            return m_have >= offset + size || m_done.load() || m_aborted.load() || m_interrupts != gen;
        });
        m_waiting--;
    }
    if (m_have < offset + size)
        return false;
    memcpy(out, m_data.data() + offset, size);
    return true;
}
