// SPDX-License-Identifier: MIT
#include "speech/dictation.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include <switch.h>

#include "speech/mic.h"
#include "util/util.h"

namespace speech {

namespace {

constexpr int kRate = 48000;
constexpr size_t kChunk = 960;            // 20 ms: the level is measured per chunk
constexpr double kMinRms = 300;           // quieter than this is never speech
constexpr double kOverNoise = 3.0;        // speech: this far over the background
constexpr int kStartChunks = 3;           // 60 ms of loud sound before it counts as speech
constexpr size_t kLeadSamples = kRate * 3 / 10;   // kept before the first speech
constexpr size_t kTailSamples = kRate * 4 / 10;   // and after the last
constexpr size_t kPartialStep = kRate;            // new audio before the live text is redone
constexpr size_t kPartialMax = (size_t)kRate * 30;  // past this, no more live text (too slow)
constexpr size_t kStackSize = 2u << 20;

size_t msToSamples(int ms) { return (size_t)ms * (kRate / 1000); }

bool spawn(pthread_t &t, void *(*fn)(void *), void *arg)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kStackSize);
    bool ok = pthread_create(&t, &attr, fn, arg) == 0;
    pthread_attr_destroy(&attr);
    return ok;
}

std::string lower(std::string s)
{
    for (auto &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}

}  // namespace

std::string cleanTranscript(const std::string &in)
{
    // Tags and sounds: [BLANK_AUDIO], [Music], (laughs), *coughs*.
    std::string s;
    int depth = 0;
    char close = 0;
    for (char c : in) {
        if (!depth && (c == '[' || c == '(' || c == '*')) {
            depth = 1;
            close = c == '[' ? ']' : c == '(' ? ')' : '*';
            continue;
        }
        if (depth) {
            if (c == close)
                depth = 0;
            continue;
        }
        s += c;
    }
    // Collapse whitespace (whisper's segments start with a space).
    std::string out;
    bool space = false;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = !out.empty();
            continue;
        }
        if (space)
            out += ' ';
        space = false;
        out += c;
    }
    // Lines whisper makes up from silence or noise.
    static const char *invented[] = {"thank you.", "thank you", "thanks for watching!", "thanks for watching.",
                                     "thank you for watching.", "thank you for watching!", "you", "bye.",
                                     "please subscribe.", "subtitles by the amara.org community"};
    std::string l = lower(out);
    for (const char *p : invented)
        if (l == p)
            return {};
    return out;
}

Dictation::~Dictation() { cancel(); }

void Dictation::join()
{
    if (!m_threads)
        return;
    pthread_join(m_capture, nullptr);
    pthread_join(m_worker, nullptr);
    m_threads = false;
}

void Dictation::start(const DictationOptions &opt)
{
    if (active())
        return;
    join();
    m_opt = opt;
    m_stop = false;
    m_cancel = false;
    m_captureDone = false;
    m_heard = false;
    m_level = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_audio.clear();
        m_audio.reserve(msToSamples(opt.max_ms));
        m_fed.clear();
        m_voiceStart = m_voiceEnd = 0;
        m_partial.clear();
        m_partialCovers = 0;
        m_result.clear();
        m_error.clear();
        m_taken = false;
        m_state = State::Idle;
    }
    const ModelInfo *model = findModel(opt.model_id);
    if (!model) {
        finish({}, "Unknown speech model.");
        return;
    }
    if (!modelPresent(*model)) {
        m_state = State::Downloading;
        m_download.start(*model);
    } else {
        m_state = State::Listening;
    }
    bool a = spawn(m_capture, &Dictation::captureEntry, this);
    bool b = a && spawn(m_worker, &Dictation::workerEntry, this);
    if (!b) {
        m_cancel = true;
        if (a)
            pthread_join(m_capture, nullptr);
        finish({}, "Couldn't start dictation.");
        return;
    }
    m_threads = true;
    logf("dictation: started (%s, %s)", opt.model_id.c_str(), opt.external_audio ? "call microphone" : "microphone");
}

void Dictation::feed(const std::vector<int16_t> &pcm)
{
    if (pcm.empty() || m_state != State::Listening)
        return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fed.insert(m_fed.end(), pcm.begin(), pcm.end());
}

void Dictation::stop() { m_stop = true; }

void Dictation::cancel()
{
    m_cancel = true;
    m_stop = true;
    m_download.cancel();
    join();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_taken = true;
    m_state = State::Idle;
}

std::string Dictation::partial() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_partial;
}

bool Dictation::takeResult(std::string &text, std::string &error)
{
    if (m_state != State::Done)
        return false;
    join();
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_taken)
        return false;
    text = m_result;
    error = m_error;
    m_taken = true;
    m_state = State::Idle;
    return true;
}

void Dictation::finish(const std::string &text, const std::string &error)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_state == State::Done)
            return;  // the first reason stands
        m_result = text;
        m_error = error;
    }
    m_level = 0;
    m_state = State::Done;
    if (!error.empty())
        logf("dictation: %s", error.c_str());
}

void *Dictation::captureEntry(void *self)
{
    ((Dictation *)self)->captureLoop();
    return nullptr;
}

void *Dictation::workerEntry(void *self)
{
    ((Dictation *)self)->workerLoop();
    return nullptr;
}

