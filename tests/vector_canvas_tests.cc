// TX5 -- the portable canvas (VectorCanvas.h) and the painter on it
// (MotionRender.h), held to values worked out by hand: what a pixel covers,
// a stroke's width and caps, a dash, clips and layers, the blend modes as
// Core Graphics computes them, a gradient, a picture drawn at its size and
// smaller, and a frame of motion with its glyphs. They were compared with Core
// Graphics itself on the Mac until the switch (TX7), which left one renderer.
// Portable.

#include "ImageOrientation.h"
#include "MotionComposition.h"
#include "MotionEvaluate.h"
#include "MotionRender.h"
#include "PortableTextMeasurer.h"
#include "TestSupport.h"
#include "VectorCanvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

const MotionColor kRed{1.0, 0.0, 0.0, 1.0};
const MotionColor kWhite{1.0, 1.0, 1.0, 1.0};

const uint8_t* At(const VectorCanvas& canvas, int x, int y) {
    return &canvas.Pixels()[(static_cast<size_t>(y) * canvas.width() + x) * 4];
}

int Alpha(const VectorCanvas& canvas, int x, int y) {
    return At(canvas, x, y)[3];
}

std::string Where(int x, int y) {
    return "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
}

double TotalCoverage(const VectorCanvas& canvas) {
    double sum = 0.0;
    for (int y = 0; y < canvas.height(); ++y) {
        for (int x = 0; x < canvas.width(); ++x) {
            sum += Alpha(canvas, x, y) / 255.0;
        }
    }
    return sum;
}

void TestFillCoverage() {
    {
        VectorCanvas canvas(16, 16);
        VectorPath rect;
        rect.AddRect(2, 3, 4, 5);
        canvas.FillPath(rect, kRed);
        bool exact = true;
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                const bool inside = x >= 2 && x < 6 && y >= 3 && y < 8;
                const uint8_t* pixel = At(canvas, x, y);
                exact = exact && pixel[3] == (inside ? 255 : 0) &&
                        pixel[0] == (inside ? 255 : 0) && pixel[1] == 0;
            }
        }
        Check(exact, "a rectangle on the pixel grid covers its pixels whole");
    }
    {
        VectorCanvas canvas(20, 4);
        VectorPath rect;
        rect.AddRect(10.5, 1, 4, 2);
        canvas.FillPath(rect, kRed);
        Check(Alpha(canvas, 10, 1) == 128 && Alpha(canvas, 11, 1) == 255 &&
                  Alpha(canvas, 13, 2) == 255 && Alpha(canvas, 14, 2) == 128 &&
                  Alpha(canvas, 15, 2) == 0 && Alpha(canvas, 9, 1) == 0,
              "a pixel half covered is half opaque: " +
                  std::to_string(Alpha(canvas, 10, 1)) + " " +
                  std::to_string(Alpha(canvas, 14, 2)));
    }
    {
        VectorCanvas canvas(64, 64);
        VectorPath disc;
        disc.AddEllipse(32.3 - 20, 31.6 - 20, 40, 40);
        canvas.FillPath(disc, kRed);
        const double area = TotalCoverage(canvas);
        Check(std::abs(area - 3.14159265 * 400.0) < 0.005 * 3.14159265 * 400.0,
              "a disc covers its area: " + std::to_string(area));
        // Two shapes over the same pixels cover them once.
        VectorCanvas twice(64, 64);
        VectorPath both = disc;
        both.AddEllipse(32.3 - 20, 31.6 - 20, 40, 40);
        twice.FillPath(both, kRed);
        Check(twice.Pixels() == canvas.Pixels(),
              "a shape filled over itself covers its edge once");
    }
    {
        VectorPath rings;
        rings.AddRect(0, 0, 20, 20);
        rings.AddRect(5, 5, 10, 10);
        VectorCanvas evenOdd(20, 20);
        evenOdd.FillPath(rings, kRed, true);
        VectorCanvas nonZero(20, 20);
        nonZero.FillPath(rings, kRed, false);
        Check(Alpha(evenOdd, 10, 10) == 0 && Alpha(evenOdd, 2, 2) == 255 &&
                  Alpha(nonZero, 10, 10) == 255,
              "even-odd leaves the inner square empty, nonzero fills it");
    }
}

