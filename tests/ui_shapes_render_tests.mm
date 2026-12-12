// FO1, FO2 -- docs/roadmap/FORMES-2026-11.md. The rounded rectangle, the
// clip and the border of the display list (RenderData.h), drawn by the real
// renderer (Renderer::RenderFramesToPixels, the passes the window presents)
// and compared twice: with an independent rasterizer written here from the
// rule the lot states -- the coverage of a rounded box's distance field,
// one pixel of ramp centred on the edge, inside the quad -- and with a
// reference image under tests/fixtures/golden/ that a person has looked at
// (tests/golden_image.h). The first says the shader does what the lot
// says; the second that it keeps doing it.
//
// What the lot promises above all is that nothing changes for a list that
// does not use the new fields: a rectangle without radius or clip, even at
// fractional coordinates where a distance field would soften its edges,
// still covers whole pixels or none. That is checked first.
//
// One pixel per point (a renderer without a layer), colour management off,
// over the black the working pass clears to. Skipped (77) without a Metal
// device.

#include "Renderer.h"

#include "golden_image.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "TestSupport.h"

#ifndef GOLDEN_REFERENCE_DIR
#error "GOLDEN_REFERENCE_DIR names tests/fixtures/golden"
#endif
#ifndef GOLDEN_OUTPUT_DIR
#error "GOLDEN_OUTPUT_DIR names where a failure writes its images"
#endif

namespace {

constexpr uint32_t kWidth = 64;
constexpr uint32_t kHeight = 48;

// What one readback sample can be off from the oracle: BGRA10_XR keeps a
// level every 1/510, and the working buffer is half float. Two levels and a
// half-float step near one.
constexpr double kOracleTolerance = 0.006;

using Pixels = std::vector<float>;

bool Draw(Renderer& renderer, const std::vector<MetalDrawCommand>& overlays,
          Pixels& rgba) {
    TimelineRenderData data;
    data.video_height = 0.0;
    data.overlays = overlays;
    return renderer.RenderFramesToPixels({}, data, kWidth, kHeight, rgba);
}

// ---- The oracle: the lot's rule, on the CPU, in double ----

double RoundedRectDistance(double px, double py, double x, double y,
                           double width, double height, double radius) {
    if (width < 0.0) {
        x += width;
        width = -width;
    }
    if (height < 0.0) {
        y += height;
        height = -height;
    }
    const double halfWidth = width * 0.5;
    const double halfHeight = height * 0.5;
    const double corner =
        std::clamp(radius, 0.0, std::min(halfWidth, halfHeight));
    const double qx = std::abs(px - (x + halfWidth)) - halfWidth + corner;
    const double qy = std::abs(py - (y + halfHeight)) - halfHeight + corner;
    const double outside = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0));
    return outside + std::min(std::max(qx, qy), 0.0) - corner;
}

double Coverage(double distance) {
    return std::clamp(0.5 - distance, 0.0, 1.0);
}

