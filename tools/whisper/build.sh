#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds whisper.cpp (MIT) for the Switch 2, once: the speech-to-text engine
# for dictation, with ggml's CPU backend (NEON, dot product and fp16 on the
# Cortex-A78C) and its Vulkan backend for the GPU (OunceVK, which libEGL
# already contains). The sources are pinned and checked against their
# SHA-256; the static libraries and headers go in .speech-deps/prefix. The
# Makefile runs this automatically; it needs curl, tar, cmake, ninja, a host
# C++ compiler and glslc (macOS: brew install shaderc; Debian/Ubuntu:
# apt install glslc), which compiles ggml's shaders.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
cache="$root/.speech-deps"
version=1.9.6
sum=7ab15dc88022d2425ad94dcffd8abbf1b6d7018089b4e48d6b40780738e0b445
# SPIR-V headers, which ggml's Vulkan backend includes.
spirv_version=vulkan-sdk-1.4.363.0
spirv_sum=5b3a0d099f5c7649e29c0938476c462e71d66ad89a0bde42fa1ba3eb476956c9
# Vulkan's C++ headers (vulkan.hpp), which OunceVK doesn't ship: the version
# of OunceVK's vulkan_core.h (VK_HEADER_VERSION), as vulkan.hpp requires.
vkhpp_version=1.4.354
vkhpp_sum=4ca3606e57728febf8aef097c9d7ba6c52385955bb4a6dc06fcf9fc3d76541de
for tool in curl tar patch cmake ninja glslc; do
    command -v "$tool" >/dev/null || {
        echo "whisper: $tool is missing"
        [ "$tool" = glslc ] && echo "whisper: install it with 'brew install shaderc' (macOS) or 'apt install glslc'"
        exit 1
    }
done
if command -v sha256sum >/dev/null; then sha() { sha256sum "$1" | cut -d' ' -f1; }; else sha() { shasum -a 256 "$1" | cut -d' ' -f1; }; fi
stamp=$(cat "$root/tools/whisper/build.sh" "$root/tools/whisper/vulkan-trim.patch" | (sha256sum 2>/dev/null || shasum -a 256) | cut -d' ' -f1)
if [ -f "$cache/ready" ] && [ "$(cat "$cache/ready")" = "$stamp" ] && [ -f "$cache/prefix/lib/libwhisper.a" ]; then
    exit 0
fi
echo "whisper: building whisper.cpp $version for the Switch 2 (first time only, a few minutes)"
mkdir -p "$cache/downloads"
tarball="$cache/downloads/whisper.cpp-$version.tar.gz"
if [ ! -f "$tarball" ] || [ "$(sha "$tarball")" != "$sum" ]; then
    curl --fail --location --retry 2 --proto '=https' --tlsv1.2 -o "$tarball.part" \
        "https://github.com/ggml-org/whisper.cpp/archive/refs/tags/v$version.tar.gz"
    [ "$(sha "$tarball.part")" = "$sum" ] || { echo "whisper: checksum mismatch"; exit 1; }
    mv "$tarball.part" "$tarball"
fi
spirv_tarball="$cache/downloads/SPIRV-Headers-$spirv_version.tar.gz"
if [ ! -f "$spirv_tarball" ] || [ "$(sha "$spirv_tarball")" != "$spirv_sum" ]; then
    curl --fail --location --retry 2 --proto '=https' --tlsv1.2 -o "$spirv_tarball.part" \
        "https://github.com/KhronosGroup/SPIRV-Headers/archive/refs/tags/$spirv_version.tar.gz"
    [ "$(sha "$spirv_tarball.part")" = "$spirv_sum" ] || { echo "whisper: SPIR-V headers checksum mismatch"; exit 1; }
    mv "$spirv_tarball.part" "$spirv_tarball"
fi
vkhpp_tarball="$cache/downloads/Vulkan-Headers-$vkhpp_version.tar.gz"
if [ ! -f "$vkhpp_tarball" ] || [ "$(sha "$vkhpp_tarball")" != "$vkhpp_sum" ]; then
    curl --fail --location --retry 2 --proto '=https' --tlsv1.2 -o "$vkhpp_tarball.part" \
        "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v$vkhpp_version.tar.gz"
    [ "$(sha "$vkhpp_tarball.part")" = "$vkhpp_sum" ] || { echo "whisper: Vulkan headers checksum mismatch"; exit 1; }
    mv "$vkhpp_tarball.part" "$vkhpp_tarball"