// TEXTE-UI-2026-12 TU1 -- a glyph's outline grown by a rectangle covers the
// rectangle's sweep of it: its sides pushed out, a hole narrower than the
// growth closed.
void TestGlyphGrowth() {
    // The same square both ways round: TrueType's ink turns one way, CFF's
    // (Inter's .otf) the other.
    VectorPath clockwise;
    clockwise.AddRect(8, 8, 4, 4);
    VectorPath counter;
    counter.MoveTo(8, 8);
    counter.LineTo(8, 12);
    counter.LineTo(12, 12);
    counter.LineTo(12, 8);
    counter.Close();
    for (const VectorPath* square : {&clockwise, &counter}) {
        VectorCanvas canvas(24, 24);
        canvas.FillGlyphs(*square, kWhite, {0.5, 0.5, 1.0, 0.0});
        // x from 7.5 to 12.5, y from 7 to 12.
        const double area = TotalCoverage(canvas);
        Check(std::abs(area - 25.0) < 0.05,
              "a square grown covers 5 by 5: " + std::to_string(area));
        Check(Alpha(canvas, 7, 9) == 128 && Alpha(canvas, 12, 9) == 128 &&
                  Alpha(canvas, 9, 7) == 255 && Alpha(canvas, 9, 6) == 0 &&
                  Alpha(canvas, 9, 11) == 255 && Alpha(canvas, 9, 12) == 0,
              "half a pixel out on either side, one up, none down: " +
                  std::to_string(Alpha(canvas, 7, 9)) + " " +
                  std::to_string(Alpha(canvas, 9, 6)) + " " +
                  std::to_string(Alpha(canvas, 9, 12)));
    }
    // A ring: the hole turns against the ink; and the ring turned the other
    // way.
    VectorPath ring;
    ring.AddRect(6, 6, 12, 12);
    ring.MoveTo(11.5, 11.5);
    ring.LineTo(11.5, 12.5);
    ring.LineTo(12.5, 12.5);
    ring.LineTo(12.5, 11.5);
    ring.Close();
    VectorPath reversed;
    reversed.MoveTo(6, 6);
    reversed.LineTo(6, 18);
    reversed.LineTo(18, 18);
    reversed.LineTo(18, 6);
    reversed.Close();
    reversed.AddRect(11.5, 11.5, 1, 1);
    for (const VectorPath* shape : {&ring, &reversed}) {
        VectorCanvas plain(24, 24);
        plain.FillGlyphs(*shape, kWhite);
        Check(std::abs(TotalCoverage(plain) - 143.0) < 0.05,
              "the ring keeps its hole without growth: " +
                  std::to_string(TotalCoverage(plain)));
        VectorCanvas grown(24, 24);
        grown.FillGlyphs(*shape, kWhite, {0.6, 0.6, 0.6, 0.6});
        // Rows are sampled: an edge 0.6 into a row reads 151 of 255, the
        // area 174.04 against 174.24.
        const double area = TotalCoverage(grown);
        Check(std::abs(area - 13.2 * 13.2) < 0.3 && Alpha(grown, 12, 12) == 255,
              "grown 0.6 each way, the ring loses its hole: " +
                  std::to_string(area));
    }
}

