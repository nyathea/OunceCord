// SPDX-License-Identifier: MIT
//
// A video file read while it downloads. A background thread fetches it from
// the start into memory; read() waits for the bytes it needs. A read far
// past what has arrived (an MP4 whose index is at the end, or a seek ahead)
// fetches just that part with a Range request instead of waiting for the
// whole file. abort() makes waiting reads fail and stops the download soon
// after; the destructor waits for the download thread, so keep a finished()
// check before dropping the last reference on the UI thread.
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "media/source.h"

class StreamSource : public MediaSource {
public:
    static constexpr uint64_t kMaxBytes = 400ull << 20;

    ~StreamSource() override;
    // Called on the download thread with the whole file once it has all
    // arrived (to keep it in the video cache). Set before start().
    void onComplete(std::function<void(const std::string &)> fn) { m_onComplete = std::move(fn); }
    // Starts downloading. The size is known once ready().
    void start(const std::string &url);

    // MediaSource. size() is 0 until ready().
    uint64_t size() const override { return m_size; }
    bool read(uint64_t offset, void *out, size_t size) override;
    void abort() override;
    void interrupt() override;
    std::string error() const override;
    bool starving() const override { return m_waiting > 0; }

    // Waits until the size is known (or the download failed / aborted).
    // True when the file can be read.
    bool waitReady() override;
    bool ready() const { return m_ready; }
    uint64_t downloaded() const { return m_have; }
    bool finished() const { return m_finished; }  // the download thread ended
    bool failed() const;

private:
    struct Chunk {
        uint64_t offset = 0;
        std::string data;
    };
    static constexpr uint64_t kJump = 3ull << 20;       // further than this: fetch the range
    static constexpr size_t kRangeSize = 2u << 20;      // bytes per range fetch
    static constexpr size_t kMaxChunks = 12;

    std::string m_host, m_path;
    std::function<void(const std::string &)> m_onComplete;
    std::thread m_thread;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::string m_data;  // the file, filled from the start
    std::atomic<uint64_t> m_size{0};
    std::atomic<uint64_t> m_have{0};
    std::atomic<bool> m_ready{false}, m_done{false}, m_aborted{false}, m_finished{false};
    std::atomic<int> m_waiting{0};
    std::atomic<uint32_t> m_interrupts{0};
    std::string m_error;

    std::mutex m_rangeMutex;  // one range fetch at a time
    std::deque<Chunk> m_chunks;  // newest at the back

    void run();
    void setError(const std::string &e);
    bool fromChunks(uint64_t offset, void *out, size_t size);
    bool fetchRange(uint64_t offset, size_t size, uint32_t gen);
};
