// SPDX-License-Identifier: MIT
//
// The speech models dictation can use (whisper.cpp's, from Hugging Face),
// and downloading one to the SD card. A model is checked against its
// SHA-256 before it is kept.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace speech {

struct ModelInfo {
    const char *id;      // "base.en"
    const char *label;   // shown in settings
    const char *file;    // on Hugging Face and the SD card
    uint64_t size;       // bytes
    const char *sha256;  // hex
};

// From fastest to most accurate.
const ModelInfo *models(int &count);
const ModelInfo *findModel(const std::string &id);
constexpr const char *kDefaultModel = "base.en";

// English-only models (".en") ignore the language setting.
bool englishOnly(const ModelInfo &m);

// Languages for the multilingual models: whisper's codes ("auto" detects).
struct Language {
    const char *code, *name;
};
const Language *languages(int &count);
const char *languageName(const std::string &code);

// Where models live: sdmc:/switch/OunceCord/models/<file>.
std::string modelPath(const ModelInfo &m);
// Downloaded and the right size.
bool modelPresent(const ModelInfo &m);

// Downloads one model on a background thread.
class ModelDownload {
public:
    ~ModelDownload();
    void start(const ModelInfo &m);
    void cancel();
    bool active() const { return m_thread.joinable() && !m_done; }
    bool done() const { return m_done; }
    bool ok() const { return m_ok; }
    std::string error() const;
    uint64_t received() const { return m_received; }
    uint64_t total() const { return m_total; }

private:
    std::thread m_thread;
    std::atomic<bool> m_done{false}, m_ok{false}, m_cancel{false};
    std::atomic<uint64_t> m_received{0}, m_total{0};
    mutable std::mutex m_mutex;
    std::string m_error;
    void run(ModelInfo m);
};

}  // namespace speech
