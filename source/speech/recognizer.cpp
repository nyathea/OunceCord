// SPDX-License-Identifier: MIT
#include "speech/recognizer.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <string>

#include <whisper.h>

#include "util/util.h"

namespace speech {

namespace {

constexpr const char *kGpuMarker = "sdmc:/switch/OunceCord/models/gpu-trying";

bool mentions(const char *text, const char *word)
{
    std::string t(text);
    for (auto &c : t)
        c = (char)std::tolower((unsigned char)c);
    return t.find(word) != std::string::npos;
}

void whisperLog(enum ggml_log_level level, const char *text, void *)
{
    // Warnings, and what the GPU backend says about the device.
    if (!text || (level < GGML_LOG_LEVEL_WARN && !mentions(text, "vulkan") && !mentions(text, "backend")))
        return;
    std::string line(text);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
        line.pop_back();
    if (!line.empty())
        logf("whisper: %s", line.c_str());
}

void setMarker(bool on)
{
    if (!on) {
        remove(kGpuMarker);
        return;
    }
    if (FILE *f = fopen(kGpuMarker, "w"))
        fclose(f);
}

}  // namespace

bool gpuCrashedLastTime()
{
    FILE *f = fopen(kGpuMarker, "r");
    if (!f)
        return false;
    fclose(f);
    remove(kGpuMarker);
    logf("speech: the GPU path didn't finish last time");
    return true;
}

bool Recognizer::load(const std::string &path, bool gpu, std::string &error)
{
    if (m_ctx && path == m_path && gpu == m_wantGpu)
        return true;
    unload();
    static bool log_set = false;
    if (!log_set) {
        whisper_log_set(whisperLog, nullptr);
        log_set = true;
    }
    uint64_t started = nowMs();
    whisper_context_params cp = whisper_context_default_params();
    cp.use_gpu = gpu;
    cp.gpu_device = 0;
    if (gpu)
        setMarker(true);
    m_ctx = whisper_init_from_file_with_params(path.c_str(), cp);
    m_gpu = gpu && m_ctx;
    if (!m_ctx && gpu) {
        logf("speech: the GPU couldn't load the model; using the CPU");
        setMarker(false);
        cp.use_gpu = false;
        m_ctx = whisper_init_from_file_with_params(path.c_str(), cp);
    }
    m_wantGpu = gpu;
    m_gpuProven = false;
    if (!m_ctx) {
        error = "The speech model couldn't be loaded (damaged, or not enough memory).";
        return false;
    }
    m_path = path;
    logf("speech: loaded %s in %llu ms (%s, on the %s)", path.c_str(), (unsigned long long)(nowMs() - started),
         whisper_is_multilingual(m_ctx) ? "multilingual" : "English", m_gpu ? "GPU" : "CPU");
    return true;
}

void Recognizer::unload()
{
    if (m_ctx)
        whisper_free(m_ctx);
    if (m_gpu && !m_gpuProven)
        setMarker(false);  // closed cleanly
    m_ctx = nullptr;
    m_path.clear();
    m_gpu = false;
}

std::vector<float> Recognizer::to16k(const std::vector<int16_t> &in)
{
    // Windowed-sinc low-pass at 7.2 kHz (under 16 kHz's 8 kHz Nyquist),
    // then every third sample.
    constexpr int kTaps = 47, kHalf = kTaps / 2;
    static float taps[kTaps];
    static bool made = false;
    if (!made) {
        const double fc = 7200.0 / 48000.0;
        double sum = 0;
        for (int i = 0; i < kTaps; i++) {
            int n = i - kHalf;
            double sinc = n == 0 ? 2 * fc : std::sin(2 * M_PI * fc * n) / (M_PI * n);
            double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (kTaps - 1)) + 0.08 * std::cos(4 * M_PI * i / (kTaps - 1));
            taps[i] = (float)(sinc * w);
            sum += taps[i];
        }
        for (float &t : taps)
            t = (float)(t / sum);
        made = true;
    }
    std::vector<float> out;
    out.reserve(in.size() / 3 + 1);
    const int64_t n = (int64_t)in.size();
    for (int64_t c = 0; c < n; c += 3) {
        float acc = 0;
        for (int k = 0; k < kTaps; k++) {
            int64_t j = c + k - kHalf;
            if (j >= 0 && j < n)
                acc += taps[k] * in[(size_t)j];
        }
        out.push_back(acc / 32768.0f);
    }
    return out;
}

RecognizeResult Recognizer::transcribe(const std::vector<int16_t> &pcm48k, const RecognizeOptions &opt)
{
    RecognizeResult r;
    r.audio_ms = pcm48k.size() / 48;
    if (!m_ctx || pcm48k.empty())
        return r;
    uint64_t started = nowMs();
    std::vector<float> pcm = to16k(pcm48k);
    // whisper wants at least a second; pad short clips with silence.
    if (pcm.size() < 16000 + 1600)
        pcm.resize(16000 + 1600, 0.0f);

    whisper_full_params p = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    p.n_threads = opt.threads;
    p.language = opt.language.c_str();
    p.detect_language = false;  // "auto" as the language detects it, then transcribes
    p.translate = false;
    p.no_context = true;
    p.no_timestamps = true;
    p.single_segment = false;
    p.print_progress = false;
    p.print_realtime = false;
    p.print_special = false;
    p.print_timestamps = false;
    p.suppress_blank = true;
    p.suppress_nst = true;
    p.initial_prompt = opt.prompt.empty() ? nullptr : opt.prompt.c_str();
    int rc = whisper_full(m_ctx, p, pcm.data(), (int)pcm.size());
    if (rc != 0) {
        logf("speech: whisper_full failed (%d)", rc);
        return r;
    }
    const int n = whisper_full_n_segments(m_ctx);
    for (int i = 0; i < n; i++) {
        const char *t = whisper_full_get_segment_text(m_ctx, i);
        if (t)
            r.text += t;
    }
    // Leading space from the tokenizer.
    size_t a = r.text.find_first_not_of(' ');
    r.text = a == std::string::npos ? std::string() : r.text.substr(a);
    r.ms = nowMs() - started;
    if (m_gpu && !m_gpuProven) {
        m_gpuProven = true;
        setMarker(false);
    }
    int lang = whisper_full_lang_id(m_ctx);
    logf("speech: %llu ms of audio in %llu ms (%.2fx real time) on the %s, %d segments, language %s",
         (unsigned long long)r.audio_ms, (unsigned long long)r.ms,
         r.audio_ms ? (double)r.ms / (double)r.audio_ms : 0.0, m_gpu ? "GPU" : "CPU", n,
         lang >= 0 ? whisper_lang_str(lang) : "?");
    return r;
}

}  // namespace speech
