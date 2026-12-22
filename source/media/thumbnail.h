// SPDX-License-Identifier: MIT
//
// A still from the start of a video (its first keyframe), as a small JPEG,
// for the album picker. Decoded in software with FFmpeg; slow-ish, so call
// it off the main thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "util/gif.h"

namespace media {

// read(offset, buf, n): fills buf with n bytes from offset (n never goes past
// size); false on an error.
using ReadAt = std::function<bool(uint64_t offset, uint8_t *buf, size_t n)>;

// The still, at most max_side pixels across. False if the video can't be read.
bool videoThumbnail(const ReadAt &read, uint64_t size, int max_side, std::string &jpeg);

// A short silent video (a GIF site's MP4) as GIF-style frames, to loop like
// a GIF: at most max_side across, frames at least min_delay_ms apart, and up
// to max_bytes of frames (a longer video plays its start). False if it can't
// be decoded.
bool videoFrames(std::string_view data, int max_side, size_t max_bytes, int min_delay_ms,
                 std::vector<gif::Frame> &frames, int &w, int &h);

}  // namespace media
