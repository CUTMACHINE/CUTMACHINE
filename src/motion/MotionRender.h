#pragma once

// MOTION-2026-09 M2 -- ROADMAP.md. An evaluated motion frame drawn into
// pixels, and the fonts a composition reaches. Layout policy stays in
// MotionEvaluate; this file only draws what the evaluated tree already
// decided, with the fonts the same measurer resolved during layout, so
// glyphs land exactly where the boxes say.
//
// TEXTE-2026-12 TX7 -- one renderer on every system. It was Core Text and
// Core Graphics on the Mac (MotionRender.mm), refused elsewhere; it is now
// the measurer of TX4 (PortableTextMeasurer) and the painter of TX5, the
// latter measured against Core Graphics on the shipped templates before the
// switch: the shapes, gradients, clips, layers and blend modes by
// VectorCanvas, the glyphs from their outlines, the pictures as FFmpeg
// decodes them. Node by node, the operations Core Graphics did in its
// order: transforms, clip-path and a transition's, mask, opacity as one
// group, background, gradient, overflow, then what the node holds and its
// children; effects in a layer of their own (MotionEffects.h), a node
// turned in depth drawn flat and laid through its plane.
//
// Not done: a photo's EXIF orientation and colour profile (REM6), and the
// filter Core Graphics scaled an image with.

#include "MotionEvaluate.h"
#include "PortableTextMeasurer.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Premultiplied RGBA, 8 bits per channel, sRGB, rows from the top.
struct MotionRaster {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> pixels;
};

// Draws an evaluated frame with the fonts and pictures `measurer` resolved
// during layout.
bool RenderMotionFrame(const MotionFrame& frame, PortableTextMeasurer& measurer,
                       MotionRaster& raster, MotionError& error);

// One tree of a frame (its root, or an instant of its shutter) painted into
// premultiplied RGBA of the frame's size.
using MotionTreePainter =
    std::function<bool(const MotionEvaluatedNode& root,
                       std::vector<uint8_t>& pixels, MotionError& error)>;

// The frame from its trees: the root, then every instant of the shutter
// averaged with it in premultiplied light as film exposes it (motion blur),
// then the composition's grain, its own every frame.
bool AssembleMotionFrame(const MotionFrame& frame,
                         const MotionTreePainter& paint, MotionRaster& raster,
                         MotionError& error);

// MOTION-2026-09 M3 -- the frame as PNG bytes (PngEncode.h): straight alpha,
// sRGB.
bool EncodeMotionPng(const MotionRaster& raster, std::string& png,
                     MotionError& error);

// The same bytes in a new file. Refuses to overwrite: numbered frames are
// what make comparisons possible.
bool WriteMotionPng(const MotionRaster& raster, const std::string& path,
                    MotionError& error);

// Makes every .ttf, .otf and .ttc in `directory` available to this process
// only (FontFaceIndex.h). A composition's fonts can then travel with it
// instead of depending on what happens to be installed; when the same face
// is also installed, the registered file wins.
bool RegisterMotionFontDirectory(const std::string& directory,
                                 MotionError& error);

// TEXTE-2026-12 TX6 (DEC72) -- the fonts the engine carries, one folder per
// family (assets/fonts: Inter): CUTMACHINE_FONTS when set, else the
// application's resources or the executable's folder, where the build
// copies them, else the build's own copy. Empty when none is there -- the
// slim engine then reads the ones inside its binary (TX7).
std::string BundledMotionFontDirectory();

// AX-2026-09 AX6 -- the families this process can draw, under the name a
// composition gives them, registered directories and the engine's own
// fonts included; sorted, each once (FontCatalog.h filters).
bool ListMotionFontFamilies(std::vector<std::string>& families,
                            MotionError& error);

// MB7 -- the family, CSS
// weight (OS/2 class) and slant of the face whose PostScript name is `name`,
// registered directories included; false when no face carries that name.
bool MotionFontForPostScriptName(const std::string& name, std::string& family,
                                 int& weight, bool& italic);
