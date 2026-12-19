// SPDX-License-Identifier: MIT
//
// Develop builds only: Settings > Experimental > "Dictation test". Records a
// few seconds from the microphone, transcribes it with the chosen model
// (downloading it first if needed) and shows the text with timings, so the
// whole chain can be checked on the console before the real dictation UI.
#pragma once

#include <atomic>
#include <mutex>
#include <string>

#include <pthread.h>

#include "speech/models.h"
#include "speech/recognizer.h"

namespace speech {

class SelfTest {
public:
    ~SelfTest();
    // Starts a test with a model (by id). Ignored while one runs.
    void start(const std::string &model_id, bool gpu = true);
    void cancel();
    bool busy() const { return m_busy; }
    // One line for the settings row.
    std::string status() const;

private:
    enum class Stage { Idle, Downloading, Recording, Loading, Transcribing, Done, Failed };
    std::atomic<bool> m_busy{false}, m_cancel{false};
    std::atomic<Stage> m_stage{Stage::Idle};
    pthread_t m_thread{};
    bool m_started = false;
    mutable std::mutex m_mutex;
    std::string m_modelId, m_result, m_error;
    bool m_gpu = true;
    uint64_t m_recordStart = 0;
    ModelDownload m_download;
    Recognizer m_recognizer;  // kept loaded between tests

    static void *entry(void *self);
    void run();
    void join();
};

}  // namespace speech
