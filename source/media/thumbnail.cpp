// SPDX-License-Identifier: MIT
#include "media/thumbnail.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <turbojpeg.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include "util/util.h"

namespace media {

namespace {

struct Reader {
    const ReadAt *read;
    uint64_t size, pos = 0;

    static int readPacket(void *opaque, uint8_t *buf, int n)
    {
        auto *r = (Reader *)opaque;
        if (r->pos >= r->size)
            return AVERROR_EOF;
        size_t want = (size_t)std::min<uint64_t>((uint64_t)n, r->size - r->pos);
        if (!(*r->read)(r->pos, buf, want))
            return AVERROR(EIO);
        r->pos += want;
        return (int)want;
    }
    static int64_t seek(void *opaque, int64_t offset, int whence)
    {
        auto *r = (Reader *)opaque;
        switch (whence & ~AVSEEK_FORCE) {
        case AVSEEK_SIZE: return (int64_t)r->size;
        case SEEK_SET: break;
        case SEEK_CUR: offset += (int64_t)r->pos; break;
        case SEEK_END: offset += (int64_t)r->size; break;
        default: return -1;
        }
        if (offset < 0 || (uint64_t)offset > r->size)
            return -1;
        r->pos = (uint64_t)offset;
        return offset;
    }
};

// A decoded frame (8-bit YUV, planar or NV12) as RGB, shrunk to fit max_side.
bool toRgb(const AVFrame *f, int max_side, std::vector<uint8_t> &rgb, int &w, int &h)
{
    const bool nv12 = f->format == AV_PIX_FMT_NV12;
    const bool full = f->format == AV_PIX_FMT_YUVJ420P || f->format == AV_PIX_FMT_YUVJ422P ||
                      f->format == AV_PIX_FMT_YUVJ444P || f->color_range == AVCOL_RANGE_JPEG;
    int sx = 1, sy = 1;  // chroma subsampling
    switch (f->format) {
    case AV_PIX_FMT_YUV420P: case AV_PIX_FMT_YUVJ420P: case AV_PIX_FMT_NV12: sx = sy = 2; break;
    case AV_PIX_FMT_YUV422P: case AV_PIX_FMT_YUVJ422P: sx = 2; break;
    case AV_PIX_FMT_YUV444P: case AV_PIX_FMT_YUVJ444P: break;
    default: return false;  // 10-bit and others: no thumbnail
    }
    const float k = std::min(1.0f, (float)max_side / std::max(f->width, f->height));
    w = std::max(1, (int)(f->width * k + 0.5f));
    h = std::max(1, (int)(f->height * k + 0.5f));
    if (f->width <= 0 || f->height <= 0)
        return false;
    // BT.709 for HD, BT.601 for smaller.
    const bool hd = f->colorspace == AVCOL_SPC_BT709 || (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720);
    const float kr = hd ? 1.5748f : 1.402f, kgu = hd ? 0.1873f : 0.344f, kgv = hd ? 0.4681f : 0.714f,
                kb = hd ? 1.8556f : 1.772f;
    rgb.resize((size_t)w * h * 3);
    for (int y = 0; y < h; y++) {
        // Brightness is blended between pixels, so odd sizes don't look
        // jagged; colour is coarser anyway.
        const float fy = std::clamp((y + 0.5f) * f->height / h - 0.5f, 0.0f, (float)(f->height - 1));
        const int py = (int)fy, py1 = std::min(py + 1, f->height - 1);
        const float ty = fy - py;
        const uint8_t *yl = f->data[0] + (ptrdiff_t)py * f->linesize[0];
        const uint8_t *yl1 = f->data[0] + (ptrdiff_t)py1 * f->linesize[0];
        const uint8_t *ul = f->data[1] + (size_t)(py / sy) * f->linesize[1];
        const uint8_t *vl = nv12 ? nullptr : f->data[2] + (size_t)(py / sy) * f->linesize[2];
        uint8_t *out = &rgb[(size_t)y * w * 3];
        for (int x = 0; x < w; x++) {
            const float fx = std::clamp((x + 0.5f) * f->width / w - 0.5f, 0.0f, (float)(f->width - 1));
            const int px = (int)fx, px1 = std::min(px + 1, f->width - 1);
            const float tx = fx - px;
            float Y = (yl[px] * (1 - tx) + yl[px1] * tx) * (1 - ty) + (yl1[px] * (1 - tx) + yl1[px1] * tx) * ty;
            float U, V;
            if (nv12) {
                U = ul[(px / 2) * 2];
                V = ul[(px / 2) * 2 + 1];
            } else {
                U = ul[px / sx];
                V = vl[px / sx];
            }
            if (!full) {
                Y = (Y - 16) * (255.0f / 219);
                U = (U - 128) * (255.0f / 224);
                V = (V - 128) * (255.0f / 224);
            } else {
                U -= 128;
                V -= 128;
            }
            auto clamp = [](float v) { return (uint8_t)std::clamp(v + 0.5f, 0.0f, 255.0f); };
            out[x * 3] = clamp(Y + kr * V);
            out[x * 3 + 1] = clamp(Y - kgu * U - kgv * V);
            out[x * 3 + 2] = clamp(Y + kb * U);
        }
    }
    return true;
}

}  // namespace

bool videoThumbnail(const ReadAt &read, uint64_t size, int max_side, std::string &jpeg)
{
    Reader rd{&read, size};
    constexpr int kBuf = 64 * 1024;
    auto *buf = (uint8_t *)av_malloc(kBuf);
    AVIOContext *io = buf ? avio_alloc_context(buf, kBuf, 0, &rd, &Reader::readPacket, nullptr, &Reader::seek) : nullptr;
    AVFormatContext *fmt = avformat_alloc_context();
    AVCodecContext *dec = nullptr;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    bool ok = false;
    std::vector<uint8_t> rgb;
    int w = 0, h = 0;
    do {
        if (!io || !fmt || !pkt || !frame)
            break;
        fmt->pb = io;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        if (avformat_open_input(&fmt, nullptr, nullptr, nullptr) < 0) {
            fmt = nullptr;  // freed by avformat_open_input
            break;
        }
        const AVCodec *codec = nullptr;
        const int stream = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (stream < 0 || !codec)
            break;
        dec = avcodec_alloc_context3(codec);
        if (!dec || avcodec_parameters_to_context(dec, fmt->streams[stream]->codecpar) < 0)
            break;
        dec->thread_count = 1;
        dec->skip_frame = AVDISCARD_NONKEY;  // only the first keyframe is wanted
        if (avcodec_open2(dec, codec, nullptr) < 0)
            break;
        bool got = false;
        for (int packets = 0; !got && packets < 300 && av_read_frame(fmt, pkt) >= 0; packets++) {
            if (pkt->stream_index == stream && avcodec_send_packet(dec, pkt) >= 0)
                got = avcodec_receive_frame(dec, frame) >= 0;
            av_packet_unref(pkt);
        }
        if (!got && avcodec_send_packet(dec, nullptr) >= 0)  // what it held back
            got = avcodec_receive_frame(dec, frame) >= 0;
        if (!got || !toRgb(frame, max_side, rgb, w, h))
            break;
        tjhandle tj = tjInitCompress();
        unsigned char *out = nullptr;
        unsigned long out_size = 0;
        if (tj && tjCompress2(tj, rgb.data(), w, 0, h, TJPF_RGB, &out, &out_size, TJSAMP_420, 80, 0) == 0) {
            jpeg.assign((const char *)out, out_size);
            ok = true;
        }
        tjFree(out);
        if (tj)
            tjDestroy(tj);
    } while (false);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&dec);
    if (fmt)
        avformat_close_input(&fmt);
    if (io) {
        av_freep(&io->buffer);
        avio_context_free(&io);
    } else {
        av_free(buf);
    }
    if (!ok)
        logf("thumbnail: couldn't make one for a video");
    return ok;
}

