// SPDX-License-Identifier: MIT
//
// The console's microphone for dictation outside a voice call (in a call,
// the voice thread owns it). audin at 48 kHz 16-bit stereo, handed out as
// mono (the louder channel). Poll read() often; nothing blocks.
#pragma once

#include <cstdint>
#include <vector>

namespace speech {

class Microphone {
public:
    ~Microphone() { close(); }
    bool open();
    void close();
    bool isOpen() const { return m_open; }
    // Appends what has arrived since the last call (48 kHz mono).
    void read(std::vector<int16_t> &out);

private:
    static constexpr int kBuffers = 4;
    static constexpr size_t kBytes = 0x1000;  // 1024 stereo samples, about 21 ms
    bool m_open = false;
    struct Impl;
    Impl *m = nullptr;
};

}  // namespace speech
