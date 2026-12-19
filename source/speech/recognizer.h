// SPDX-License-Identifier: MIT
//
// Speech to text with whisper.cpp on the CPU. Load a model once, then
// transcribe clips of 48 kHz mono audio (resampled to whisper's 16 kHz).
// Not thread-safe: use from one thread at a time (it is slow; never the UI
// thread).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct whisper_context;

namespace speech {

struct RecognizeOptions {
    std::string language = "en";  // "auto" detects it (multilingual models)
    std::string prompt;           // words and style to expect
    int threads = 4;
};

struct RecognizeResult {
    std::string text;
    uint64_t ms = 0;          // how long it took
    uint64_t audio_ms = 0;    // how long the clip was
};

class Recognizer {
public:
    ~Recognizer() { unload(); }
    // gpu: run on the GPU (Vulkan), falling back to the CPU if it can't.
    bool load(const std::string &path, bool gpu, std::string &error);
    bool onGpu() const { return m_gpu; }
    void unload();
    bool loaded() const { return m_ctx != nullptr; }
    const std::string &path() const { return m_path; }
    RecognizeResult transcribe(const std::vector<int16_t> &pcm48k, const RecognizeOptions &opt);

    // 48 kHz 16-bit to 16 kHz float, low-passed first.
    static std::vector<float> to16k(const std::vector<int16_t> &pcm48k);

private:
    whisper_context *m_ctx = nullptr;
    std::string m_path;
    bool m_gpu = false, m_wantGpu = false;
    bool m_gpuProven = false;  // a transcription has finished on the GPU
};

// The GPU path is new: a marker file is kept while it is unproven (from
// loading until the first transcription finishes). Found at startup, it
// means the app died there last time; this removes it and returns true.
bool gpuCrashedLastTime();

}  // namespace speech
