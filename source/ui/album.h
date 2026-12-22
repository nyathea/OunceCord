// SPDX-License-Identifier: MIT
//
// The console's screenshot album, for attaching pictures. Lists from the
// album service (caps:a, which has ready-made thumbnails) and also scans the
// album folders directly (system memory and microSD via the image directory
// file systems, and sdmc:/Nintendo/Album), since the service's listing can
// leave files out. Duplicates are merged. Video clips are listed too.
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

#include <switch.h>

#include "util/albumfile.h"

class Album {
public:
    static constexpr size_t kMaxItems = 3000;              // newest first
    static constexpr uint64_t kMaxFileBytes = 20u << 20;   // pictures: Discord's upload limit without Nitro
    static constexpr uint64_t kMaxVideoBytes = 500u << 20; // videos: Nitro's limit

    struct Item {
        std::string key;  // image-cache path of the thumbnail ("local:album/...")
        album::Date date;
        uint64_t size = 0;
        bool caps = false;
        CapsAlbumFileId id{};  // when caps
        std::string path;      // otherwise, a file path (sdmc:/..., albumnand:/...)
        bool saved = false;    // from the Saved folder (any picture, named by the user)
        std::string name;      // saved: the file name
        bool video = false;    // an MP4 clip
        bool sd = false;       // on the microSD card (else the console's memory)

        std::string label() const { return saved ? name : date.label(); }
        std::string uploadName() const { return saved ? name : video ? date.videoFileName() : date.fileName(); }
        std::string contentType() const;
    };

    // Lists the screenshots (and clips when videos are on). False (with
    // error()) when none could be read.
    bool refresh();
    // The same on a thread of its own: items() keeps what was found before
    // until poll() (on the main thread) takes the new list. One at a time.
    void refreshAsync();
    // Takes a finished background listing; true when items() changed.
    bool poll();
    bool refreshing() const { return m_running; }
    bool listed() const { return m_listed; }  // a listing has finished at least once
    void setVideos(bool on) { m_videos = on; }
    const std::vector<Item> &items() const { return m_items; }
    // How many of items() are in the console's memory and on the microSD card.
    void counts(int &system, int &sd) const;
    // Pictures in config::kSavedDir, newest first.
    bool refreshSaved();
    const std::vector<Item> &saved() const { return m_saved; }
    const std::string &savedError() const { return m_savedError; }
    const std::string &error() const { return m_error; }
    void exit();

    // For the image cache's local loader; thread-safe.
    bool loadThumbnail(const std::string &key, std::string &jpeg);
    // The whole file, for sending; fails above max_bytes (the upload limit).
    bool loadFile(const Item &item, std::string &data, std::string &error, uint64_t max_bytes);

private:
    std::mutex m_mutex;  // guards m_byKey and caps calls
    std::vector<Item> m_items, m_saved;
    // Background listing.
    std::thread m_thread;
    std::atomic<bool> m_running{false}, m_done{false};
    std::vector<Item> m_found;   // its result, for poll()
    std::string m_foundError;
    bool m_listed = false;
    void list(bool videos, std::vector<Item> &items, std::string &error);
    std::string m_savedError;
    void index();  // rebuilds m_byKey; call with m_mutex held
    std::map<std::string, Item> m_byKey;
    std::string m_error;
    bool m_capsTried = false, m_capsOk = false;
    bool m_videos = false;
    bool m_mountTried = false;
    std::vector<std::string> m_mounts;  // mounted image directories ("albumnand:")

    void listCaps(std::vector<Item> &out);
    // Scans root/YYYY/MM/DD/*.jpg (and root/Extra/<id>/YYYY/...).
    void listDir(const std::string &root, std::vector<Item> &out, int &skipped, std::string &example);
};
