#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds the parts of FFmpeg (LGPL 2.1) that video playback needs, once, for
# the Switch 2: reading MP4/MOV and MKV/WebM, the sound decoders (AAC, Opus,
# Vorbis, MP3, FLAC, ALAC, PCM), the resampler, the bitstream filters that
# hand H.264 and VP9 to the console's hardware decoder, and CPU decoders for
# what the hardware can't take (HEVC, 10-bit H.264 and VP9). No GPL or
# non-free parts, no network code.
#
# The source is pinned and checked against its SHA-256. horizon.patch (from
# KaiVideo, MIT) lets configure target Horizon. The result goes in
# .media-deps/prefix. The Makefile runs this automatically; it needs curl,
# tar, make and patch.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
cache="$root/.media-deps"
version=7.1
sum=40973d44970dbc83ef302b0609f2e74982be2d85916dd2ee7472d30678a7abe6
for tool in curl tar make patch; do
    command -v "$tool" >/dev/null || { echo "ffmpeg: $tool is missing"; exit 1; }
done
if command -v sha256sum >/dev/null; then sha() { sha256sum "$1" | cut -d' ' -f1; }; else sha() { shasum -a 256 "$1" | cut -d' ' -f1; }; fi
stamp=$(cat "$root/tools/ffmpeg/build.sh" "$root/tools/ffmpeg/horizon.patch" | (sha256sum 2>/dev/null || shasum -a 256) | cut -d' ' -f1)
if [ -f "$cache/ready" ] && [ "$(cat "$cache/ready")" = "$stamp" ] && [ -f "$cache/prefix/lib/libavcodec.a" ]; then
    exit 0
fi
echo "ffmpeg: building FFmpeg $version for the Switch 2 (first time only, a few minutes)"
mkdir -p "$cache/downloads"
tarball="$cache/downloads/ffmpeg-$version.tar.xz"
if [ ! -f "$tarball" ] || [ "$(sha "$tarball")" != "$sum" ]; then
    curl --fail --location --retry 2 --proto '=https' --tlsv1.2 -o "$tarball.part" \
        "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz"
    [ "$(sha "$tarball.part")" = "$sum" ] || { echo "ffmpeg: checksum mismatch"; exit 1; }
    mv "$tarball.part" "$tarball"
fi
src="$cache/src"
rm -rf "$src" "$cache/prefix"
mkdir -p "$src"
tar -xJf "$tarball" --strip-components=1 -C "$src"
patch -d "$src" -Np1 -i "$root/tools/ffmpeg/horizon.patch" > /dev/null
jobs=${MEDIA_DEPS_JOBS:-$( (nproc || sysctl -n hw.ncpu) 2>/dev/null || echo 8)}
(
    . "$DEVKITPRO/switch2vars.sh"
    cd "$src"
    ./configure --prefix="$cache/prefix" \
        --enable-cross-compile --cross-prefix=aarch64-none-elf- \
        --arch=aarch64 --target-os=horizon --enable-pic \
        --extra-cflags="$CPPFLAGS $CFLAGS -D_GNU_SOURCE" \
        --extra-ldflags="$LDFLAGS" \
        --disable-shared --enable-static \
        --disable-runtime-cpudetect --disable-programs --disable-doc --disable-debug \
        --disable-autodetect --disable-network --disable-everything \
        --disable-avdevice --disable-swscale --disable-avfilter \
        --enable-avcodec --enable-avformat --enable-swresample \
        --enable-neon \
        --enable-demuxer=mov,matroska \
        --enable-decoder=h264,hevc,vp9,aac,opus,vorbis,mp3float,flac,alac,pcm_s16le,pcm_s16be,pcm_s24le,pcm_f32le \
        --enable-parser=h264,hevc,vp9,vp8,av1,aac,opus,vorbis,mpegaudio,flac \
        --enable-bsf=h264_mp4toannexb,vp9_superframe_split
    grep -q 'define CONFIG_GPL 0' config.h
    grep -q 'define CONFIG_NONFREE 0' config.h
    grep -q 'define HAVE_PTHREADS 1' config.h
    make -j"$jobs"
    make install
) > "$cache/build.log" 2>&1 || { tail -n 40 "$cache/build.log"; exit 1; }
echo "$stamp" > "$cache/ready"
echo "ffmpeg: ready"
