// SPDX-License-Identifier: MIT
#include "media/player.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <malloc.h>
#include <switch.h>
#include <switch2/video/decoder.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
}

#include "util/util.h"

namespace {

constexpr int kAudioBuffers = 4;
constexpr size_t kAudioFrames = 2048;  // per buffer: about 43 ms
constexpr size_t kAudioBufferBytes = (kAudioFrames * 4 + 0xfff) & ~(size_t)0xfff;
constexpr int kAudioRate = 48000;       // audout's rate, stereo 16-bit
constexpr int kIoBufferSize = 64 * 1024;
constexpr int kCpuThreads = 3;          // for FFmpeg's video decoders
// What the hardware decoder takes for H.264 and VP9: up to 1080p (either way
// up), 8-bit. Bigger, and 10-bit, go to the CPU.
constexpr int kHardwarePixels = 1920 * 1088;
// A frame this late (µs) is dropped instead of shown, unless nothing has
// been shown for kDropGapMs.
constexpr int64_t kLateUs = 40'000;
constexpr uint64_t kDropGapMs = 250;
// The sound and the clock further apart than this (µs): jump, don't steer.
constexpr int64_t kResyncUs = 300'000;
// After a seek, frames further than this past the target are from before it.
constexpr int64_t kStaleUs = 2'000'000;

VideoDecoder *dec(void *p) { return (VideoDecoder *)p; }

std::string hexString(Result rc)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%x", (unsigned)rc);
    return buf;
}

std::string codecName(AVCodecID id)
{
    switch (id) {
    case AV_CODEC_ID_H264: return "H.264";
    case AV_CODEC_ID_HEVC: return "HEVC";
    case AV_CODEC_ID_VP8: return "VP8";
    case AV_CODEC_ID_VP9: return "VP9";
    case AV_CODEC_ID_AV1: return "AV1";
    default: return avcodec_get_name(id);
    }
}

// FFmpeg's warnings and errors go to the log.
void avLog(void *, int level, const char *fmt, va_list args)
{
    if (level > AV_LOG_WARNING)
        return;
    char line[256];
    vsnprintf(line, sizeof(line), fmt, args);
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
        line[--n] = 0;
    if (n)
        logf("ffmpeg: %s", line);
}

int64_t toUs(int64_t ts, AVRational tb) { return av_rescale_q(ts, tb, AVRational{1, 1000000}); }

}  // namespace

// --- FFmpeg reading a MediaSource ---------------------------------------------

struct VideoPlayer::Input {
    MediaSource *src = nullptr;
    uint64_t pos = 0;
    AVIOContext *io = nullptr;
    AVFormatContext *fmt = nullptr;
    int stream = -1;
    AVPacket *pkt = nullptr;

    static int read(void *opaque, uint8_t *buf, int size)
    {
        auto *in = (Input *)opaque;
        uint64_t total = in->src->size();
        if (in->pos >= total)
            return AVERROR_EOF;
        size_t n = (size_t)std::min<uint64_t>((uint64_t)size, total - in->pos);
        if (!in->src->read(in->pos, buf, n))
            return AVERROR(EIO);
        in->pos += n;
        return (int)n;
    }
    static int64_t seek(void *opaque, int64_t offset, int whence)
    {
        auto *in = (Input *)opaque;
        int64_t total = (int64_t)in->src->size();
        switch (whence & ~AVSEEK_FORCE) {
        case AVSEEK_SIZE: return total;
        case SEEK_SET: break;
        case SEEK_CUR: offset += (int64_t)in->pos; break;
        case SEEK_END: offset += total; break;
        default: return -1;
        }
        if (offset < 0 || offset > total)
            return -1;
        in->pos = (uint64_t)offset;
        return offset;
    }

    bool open(MediaSource *source, std::string &error)
    {
        src = source;
        auto *buf = (uint8_t *)av_malloc(kIoBufferSize);
        io = buf ? avio_alloc_context(buf, kIoBufferSize, 0, this, &Input::read, nullptr, &Input::seek) : nullptr;
        fmt = avformat_alloc_context();
        pkt = av_packet_alloc();
        if (!io || !fmt || !pkt) {
            if (!io)
                av_free(buf);
            error = "Out of memory for the video.";
            return false;
        }
        fmt->pb = io;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        int rc = avformat_open_input(&fmt, nullptr, nullptr, nullptr);
        if (rc < 0) {
            fmt = nullptr;  // freed by avformat_open_input
            error = "This file isn't a video that can be played (MP4, MOV, MKV or WebM).";
            return false;
        }
        if (avformat_find_stream_info(fmt, nullptr) < 0)
            logf("player: couldn't read all of the streams' details");
        return true;
    }
    ~Input()
    {
        av_packet_free(&pkt);
        if (fmt)
            avformat_close_input(&fmt);
        if (io) {
            av_freep(&io->buffer);
            avio_context_free(&io);
        }
    }
    AVStream *st() const { return fmt->streams[stream]; }
    // To the keyframe at or before us (past the file's start offset).
    void seekTo(int64_t us, int64_t offset_us)
    {
        // An interrupted read (a seek or stop) leaves the reader in error.
        io->error = 0;
        io->eof_reached = 0;
        int64_t ts = av_rescale_q(us + offset_us, AVRational{1, 1000000}, st()->time_base);
        if (av_seek_frame(fmt, stream, ts, AVSEEK_FLAG_BACKWARD) < 0)
            av_seek_frame(fmt, stream, ts, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
    }
    // The next packet of this stream into pkt; false at the end or on an error.
    bool next()
    {
        while (true) {
            av_packet_unref(pkt);
            if (av_read_frame(fmt, pkt) < 0)
                return false;
            if (pkt->stream_index == stream)
                return true;
        }
    }
};

// --- Opening -------------------------------------------------------------------

VideoPlayer::VideoPlayer() = default;
VideoPlayer::~VideoPlayer() { close(); }

bool VideoPlayer::open(std::shared_ptr<MediaSource> source, std::string &error, bool sound)
{
    close();
    static bool log_set = false;
    if (!log_set) {
        av_log_set_level(AV_LOG_WARNING);
        av_log_set_callback(avLog);
        log_set = true;
    }
    if (!source) {
        error = "Nothing to play.";
        return false;
    }
    m_source = std::move(source);
    m_wantSound = sound;
    m_open = true;
    m_prepared = false;
    m_paused = false;
    m_stalled = false;
    m_running = false;
    m_dropped = 0;
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_error.clear();
    }
    m_openThread = std::thread(&VideoPlayer::prepare, this);
    return true;
}

