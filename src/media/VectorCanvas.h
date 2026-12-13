#pragma once

// TX5 -- a canvas without Apple: what MotionRender.mm asks of Core Graphics
// (paths filled and stroked, gradients, pictures, clips, transparency layers
// and blend modes), on premultiplied RGBA of 8 bits a channel, rows from the
// top. Each rule below was measured against Core Graphics, primitive by
// primitive:
//
// - a pixel row is cut into 32 scanlines; on each, the spans the winding
//   rule fills are joined and covered exactly across. Two shapes over the
//   same pixel cover it once (a stroke's caps and joins, a glyph's
//   overlapping contours), as in Core Graphics, where adding their areas
//   would cover it twice;
// - a path's curve is halved until its chord strays at most 0.05 pixel from
//   it (three quarters of its largest second difference), five halvings at
//   most: the circles of Core Graphics to the byte, from a radius of 6 to
//   120 pixels, but for two radii in eight;
// - a glyph's curves are coarser, as Core Text draws them: each curve cut in
//   equal parts, halving until it strays at most 0.22 pixel. A glyph of
//   straight edges is the same to the byte; a curved one to the byte at some
//   sizes, within a few levels at most at the others;
// - two clips multiply their coverages;
// - a transparency layer is drawn unclipped and laid back once through the
//   clip it began in, with the alpha and the blend mode it began with: its
//   edge is not clipped twice;
// - a colour is premultiplied, scaled by coverage, clip and alpha, and laid
//   over what is there (source-over), each channel rounded to 8 bits;
// - the separable blend modes are the W3C's but for three: soft light is
//   (1 - 2s) b^2 + 2 s b, and dodge and burn are not held to [0, 1] before
//   they are mixed with what they cover, so a translucent dodge past white
//   lands on white;
// - a gradient mixes the straight components of its stops, and is dithered
//   as Core Graphics dithers it: each level rounded down after a noise of
//   less than one level, so the two never agree pixel for pixel;
// - a picture is sampled bilinearly, its edges covered by area: the same to
//   the byte at its own size, even half a pixel off. Core Graphics enlarges
//   and shrinks a picture with another filter, not reproduced.

#include "MotionComposition.h"
#include "MotionGeometry.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// A path in user space: moves, lines, quadratic and cubic curves, closes.
struct VectorPath {
    enum class Verb : uint8_t { Move, Line, Quad, Cubic, Close };
    std::vector<Verb> verbs;
    // x then y of each point a verb takes: one for a move or a line, two for
    // a quadratic curve, three for a cubic one.
    std::vector<double> coords;

    void MoveTo(double x, double y);
    void LineTo(double x, double y);
    void QuadTo(double cx, double cy, double x, double y);
    void CubicTo(double c1x, double c1y, double c2x, double c2y, double x,
                 double y);
    void Close();

    void AddRect(double x, double y, double width, double height);
    // Core Graphics' rounded rectangle: quarter ellipses of `radius` (no
    // more than half of either side) joined by straight sides.
    void AddRoundedRect(double x, double y, double width, double height,
                        double radius);
    // Four cubic quarters, as CGContextAddEllipseInRect draws them.
    void AddEllipse(double x, double y, double width, double height);

    bool Empty() const { return verbs.empty(); }
};

struct VectorStroke {
    enum class Cap : uint8_t { Butt, Round, Square };
    enum class Join : uint8_t { Miter, Round, Bevel };
    double width = 1.0;
    Cap cap = Cap::Butt;
    Join join = Join::Miter;
    // Core Graphics' default; SVG's is 4.
    double miter_limit = 10.0;
    // Lengths on, off, on...; empty for a solid line.
    std::vector<double> dash;
    double dash_offset = 0.0;
};

// TEXTE-UI-2026-12 TU1 -- how far a glyph's outline is pushed out, in
// pixels, each way (y down): the outline is swept by that rectangle. Core
// Graphics grows a glyph it smooths this way.
struct GlyphGrowth {
    double left = 0.0;
    double right = 0.0;
    double up = 0.0;
    double down = 0.0;
};

// CSS mix-blend-mode, and the Porter-Duff operations MotionRender.mm uses.
enum class VectorBlend : uint8_t {
    Normal,
    Multiply,
    Screen,
    Overlay,
    Darken,
    Lighten,
    ColorDodge,
    ColorBurn,
    HardLight,
    SoftLight,
    Difference,
    Exclusion,
    PlusLighter,
    DestinationIn,
    DestinationOut,
    SourceAtop,
};

// In user space. Linear: from (x0, y0) to (x1, y1). Radial: centred on
// (x0, y0), of radii x1 and y1. Both extend their end colours.
struct VectorGradient {
    bool radial = false;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    // Positions in [0, 1], straight colours, mixed between neighbours as
    // given.
    std::vector<std::pair<double, MotionColor>> stops;
};

// Premultiplied RGBA, 8 bits a channel, rows from the top.
struct VectorImage {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> rgba;
};

// TX7 -- a decoded picture, straight alpha, as the canvas takes it:
// premultiplied, (c * a + 127) / 255. An opaque picture is taken as it is.
VectorImage PremultipliedImage(int32_t width, int32_t height,
                               std::vector<uint8_t> straight, bool opaque);

class VectorCanvas {
public:
    // Transparent, `width` by `height` pixels.
    VectorCanvas(int32_t width, int32_t height);
    ~VectorCanvas();
    VectorCanvas(const VectorCanvas&) = delete;
    VectorCanvas& operator=(const VectorCanvas&) = delete;

    int32_t width() const { return width_; }
    int32_t height() const { return height_; }

    void Save();
    void Restore();

    // User space into pixels.
    void Concat(const MotionAffine& transform);
    void SetTransform(const MotionAffine& transform);
    const MotionAffine& Transform() const;
    void SetAlpha(double alpha);
    // What a picture or a layer is laid down with; fills, strokes and
    // gradients are always laid over.
    void SetBlend(VectorBlend blend);

    // Intersects the clip with the path, by the nonzero rule.
    void ClipPath(const VectorPath& path);
    void ClipRect(double x, double y, double width, double height);
    // MotionRender.mm's mask-image: inside the user-space box, what the
    // gradient's alpha says; outside, nothing.
    void ClipGradientMask(const VectorGradient& gradient, double x, double y,
                          double width, double height);

    void FillPath(const VectorPath& path, const MotionColor& color,
                  bool even_odd = false);
    // Glyph outlines, flattened as Core Text draws glyphs, and grown by
    // `growth` (TEXTE-UI-2026-12 TU1).
    void FillGlyphs(const VectorPath& outlines, const MotionColor& color,
                    const GlyphGrowth& growth = {});
    void StrokePath(const VectorPath& path, const MotionColor& color,
                    const VectorStroke& stroke);
    // Over the whole clip.
    void FillGradient(const VectorGradient& gradient);
    // The picture's pixel grid, (0, 0) to (width, height), mapped into user
    // space by `image_to_user`.
    void DrawImage(const VectorImage& image, const MotionAffine& image_to_user);

    void BeginLayer();
    void EndLayer();

    // The pixels, once every layer has ended.
    const std::vector<uint8_t>& Pixels() const { return pixels_; }
    std::vector<uint8_t> TakePixels();

    struct Impl;

private:
    int32_t width_ = 0;
    int32_t height_ = 0;
    std::vector<uint8_t> pixels_;
    std::unique_ptr<Impl> impl_;
};