void TestStroke() {
    VectorPath line;
    line.MoveTo(4, 10);
    line.LineTo(30, 10);
    {
        VectorCanvas canvas(40, 20);
        VectorStroke stroke;
        stroke.width = 4;
        canvas.StrokePath(line, kWhite, stroke);
        bool body = true;
        for (int x = 4; x < 30; ++x) {
            body = body && Alpha(canvas, x, 8) == 255 &&
                   Alpha(canvas, x, 11) == 255 && Alpha(canvas, x, 7) == 0 &&
                   Alpha(canvas, x, 12) == 0;
        }
        Check(body && Alpha(canvas, 3, 10) == 0 && Alpha(canvas, 30, 10) == 0,
              "a butt stroke four wide covers four rows and stops at its ends");
    }
    {
        VectorCanvas canvas(40, 20);
        VectorStroke stroke;
        stroke.width = 4;
        stroke.cap = VectorStroke::Cap::Square;
        canvas.StrokePath(line, kWhite, stroke);
        Check(Alpha(canvas, 2, 10) == 255 && Alpha(canvas, 31, 10) == 255 &&
                  Alpha(canvas, 1, 10) == 0 && Alpha(canvas, 32, 10) == 0,
              "a square cap reaches half the width past each end");
    }
    {
        VectorCanvas canvas(40, 20);
        VectorStroke stroke;
        stroke.width = 2;
        stroke.dash = {4, 3};
        canvas.StrokePath(line, kWhite, stroke);
        int dashes = 0;
        bool on = false;
        for (int x = 0; x < 40; ++x) {
            const bool covered = Alpha(canvas, x, 10) == 255;
            dashes += covered && !on ? 1 : 0;
            on = covered;
        }
        Check(dashes == 4 && Alpha(canvas, 4, 10) == 255 &&
                  Alpha(canvas, 8, 10) == 0 && Alpha(canvas, 11, 10) == 255,
              "a line 26 long dashed 4 on, 3 off shows four dashes: " +
                  std::to_string(dashes));
    }
}

void TestClipsAndLayers() {
    {
        VectorCanvas canvas(20, 20);
        canvas.ClipRect(0, 0, 10, 10);
        VectorPath all;
        all.AddRect(0, 0, 20, 20);
        canvas.FillPath(all, kRed);
        Check(Alpha(canvas, 9, 9) == 255 && Alpha(canvas, 10, 9) == 0 &&
                  Alpha(canvas, 9, 10) == 0,
              "a clip keeps a fill to its rectangle");
    }
    {
        // Two clips half covering the same pixel multiply.
        VectorCanvas canvas(4, 4);
        canvas.ClipRect(1.5, 0, 3, 4);
        canvas.ClipRect(0, 1.5, 4, 3);
        VectorPath all;
        all.AddRect(0, 0, 4, 4);
        canvas.FillPath(all, kRed);
        Check(std::abs(Alpha(canvas, 1, 1) - 64) <= 1 &&
                  Alpha(canvas, 2, 2) == 255,
              "two clips multiply their coverages: " +
                  std::to_string(Alpha(canvas, 1, 1)));
    }
    {
        VectorCanvas canvas(8, 8);
        canvas.SetAlpha(0.5);
        canvas.BeginLayer();
        VectorPath all;
        all.AddRect(0, 0, 8, 8);
        canvas.FillPath(all, kWhite);
        canvas.FillPath(all, kWhite);
        canvas.EndLayer();
        const uint8_t* pixel = At(canvas, 4, 4);
        Check(pixel[3] == 128 && pixel[0] == 128,
              "a layer is laid back once with its alpha");
    }
    {
        // A layer's edge is clipped once, not once inside and once out.
        VectorCanvas canvas(8, 4);
        canvas.ClipRect(2.5, 0, 4, 4);
        canvas.BeginLayer();
        VectorPath all;
        all.AddRect(0, 0, 8, 4);
        canvas.FillPath(all, kWhite);
        canvas.EndLayer();
        Check(Alpha(canvas, 2, 1) == 128 && Alpha(canvas, 3, 1) == 255,
              "a layer's clipped edge is half covered: " +
                  std::to_string(Alpha(canvas, 2, 1)));
    }
}