bool videoFrames(std::string_view data, int max_side, size_t max_bytes, int min_delay_ms,
                 std::vector<gif::Frame> &frames, int &w, int &h)
{
    frames.clear();
    ReadAt read = [&](uint64_t offset, uint8_t *buf, size_t n) {
        memcpy(buf, data.data() + offset, n);
        return true;
    };
    Reader rd{&read, data.size()};
    constexpr int kBuf = 64 * 1024;
    auto *buf = (uint8_t *)av_malloc(kBuf);
    AVIOContext *io = buf ? avio_alloc_context(buf, kBuf, 0, &rd, &Reader::readPacket, nullptr, &Reader::seek) : nullptr;
    AVFormatContext *fmt = avformat_alloc_context();
    AVCodecContext *dec = nullptr;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    std::vector<uint8_t> rgb;
    size_t bytes = 0;
    std::vector<double> times;  // when each kept frame shows
    double gap = min_delay_ms / 1000.0, end_time = 0;
    constexpr double kMaxSeconds = 60;
    bool stop = false;
    do {
        if (!io || !fmt || !pkt || !frame)
            break;
        fmt->pb = io;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        if (avformat_open_input(&fmt, nullptr, nullptr, nullptr) < 0) {
            fmt = nullptr;  // freed by avformat_open_input
            break;
        }
        const AVCodec *codec = nullptr;
        const int stream = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (stream < 0 || !codec)
            break;
        const AVStream *st = fmt->streams[stream];
        const AVRational tb = st->time_base;
        // The whole loop has to fit in max_bytes: a long one is decoded
        // smaller, down to a point.
        // (The container's own duration isn't filled in without probing.)
        const double length = st->duration > 0   ? st->duration * av_q2d(tb)
                              : fmt->duration > 0 ? (double)fmt->duration / AV_TIME_BASE
                                                  : 0;
        const double secs = std::min(kMaxSeconds, length);
        const double fps = st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0 ? av_q2d(st->avg_frame_rate) : 30;
        const int src_w = st->codecpar->width, src_h = st->codecpar->height;
        if (secs > 0 && src_w > 0 && src_h > 0) {
            const double count = secs * std::min(fps, 1000.0 / min_delay_ms) + 2;
            const double k = std::min(1.0, (double)max_side / std::max(src_w, src_h));
            const double need = count * (src_w * k) * (src_h * k) * 4;
            if (need > max_bytes) {
                constexpr int kMinSide = 200;
                const double side = std::max(src_w, src_h) * k;
                max_side = std::max(std::min((int)side, kMinSide), (int)(side * std::sqrt(max_bytes / need)) - 1);
                // Longer still: fewer frames, evenly spread.
                const double left = need * (max_side / side) * (max_side / side);
                if (left > max_bytes)
                    gap = std::max(gap, secs / (max_bytes / (left / count) - 2));
            }
        }
        dec = avcodec_alloc_context3(codec);
        if (!dec || avcodec_parameters_to_context(dec, fmt->streams[stream]->codecpar) < 0)
            break;
        dec->thread_count = 2;
        if (avcodec_open2(dec, codec, nullptr) < 0)
            break;
        // Keeps a frame if it's far enough past the last one kept.
        auto take = [&]() {
            double t = frame->best_effort_timestamp == AV_NOPTS_VALUE
                           ? (times.empty() ? 0 : times.back() + gap)
                           : frame->best_effort_timestamp * av_q2d(tb);
            double dur = frame->duration > 0 ? frame->duration * av_q2d(tb) : 0.04;
            if (!times.empty() && t - times.front() > kMaxSeconds) {
                stop = true;
                return;
            }
            end_time = std::max(end_time, t + dur);
            if (!times.empty() && t - times.back() < gap)
                return;
            int fw = 0, fh = 0;
            if (!toRgb(frame, max_side, rgb, fw, fh))
                return;
            if (frames.empty()) {
                w = fw;
                h = fh;
            } else if (fw != w || fh != h) {
                return;  // changed size midway: skip
            }
            const size_t size = (size_t)w * h * 4;
            if (bytes + size > max_bytes) {
                // Still too much: every other frame goes, rather than the
                // end of the loop.
                if (frames.size() < 4) {
                    stop = true;
                    return;
                }
                gap = 1.8 * (times.back() - times.front()) / (times.size() - 1);
                size_t kept = 0;
                for (size_t i = 0; i < frames.size(); i += 2, kept++)
                    if (i != kept) {
                        frames[kept] = std::move(frames[i]);
                        times[kept] = times[i];
                    }
                frames.resize(kept);
                times.resize(kept);
                bytes = kept * size;
                if (t - times.back() < gap)
                    return;
            }
            gif::Frame f;
            f.rgba.resize(size);
            for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
                f.rgba[i * 4] = rgb[i * 3];
                f.rgba[i * 4 + 1] = rgb[i * 3 + 1];
                f.rgba[i * 4 + 2] = rgb[i * 3 + 2];
                f.rgba[i * 4 + 3] = 255;
            }
            frames.push_back(std::move(f));
            times.push_back(t);
            bytes += size;
        };
        while (!stop && av_read_frame(fmt, pkt) >= 0) {
            if (pkt->stream_index == stream && avcodec_send_packet(dec, pkt) >= 0)
                while (!stop && avcodec_receive_frame(dec, frame) >= 0)
                    take();
            av_packet_unref(pkt);
        }
        if (!stop && avcodec_send_packet(dec, nullptr) >= 0)  // what it held back
            while (!stop && avcodec_receive_frame(dec, frame) >= 0)
                take();
        // Each frame lasts until the next, the last until the video ends.
        for (size_t i = 0; i < frames.size(); i++) {
            const double next = i + 1 < times.size() ? times[i + 1] : end_time;
            frames[i].delay_ms = std::max(10, (int)((next - times[i]) * 1000 + 0.5));
        }
    } while (false);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&dec);
    if (fmt)
        avformat_close_input(&fmt);
    if (io) {
        av_freep(&io->buffer);
        avio_context_free(&io);
    } else {
        av_free(buf);
    }
    if (frames.empty()) {
        logf("thumbnail: couldn't decode a GIF video");
        return false;
    }
    return true;
}

}  // namespace media