fi
src="$cache/src"
rm -rf "$src" "$cache/build" "$cache/prefix" "$cache/spirv-src" "$cache/spirv-build" "$cache/spirv" "$cache/vkhpp"
mkdir -p "$src" "$cache/spirv-src" "$cache/vkhpp"
tar -xzf "$tarball" --strip-components=1 -C "$src"
# Leaves out the GPU shaders for model types OunceCord doesn't use (about
# 30 MB): see the patch.
patch -d "$src" -Np1 -i "$root/tools/whisper/vulkan-trim.patch" > /dev/null
tar -xzf "$spirv_tarball" --strip-components=1 -C "$cache/spirv-src"
# Only the .hpp files: the C headers stay OunceVK's.
tar -xzf "$vkhpp_tarball" --strip-components=2 -C "$cache/vkhpp" --include='*/include/vulkan/*.hpp'
jobs=${SPEECH_DEPS_JOBS:-$( (nproc || sysctl -n hw.ncpu) 2>/dev/null || echo 8)}
log="$cache/build.log"
(
    # The SPIR-V headers, installed (headers and a CMake package) with the
    # host's tools: nothing in them is compiled.
    cmake -S "$cache/spirv-src" -B "$cache/spirv-build" -DCMAKE_INSTALL_PREFIX="$cache/spirv" -DSPIRV_HEADERS_ENABLE_TESTS=OFF
    cmake --install "$cache/spirv-build"
) > "$log" 2>&1 || { echo "whisper: SPIR-V headers failed; the end of $log:"; tail -30 "$log"; exit 1; }
(
    . "$DEVKITPRO/switch2vars.sh"
    # Horizon has no dynamic libraries: vulkan.hpp's dispatcher gets
    # vkGetInstanceProcAddr directly (ggml passes it) instead of dlopen.
    # ggml's multi-GPU code (never run: there is one GPU) wants a Linux fcntl.
    export CXXFLAGS="$CXXFLAGS -DVULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL=0 -DF_DUPFD_CLOEXEC=F_DUPFD"
    # Static, the CPU and Vulkan backends, no OpenMP (ggml's own thread pool instead), no
    # examples or tests; objects named file.c.o (ggml has ggml.c and ggml.cpp).
    # GGML_NATIVE off: the toolchain's -mcpu=cortex-a78c
    # already picks NEON, dot product and fp16.
    cmake -S "$src" -B "$cache/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/libounce/cmake/Switch2.cmake" \
        -DCMAKE_INSTALL_PREFIX="$cache/prefix" -DDKP_USE_DOUBLE_OBJECT_FILE_EXTENSIONS=ON \
        -DBUILD_SHARED_LIBS=OFF \
        -DWHISPER_BUILD_EXAMPLES=OFF -DWHISPER_BUILD_TESTS=OFF -DWHISPER_BUILD_SERVER=OFF \
        -DWHISPER_SDL2=OFF -DWHISPER_CURL=OFF -DWHISPER_FFMPEG=OFF \
        -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_BACKEND_DL=OFF \
        -DGGML_METAL=OFF -DGGML_CUDA=OFF -DGGML_BLAS=OFF \
        -DGGML_VULKAN=ON -DVulkan_INCLUDE_DIR="$PORTLIBS_PREFIX/include" \
        -DVulkan_LIBRARY="$PORTLIBS_PREFIX/lib/libEGL.a" -DVulkan_GLSLC_EXECUTABLE="$(command -v glslc)" \
        -DSPIRV-Headers_DIR="$cache/spirv/share/cmake/SPIRV-Headers" \
        -DCMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES="$DEVKITPRO/libounce/include;$PORTLIBS_PREFIX/include;$cache/vkhpp;$cache/spirv/include" \
        -DGGML_CCACHE=OFF -DGGML_LLAMAFILE=OFF
    cmake --build "$cache/build" -j"$jobs"
    cmake --install "$cache/build"
) >> "$log" 2>&1 || { echo "whisper: build failed; the end of $log:"; tail -30 "$log"; exit 1; }
echo "$stamp" > "$cache/ready"
echo "whisper: ready"