// Core Graphics' values, measured on #4060a0 under #d500f9.
void TestBlendModes() {
    const MotionColor under{0x40 / 255.0, 0x60 / 255.0, 0xa0 / 255.0, 1.0};
    const MotionColor over{0xd5 / 255.0, 0.0, 0xf9 / 255.0, 1.0};
    struct Expected {
        const char* what;
        double alpha;
        int red;
        int green;
        int blue;
        VectorBlend blend;
    };
    const Expected cases[] = {
        {"soft light is (1 - 2s) b^2 + 2 s b", 1.0, 96, 36, 217,
         VectorBlend::SoftLight},
        {"multiply", 1.0, 53, 0, 156, VectorBlend::Multiply},
        {"a translucent dodge past white lands on white", 0.7, 255, 96, 255,
         VectorBlend::ColorDodge},
        {"a translucent burn past black lands on black", 0.7, 38, 0, 158,
         VectorBlend::ColorBurn},
    };
    for (const Expected& expected : cases) {
        VectorCanvas canvas(4, 4);
        VectorPath all;
        all.AddRect(0, 0, 4, 4);
        canvas.FillPath(all, under);
        canvas.Save();
        canvas.SetBlend(expected.blend);
        canvas.BeginLayer();
        canvas.SetAlpha(expected.alpha);
        canvas.FillPath(all, over);
        canvas.EndLayer();
        canvas.Restore();
        const uint8_t* pixel = At(canvas, 1, 1);
        Check(std::abs(pixel[0] - expected.red) <= 1 &&
                  std::abs(pixel[1] - expected.green) <= 1 &&
                  std::abs(pixel[2] - expected.blue) <= 1,
              std::string(expected.what) + ": " + std::to_string(pixel[0]) +
                  " " + std::to_string(pixel[1]) + " " +
                  std::to_string(pixel[2]));
    }
}

void TestGradientAndPicture() {
    {
        VectorCanvas canvas(256, 2);
        VectorGradient gradient;
        gradient.x0 = 0;
        gradient.x1 = 256;
        gradient.stops = {{0.0, {0, 0, 0, 1}}, {1.0, {1, 1, 1, 1}}};
        canvas.FillGradient(gradient);
        bool close = true;
        for (int x = 0; x < 256; ++x) {
            const double expected = (x + 0.5) / 256.0 * 255.0;
            close = close && std::abs(At(canvas, x, 0)[0] - expected) <= 1.0 &&
                    Alpha(canvas, x, 1) == 255;
        }
        Check(close, "a gradient is within a level of its colours, dithered");
    }
    {
        VectorImage image;
        image.width = 3;
        image.height = 2;
        image.rgba = {255, 0,  0,  255, 0,  128, 0,  128, 0,  0,  0,  0,
                      10,  20, 30, 40,  50, 60,  70, 80,  90, 90, 90, 255};
        VectorCanvas canvas(8, 8);
        MotionAffine at;
        at.tx = 2;
        at.ty = 3;
        canvas.DrawImage(image, at);
        bool same = true;
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 3; ++x) {
                for (int channel = 0; channel < 4; ++channel) {
                    same = same && At(canvas, 2 + x, 3 + y)[channel] ==
                                       image.rgba[(y * 3 + x) * 4 + channel];
                }
            }
        }
        Check(same && Alpha(canvas, 1, 3) == 0 && Alpha(canvas, 5, 4) == 0,
              "a picture drawn at its own size on the grid is copied");
    }
}

// TX7 (DEC75) -- a picture drawn smaller than it is keeps the same
// sharpness wherever it falls on the pixel grid: reduced to about its size
// and then sampled between its pixels, a map drawn at 0.3 under a moving
// camera went from sharp to soft and back every eleven frames.
double Sharpness(const VectorCanvas& canvas, int from, int to) {
    double sum = 0.0;
    double squares = 0.0;
    int count = 0;
    for (int y = from; y < to; ++y) {
        for (int x = from; x < to; ++x) {
            const double laplacian =
                4.0 * At(canvas, x, y)[1] - At(canvas, x - 1, y)[1] -
                At(canvas, x + 1, y)[1] - At(canvas, x, y - 1)[1] -
                At(canvas, x, y + 1)[1];
            sum += laplacian;
            squares += laplacian * laplacian;
            ++count;
        }
    }
    const double mean = sum / count;
    return squares / count - mean * mean;
}

