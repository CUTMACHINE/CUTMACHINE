#pragma once

#include <cstdint>
#include <string>
#include <vector>

// REMOTION-PARITY-2026-09 REM6, TX7 -- a still picture shown the way its file
// says to show it, as a browser does (image-orientation: from-image): a phone
// photo stored on its side comes back upright. FFmpeg turns a video by its
// container's display matrix but leaves a photo's EXIF orientation alone, so
// the engine reads the tag itself, from a JPEG's APP1 Exif segment or a PNG's
// eXIf chunk, and turns the decoded pixels.

// The EXIF orientation of the picture at `path`, 1 to 8; 1 (as stored) for a
// file that has none, is not a JPEG or a PNG, or cannot be read.
int32_t ReadImageOrientation(const std::string& path);

// The orientation's tag parsed from a TIFF block (an Exif payload after its
// "Exif\0\0" header, or a PNG eXIf chunk); 1 when it has none.
int32_t ImageOrientationInTiff(const uint8_t* tiff, size_t size);

// Turns and mirrors 4-byte pixels, rows top to bottom, from the stored
// picture to the shown one; a quarter turn swaps width and height.
void OrientImage(int32_t orientation, int32_t& width, int32_t& height,
                 std::vector<uint8_t>& pixels);
