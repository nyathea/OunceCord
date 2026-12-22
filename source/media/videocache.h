// SPDX-License-Identifier: MIT
//
// Videos played before, kept on the SD card so they open at once the next
// time. A video is saved once its download finishes. When the cache grows
// past kMaxBytes, the videos played longest ago are deleted until it fits.
// An index file remembers each video's size and when it was last played.
// Thread-safe: downloads save from their own threads.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class VideoCache {
public:
    static constexpr uint64_t kMaxBytes = 1ull << 30;
    static constexpr uint64_t kMaxFileBytes = 256ull << 20;  // bigger videos aren't kept

    // Loads the index and tidies the folder (left-over partial files, files
    // the index doesn't know).
    void init();
    // The cached file for a video URL, or "" if it isn't cached. Marks it as
    // just played, and keeps it from being deleted until release().
    std::string acquire(const std::string &url);
    void release();
    // Saves a downloaded video, then deletes old ones past the limit.
    void store(const std::string &url, const std::string &data);

private:
    struct Entry {
        std::string name;
        uint64_t size = 0;
        int64_t used = 0;  // unix time last played
    };
    std::mutex m_mutex;
    std::vector<Entry> m_entries;
    std::string m_inUse;  // file name being played
    bool m_ready = false;

    static std::string nameFor(const std::string &url);
    static std::string pathOf(const std::string &name);
    void saveIndex();  // with m_mutex held
    void evict();      // with m_mutex held
};