void TestReducedPicture() {
    // Detail at every scale: noise, and stripes four pixels apart.
    VectorImage detail;
    detail.width = 512;
    detail.height = 512;
    detail.rgba.resize(size_t{512} * 512 * 4);
    uint32_t seed = 12345;
    for (size_t at = 0; at < detail.rgba.size(); at += 4) {
        seed = seed * 1664525u + 1013904223u;
        const int x = static_cast<int>(at / 4 % 512);
        const int noise = static_cast<int>(seed >> 25);
        const uint8_t value =
            static_cast<uint8_t>((x / 2) % 2 == 0 ? 60 + noise : 190 - noise);
        detail.rgba[at] = value;
        detail.rgba[at + 1] = value;
        detail.rgba[at + 2] = value;
        detail.rgba[at + 3] = 255;
    }
    for (const double scale : {0.3, 0.35, 0.2}) {
        double least = 0.0;
        double most = 0.0;
        for (int phase = 0; phase < 8; ++phase) {
            VectorCanvas canvas(160, 160);
            MotionAffine at;
            at.a = at.d = scale;
            at.tx = at.ty = 2.0 + phase / 8.0;
            canvas.DrawImage(detail, at);
            const double sharpness = Sharpness(canvas, 10, 90);
            least = phase == 0 ? sharpness : std::min(least, sharpness);
            most = phase == 0 ? sharpness : std::max(most, sharpness);
        }
        Check(most / least < 1.03,
              "a picture drawn at " + std::to_string(scale) +
                  " is as sharp at every eighth of a pixel (" +
                  std::to_string(least) + " to " + std::to_string(most) + ")");
    }
    {
        VectorImage flat;
        flat.width = 300;
        flat.height = 200;
        flat.rgba.resize(size_t{300} * 200 * 4);
        for (size_t at = 0; at < flat.rgba.size(); at += 4) {
            flat.rgba[at] = 200;
            flat.rgba[at + 1] = 100;
            flat.rgba[at + 2] = 50;
            flat.rgba[at + 3] = 255;
        }
        VectorCanvas canvas(120, 80);
        MotionAffine at;
        at.a = at.d = 0.3;
        at.tx = at.ty = 3.3;
        canvas.DrawImage(flat, at);
        bool same = true;
        for (int y = 6; y < 60; ++y) {
            for (int x = 6; x < 90; ++x) {
                const uint8_t* pixel = At(canvas, x, y);
                same = same && pixel[0] == 200 && pixel[1] == 100 &&
                       pixel[2] == 50 && pixel[3] == 255;
            }
        }
        Check(same, "a flat colour reduced stays that colour");
    }
    {
        // The filter's negative lobes overshoot next to an edge: a colour
        // never passes its alpha.
        VectorImage edge;
        edge.width = 200;
        edge.height = 200;
        edge.rgba.assign(size_t{200} * 200 * 4, 0);
        for (int y = 0; y < 200; ++y) {
            for (int x = 100; x < 200; ++x) {
                for (int channel = 0; channel < 4; ++channel) {
                    edge.rgba[(static_cast<size_t>(y) * 200 + x) * 4 +
                              channel] = 255;
                }
            }
        }
        VectorCanvas canvas(100, 100);
        MotionAffine at;
        at.a = at.d = 0.37;
        at.tx = at.ty = 5.4;
        canvas.DrawImage(edge, at);
        bool valid = true;
        for (size_t at = 0; at < canvas.Pixels().size(); at += 4) {
            const uint8_t* pixel = &canvas.Pixels()[at];
            valid = valid && pixel[0] <= pixel[3] && pixel[1] <= pixel[3] &&
                    pixel[2] <= pixel[3];
        }
        Check(valid, "a reduced edge keeps every colour within its alpha");
    }
    {
        // Turned by next to nothing, the same picture.
        VectorCanvas straight(160, 160);
        VectorCanvas turned(160, 160);
        MotionAffine at;
        at.a = at.d = 0.3;
        at.tx = at.ty = 2.4;
        straight.DrawImage(detail, at);
        const double angle = 1e-7;
        at.a = at.d = 0.3 * std::cos(angle);
        at.b = 0.3 * std::sin(angle);
        at.c = -at.b;
        turned.DrawImage(detail, at);
        int worst = 0;
        for (int y = 4; y < 150; ++y) {
            for (int x = 4; x < 150; ++x) {
                for (int channel = 0; channel < 4; ++channel) {
                    worst =
                        std::max(worst, std::abs(At(straight, x, y)[channel] -
                                                 At(turned, x, y)[channel]));
                }
            }
        }
        Check(worst <= 1,
              "a reduced picture turned by next to nothing is the "
              "same, within a level (" +
                  std::to_string(worst) + ")");
    }
}