// The list composited over black as the lot describes it: a quad covers the
// pixels whose centre it contains; its colour is its vertical gradient at
// that centre; its alpha is scaled by the rectangle's own coverage when it
// is rounded and by the clip's when it is clipped; source-over blending.
// FO2 -- a border is what the rectangle covers less what its inside (the
// rectangle inset by the width, radius less the width) covers, laid over
// the fill by source over before the clip cuts both.
Pixels Oracle(const std::vector<MetalRect>& rects) {
    Pixels rgba(static_cast<size_t>(kWidth) * kHeight * 4, 0.0f);
    for (size_t pixel = 0; pixel < kWidth * kHeight; ++pixel)
        rgba[pixel * 4 + 3] = 1.0f;
    for (const MetalRect& rect : rects) {
        const double left = std::min(rect.x, rect.x + rect.width);
        const double top = std::min(rect.y, rect.y + rect.height);
        const double width = std::abs(rect.width);
        const double height = std::abs(rect.height);
        for (uint32_t row = 0; row < kHeight; ++row) {
            for (uint32_t column = 0; column < kWidth; ++column) {
                const double px = column + 0.5;
                const double py = row + 0.5;
                if (px < left || px >= left + width || py < top ||
                    py >= top + height)
                    continue;
                const double t = (py - top) / height;
                const double outer =
                    rect.corner_radius > 0.0
                        ? Coverage(RoundedRectDistance(px, py, rect.x, rect.y,
                                                       rect.width, rect.height,
                                                       rect.corner_radius))
                        : 1.0;
                const double clip =
                    rect.clip.active()
                        ? Coverage(RoundedRectDistance(
                              px, py, rect.clip.x, rect.clip.y, rect.clip.width,
                              rect.clip.height, rect.clip.radius))
                        : 1.0;
                const double fillAlpha =
                    (rect.alpha + (rect.bottom_alpha - rect.alpha) * t) * outer;
                double color[3] = {
                    rect.red + (rect.bottom_red - rect.red) * t,
                    rect.green + (rect.bottom_green - rect.green) * t,
                    rect.blue + (rect.bottom_blue - rect.blue) * t,
                };
                double alpha = fillAlpha;
                if (rect.border_width > 0.0) {
                    const double w = rect.border_width;
                    const double innerWidth = width - 2.0 * w;
                    const double innerHeight = height - 2.0 * w;
                    const double inside =
                        innerWidth > 0.0 && innerHeight > 0.0
                            ? Coverage(RoundedRectDistance(
                                  px, py, left + w, top + w, innerWidth,
                                  innerHeight,
                                  std::max(rect.corner_radius - w, 0.0)))
                            : 0.0;
                    const double borderAlpha =
                        rect.border_color.a * std::max(outer - inside, 0.0);
                    if (borderAlpha > 0.0) {
                        alpha = borderAlpha + fillAlpha * (1.0 - borderAlpha);
                        const double border[3] = {rect.border_color.r,
                                                  rect.border_color.g,
                                                  rect.border_color.b};
                        for (int channel = 0; channel < 3; ++channel)
                            color[channel] = (border[channel] * borderAlpha +
                                              color[channel] * fillAlpha *
                                                  (1.0 - borderAlpha)) /
                                             alpha;
                    }
                }
                alpha *= clip;
                float* out = &rgba[(row * kWidth + column) * 4];
                for (int channel = 0; channel < 3; ++channel)
                    out[channel] = static_cast<float>(
                        color[channel] * alpha + out[channel] * (1.0 - alpha));
            }
        }
    }
    return rgba;
}

std::vector<MetalDrawCommand> Commands(const std::vector<MetalRect>& rects) {
    return {rects.begin(), rects.end()};
}

// The largest difference over the colour channels, and where.
double LargestDifference(const Pixels& expected, const Pixels& actual,
                         std::string& where) {
    double largest = 0.0;
    for (size_t pixel = 0; pixel < kWidth * kHeight; ++pixel) {
        for (int channel = 0; channel < 3; ++channel) {
            const double difference = std::abs(expected[pixel * 4 + channel] -
                                               actual[pixel * 4 + channel]);
            if (difference > largest) {
                largest = difference;
                where = "x " + std::to_string(pixel % kWidth) + ", y " +
                        std::to_string(pixel / kWidth) + ", channel " +
                        std::to_string(channel) + ": expected " +
                        std::to_string(expected[pixel * 4 + channel]) +
                        ", drawn " +
                        std::to_string(actual[pixel * 4 + channel]);
            }
        }
    }
    return largest;
}

void CompareWithOracle(Renderer& renderer, const std::string& label,
                       const std::vector<MetalRect>& rects, Pixels& drawn) {
    Check(Draw(renderer, Commands(rects), drawn), label + ": rendered");
    if (drawn.size() != static_cast<size_t>(kWidth) * kHeight * 4) return;
    std::string where;
    const double largest = LargestDifference(Oracle(rects), drawn, where);
    Check(largest <= kOracleTolerance,
          label + ": drawn as the lot's rule draws it (largest difference " +
              std::to_string(largest) + " at " + where + ")");
}

