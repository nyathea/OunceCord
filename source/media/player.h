// SPDX-License-Identifier: MIT
//
// Plays a video file (MP4/MOV or MKV/WebM) read by FFmpeg. H.264, VP9, VP8
// and AV1 go to the console's hardware decoder (libounce's VideoDecoder);
// what it can't take (HEVC, 10-bit, H.264 and VP9 over 1080p) is decoded by
// FFmpeg on the CPU. Sound in any format FFmpeg decodes (AAC, Opus, Vorbis,
// MP3, FLAC...) is resampled to 48 kHz stereo for audout. A video thread
// feeds the decoder and keeps a few decoded frames ready; an audio thread
// decodes and queues sound; update(), on the UI thread, uploads the frame
// that is due to GL textures for Renderer::drawNv12.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <GLES3/gl3.h>

#include "media/source.h"

struct AVCodecContext;
struct AVBSFContext;

class VideoPlayer {
public:
    VideoPlayer();
    ~VideoPlayer();

    // Starts playing from the beginning. The file is read and the decoders
    // set up on a thread of its own (the source may still be downloading):
    // loading() until then, and error() if it can't be played. False (with a
    // reason) only for what fails at once.
    // sound: false plays without audio (a voice call owns the speaker).
    bool open(std::shared_ptr<MediaSource> source, std::string &error, bool sound = true);
    bool hasSound() const { return m_audioOpen; }
    // Still reading the file's header and starting the decoders.
    bool loading() const { return m_open && !m_prepared; }
    // Waiting for more of the file to download (the clock is held).
    bool buffering() const { return m_stalled; }
    void close();
    bool isOpen() const { return m_open; }

    // UI thread, once per frame: advances to the frame due now.
    void update();
    bool hasFrame() const { return m_yTex != 0 && m_frameW > 0; }
    GLuint yTexture() const { return m_yTex; }
    GLuint uvTexture() const { return m_uvTex; }
    int width() const { return m_frameW; }
    int height() const { return m_frameH; }
    bool bt709() const { return m_bt709; }
    bool hasVideo() const { return m_hasVideo; }

    void setPaused(bool paused);
    bool paused() const { return m_paused; }
    // Jumps to a time (from the keyframe at or before it).
    void seek(int64_t us);
    int64_t position() const;  // microseconds
    int64_t duration() const { return m_durationUs; }
    bool ended() const;
    // Set when playback stopped on an error.
    std::string error() const;

    // FFmpeg's reader over a MediaSource (defined in player.cpp).
    struct Input;

private:
    struct Frame {
        std::vector<uint8_t> y, uv;
        int w = 0, h = 0;
        int64_t pts_us = 0;
    };
    static constexpr size_t kMaxFrames = 4;

    bool m_open = false;
    std::atomic<bool> m_prepared{false};
    std::thread m_openThread;
    bool m_wantSound = true;
    std::shared_ptr<MediaSource> m_source;
    // Video and sound each read the file through their own Input, so the
    // two threads never share FFmpeg state.
    std::unique_ptr<Input> m_videoIn, m_audioIn;
    std::atomic<int64_t> m_durationUs{0};
    int64_t m_startOffsetUs = 0;  // the file's first timestamp: shown as 0
    std::atomic<bool> m_hasVideo{false};
    std::atomic<bool> m_bt709{false};

    // Video: the hardware decoder, or FFmpeg's (m_soft) on the CPU.
    void *m_decoder = nullptr;  // VideoDecoder
    AVCodecContext *m_soft = nullptr;
    AVBSFContext *m_bsf = nullptr;  // H.264 to Annex-B, VP9 superframes split
    // Sound.
    AVCodecContext *m_audioCodec = nullptr;
    std::atomic<bool> m_audioOpen{false};

    // Playback clock: m_clockPos at m_clockWallMs, running unless paused or
    // waiting for the first frame after a start/seek.
    mutable std::mutex m_clockMutex;
    int64_t m_clockPos = 0;
    uint64_t m_clockWallMs = 0;
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_running{false};  // clock started (first frame shown)
    std::atomic<bool> m_stalled{false};  // held while the download catches up
    std::atomic<uint32_t> m_holds{0};    // pauses and stalls so far: older sound doesn't steer
    int64_t m_startUs = 0;               // where the current run began

    std::thread m_videoThread, m_audioThread;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_videoDone{false};
    std::atomic<bool> m_audioDone{false};
    mutable std::mutex m_frameMutex;
    std::deque<Frame> m_ready;  // decoded, in presentation order
    std::vector<Frame> m_spare;
    std::string m_error;
    // Frames decoded but not shown because they were already late.
    std::atomic<uint32_t> m_dropped{0};

    GLuint m_yTex = 0, m_uvTex = 0;
    int m_frameW = 0, m_frameH = 0;
    int m_texW = 0, m_texH = 0;

    void prepare();  // m_openThread
    bool openVideo(std::string &error);
    bool openAudio();
    void startThreads(int64_t from_us);
    void stopThreads();
    void videoLoop(int64_t from_us);
    void audioLoop(int64_t from_us);
    void fail(const std::string &why);
    // The sound reached us at this wall time: steer the clock to it.
    void syncToAudio(int64_t audio_us);
    // How late a frame at pts is (negative: early); 0 when not playing.
    int64_t lateness(int64_t pts_us) const;
    void upload(const Frame &f);
    // Waits for room in m_ready, then gives a frame to fill. False if stopping.
    bool takeSpare(Frame &f);
    void pushFrame(Frame &&f);
};
