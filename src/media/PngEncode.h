#pragma once

// TEXTE-2026-12 TX7 -- a picture written as PNG without ImageIO, so that a
// motion frame and a carton are encoded the same on the Mac and under Linux.
// It writes what ImageIO wrote for them, which FFmpeg and the agent read:
// 8-bit RGBA, straight alpha rounded to the nearest from the premultiplied
// pixels (c * 255 / a), an sRGB chunk with the perceptual intent, and the
// fastest deflate, ImageIO's own choice. Each row takes the filter whose
// bytes sum least (the PNG specification's heuristic).

#include <cstdint>
#include <string>
#include <vector>

// Premultiplied RGBA, 8 bits per channel, rows from the top, as `width` x
// `height` pixels. False, with the reason, when the size does not match the
// pixels or the picture is empty.
bool EncodeRgbaPng(int32_t width, int32_t height,
                   const std::vector<uint8_t>& premultiplied, std::string& png,
                   std::string& error);
