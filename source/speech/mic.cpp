// SPDX-License-Identifier: MIT
#include "speech/mic.h"

#include <algorithm>
#include <cstring>

#include <malloc.h>
#include <switch.h>

#include "util/util.h"

namespace speech {

struct Microphone::Impl {
    AudioInBuffer in[kBuffers] = {};
    void *mem[kBuffers] = {};
};

bool Microphone::open()
{
    if (m_open)
        return true;
    Result rc = audinInitialize();
    if (R_FAILED(rc)) {
        logf("speech: audinInitialize failed 0x%x", rc);
        return false;
    }
    if (audinGetSampleRate() != 48000 || audinGetChannelCount() != 2 || audinGetPcmFormat() != PcmFormat_Int16) {
        logf("speech: microphone format %u Hz x%u isn't supported", (unsigned)audinGetSampleRate(),
             (unsigned)audinGetChannelCount());
        audinExit();
        return false;
    }
    m = new Impl;
    for (int i = 0; i < kBuffers; i++) {
        m->mem[i] = memalign(0x1000, kBytes);
        if (!m->mem[i]) {
            m_open = true;
            close();
            return false;
        }
        memset(m->mem[i], 0, kBytes);
        m->in[i].buffer = m->mem[i];
        m->in[i].buffer_size = kBytes;
        m->in[i].data_size = kBytes;
        audinAppendAudioInBuffer(&m->in[i]);
    }
    rc = audinStartAudioIn();
    if (R_FAILED(rc)) {
        logf("speech: audinStartAudioIn failed 0x%x", rc);
        m_open = true;
        close();
        return false;
    }
    m_open = true;
    return true;
}

void Microphone::close()
{
    if (!m_open)
        return;
    audinStopAudioIn();
    audinExit();  // releases the buffers
    if (m) {
        for (void *p : m->mem)
            free(p);
        delete m;
        m = nullptr;
    }
    m_open = false;
}

void Microphone::read(std::vector<int16_t> &out)
{
    if (!m_open)
        return;
    for (int k = 0; k < kBuffers; k++) {
        AudioInBuffer *released = nullptr;
        u32 count = 0;
        if (R_FAILED(audinGetReleasedAudioInBuffer(&released, &count)) || !count || !released)
            break;
        const int16_t *pcm = (const int16_t *)released->buffer;
        size_t frames = std::min<size_t>(released->data_size, kBytes) / 4;
        // One channel may be silent: take the louder.
        int64_t e[2] = {};
        for (size_t i = 0; i < frames; i++) {
            e[0] += (int64_t)pcm[i * 2] * pcm[i * 2];
            e[1] += (int64_t)pcm[i * 2 + 1] * pcm[i * 2 + 1];
        }
        int ch = e[1] > e[0] ? 1 : 0;
        for (size_t i = 0; i < frames; i++)
            out.push_back(pcm[i * 2 + ch]);
        released->data_size = kBytes;
        audinAppendAudioInBuffer(released);
    }
}

}  // namespace speech
