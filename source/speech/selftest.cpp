// SPDX-License-Identifier: MIT
#include "speech/selftest.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <switch.h>

#include "speech/mic.h"
#include "util/util.h"

namespace speech {

namespace {
constexpr uint64_t kRecordMs = 5000;
constexpr size_t kStackSize = 2u << 20;  // whisper's decoder is deep
}  // namespace

SelfTest::~SelfTest() { cancel(); }

void SelfTest::join()
{
    if (m_started) {
        pthread_join(m_thread, nullptr);
        m_started = false;
    }
}

void SelfTest::cancel()
{
    m_cancel = true;
    m_download.cancel();
    join();
}

void SelfTest::start(const std::string &model_id, bool gpu)
{
    if (m_busy)
        return;
    join();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_modelId = model_id;
        m_gpu = gpu;
        m_result.clear();
        m_error.clear();
    }
    m_cancel = false;
    m_busy = true;
    m_stage = Stage::Idle;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kStackSize);
    m_started = pthread_create(&m_thread, &attr, &SelfTest::entry, this) == 0;
    pthread_attr_destroy(&attr);
    if (!m_started) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_error = "Couldn't start the test thread.";
        m_stage = Stage::Failed;
        m_busy = false;
    }
}

void *SelfTest::entry(void *self)
{
    ((SelfTest *)self)->run();
    return nullptr;
}

void SelfTest::run()
{
    auto fail = [&](const std::string &e) {
        logf("speech test: %s", e.c_str());
        std::lock_guard<std::mutex> lock(m_mutex);
        m_error = e;
        m_stage = Stage::Failed;
        m_busy = false;
    };
    std::string id;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        id = m_modelId;
    }
    const ModelInfo *model = findModel(id);
    if (!model)
        return fail("Unknown model.");
    if (!modelPresent(*model)) {
        m_stage = Stage::Downloading;
        m_download.start(*model);
        while (!m_download.done() && !m_cancel)
            svcSleepThread(50'000'000);
        if (m_cancel)
            return fail("Cancelled.");
        if (!m_download.ok())
            return fail(m_download.error());
    }

    // Record.
    Microphone mic;
    if (!mic.open())
        return fail("Couldn't open the microphone.");
    m_stage = Stage::Recording;
    m_recordStart = nowMs();
    std::vector<int16_t> pcm;
    pcm.reserve(48 * kRecordMs);
    while (nowMs() - m_recordStart < kRecordMs && !m_cancel) {
        mic.read(pcm);
        svcSleepThread(10'000'000);
    }
    mic.read(pcm);
    mic.close();
    if (m_cancel)
        return fail("Cancelled.");
    int peak = 0;
    for (int16_t s : pcm)
        peak = std::max(peak, std::abs((int)s));
    logf("speech test: recorded %zu samples, peak %d", pcm.size(), peak);

    m_stage = Stage::Loading;
    std::string error;
    if (!m_recognizer.load(modelPath(*model), m_gpu, error))
        return fail(error);
    m_stage = Stage::Transcribing;
    RecognizeOptions opt;
    opt.language = englishOnly(*model) ? "en" : "auto";
    RecognizeResult r = m_recognizer.transcribe(pcm, opt);
    logf("speech test: \"%s\"", r.text.c_str());
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        char timing[96];
        snprintf(timing, sizeof(timing), " (%.1fs for %.1fs of audio, %s)", r.ms / 1000.0, r.audio_ms / 1000.0,
                 m_recognizer.onGpu() ? "GPU" : "CPU");
        m_result = (r.text.empty() ? std::string("(nothing heard)") : "\"" + r.text + "\"") + timing;
        m_stage = Stage::Done;
    }
    m_busy = false;
}

std::string SelfTest::status() const
{
    switch (m_stage.load()) {
    case Stage::Idle: return m_busy ? "Starting..." : "Records 5 seconds, then shows what it heard.";
    case Stage::Downloading: {
        uint64_t got = m_download.received(), total = m_download.total();
        return "Downloading the model: " + std::to_string(got >> 20) + " of " + std::to_string(total >> 20) + " MB";
    }
    case Stage::Recording: {
        uint64_t left = kRecordMs - std::min(kRecordMs, nowMs() - m_recordStart);
        return "Speak now... " + std::to_string((left + 999) / 1000) + "s";
    }
    case Stage::Loading: return "Loading the model...";
    case Stage::Transcribing: return "Transcribing...";
    case Stage::Done: {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_result;
    }
    case Stage::Failed: {
        std::lock_guard<std::mutex> lock(m_mutex);
        return "Failed: " + m_error;
    }
    }
    return {};
}

}  // namespace speech