void TestPortableFrame() {
    const char json[] = R"json({
      "width": 96, "height": 48, "fps": 25, "duration": 1,
      "root": {"type": "fill", "children": [
        {"type": "box", "style": {"position": "absolute", "left": 0,
          "top": 0, "width": 96, "height": 48, "backgroundColor": "#ff0000"}},
        {"type": "text", "content": "Hi",
         "style": {"position": "absolute", "left": 8, "top": 8,
                   "fontFamily": "Inter", "fontSize": 24,
                   "color": "#ffffff"}}]}})json";
    MotionComposition composition;
    MotionError error;
    if (!ParseMotionComposition(json, composition, error)) {
        Check(false, "the frame parses: " + error.message);
        return;
    }
    PortableTextMeasurer measurer;
    MotionFrame frame;
    MotionRaster raster;
    if (!EvaluateMotionFrame(composition, mcp_json::Value(), 0, measurer, frame,
                             error) ||
        !RenderMotionFrame(frame, measurer, raster, error)) {
        Check(false,
              "the frame is painted: " + error.code + " " + error.message);
        return;
    }
    const auto pixel = [&](int x, int y) {
        return &raster.pixels[(static_cast<size_t>(y) * raster.width + x) * 4];
    };
    int white = 0;
    for (int y = 0; y < raster.height; ++y) {
        for (int x = 0; x < raster.width; ++x) {
            const uint8_t* at = pixel(x, y);
            white += at[1] > 200 ? 1 : 0;
        }
    }
    Check(raster.width == 96 && raster.height == 48 &&
              pixel(90, 40)[0] == 255 && pixel(90, 40)[1] == 0 &&
              pixel(90, 40)[3] == 255,
          "the box is painted red");
    // "Hi" at 24 px: two stems and a dot, some forty pixels of glyph.
    Check(white > 40 && white < 300 && pixel(70, 20)[1] == 0,
          "the glyphs are drawn where the text is: " + std::to_string(white));
}

void TestAssembledFrame() {
    MotionFrame frame;
    frame.width = 2;
    frame.height = 1;
    frame.motion_blur.resize(2);
    int calls = 0;
    MotionRaster raster;
    MotionError error;
    const bool ok = AssembleMotionFrame(
        frame,
        [&](const MotionEvaluatedNode&, std::vector<uint8_t>& pixels,
            MotionError&) {
            const uint8_t value = calls == 0 ? 0 : calls == 1 ? 30 : 61;
            pixels.assign(8, value);
            ++calls;
            return true;
        },
        raster, error);
    Check(ok && calls == 3 && raster.pixels.size() == 8 &&
              raster.pixels[0] == 30 && raster.pixels[7] == 30,
          "the shutter's instants are averaged, rounded: " +
              std::to_string(ok && !raster.pixels.empty() ? raster.pixels[0]
                                                          : -1));
}