void VideoPlayer::prepare()
{
    uint64_t started = nowMs();
    std::string error;
    if (!m_source->waitReady()) {
        fail("Couldn't download the video.");
        return;
    }
    m_videoIn = std::make_unique<Input>();
    if (!m_videoIn->open(m_source.get(), error)) {
        fail(error);
        return;
    }
    AVFormatContext *fmt = m_videoIn->fmt;
    m_startOffsetUs = fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time : 0;
    m_durationUs = fmt->duration != AV_NOPTS_VALUE ? fmt->duration : 0;
    int vs = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    int as = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, vs, nullptr, 0);
    if (vs >= 0 && (fmt->streams[vs]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        vs = -1;  // a cover picture, not a video
    if (vs < 0 && as < 0) {
        fail("The file has no video or sound in it.");
        return;
    }
    m_videoIn->stream = vs;
    if (vs >= 0) {
        if (!openVideo(error)) {
            fail(error);
            return;
        }
        m_hasVideo = true;
    }
    if (as >= 0 && !m_wantSound) {
        logf("player: no sound: in a voice call");
    } else if (as >= 0) {
        // Sound reads the file on its own.
        m_audioIn = std::make_unique<Input>();
        std::string ignored;
        if (m_audioIn->open(m_source.get(), ignored)) {
            m_audioIn->stream = as;
            if (!openAudio())
                m_audioIn.reset();
        } else {
            m_audioIn.reset();
        }
    }
    if (!m_hasVideo && !m_audioOpen) {
        fail("The sound in this file can't be played (" +
             std::string(avcodec_get_name(fmt->streams[as]->codecpar->codec_id)) + ").");
        return;
    }
    logf("player: ready in %llu ms: %.1fs, video %s, sound %s", (unsigned long long)(nowMs() - started),
         m_durationUs.load() / 1e6, m_hasVideo.load() ? codecName(fmt->streams[vs]->codecpar->codec_id).c_str() : "none",
         m_audioOpen ? codecName(m_audioCodec->codec_id).c_str() : "none");
    startThreads(0);
    m_prepared = true;
}

bool VideoPlayer::openVideo(std::string &error)
{
    AVStream *st = m_videoIn->st();
    AVCodecParameters *par = st->codecpar;
    const AVPixFmtDescriptor *pix = av_pix_fmt_desc_get((AVPixelFormat)par->format);
    const int bits = pix ? pix->comp[0].depth : 8;
    const int w = par->width, h = par->height;
    double fps = av_q2d(av_guess_frame_rate(m_videoIn->fmt, st, nullptr));
    m_bt709 = par->color_space == AVCOL_SPC_BT709 ||
              (par->color_space == AVCOL_SPC_UNSPECIFIED && std::max(w, h) >= 1280);
    const std::string name = codecName(par->codec_id);
    logf("player: video %s %dx%d %d-bit, %.3g fps", name.c_str(), w, h, bits, fps);

    // The console's decoder first, for what it takes.
    if (std::max(w, h) > 4096) {
        error = "This video is too big to play here (" + std::to_string(w) + "x" + std::to_string(h) + ").";
        return false;
    }
    bool hardware = false;
    ViddecCodec codec = ViddecCodec_H264;
    const char *filter = nullptr;
    switch (par->codec_id) {
    case AV_CODEC_ID_H264:
        hardware = bits <= 8 && w * h <= kHardwarePixels;
        filter = "h264_mp4toannexb";
        break;
    case AV_CODEC_ID_VP9:
        hardware = bits <= 8 && w * h <= kHardwarePixels;
        codec = ViddecCodec_Vp9;
        filter = "vp9_superframe_split";
        break;
    case AV_CODEC_ID_AV1:
        hardware = bits <= 8;
        codec = ViddecCodec_Av1;
        break;
    case AV_CODEC_ID_VP8:
        hardware = true;
        codec = ViddecCodec_Vp8;
        break;
    default: break;
    }
    if (hardware) {
        if (filter) {
            const AVBitStreamFilter *spec = av_bsf_get_by_name(filter);
            if (!spec || av_bsf_alloc(spec, &m_bsf) < 0 || avcodec_parameters_copy(m_bsf->par_in, par) < 0 ||
                (m_bsf->time_base_in = st->time_base, av_bsf_init(m_bsf) < 0)) {
                av_bsf_free(&m_bsf);
                hardware = false;
                logf("player: the %s filter couldn't start", filter);
            }
        }
    }
    if (hardware) {
        // H.264 codes 1080 lines as 1088: the decoder sizes its images from
        // what it's told, and with B-frames 1080 isn't enough.
        VideoDecoderConfig config{};
        config.codec = codec;
        config.width = codec == ViddecCodec_H264 ? (uint32_t)((w + 15) & ~15) : (uint32_t)w;
        config.height = codec == ViddecCodec_H264 ? (uint32_t)((h + 15) & ~15) : (uint32_t)h;
        config.frame_rate = fps >= 1 && fps <= VIDEO_DECODER_MAX_FRAME_RATE ? (uint32_t)(fps + 0.5) : 0;
        config.max_sample_size = 8 * 1024 * 1024;
        if (codec == ViddecCodec_H264 && m_bsf) {
            config.codec_config = m_bsf->par_out->extradata;
            config.codec_config_size = (size_t)m_bsf->par_out->extradata_size;
        }
        auto *d = new VideoDecoder{};
        Result rc = videoDecoderCreate(d, &config);
        if (R_SUCCEEDED(rc)) {
            m_decoder = d;
            logf("player: %s on the hardware decoder", name.c_str());
            return true;
        }
        delete d;
        av_bsf_free(&m_bsf);
        logf("player: the hardware decoder refused %s %dx%d (0x%x)", name.c_str(), w, h, rc);
        if (par->codec_id == AV_CODEC_ID_AV1 || par->codec_id == AV_CODEC_ID_VP8) {
            error = "The console's decoder can't play this " + name + " video (" + std::to_string(w) + "x" +
                    std::to_string(h) + ", error 0x" + hexString(rc) + ").";
            return false;
        }
    }
    // Otherwise FFmpeg, on the CPU.
    const AVCodec *c = avcodec_find_decoder(par->codec_id);
    m_soft = c ? avcodec_alloc_context3(c) : nullptr;
    if (!m_soft || avcodec_parameters_to_context(m_soft, par) < 0) {
        error = "Videos in " + name + " can't be played here.";
        return false;
    }
    m_soft->thread_count = kCpuThreads;
    m_soft->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    m_soft->pkt_timebase = st->time_base;
    if (avcodec_open2(m_soft, c, nullptr) < 0) {
        error = "This " + name + " video can't be decoded.";
        return false;
    }
    logf("player: %s on the CPU", name.c_str());
    return true;
}

bool VideoPlayer::openAudio()
{
    AVCodecParameters *par = m_audioIn->st()->codecpar;
    const AVCodec *c = avcodec_find_decoder(par->codec_id);
    m_audioCodec = c ? avcodec_alloc_context3(c) : nullptr;
    if (!m_audioCodec || avcodec_parameters_to_context(m_audioCodec, par) < 0 ||
        (m_audioCodec->pkt_timebase = m_audioIn->st()->time_base, avcodec_open2(m_audioCodec, c, nullptr) < 0)) {
        logf("player: no sound: %s can't be decoded", avcodec_get_name(par->codec_id));
        avcodec_free_context(&m_audioCodec);
        return false;
    }
    Result rc = audoutInitialize();
    if (R_SUCCEEDED(rc))
        rc = audoutStartAudioOut();
    if (R_FAILED(rc)) {
        logf("player: audio out failed 0x%x", rc);
        audoutExit();
        avcodec_free_context(&m_audioCodec);
        return false;
    }
    m_audioOpen = true;
    logf("player: sound %s, %d Hz, %d channels", codecName(par->codec_id).c_str(), par->sample_rate,
         par->ch_layout.nb_channels);
    return true;
}

void VideoPlayer::close()
{
    if (!m_open && !m_decoder && !m_source && !m_soft && !m_audioCodec && !m_openThread.joinable())
        return;
    if (m_source)
        m_source->abort();
    if (m_openThread.joinable())
        m_openThread.join();
    stopThreads();
    if (m_decoder) {
        videoDecoderClose(dec(m_decoder));
        delete dec(m_decoder);
        m_decoder = nullptr;
    }
    avcodec_free_context(&m_soft);
    av_bsf_free(&m_bsf);
    avcodec_free_context(&m_audioCodec);
    if (m_audioOpen) {
        audoutStopAudioOut();
        audoutExit();
        m_audioOpen = false;
    }
    m_videoIn.reset();
    m_audioIn.reset();
    if (m_yTex)
        glDeleteTextures(1, &m_yTex);
    if (m_uvTex)
        glDeleteTextures(1, &m_uvTex);
    m_yTex = m_uvTex = 0;
    m_frameW = m_frameH = m_texW = m_texH = 0;
    m_spare.clear();
    m_durationUs = 0;
    m_startOffsetUs = 0;
    m_hasVideo = false;
    m_bt709 = false;
    m_source.reset();
    m_open = false;
    m_prepared = false;
    m_stalled = false;
    m_running = false;
}

// --- Threads -------------------------------------------------------------------

void VideoPlayer::startThreads(int64_t from_us)
{
    m_stop = false;
    m_videoDone = !m_hasVideo;
    m_audioDone = !m_audioOpen;
    m_running = false;
    m_stalled = false;
    m_startUs = from_us;
    {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        m_clockPos = from_us;
        m_clockWallMs = nowMs();
    }
    if (m_hasVideo)
        m_videoThread = std::thread(&VideoPlayer::videoLoop, this, from_us);
    else
        m_running = true;  // sound only: start the clock now
    if (m_audioOpen)
        m_audioThread = std::thread(&VideoPlayer::audioLoop, this, from_us);
}

void VideoPlayer::stopThreads()
{
    m_stop = true;
    if (m_source)
        m_source->interrupt();  // reads waiting for the download
    if (m_videoThread.joinable())
        m_videoThread.join();
    if (m_audioThread.joinable())
        m_audioThread.join();
    std::lock_guard<std::mutex> lock(m_frameMutex);
    for (auto &f : m_ready)
        m_spare.push_back(std::move(f));
    m_ready.clear();
}

void VideoPlayer::fail(const std::string &why)
{
    // A download problem explains a failed read better than FFmpeg can.
    std::string source_error = m_source ? m_source->error() : std::string();
    const std::string &e = source_error.empty() ? why : source_error;
    logf("player: %s", e.c_str());
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (m_error.empty())
        m_error = e;
}

int64_t VideoPlayer::lateness(int64_t pts_us) const
{
    if (!m_running || m_paused || m_stalled)
        return 0;
    return position() - pts_us;
}

void VideoPlayer::syncToAudio(int64_t audio_us)
{
    std::lock_guard<std::mutex> lock(m_clockMutex);
    if (!m_running || m_paused || m_stalled)
        return;
    uint64_t now = nowMs();
    int64_t cur = m_clockPos + (int64_t)(now - m_clockWallMs) * 1000;
    int64_t drift = audio_us - cur;
    m_clockPos = (drift > kResyncUs || drift < -kResyncUs) ? audio_us : cur + drift / 8;
    m_clockWallMs = now;
}

std::string VideoPlayer::error() const
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    return m_error;
}