void CompareWithReference(const std::string& name, const Pixels& drawn) {
    if (drawn.size() != static_cast<size_t>(kWidth) * kHeight * 4) return;
    // Opaque over black: the colour channels carry everything.
    std::vector<float> rgb;
    rgb.reserve(static_cast<size_t>(kWidth) * kHeight * 3);
    for (size_t pixel = 0; pixel < kWidth * kHeight; ++pixel)
        for (int channel = 0; channel < 3; ++channel)
            rgb.push_back(drawn[pixel * 4 + channel]);
    GoldenCheck check;
    check.name = name;
    check.reference_dir = GOLDEN_REFERENCE_DIR;
    check.output_dir = GOLDEN_OUTPUT_DIR;
    check.depth = GoldenDepth::Eight;
    // Exact on the machine that wrote the reference; one level at a
    // rounding edge for another GPU.
    check.tolerance = {50.0, 2.0, 1.0};
    const GoldenResult result =
        CheckGoldenImage(GoldenImageFromFloat(kWidth, kHeight, 3, rgb), check);
    Check(result.passed, name + ": " + result.message);
}

MetalRect Solid(double x, double y, double width, double height,
                ui::theme::Color color) {
    return MetalRect{x, y, width, height, color, color};
}

const ui::theme::Color kBody = ui::theme::kTrackVideo;
const ui::theme::Color kBodyLow{0.10f, 0.12f, 0.14f, 1.0f};
const ui::theme::Color kRed = ui::theme::kAccent;
const ui::theme::Color kText = ui::theme::kTextClip;

}  // namespace

