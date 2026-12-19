// SPDX-License-Identifier: MIT
//
// Dictation: listens to the microphone, notices when the speaker has
// stopped, and turns what was said into text with whisper.cpp.
//
// Two threads: the capture thread reads the microphone (or audio fed from
// the voice call, which owns it then), measures the level and decides when
// speech has ended; the transcriber loads the model, re-reads the clip
// every so often for live text while it grows, and does the final pass.
// The UI thread polls state(), partial() and takeResult().
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <pthread.h>

#include "speech/models.h"
#include "speech/recognizer.h"

namespace speech {

struct DictationOptions {
    std::string model_id = kDefaultModel;
    bool external_audio = false;  // audio comes through feed() (a voice call)
    int silence_ms = 1500;        // quiet this long after speech: done
    int no_speech_ms = 8000;      // nothing said this long: give up
    int max_ms = 60000;           // the longest clip
    std::string prompt;           // words and style to expect
    int threads = 4;
    bool gpu = true;                 // Vulkan, else the CPU
    std::string language = "auto";   // for multilingual models
};

class Dictation {
public:
    enum class State {
        Idle,
        Downloading,   // the model, first
        Listening,
        Transcribing,  // speech ended: the final pass
        Done,          // takeResult() has the text (or why there is none)
    };

    ~Dictation();
    // Starts listening (downloading the model first if it isn't there).
    void start(const DictationOptions &opt);
    // Audio from elsewhere (48 kHz mono), when external_audio.
    void feed(const std::vector<int16_t> &pcm);
    // Stop listening and transcribe what was said so far.
    void stop();
    // Stop and throw it away.
    void cancel();

    State state() const { return m_state; }
    bool active() const { return m_state != State::Idle && m_state != State::Done; }
    bool externalAudio() const { return m_opt.external_audio; }
    float level() const { return m_level; }        // 0..1, for a meter
    bool heardSpeech() const { return m_heard; }
    std::string partial() const;                    // live text so far
    uint64_t downloaded() const { return m_download.received(); }
    uint64_t downloadTotal() const { return m_download.total(); }
    // Once Done: the text (may be empty) and, if it failed, why.
    bool takeResult(std::string &text, std::string &error);

private:
    DictationOptions m_opt;
    std::atomic<State> m_state{State::Idle};
    std::atomic<bool> m_stop{false}, m_cancel{false}, m_captureDone{false}, m_heard{false};
    std::atomic<float> m_level{0};
    pthread_t m_capture{}, m_worker{};
    bool m_threads = false;

    mutable std::mutex m_mutex;
    std::vector<int16_t> m_audio;   // the clip so far
    std::vector<int16_t> m_fed;     // external audio not yet taken
    size_t m_voiceStart = 0, m_voiceEnd = 0;  // samples: first and last speech
    std::string m_partial;
    size_t m_partialCovers = 0;     // samples the partial was made from
    std::string m_result, m_error;
    bool m_taken = true;

    ModelDownload m_download;
    Recognizer m_recognizer;  // stays loaded between dictations

    static void *captureEntry(void *self);
    static void *workerEntry(void *self);
    void captureLoop();
    void workerLoop();
    void finish(const std::string &text, const std::string &error);
    void join();
};

// Tidies whisper's output: drops [BLANK_AUDIO]-style tags, sounds in
// brackets and the stock phrases it invents in silence; collapses spaces.
std::string cleanTranscript(const std::string &text);

}  // namespace speech