// REM6, TX7 -- a photo's EXIF orientation, read from the TIFF block a JPEG
// and a PNG carry, and the eight ways to show a picture of 3 x 2 pixels
// numbered 0 to 5 in reading order.
void TestOrientation() {
    // A big-endian TIFF block whose only entry is Orientation (0x0112), a
    // SHORT of 6; the same little-endian, a LONG of 8.
    const std::vector<uint8_t> big = {'M', 'M',  0,    42, 0, 0, 0, 8, 0,
                                      1,   0x01, 0x12, 0,  3, 0, 0, 0, 1,
                                      0,   6,    0,    0,  0, 0, 0, 0};
    const std::vector<uint8_t> little = {'I', 'I',  42,   0, 8, 0, 0, 0, 1,
                                         0,   0x12, 0x01, 4, 0, 1, 0, 0, 0,
                                         8,   0,    0,    0, 0, 0, 0, 0};
    Check(ImageOrientationInTiff(big.data(), big.size()) == 6 &&
              ImageOrientationInTiff(little.data(), little.size()) == 8 &&
              ImageOrientationInTiff(big.data(), 7) == 1,
          "the tag is read in either byte order, and nothing from a short "
          "block");

    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "cutmachine_orientation";
    std::filesystem::create_directories(directory);
    const auto write = [&](const std::string& name,
                           const std::vector<uint8_t>& bytes) {
        const std::string path = (directory / name).string();
        std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        return path;
    };
    // A JPEG's markers up to the start of scan: an APP0, an APP1 of XMP,
    // then the Exif one.
    std::vector<uint8_t> jpeg = {0xFF, 0xD8, 0xFF, 0xE0, 0,   4,   0,   0,
                                 0xFF, 0xE1, 0,    6,    'h', 't', 't', 'p'};
    const uint16_t exifLength = static_cast<uint16_t>(2 + 6 + big.size());
    jpeg.insert(jpeg.end(), {0xFF, 0xE1, static_cast<uint8_t>(exifLength >> 8),
                             static_cast<uint8_t>(exifLength & 0xFF), 'E', 'x',
                             'i', 'f', 0, 0});
    jpeg.insert(jpeg.end(), big.begin(), big.end());
    jpeg.insert(jpeg.end(), {0xFF, 0xDA, 0, 2, 0xFF, 0xD9});
    // A PNG's chunks: its eXIf after the picture's data, as some writers
    // put it. The CRCs are not checked.
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
                                0,    0,   0,   2,   'I',  'D',  'A',  'T',
                                9,    9,   0,   0,   0,    0};
    png.insert(png.end(), {0, 0, 0, static_cast<uint8_t>(little.size()), 'e',
                           'X', 'I', 'f'});
    png.insert(png.end(), little.begin(), little.end());
    png.insert(png.end(),
               {0, 0, 0, 0, 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0, 0, 0, 0});
    Check(ReadImageOrientation(write("turned.jpg", jpeg)) == 6 &&
              ReadImageOrientation(write("turned.png", png)) == 8 &&
              ReadImageOrientation(write("plain.bin", {1, 2, 3})) == 1 &&
              ReadImageOrientation((directory / "none.jpg").string()) == 1,
          "the orientation of a JPEG and of a PNG, and 1 for the rest");
    std::filesystem::remove_all(directory);

    // Shown, each orientation's pixels in reading order (EXIF 2.32, 4.6.5).
    const std::vector<std::vector<uint8_t>> shown = {
        {0, 1, 2, 3, 4, 5}, {2, 1, 0, 5, 4, 3}, {5, 4, 3, 2, 1, 0},
        {3, 4, 5, 0, 1, 2}, {0, 3, 1, 4, 2, 5}, {3, 0, 4, 1, 5, 2},
        {5, 2, 4, 1, 3, 0}, {2, 5, 1, 4, 0, 3}};
    for (int32_t orientation = 1; orientation <= 8; ++orientation) {
        std::vector<uint8_t> pixels;
        for (uint8_t value = 0; value < 6; ++value) {
            pixels.insert(pixels.end(), {value, value, value, 255});
        }
        int32_t width = 3;
        int32_t height = 2;
        OrientImage(orientation, width, height, pixels);
        std::vector<uint8_t> order;
        for (size_t at = 0; at < pixels.size(); at += 4) {
            order.push_back(pixels[at]);
        }
        const bool quarter = orientation >= 5;
        Check(width == (quarter ? 2 : 3) && height == (quarter ? 3 : 2) &&
                  order == shown[static_cast<size_t>(orientation) - 1],
              "orientation " + std::to_string(orientation) +
                  " shows its "
                  "pixels where EXIF says");
    }
}

}  // namespace

int main() {
    Test("what a fill covers", TestFillCoverage);
    Test("a glyph's outline grown", TestGlyphGrowth);
    Test("strokes, caps and dashes", TestStroke);
    Test("clips and layers", TestClipsAndLayers);
    Test("the blend modes as Core Graphics computes them", TestBlendModes);
    Test("a gradient and a picture", TestGradientAndPicture);
    Test("a picture drawn smaller than it is", TestReducedPicture);
    Test("a frame painted without Core Graphics", TestPortableFrame);
    Test("motion blur assembled from its instants", TestAssembledFrame);
    Test("a photo's EXIF orientation", TestOrientation);
    return failures == 0 ? 0 : 1;
}