bool VideoPlayer::takeSpare(Frame &f)
{
    while (!m_stop) {
        {
            std::lock_guard<std::mutex> lock(m_frameMutex);
            if (m_ready.size() < kMaxFrames) {
                if (!m_spare.empty()) {
                    f = std::move(m_spare.back());
                    m_spare.pop_back();
                }
                return true;
            }
        }
        svcSleepThread(2'000'000);
    }
    return false;
}

void VideoPlayer::pushFrame(Frame &&f)
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    m_ready.push_back(std::move(f));
}

void VideoPlayer::videoLoop(int64_t from_us)
{
    Input &in = *m_videoIn;
    const AVRational tb = in.st()->time_base;
    logf("player: video thread from %.2fs", from_us / 1e6);
    in.seekTo(from_us, m_startOffsetUs);
    if (m_bsf)
        av_bsf_flush(m_bsf);
    if (m_soft)
        avcodec_flush_buffers(m_soft);

    // The stream's next packet (through the bitstream filter, if any).
    bool input_done = false;
    auto nextPacket = [&](AVPacket *out) {
        while (!m_stop) {
            if (m_bsf) {
                int r = av_bsf_receive_packet(m_bsf, out);
                if (r == 0)
                    return true;
                if (r == AVERROR_EOF)
                    return false;
                if (input_done)
                    return false;
                if (!in.next()) {
                    input_done = true;
                    av_bsf_send_packet(m_bsf, nullptr);
                } else if (av_bsf_send_packet(m_bsf, in.pkt) < 0) {
                    av_packet_unref(in.pkt);
                }
                continue;
            }
            if (!in.next())
                return false;
            av_packet_move_ref(out, in.pkt);
            return true;
        }
        return false;
    };
    auto pktUs = [&](const AVPacket *p) {
        int64_t ts = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts != AV_NOPTS_VALUE ? p->dts : 0;
        return toUs(ts, tb) - m_startOffsetUs;
    };

    AVPacket *cur = av_packet_alloc(), *ahead = av_packet_alloc();
    uint64_t last_push = 0, last_report = nowMs();
    uint32_t reported = 0;
    // Whether a decoded frame is worth showing: after a seek target, and
    // not already late (unless nothing has been shown for a while).
    // Seeking lands on the keyframe at or before the target, so until a
    // frame near the target has come, ones well past it are left over from
    // before the seek (the decoder can still hold some): shown, they'd hold
    // the picture until the clock caught up with them.
    bool settled = false;
    auto wanted = [&](int64_t pts) {
        if (pts + 1000 < from_us)
            return false;
        if (!settled) {
            if (pts > from_us + kStaleUs) {
                m_dropped++;
                return false;
            }
            settled = true;
        }
        if (lateness(pts) > kLateUs && nowMs() - last_push < kDropGapMs) {
            m_dropped++;
            return false;
        }
        return true;
    };
    auto report = [&]() {
        if (nowMs() - last_report < 5000)
            return;
        last_report = nowMs();
        uint32_t d = m_dropped;
        if (d != reported)
            logf("player: %u late frames dropped so far", d);
        reported = d;
    };
    if (m_decoder) {
        // Hardware: one packet is held back so the last can say it's last.
        VideoDecoder *d = dec(m_decoder);
        bool logged_frame = false;
        // Moves decoded frames into m_ready while there is room. True at the
        // end of the stream.
        auto drain = [&]() {
            while (!m_stop) {
                {
                    std::lock_guard<std::mutex> lock(m_frameMutex);
                    if (m_ready.size() >= kMaxFrames)
                        return false;
                }
                VideoFrame vf;
                if (R_FAILED(videoDecoderGetFrame(d, &vf, 0)))
                    return false;
                bool eos = vf.end_of_stream;
                int64_t pts = vf.timestamp_ns / 1000;
                if (!logged_frame) {
                    logged_frame = true;
                    logf("player: first frame %ux%u at %.3fs, %s", vf.width, vf.height, pts / 1e6,
                         vf.planes[0] ? "pitch-linear" : "block-linear");
                }
                // Frames before a seek target, or late, are decoded but not shown.
                if (vf.width && vf.height && wanted(pts)) {
                    Frame f;
                    {
                        std::lock_guard<std::mutex> lock(m_frameMutex);
                        if (!m_spare.empty()) {
                            f = std::move(m_spare.back());
                            m_spare.pop_back();
                        }
                    }
                    f.w = (int)vf.width & ~1;
                    f.h = (int)vf.height & ~1;
                    f.pts_us = pts;
                    f.y.resize((size_t)f.w * f.h);
                    f.uv.resize((size_t)f.w * f.h / 2);
                    if (vf.planes[0] && vf.planes[1]) {
                        for (int r = 0; r < f.h; r++)
                            memcpy(&f.y[(size_t)r * f.w], vf.planes[0] + (size_t)r * vf.pitches[0], f.w);
                        for (int r = 0; r < f.h / 2; r++)
                            memcpy(&f.uv[(size_t)r * f.w], vf.planes[1] + (size_t)r * vf.pitches[1], f.w);
                    } else {
                        videoDecoderCopyFrame(d, &vf, f.y.data(), f.w, f.uv.data(), f.w);
                    }
                    pushFrame(std::move(f));
                    last_push = nowMs();
                }
                videoDecoderReleaseFrame(d, &vf);
                report();
                if (eos)
                    return true;
            }
            return false;
        };
        bool eos = false;
        bool have = nextPacket(cur);
        while (have && !m_stop && !eos) {
            bool more = nextPacket(ahead);
            while (!m_stop) {
                eos = drain() || eos;
                Result rc = videoDecoderSubmit(d, cur->data, cur->size, pktUs(cur) * 1000, !more, 10'000'000ULL);
                if (R_SUCCEEDED(rc))
                    break;
                if (rc != KERNELRESULT(TimedOut)) {
                    fail("The video decoder stopped (error 0x" + hexString(rc) + ").");
                    m_stop = true;
                }
            }
            av_packet_unref(cur);
            std::swap(cur, ahead);
            have = more;
        }
        // Collect what is still in the decoder.
        uint64_t give_up = nowMs() + 3000;
        while (!m_stop && !eos && nowMs() < give_up) {
            if (drain())
                break;
            svcSleepThread(2'000'000);
        }
    } else {
        // FFmpeg on the CPU, converted to NV12 for drawNv12.
        AVFrame *frame = av_frame_alloc();
        bool warned = false;
        // How much decoding to skip to catch up: 0 none, 1 loop filter on
        // non-reference frames, 2 non-reference frames, 3 all but keyframes.
        int skip = 0;
        auto setSkip = [&](int level) {
            if (level == skip)
                return;
            static const char *names[] = {"none", "some deblocking", "non-reference frames", "all but keyframes"};
            logf("player: the CPU is %s, skipping: %s", level > skip ? "behind" : "catching up", names[level]);
            skip = level;
            m_soft->skip_loop_filter = level >= 2 ? AVDISCARD_ALL : level == 1 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
            m_soft->skip_frame = level >= 3 ? AVDISCARD_NONKEY : level == 2 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
        };
        auto receive = [&]() {
            while (!m_stop) {
                int r = avcodec_receive_frame(m_soft, frame);
                if (r == AVERROR(EAGAIN) || r == AVERROR_EOF)
                    return r == AVERROR_EOF;
                if (r < 0) {
                    fail("The video couldn't be decoded.");
                    m_stop = true;
                    return true;
                }
                int64_t ts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
                int64_t pts = ts != AV_NOPTS_VALUE ? toUs(ts, tb) - m_startOffsetUs : 0;
                const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get((AVPixelFormat)frame->format);
                const bool nv12 = frame->format == AV_PIX_FMT_NV12;
                const bool planar = desc && desc->nb_components >= 3 && (desc->flags & AV_PIX_FMT_FLAG_PLANAR) &&
                                    !(desc->flags & AV_PIX_FMT_FLAG_RGB);
                if (!nv12 && !planar) {
                    if (!warned)
                        logf("player: can't show the %s picture format", desc ? desc->name : "?");
                    warned = true;
                    av_frame_unref(frame);
                    continue;
                }
                int64_t late = lateness(pts);
                if (pts + 1000 >= from_us) {
                    int want = late > 1'500'000 ? 3 : late > 200'000 ? 2 : late > 80'000 ? std::max(skip, 1)
                               : late < 0 ? 0 : skip;
                    // Step down one level at a time once on time again.
                    setSkip(want < skip ? (late < 0 ? 0 : skip) : want);
                }
                Frame f;
                if (wanted(pts) && takeSpare(f)) {
                    f.w = frame->width & ~1;
                    f.h = frame->height & ~1;
                    f.pts_us = pts;
                    f.y.resize((size_t)f.w * f.h);
                    f.uv.resize((size_t)f.w * f.h / 2);
                    const int depth = desc ? desc->comp[0].depth : 8;
                    const bool wide = depth > 8;  // 16-bit samples
                    const int shift = depth - 8;
                    // Luma, as is (10-bit made 8-bit).
                    for (int r = 0; r < f.h; r++) {
                        const uint8_t *src = frame->data[0] + (size_t)r * frame->linesize[0];
                        uint8_t *dst = &f.y[(size_t)r * f.w];
                        if (!wide)
                            memcpy(dst, src, f.w);
                        else
                            for (int x = 0; x < f.w; x++)
                                dst[x] = (uint8_t)(((const uint16_t *)src)[x] >> shift);
                    }
                    if (nv12) {
                        for (int r = 0; r < f.h / 2; r++)
                            memcpy(&f.uv[(size_t)r * f.w], frame->data[1] + (size_t)r * frame->linesize[1], f.w);
                    } else {
                        // U and V interleaved, at half size (4:2:2 and 4:4:4
                        // pick every other sample).
                        const int sx = desc->log2_chroma_w ? 1 : 2, sy = desc->log2_chroma_h ? 1 : 2;
                        for (int r = 0; r < f.h / 2; r++) {
                            const uint8_t *u = frame->data[1] + (size_t)(r * sy) * frame->linesize[1];
                            const uint8_t *v = frame->data[2] + (size_t)(r * sy) * frame->linesize[2];
                            uint8_t *dst = &f.uv[(size_t)r * f.w];
                            for (int x = 0; x < f.w / 2; x++) {
                                if (!wide) {
                                    dst[x * 2] = u[x * sx];
                                    dst[x * 2 + 1] = v[x * sx];
                                } else {
                                    dst[x * 2] = (uint8_t)(((const uint16_t *)u)[x * sx] >> shift);
                                    dst[x * 2 + 1] = (uint8_t)(((const uint16_t *)v)[x * sx] >> shift);
                                }
                            }
                        }
                    }
                    pushFrame(std::move(f));
                    last_push = nowMs();
                }
                av_frame_unref(frame);
                report();
            }
            return true;
        };
        bool eos = false;
        while (!m_stop && !eos) {
            bool have = nextPacket(cur);
            int r = avcodec_send_packet(m_soft, have ? cur : nullptr);
            av_packet_unref(cur);
            if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF)
                logf("player: a video packet was refused (%d)", r);
            eos = receive();
            if (!have) {
                // Everything sent: take the rest.
                while (!m_stop && !receive())
                    ;
                break;
            }
        }
        av_frame_free(&frame);
    }
    av_packet_free(&cur);
    av_packet_free(&ahead);
    m_videoDone = true;
}