int main() {
    @autoreleasepool {
        if (MTLCreateSystemDefaultDevice() == nil) {
            std::cout << "SKIP: no Metal device\n";
            return 77;
        }
        Renderer renderer;
        if (!renderer.Initialize(nil)) {
            std::cerr << "FAIL: the renderer starts without a view\n";
            return 1;
        }

        Test("a rectangle without radius or clip keeps its hard edges, even "
             "at fractional coordinates",
             [&] {
                 // Edges at .3 and .7 of a pixel: a distance field would
                 // give their columns and rows a partial coverage.
                 MetalRect fractional = Solid(10.3, 8.6, 30.4, 20.2, kRed);
                 MetalRect explicitZero = fractional;
                 explicitZero.corner_radius = 0.0;
                 explicitZero.clip = MetalClip{};
                 Pixels drawn;
                 CompareWithOracle(renderer, "hard rectangle", {fractional},
                                   drawn);
                 Pixels again;
                 Check(Draw(renderer, Commands({explicitZero}), again),
                       "the zero-valued rectangle renders");
                 Check(again == drawn,
                       "zero radius and an empty clip draw the same bytes as "
                       "a rectangle that names neither");
                 size_t partial = 0;
                 for (size_t pixel = 0; pixel < kWidth * kHeight; ++pixel) {
                     const float red = drawn[pixel * 4];
                     if (std::abs(red) > kOracleTolerance &&
                         std::abs(red - kRed.r) > kOracleTolerance)
                         ++partial;
                 }
                 Check(partial == 0,
                       "no pixel of a hard rectangle is partly covered (" +
                           std::to_string(partial) + " are)");
             });

        Test("a rounded rectangle changes only its corners, and keeps its "
             "gradient",
             [&] {
                 MetalRect hard{8.0, 8.0, 48.0, 32.0, kBody, kBodyLow};
                 MetalRect rounded = hard;
                 rounded.corner_radius = 8.0;
                 Pixels hardPixels;
                 Check(Draw(renderer, Commands({hard}), hardPixels),
                       "the hard rectangle renders");
                 Pixels drawn;
                 CompareWithOracle(renderer, "rounded rectangle", {rounded},
                                   drawn);
                 CompareWithReference("ui_shapes_rounded", drawn);
                 // Outside the four 8 x 8 corner squares, the same bytes.
                 size_t changedOutsideCorners = 0;
                 size_t changedInCorners = 0;
                 for (uint32_t row = 0; row < kHeight; ++row) {
                     for (uint32_t column = 0; column < kWidth; ++column) {
                         const size_t index = (row * kWidth + column) * 4;
                         const bool same =
                             std::equal(hardPixels.begin() + index,
                                        hardPixels.begin() + index + 4,
                                        drawn.begin() + index);
                         const bool inCorner = (column < 16 || column >= 48) &&
                                               (row < 16 || row >= 32);
                         if (!same && inCorner) ++changedInCorners;
                         if (!same && !inCorner) ++changedOutsideCorners;
                     }
                 }
                 Check(changedOutsideCorners == 0,
                       "the straight edges cover what they covered before (" +
                           std::to_string(changedOutsideCorners) +
                           " pixels changed outside the corners)");
                 Check(changedInCorners > 0, "the corners are rounded");
             });

        Test("a radius past half the shorter side makes a pill", [&] {
            MetalRect pill = Solid(8.0, 16.0, 48.0, 16.0, kText);
            pill.corner_radius = 100.0;
            MetalRect clamped = pill;
            clamped.corner_radius = 8.0;
            Pixels drawn;
            CompareWithOracle(renderer, "pill", {pill}, drawn);
            CompareWithReference("ui_shapes_pill", drawn);
            Pixels same;
            Check(Draw(renderer, Commands({clamped}), same) && same == drawn,
                  "a radius of 100 draws what half the height draws");
        });

        Test("a clip rounds a clip whose name strip and edge would square "
             "its corners again",
             [&] {
                 // A timeline clip as TimelineDrawing.cc stacks it: the
                 // body, the light top edge, the name strip at the bottom
                 // and a shade under it, all four cut by the body's
                 // outline. Without the clip, the strip and the edge would
                 // fill the body's corners back.
                 const MetalClip outline{6.0, 6.0, 52.0, 36.0, 6.0};
                 MetalRect body{6.0, 6.0, 52.0, 36.0, kBody, kBodyLow};
                 body.corner_radius = 6.0;
                 MetalRect edge =
                     Solid(6.0, 6.0, 52.0, 1.0, ui::theme::kEdgeLight);
                 MetalRect strip{6.0,  28.0, 52.0, 14.0,
                                 0.0f, 0.0f, 0.0f, 0.40f};
                 MetalRect shade{6.0, 40.0, 52.0, 2.0, 0.0f, 0.0f, 0.0f, 0.28f};
                 // And a rectangle reaching past the clip's left side, cut
                 // there, as a waveform column at the clip's head would be.
                 MetalRect column = Solid(2.0, 14.0, 10.0, 8.0, kRed);
                 for (MetalRect* shape : {&edge, &strip, &shade, &column})
                     shape->clip = outline;
                 Pixels drawn;
                 CompareWithOracle(renderer, "clipped clip",
                                   {body, edge, strip, shade, column}, drawn);
                 CompareWithReference("ui_shapes_clip", drawn);
                 // The corner pixel itself stays the background: neither
                 // the edge nor the strip comes back into it.
                 const auto red = [&](uint32_t x, uint32_t y) {
                     return drawn[(y * kWidth + x) * 4];
                 };
                 Check(red(6, 6) < 0.02f && red(57, 41) < 0.02f,
                       "the corners of the stacked clip stay empty");
                 Check(red(4, 17) < 0.02f,
                       "the column is cut at the clip's side");
             });

        Test("a rectangle wholly outside its clip draws nothing", [&] {
            MetalRect outside = Solid(40.0, 8.0, 16.0, 16.0, kRed);
            outside.clip = MetalClip{4.0, 4.0, 20.0, 20.0, 4.0};
            Pixels drawn;
            Check(Draw(renderer, Commands({outside}), drawn),
                  "the clipped rectangle renders");
            Pixels empty;
            Check(Draw(renderer, {}, empty), "the empty list renders");
            Check(drawn == empty, "nothing of it is drawn");
        });

        Test("a clip given with a negative size is the same clip", [&] {
            MetalRect forward = Solid(4.0, 4.0, 56.0, 40.0, kText);
            forward.clip = MetalClip{10.0, 10.0, 30.0, 20.0, 5.0};
            MetalRect backward = forward;
            backward.clip = MetalClip{40.0, 30.0, -30.0, -20.0, 5.0};
            MetalRect whole = forward;
            whole.clip = MetalClip{};
            Pixels a;
            Pixels b;
            Pixels uncut;
            Check(Draw(renderer, Commands({forward}), a) &&
                      Draw(renderer, Commands({backward}), b) && a == b,
                  "both orientations cut the same pixels");
            Check(Draw(renderer, Commands({whole}), uncut) && uncut != a,
                  "and they do cut");
        });

        // FO2 -- docs/roadmap/FORMES-2026-11.md. The border.
        Test("a 2-point border without radius draws what the selection's "
             "four rectangles draw",
             [&] {
                 // TimelineDrawing.cc frames a selected clip with four
                 // 2-point rectangles in the primary text, over its body.
                 const MetalRect body{8.0, 8.0, 48.0, 32.0, kBody, kBodyLow};
                 const ui::theme::Color edge = ui::theme::kTextPrimary;
                 const std::vector<MetalRect> strokes = {
                     body,
                     Solid(8.0, 8.0, 48.0, 2.0, edge),
                     Solid(8.0, 38.0, 48.0, 2.0, edge),
                     Solid(8.0, 8.0, 2.0, 32.0, edge),
                     Solid(54.0, 8.0, 2.0, 32.0, edge),
                 };
                 MetalRect frame{8.0, 8.0, 48.0, 32.0, 0.0f, 0.0f, 0.0f, 0.0f};
                 frame.border_width = 2.0;
                 frame.border_color = edge;
                 MetalRect bordered = body;
                 bordered.border_width = 2.0;
                 bordered.border_color = edge;
                 Pixels before;
                 Pixels framed;
                 Pixels single;
                 Check(Draw(renderer, Commands(strokes), before),
                       "the four rectangles render");
                 CompareWithOracle(renderer, "border over a body",
                                   {body, frame}, framed);
                 Check(framed == before,
                       "a frame with a 2-point border over the body draws "
                       "the same bytes as the four rectangles");
                 Check(Draw(renderer, Commands({bordered}), single) &&
                           single == before,
                       "so does the body given the border itself");
             });

        Test("a rounded border follows the corners, over its fill", [&] {
            MetalRect rounded{8.0, 8.0, 48.0, 32.0, kBody, kBodyLow};
            rounded.corner_radius = 8.0;
            rounded.border_width = 2.0;
            rounded.border_color = kRed;
            Pixels drawn;
            CompareWithOracle(renderer, "rounded border", {rounded}, drawn);
            CompareWithReference("ui_shapes_border", drawn);
        });

        Test("a translucent border and fill, cut by a clip", [&] {
            // A focus ring as the timeline could draw one: the accent at a
            // fifth over the body, a 1-point accent edge, inside a clip
            // whose corner cuts both.
            MetalRect body{6.0, 6.0, 52.0, 36.0, kBody, kBodyLow};
            body.corner_radius = 6.0;
            MetalRect ring{4.0,
                           4.0,
                           40.0,
                           30.0,
                           ui::theme::WithAlpha(kRed, 0.2f),
                           ui::theme::WithAlpha(kRed, 0.2f)};
            ring.corner_radius = 4.0;
            ring.border_width = 1.0;
            ring.border_color = ui::theme::WithAlpha(kRed, 0.8f);
            ring.clip = MetalClip{6.0, 6.0, 52.0, 36.0, 6.0};
            Pixels drawn;
            CompareWithOracle(renderer, "translucent clipped border",
                              {body, ring}, drawn);
            CompareWithReference("ui_shapes_border_clip", drawn);
        });

        Test("a border past half the shorter side fills the rectangle", [&] {
            MetalRect thick = Solid(8.0, 16.0, 48.0, 16.0, kBody);
            thick.border_width = 20.0;
            thick.border_color = kText;
            Pixels drawn;
            Pixels solid;
            Check(Draw(renderer, Commands({thick}), drawn) &&
                      Draw(renderer,
                           Commands({Solid(8.0, 16.0, 48.0, 16.0, kText)}),
                           solid) &&
                      drawn == solid,
                  "the rectangle is the border's colour throughout");
        });

        Test("a border of zero width draws nothing, whatever its colour", [&] {
            MetalRect plain{8.0, 8.0, 48.0, 32.0, kBody, kBodyLow};
            MetalRect coloured = plain;
            coloured.border_color = kRed;
            Pixels a;
            Pixels b;
            Check(Draw(renderer, Commands({plain}), a) &&
                      Draw(renderer, Commands({coloured}), b) && a == b,
                  "the same bytes as a rectangle without a border");
        });
    }
    return failures == 0 ? 0 : 1;
}
