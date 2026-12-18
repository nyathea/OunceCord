// SPDX-License-Identifier: MIT
//
// Random-access byte sources for the demuxer: a downloaded file in memory,
// a file on the SD card, or one still downloading (media/stream.h). read()
// is thread-safe.
#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>

class MediaSource {
public:
    virtual ~MediaSource() = default;
    virtual uint64_t size() const = 0;
    virtual bool read(uint64_t offset, void *out, size_t size) = 0;
    // For sources that arrive over time (StreamSource):
    // stop waiting: reads blocked for data fail at once.
    virtual void abort() {}
    // Makes reads waiting right now fail, without stopping the source (a
    // seek or stop in the player).
    virtual void interrupt() {}
    // Why reads failed, if the source knows.
    virtual std::string error() const { return {}; }
    // A read is waiting for data that hasn't arrived.
    virtual bool starving() const { return false; }
    // Waits until size() is known. False if the source failed first.
    virtual bool waitReady() { return true; }
};

class MemorySource : public MediaSource {
public:
    explicit MemorySource(std::string data) : m_data(std::move(data)) {}
    uint64_t size() const override { return m_data.size(); }
    bool read(uint64_t offset, void *out, size_t size) override;

private:
    std::string m_data;
};

class FileSource : public MediaSource {
public:
    ~FileSource() override;
    bool open(const std::string &path);
    uint64_t size() const override { return m_size; }
    bool read(uint64_t offset, void *out, size_t size) override;

private:
    std::mutex m_mutex;
    FILE *m_file = nullptr;
    uint64_t m_size = 0;
};