void VideoPlayer::audioLoop(int64_t from_us)
{
    Input &in = *m_audioIn;
    const AVRational tb = in.st()->time_base;
    in.seekTo(from_us, m_startOffsetUs);
    avcodec_flush_buffers(m_audioCodec);

    struct Buf {
        AudioOutBuffer out{};
        void *mem = nullptr;
        int64_t end_us = 0;  // where the sound is once this has played
        uint32_t holds = 0;  // m_holds when queued
    };
    Buf bufs[kAudioBuffers];
    std::vector<AudioOutBuffer *> free_list;
    for (auto &b : bufs) {
        b.mem = memalign(0x1000, kAudioBufferBytes);
        if (!b.mem)
            continue;
        b.out.buffer = b.mem;
        b.out.buffer_size = kAudioBufferBytes;
        free_list.push_back(&b.out);
    }
    int queued = 0;
    std::vector<int16_t> pcm;  // stereo, interleaved
    int64_t pcm_us = from_us;  // the time of pcm[0]
    auto frameUs = [](size_t frames) { return (int64_t)frames * 1000000 / kAudioRate; };
    auto bufOf = [&](AudioOutBuffer *b) -> Buf * {
        for (auto &x : bufs)
            if (&x.out == b)
                return &x;
        return nullptr;
    };
    // A buffer finished playing: the sound is at its end now.
    auto played = [&](AudioOutBuffer *b) {
        // Queued before a pause or stall: it played while the clock was held.
        if (Buf *x = bufOf(b); x && x->holds == m_holds)
            syncToAudio(x->end_us);
    };
    AVFrame *frame = av_frame_alloc();
    SwrContext *swr = nullptr;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout swr_layout{};
    int swr_rate = 0, swr_fmt = -1;
    bool input_done = false, decoder_done = false;

    // Decodes until pcm has a buffer's worth (or the sound ends).
    auto fill = [&]() {
        while (pcm.size() < kAudioFrames * 2 && !decoder_done && !m_stop) {
            int r = avcodec_receive_frame(m_audioCodec, frame);
            if (r == AVERROR(EAGAIN)) {
                if (input_done) {
                    decoder_done = true;
                    break;
                }
                if (!in.next()) {
                    input_done = true;
                    avcodec_send_packet(m_audioCodec, nullptr);
                } else {
                    avcodec_send_packet(m_audioCodec, in.pkt);
                }
                continue;
            }
            if (r < 0) {
                decoder_done = true;
                break;
            }
            // (Re)made when the sound's format changes.
            if (!swr || frame->sample_rate != swr_rate || frame->format != swr_fmt ||
                av_channel_layout_compare(&frame->ch_layout, &swr_layout)) {
                swr_free(&swr);
                av_channel_layout_uninit(&swr_layout);
                av_channel_layout_copy(&swr_layout, &frame->ch_layout);
                swr_rate = frame->sample_rate;
                swr_fmt = frame->format;
                if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, kAudioRate, &frame->ch_layout,
                                        (AVSampleFormat)frame->format, frame->sample_rate, 0, nullptr) < 0 ||
                    swr_init(swr) < 0) {
                    logf("player: the sound's format can't be converted");
                    swr_free(&swr);
                    decoder_done = true;
                    break;
                }
            }
            int out_max = swr_get_out_samples(swr, frame->nb_samples);
            size_t at = pcm.size();
            pcm.resize(at + (size_t)std::max(out_max, 0) * 2);
            uint8_t *out = (uint8_t *)(pcm.data() + at);
            int got = swr_convert(swr, &out, out_max, (const uint8_t **)frame->extended_data, frame->nb_samples);
            pcm.resize(at + (size_t)std::max(got, 0) * 2);
            // Before a seek target: drop it.
            int64_t ts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
            size_t drop = 0;
            int64_t pts = ts != AV_NOPTS_VALUE ? toUs(ts, tb) - m_startOffsetUs : AV_NOPTS_VALUE;
            if (pts != AV_NOPTS_VALUE && got > 0 && pts < from_us) {
                drop = (size_t)std::min<int64_t>(got, (from_us - pts) * kAudioRate / 1000000) * 2;
                pcm.erase(pcm.begin() + (ptrdiff_t)at, pcm.begin() + (ptrdiff_t)(at + drop));
            }
            // The first sound after a gap sets the time of the queue.
            if (at == 0 && pts != AV_NOPTS_VALUE)
                pcm_us = pts + frameUs(drop / 2);
            av_frame_unref(frame);
        }
    };

    logf("player: audio thread from %.2fs", from_us / 1e6);
    // Wait for the picture before starting the sound.
    while (!m_stop && !m_running)
        svcSleepThread(2'000'000);

    while (!m_stop) {
        if (m_paused || m_stalled) {
            svcSleepThread(10'000'000);
            continue;
        }
        fill();
        if (pcm.empty() && decoder_done)
            break;
        while (free_list.empty() && !m_stop) {
            AudioOutBuffer *released = nullptr;
            u32 count = 0;
            if (R_SUCCEEDED(audoutWaitPlayFinish(&released, &count, 20'000'000ULL)) && released && count) {
                free_list.push_back(released);
                queued--;
                played(released);
            }
        }
        if (m_stop)
            break;
        AudioOutBuffer *b = free_list.back();
        free_list.pop_back();
        size_t n = std::min(pcm.size(), kAudioFrames * 2);
        memcpy(b->buffer, pcm.data(), n * 2);
        b->data_size = n * 2;
        b->data_offset = 0;
        pcm.erase(pcm.begin(), pcm.begin() + (ptrdiff_t)n);
        pcm_us += frameUs(n / 2);
        if (Buf *x = bufOf(b)) {
            x->end_us = pcm_us;
            x->holds = m_holds;
        }
        if (R_SUCCEEDED(audoutAppendAudioOutBuffer(b)))
            queued++;
        else
            free_list.push_back(b);
    }
    // Let queued sound finish (or drop it when stopping), then free buffers.
    uint64_t give_up = nowMs() + 500;
    while (queued > 0 && nowMs() < give_up) {
        AudioOutBuffer *released = nullptr;
        u32 count = 0;
        if (R_SUCCEEDED(audoutWaitPlayFinish(&released, &count, 20'000'000ULL)) && released && count)
            queued--;
    }
    if (queued > 0) {
        // Still held by the service: stopping releases them.
        audoutStopAudioOut();
        audoutFlushAudioOutBuffers(nullptr);
        audoutStartAudioOut();
    }
    for (auto &b : bufs)
        free(b.mem);
    swr_free(&swr);
    av_channel_layout_uninit(&swr_layout);
    av_frame_free(&frame);
    m_audioDone = true;
}