void Dictation::captureLoop()
{
    // Wait for the model download (the worker watches it).
    while (m_state == State::Downloading && !m_cancel)
        svcSleepThread(20'000'000);
    if (m_cancel || m_state != State::Listening) {
        m_captureDone = true;
        return;
    }
    Microphone mic;
    if (!m_opt.external_audio && !mic.open()) {
        m_captureDone = true;
        m_cancel = true;  // tells the worker
        finish({}, "Couldn't open the microphone.");
        return;
    }
    const size_t silence = msToSamples(m_opt.silence_ms), no_speech = msToSamples(m_opt.no_speech_ms),
                 max = msToSamples(m_opt.max_ms);
    std::vector<int16_t> in;
    size_t measured = 0;  // samples of m_audio measured so far
    double noise = 200, smooth = 0;
    int loud_run = 0;
    bool heard = false;
    size_t voice_end = 0;
    const char *why = "stopped";
    while (!m_stop && !m_cancel) {
        in.clear();
        if (m_opt.external_audio) {
            std::lock_guard<std::mutex> lock(m_mutex);
            in.swap(m_fed);
        } else {
            mic.read(in);
        }
        size_t total;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_audio.insert(m_audio.end(), in.begin(), in.end());
            if (m_audio.size() > max)
                m_audio.resize(max);
            total = m_audio.size();
        }
        // Measure each new 20 ms.
        while (measured + kChunk <= total) {
            double sum = 0;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (size_t i = 0; i < kChunk; i++) {
                    double v = m_audio[measured + i];
                    sum += v * v;
                }
            }
            double rms = std::sqrt(sum / kChunk);
            // The background: follows quiet down fast, loud up slowly.
            noise = rms < noise ? noise * 0.9 + rms * 0.1 : noise * 0.995 + rms * 0.005;
            noise = std::max(noise, 30.0);
            bool loud = rms >= std::max(kMinRms, noise * kOverNoise);
            loud_run = loud ? loud_run + 1 : 0;
            if (loud_run >= kStartChunks) {
                if (!heard) {
                    heard = true;
                    m_heard = true;
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_voiceStart = measured + kChunk > kChunk * kStartChunks ? measured + kChunk - kChunk * kStartChunks : 0;
                }
                voice_end = measured + kChunk;
                std::lock_guard<std::mutex> lock(m_mutex);
                m_voiceEnd = voice_end;
            }
            // The meter: log scale, about 40 dB of range, eased.
            double db = 20 * std::log10(std::max(rms, 1.0) / 32768.0);
            double lv = std::clamp((db + 55) / 40, 0.0, 1.0);
            smooth = lv > smooth ? lv : smooth * 0.85 + lv * 0.15;
            m_level = (float)smooth;
            measured += kChunk;
        }
        if (heard && measured >= voice_end + silence) {
            why = "quiet after speech";
            break;
        }
        if (!heard && measured >= no_speech) {
            why = "nothing heard";
            break;
        }
        if (total >= max) {
            why = "longest clip";
            break;
        }
        svcSleepThread(10'000'000);
    }
    mic.close();
    logf("dictation: listening ended (%s) after %.1fs", m_cancel ? "cancelled" : why, measured / (double)kRate);
    m_level = 0;
    m_captureDone = true;
}

void Dictation::workerLoop()
{
    if (m_state == State::Downloading) {
        while (!m_download.done() && !m_cancel)
            svcSleepThread(50'000'000);
        if (m_cancel)
            return finish({}, {});
        if (!m_download.ok())
            return finish({}, m_download.error());
        m_state = State::Listening;
    }
    const ModelInfo *model = findModel(m_opt.model_id);
    std::string error;
    if (!m_recognizer.load(modelPath(*model), m_opt.gpu, error)) {
        m_cancel = true;
        while (!m_captureDone)
            svcSleepThread(10'000'000);
        return finish({}, error);
    }
    RecognizeOptions ro;
    ro.language = englishOnly(*model) ? "en" : m_opt.language;
    ro.prompt = m_opt.prompt;
    ro.threads = m_opt.threads;

    // Live text while listening: redo the clip whenever a second more of it
    // has come in (and something has been said).
    while (!m_captureDone && !m_cancel) {
        std::vector<int16_t> clip;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_heard && m_audio.size() <= kPartialMax && m_audio.size() >= m_partialCovers + kPartialStep) {
                size_t from = m_voiceStart > kLeadSamples ? m_voiceStart - kLeadSamples : 0;
                clip.assign(m_audio.begin() + (ptrdiff_t)from, m_audio.end());
                m_partialCovers = m_audio.size();
            }
        }
        if (clip.empty()) {
            svcSleepThread(30'000'000);
            continue;
        }
        size_t covers = m_partialCovers;
        RecognizeResult r = m_recognizer.transcribe(clip, ro);
        std::lock_guard<std::mutex> lock(m_mutex);
        m_partial = cleanTranscript(r.text);
        m_partialCovers = covers;
    }
    if (m_cancel)
        return finish({}, {});
    m_state = State::Transcribing;

    // The final pass, over the speech (with a little either side).
    std::vector<int16_t> clip;
    bool reuse = false;
    std::string reused;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_heard)
            return finish({}, "Didn't hear anything.");
        size_t from = m_voiceStart > kLeadSamples ? m_voiceStart - kLeadSamples : 0;
        size_t to = std::min(m_audio.size(), m_voiceEnd + kTailSamples);
        // The live text already covers all of the speech: use it.
        if (!m_partial.empty() && m_partialCovers >= to) {
            reuse = true;
            reused = m_partial;
        } else {
            clip.assign(m_audio.begin() + (ptrdiff_t)from, m_audio.begin() + (ptrdiff_t)to);
        }
    }
    if (reuse) {
        logf("dictation: the live text covers it all");
        return finish(reused, {});
    }
    RecognizeResult r = m_recognizer.transcribe(clip, ro);
    if (m_cancel)
        return finish({}, {});
    std::string text = cleanTranscript(r.text);
    finish(text, text.empty() ? "Couldn't make out any words." : std::string());
}

}  // namespace speech