// --- Showing -------------------------------------------------------------------

void VideoPlayer::upload(const Frame &f)
{
    if (!m_yTex) {
        glGenTextures(1, &m_yTex);
        glGenTextures(1, &m_uvTex);
        for (GLuint tex : {m_yTex, m_uvTex}) {
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, m_yTex);
    if (f.w != m_texW || f.h != m_texH)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, f.w, f.h, 0, GL_RED, GL_UNSIGNED_BYTE, f.y.data());
    else
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f.w, f.h, GL_RED, GL_UNSIGNED_BYTE, f.y.data());
    glBindTexture(GL_TEXTURE_2D, m_uvTex);
    if (f.w != m_texW || f.h != m_texH)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, f.w / 2, f.h / 2, 0, GL_RG, GL_UNSIGNED_BYTE, f.uv.data());
    else
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f.w / 2, f.h / 2, GL_RG, GL_UNSIGNED_BYTE, f.uv.data());
    m_texW = f.w;
    m_texH = f.h;
    m_frameW = f.w;
    m_frameH = f.h;
}

void VideoPlayer::update()
{
    if (!m_open || !m_prepared || !m_hasVideo)
        return;
    // Out of frames because the download is behind: hold the clock (and the
    // sound) until frames come again.
    if (m_running && !m_paused) {
        bool empty;
        {
            std::lock_guard<std::mutex> lock(m_frameMutex);
            empty = m_ready.empty();
        }
        if (!m_stalled && empty && !m_videoDone && m_source->starving()) {
            int64_t pos = position();
            std::lock_guard<std::mutex> lock(m_clockMutex);
            m_clockPos = pos;
            m_stalled = true;
            m_holds++;
            logf("player: buffering at %.2fs", pos / 1e6);
        } else if (m_stalled && (!empty || m_videoDone)) {
            std::lock_guard<std::mutex> lock(m_clockMutex);
            m_clockWallMs = nowMs();
            m_stalled = false;
            logf("player: playing again");
        }
    }
    Frame show;
    bool have = false;
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        if (!m_ready.empty()) {
            if (!m_running) {
                // First frame after a start or seek: show it and start the clock.
                show = std::move(m_ready.front());
                m_ready.pop_front();
                have = true;
            } else {
                int64_t now = position();
                // A frame from before a seek, far ahead of the ones behind
                // it, would hold the picture: drop it.
                while (m_ready.size() >= 2 && m_ready.front().pts_us > now + kStaleUs &&
                       m_ready.back().pts_us < m_ready.front().pts_us) {
                    m_spare.push_back(std::move(m_ready.front()));
                    m_ready.pop_front();
                }
                // Skip frames that are already late, keep the newest due one.
                while (m_ready.size() >= 2 && m_ready[1].pts_us <= now) {
                    m_spare.push_back(std::move(m_ready.front()));
                    m_ready.pop_front();
                }
                if (m_ready.front().pts_us <= now) {
                    show = std::move(m_ready.front());
                    m_ready.pop_front();
                    have = true;
                }
            }
        }
    }
    if (!have)
        return;
    upload(show);
    if (!m_running) {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        m_clockPos = std::max(m_startUs, show.pts_us);
        m_clockWallMs = nowMs();
        m_running = true;
    }
    std::lock_guard<std::mutex> lock(m_frameMutex);
    m_spare.push_back(std::move(show));
}

int64_t VideoPlayer::position() const
{
    std::lock_guard<std::mutex> lock(m_clockMutex);
    if (m_paused || !m_running || m_stalled)
        return m_clockPos;
    int64_t p = m_clockPos + (int64_t)(nowMs() - m_clockWallMs) * 1000;
    const int64_t dur = m_durationUs;
    return dur > 0 ? std::min(p, dur) : p;
}

bool VideoPlayer::ended() const
{
    if (!m_open || !m_running)
        return false;
    if (m_durationUs <= 0) {
        // No length in the file: when everything has been played.
        std::lock_guard<std::mutex> lock(m_frameMutex);
        return m_videoDone && m_audioDone && m_ready.empty();
    }
    return position() >= m_durationUs.load() && m_videoDone;
}

void VideoPlayer::setPaused(bool paused)
{
    if (paused == m_paused || !m_open)
        return;
    int64_t pos = position();
    std::lock_guard<std::mutex> lock(m_clockMutex);
    m_clockPos = pos;
    m_clockWallMs = nowMs();
    m_paused = paused;
    if (paused)
        m_holds++;
}

void VideoPlayer::seek(int64_t us)
{
    if (!m_open || !m_prepared)
        return;
    us = std::clamp<int64_t>(us, 0, std::max<int64_t>(0, m_durationUs - 100000));
    stopThreads();
    if (m_decoder)
        videoDecoderFlush(dec(m_decoder));
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_error.clear();
    }
    startThreads(us);
}
