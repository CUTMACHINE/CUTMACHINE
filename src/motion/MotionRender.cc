#include "MotionRender.h"

#include "FontFaceIndex.h"
#include "MotionEffects.h"
#include "MotionGeometry.h"
#include "MotionMedia.h"
#include "PngEncode.h"
#include "VectorCanvas.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <utility>

namespace {

constexpr double kPi = 3.14159265358979323846;

bool Fail(MotionError& error, std::string code, std::string path,
          std::string message) {
    error = {std::move(code), std::move(path), std::move(message)};
    return false;
}

MotionAffine Translation(double x, double y) {
    MotionAffine affine;
    affine.tx = x;
    affine.ty = y;
    return affine;
}

MotionAffine Rotation(double degrees) {
    const double radians = degrees * kPi / 180.0;
    MotionAffine affine;
    affine.a = std::cos(radians);
    affine.b = std::sin(radians);
    affine.c = -std::sin(radians);
    affine.d = std::cos(radians);
    return affine;
}

MotionAffine Scaling(double x, double y) {
    MotionAffine affine;
    affine.a = x;
    affine.d = y;
    return affine;
}

// PERF11 -- what the frames being painted
// may hold of converted video pictures, in the whole process: a 4K picture
// is 33 MB, a frame of four bands holds four, and twelve workers painting
// at once would hold 1.6 GB on a machine of 16. A frame asks for all of its
// pictures before it decodes the first; when the others hold too much it
// waits for one of them to finish. A frame alone always passes, whatever it
// asks for. Only the frames of a parallel render wait: a frame rendered on
// its own (the monitor, on the main thread) is counted and never held up
// behind an export running in the same process.
constexpr size_t kPictureBudgetBytes = size_t{1} << 30;

class PictureBudget {
public:
    void Acquire(size_t bytes) {
        std::unique_lock<std::mutex> lock(mutex_);
        freed_.wait(lock, [&] {
            return held_ == 0 || held_ + bytes <= kPictureBudgetBytes;
        });
        held_ += bytes;
    }
    // Counted, never waited for: a frame rendered on its own, and a picture
    // read while its frame is being painted, whose frame holds pictures the
    // others would be waiting for.
    void Charge(size_t bytes) {
        const std::lock_guard<std::mutex> lock(mutex_);
        held_ += bytes;
    }
    void Release(size_t bytes) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            held_ -= std::min(held_, bytes);
        }
        freed_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable freed_;
    size_t held_ = 0;
};

PictureBudget& Budget() {
    static PictureBudget budget;
    return budget;
}

// What one frame's painting holds: the measurer, which knows the fonts and
// the pictures, and the frame's video pictures by file and picture index,
// with what they are charged to the budget. Every shutter instant and every
// node that shows the same picture draws the one image.
struct Painter {
    PortableTextMeasurer& measurer;
    using VideoKey = std::pair<std::string, int64_t>;
    std::map<VideoKey, VectorImage> videos;
    size_t video_bytes = 0;

    explicit Painter(PortableTextMeasurer& owner) : measurer(owner) {}
    Painter(const Painter&) = delete;
    Painter& operator=(const Painter&) = delete;
    // Lets go of the frame's pictures however the frame ends.
    ~Painter() { Budget().Release(video_bytes); }
};

// Rotation and scale around the centre of a box, after a translation: the
// order of CSS individual transforms.
void Transform(VectorCanvas& canvas, const MotionBox& box, double translateX,
               double translateY, double rotate, double scaleX, double scaleY) {
    const double centerX = box.x + box.width / 2.0;
    const double centerY = box.y + box.height / 2.0;
    canvas.Concat(Translation(centerX + translateX, centerY + translateY));
    canvas.Concat(Rotation(rotate));
    canvas.Concat(Scaling(scaleX, scaleY));
    canvas.Concat(Translation(-centerX, -centerY));
}

// MOTION-WEB-2026-10 MW5 -- about the transform origin, the skew between
// the rotation and the scale.
void TransformNode(VectorCanvas& canvas, const MotionEvaluatedNode& node) {
    if (node.origin.IsCentre() && node.skew_x == 0.0 && node.skew_y == 0.0) {
        Transform(canvas, node.box, node.translate_x, node.translate_y,
                  node.rotate, node.scale_x, node.scale_y);
        return;
    }
    const double pivotX = MotionPivotX(node);
    const double pivotY = MotionPivotY(node);
    canvas.Concat(
        Translation(pivotX + node.translate_x, pivotY + node.translate_y));
    canvas.Concat(Rotation(node.rotate));
    MotionAffine skew;
    skew.b = std::tan(node.skew_y * kPi / 180.0);
    skew.c = std::tan(node.skew_x * kPi / 180.0);
    canvas.Concat(skew);
    canvas.Concat(Scaling(node.scale_x, node.scale_y));
    canvas.Concat(Translation(-pivotX, -pivotY));
}

// M1b -- the path the evaluator already transformed and trimmed.
VectorPath MakePath(const MotionPath& geometry) {
    VectorPath path;
    bool open = false;
    for (const MotionPathSegment& segment : geometry) {
        switch (segment.verb) {
            case MotionPathVerb::Move:
                path.MoveTo(segment.x, segment.y);
                open = true;
                break;
            case MotionPathVerb::Line:
                if (open) {
                    path.LineTo(segment.x, segment.y);
                }
                break;
            case MotionPathVerb::Cubic:
                if (open) {
                    path.CubicTo(segment.x1, segment.y1, segment.x2, segment.y2,
                                 segment.x, segment.y);
                }
                break;
            case MotionPathVerb::Close:
                if (open) {
                    path.Close();
                }
                break;
        }
    }
    return path;
}

// SVG paint order: fill, then stroke centred on the outline.
void DrawPath(VectorCanvas& canvas, const MotionPathPaint& paint) {
    if (paint.geometry.empty()) {
        return;
    }
    const VectorPath path = MakePath(paint.geometry);
    if (paint.has_fill && paint.fill.alpha > 0.0) {
        canvas.FillPath(path, paint.fill, paint.fill_rule == "evenodd");
    }
    if (paint.has_stroke && paint.stroke.alpha > 0.0 &&
        paint.stroke_width > 0.0) {
        VectorStroke stroke;
        stroke.width = paint.stroke_width;
        stroke.cap = paint.linecap == "round"    ? VectorStroke::Cap::Round
                     : paint.linecap == "square" ? VectorStroke::Cap::Square
                                                 : VectorStroke::Cap::Butt;
        stroke.join = paint.linejoin == "round"   ? VectorStroke::Join::Round
                      : paint.linejoin == "bevel" ? VectorStroke::Join::Bevel
                                                  : VectorStroke::Join::Miter;
        // SVG's default stroke-miterlimit.
        stroke.miter_limit = 4.0;
        stroke.dash = paint.dash;
        stroke.dash_offset = paint.dash_offset;
        canvas.StrokePath(path, paint.stroke, stroke);
    }
}

// Glyphs of one run of text at its baseline, each filled then outlined when
// the style has a -webkit-text-stroke, as Core Graphics draws them one by
// one.
bool DrawGlyphs(VectorCanvas& canvas, Painter& painter,
                const MotionTextStyle& style, const std::string& text,
                const MotionColor& color, double x, double baseline,
                MotionError& error) {
    std::vector<VectorPath> glyphs;
    if (!painter.measurer.TextOutlines(text, style, x, baseline, glyphs,
                                       error)) {
        return false;
    }
    VectorStroke stroke;
    stroke.width = style.stroke_width;
    stroke.join = VectorStroke::Join::Miter;
    for (const VectorPath& glyph : glyphs) {
        canvas.FillGlyphs(glyph, color);
        if (style.stroke_width > 0.0) {
            canvas.StrokePath(glyph, style.stroke_color, stroke);
        }
    }
    return true;
}

// M1b -- a text painted unit by unit: each line, word or character at the
// position layout gave it, with its own colour, background, opacity and
// transform.
bool DrawUnits(VectorCanvas& canvas, const MotionEvaluatedNode& node,
               Painter& painter, MotionError& error) {
    for (const MotionTextUnitState& unit : node.units) {
        MotionBox box;
        std::string text;
        double baseline = 0.0;
        // TX3 -- the box is centred on the glyphs; under letter or word
        // spacing they start a little to its right, after a kerned pair a
        // little to its left (TX2).
        double glyphOffset = 0.0;
        if (node.unit_kind == MotionTextUnit::Line) {
            const MotionTextLine& line = node.text_layout.lines[unit.index];
            box = {line.x, line.y, line.width, line.height};
            text = line.text;
            baseline = line.baseline;
        } else {
            const MotionTextSpan& span = node.unit_kind == MotionTextUnit::Word
                                             ? node.words[unit.index]
                                             : node.chars[unit.index];
            box = {span.x, span.y, span.width, span.height};
            text = span.text;
            baseline = span.baseline;
            glyphOffset = span.glyph_offset;
        }
        box.x += node.box.x;
        box.y += node.box.y;
        if (unit.opacity <= 0.0 || unit.scale_x == 0.0 || unit.scale_y == 0.0) {
            continue;
        }
        canvas.Save();
        Transform(canvas, box, unit.translate_x, unit.translate_y, unit.rotate,
                  unit.scale_x, unit.scale_y);
        const bool group = unit.opacity < 1.0;
        if (group) {
            canvas.SetAlpha(unit.opacity);
            canvas.BeginLayer();
        }
        if (unit.has_background) {
            VectorPath rect;
            rect.AddRect(box.x, box.y, box.width, box.height);
            canvas.FillPath(rect, unit.background);
        }
        const bool ok =
            DrawGlyphs(canvas, painter, node.text_style, text, unit.color,
                       box.x + glyphOffset, node.box.y + baseline, error);
        if (group) {
            canvas.EndLayer();
        }
        canvas.Restore();
        if (!ok) {
            return false;
        }
    }
    return true;
}

// REM2 -- the box, rounded by its borderRadius as CSS rounds it: never more
// than half the smaller side.
VectorPath RoundedBox(const MotionEvaluatedNode& node) {
    VectorPath path;
    const double radius = std::min(
        {node.border_radius, node.box.width / 2.0, node.box.height / 2.0});
    if (radius > 0.0) {
        path.AddRoundedRect(node.box.x, node.box.y, node.box.width,
                            node.box.height, radius);
    } else {
        path.AddRect(node.box.x, node.box.y, node.box.width, node.box.height);
    }
    return path;
}

// An image's or a video's picture in its box, by objectFit. A border radius
// clips the picture, as CSS clips a replaced element's content.
void DrawPicture(VectorCanvas& canvas, const MotionEvaluatedNode& node,
                 const VectorImage& image) {
    const double imageWidth = image.width;
    const double imageHeight = image.height;
    canvas.Save();
    if (node.border_radius > 0.0) {
        canvas.ClipPath(RoundedBox(node));
    }
    MotionBox target = node.box;
    if (node.object_fit != "fill" && imageWidth > 0.0 && imageHeight > 0.0) {
        double scale = 1.0;
        if (node.object_fit == "contain") {
            scale = std::min(node.box.width / imageWidth,
                             node.box.height / imageHeight);
        } else if (node.object_fit == "cover") {
            scale = std::max(node.box.width / imageWidth,
                             node.box.height / imageHeight);
        }
        const double width = imageWidth * scale;
        const double height = imageHeight * scale;
        target = {node.box.x + (node.box.width - width) / 2.0,
                  node.box.y + (node.box.height - height) / 2.0, width, height};
        canvas.ClipRect(node.box.x, node.box.y, node.box.width,
                        node.box.height);
    }
    if (imageWidth > 0.0 && imageHeight > 0.0) {
        canvas.DrawImage(image,
                         Translation(target.x, target.y)
                             .After(Scaling(target.width / imageWidth,
                                            target.height / imageHeight)));
    }
    canvas.Restore();
}

bool DrawImageNode(VectorCanvas& canvas, const MotionEvaluatedNode& node,
                   Painter& painter, MotionError& error) {
    const std::shared_ptr<const VectorImage> image =
        painter.measurer.Image(node.image_source, error);
    if (image == nullptr) {
        return false;
    }
    DrawPicture(canvas, node, *image);
    return true;
}

// REM2 -- the picture a video node shows at this instant, decoded as the
// evaluator named it. PERF11 -- found among the frame's pictures
// (PrepareVideos); read here only when it is not there.
bool DrawVideo(VectorCanvas& canvas, const MotionEvaluatedNode& node,
               Painter& painter, MotionError& error) {
    if (node.media.state != "playing") {
        return true;
    }
    std::string path;
    if (!painter.measurer.MediaPath(node.media.src, node.media.media, path,
                                    error)) {
        error.path = node.path;
        return false;
    }
    const Painter::VideoKey key(path, node.media.frame);
    auto found = painter.videos.find(key);
    if (found == painter.videos.end()) {
        MotionVideoPicture picture;
        std::string code;
        std::string message;
        if (!ReadMotionVideoFrame(path, node.media.frame, picture, code,
                                  message)) {
            return Fail(error, code, node.path, message);
        }
        const size_t bytes = picture.rgba.size();
        Budget().Charge(bytes);
        painter.video_bytes += bytes;
        found = painter.videos
                    .emplace(key, PremultipliedImage(
                                      picture.width, picture.height,
                                      std::move(picture.rgba), picture.opaque))
                    .first;
    }
    DrawPicture(canvas, node, found->second);
    return true;
}

bool DrawNode(VectorCanvas& canvas, const MotionEvaluatedNode& node,
              Painter& painter, MotionError& error, bool effects = true,
              bool blended = false);

// MOTION-DESIGN-2026-09 -- CSS mix-blend-mode keywords (the parser admits no
// other).
VectorBlend BlendModeNamed(const std::string& name) {
    static const std::pair<const char*, VectorBlend> kModes[] = {
        {"multiply", VectorBlend::Multiply},
        {"screen", VectorBlend::Screen},
        {"overlay", VectorBlend::Overlay},
        {"darken", VectorBlend::Darken},
        {"lighten", VectorBlend::Lighten},
        {"color-dodge", VectorBlend::ColorDodge},
        {"color-burn", VectorBlend::ColorBurn},
        {"hard-light", VectorBlend::HardLight},
        {"soft-light", VectorBlend::SoftLight},
        {"difference", VectorBlend::Difference},
        {"exclusion", VectorBlend::Exclusion},
        {"plus-lighter", VectorBlend::PlusLighter},
        {"mask-in", VectorBlend::DestinationIn},
        {"mask-out", VectorBlend::DestinationOut},
        {"atop", VectorBlend::SourceAtop}};
    for (const auto& [mode, value] : kModes) {
        if (name == mode) {
            return value;
        }
    }
    return VectorBlend::Normal;
}

// REM2 -- an instance draws the other composition on its own canvas, mapped
// into its box, and clipped to that canvas as a precomposition is.
bool DrawInstance(VectorCanvas& canvas, const MotionEvaluatedNode& node,
                  Painter& painter, MotionError& error) {
    if (node.instance_root.empty()) {
        return true;
    }
    const MotionInstanceState& instance = node.instance;
    canvas.Save();
    canvas.ClipRect(instance.origin_x, instance.origin_y,
                    instance.width * instance.scale_x,
                    instance.height * instance.scale_y);
    if (node.object_fit == "cover" || node.object_fit == "none") {
        canvas.ClipRect(node.box.x, node.box.y, node.box.width,
                        node.box.height);
    }
    canvas.Concat(Translation(instance.origin_x, instance.origin_y));
    canvas.Concat(Scaling(instance.scale_x, instance.scale_y));
    const bool ok =
        DrawNode(canvas, node.instance_root.front(), painter, error);
    canvas.Restore();
    return ok;
}

// REM3 -- a clip-path shape, or a transition's, as a path in the node's
// space.
VectorPath ClipShape(const MotionResolvedClip& clip) {
    VectorPath path;
    switch (clip.kind) {
        case MotionClipKind::Polygon:
            for (size_t index = 0; index < clip.points.size(); ++index) {
                if (index == 0) {
                    path.MoveTo(clip.points[index].first,
                                clip.points[index].second);
                } else {
                    path.LineTo(clip.points[index].first,
                                clip.points[index].second);
                }
            }
            if (!clip.points.empty()) {
                path.Close();
            }
            break;
        case MotionClipKind::Circle:
        case MotionClipKind::Ellipse:
            path.AddEllipse(clip.cx - clip.rx, clip.cy - clip.ry, 2.0 * clip.rx,
                            2.0 * clip.ry);
            break;
        case MotionClipKind::Inset: {
            const double radius = std::min(
                {clip.round, clip.rect.width / 2.0, clip.rect.height / 2.0});
            if (radius > 0.0) {
                path.AddRoundedRect(clip.rect.x, clip.rect.y, clip.rect.width,
                                    clip.rect.height, radius);
            } else {
                path.AddRect(clip.rect.x, clip.rect.y, clip.rect.width,
                             clip.rect.height);
            }
            break;
        }
        case MotionClipKind::None:
            break;
    }
    return path;
}

// The clips a node applies to itself and its descendants: its clip-path,
// then a transition's wipe or iris. Both move with its transforms.
void ClipNode(VectorCanvas& canvas, const MotionEvaluatedNode& node) {
    for (const MotionResolvedClip* clip :
         {node.has_clip ? &node.clip_shape : nullptr, &node.transition_clip}) {
        if (clip == nullptr || clip->kind == MotionClipKind::None) {
            continue;
        }
        canvas.ClipPath(ClipShape(*clip));
    }
}

// CSS mixes gradient colours with premultiplied alpha: from transparent to
// red, the middle is a translucent red, never a dark one. The canvas mixes
// straight components, as Core Graphics does, so each segment is cut into
// sixteen steps mixed here -- the very stops MotionRender.mm gave it.
VectorGradient MakeGradient(const MotionResolvedGradient& resolved) {
    VectorGradient gradient;
    gradient.radial = resolved.kind != MotionGradientKind::Linear;
    gradient.x0 = resolved.x0;
    gradient.y0 = resolved.y0;
    gradient.x1 = resolved.x1;
    gradient.y1 = resolved.y1;
    const auto push = [&](double position, const MotionColor& color) {
        gradient.stops.emplace_back(std::clamp(position, 0.0, 1.0), color);
    };
    const auto& stops = resolved.stops;
    for (size_t index = 0; index < stops.size(); ++index) {
        if (index == 0) {
            push(stops[0].first, stops[0].second);
            continue;
        }
        const MotionColor& from = stops[index - 1].second;
        const MotionColor& to = stops[index].second;
        constexpr int kSteps = 16;
        for (int step = 1; step <= kSteps; ++step) {
            const double t = static_cast<double>(step) / kSteps;
            const double alpha = from.alpha + (to.alpha - from.alpha) * t;
            const auto channel = [&](double a, double b) {
                const double mixed =
                    a * from.alpha + (b * to.alpha - a * from.alpha) * t;
                return alpha > 0.0 ? std::clamp(mixed / alpha, 0.0, 1.0) : 0.0;
            };
            const MotionColor color{channel(from.red, to.red),
                                    channel(from.green, to.green),
                                    channel(from.blue, to.blue), alpha};
            push(stops[index - 1].first +
                     (stops[index].first - stops[index - 1].first) * t,
                 color);
        }
    }
    return gradient;
}

// A resolved gradient over the whole current clip.
void DrawGradient(VectorCanvas& canvas,
                  const MotionResolvedGradient& resolved) {
    if (resolved.kind != MotionGradientKind::Linear &&
        (resolved.x1 <= 0.0 || resolved.y1 <= 0.0)) {
        return;
    }
    canvas.FillGradient(MakeGradient(resolved));
}

// REM3 -- mask-image: the gradient's coverage multiplies everything the
// node paints; outside its box, nothing shows (CSS's mask painting area).
void MaskNode(VectorCanvas& canvas, const MotionEvaluatedNode& node) {
    if (node.mask.kind != MotionGradientKind::Linear &&
        (node.mask.x1 <= 0.0 || node.mask.y1 <= 0.0)) {
        canvas.ClipRect(0.0, 0.0, 0.0, 0.0);
        return;
    }
    canvas.ClipGradientMask(MakeGradient(node.mask), node.box.x, node.box.y,
                            node.box.width, node.box.height);
}

// Premultiplied 8-bit pixels as the effects take them, and back.
MotionLayer ToLayer(const std::vector<uint8_t>& pixels, int32_t width,
                    int32_t height) {
    MotionLayer layer;
    layer.width = width;
    layer.height = height;
    layer.rgba.resize(pixels.size());
    for (size_t at = 0; at < pixels.size(); ++at) {
        layer.rgba[at] = pixels[at] / 255.0f;
    }
    return layer;
}

VectorImage FromLayer(const MotionLayer& layer) {
    VectorImage image;
    image.width = layer.width;
    image.height = layer.height;
    image.rgba.resize(layer.rgba.size());
    for (size_t at = 0; at + 3 < layer.rgba.size(); at += 4) {
        const float alpha = std::clamp(layer.rgba[at + 3], 0.0f, 1.0f);
        image.rgba[at + 3] = static_cast<uint8_t>(std::lround(alpha * 255.0f));
        for (int channel = 0; channel < 3; ++channel) {
            // Premultiplied: a channel never exceeds its alpha.
            const float value =
                std::clamp(layer.rgba[at + channel], 0.0f, alpha);
            image.rgba[at + channel] =
                static_cast<uint8_t>(std::lround(value * 255.0f));
        }
    }
    return image;
}

// REM3 -- a node with effects: drawn alone into a layer of frame pixels
// covering what its effects may write (its filter_domain, cut to the frame
// widened by their reach), the effects applied there (MotionEffects.h),
// then laid back through its clip, its mask and its opacity -- CSS's order:
// filter, clip-path, mask, opacity.
bool DrawFiltered(VectorCanvas& canvas, const MotionEvaluatedNode& node,
                  Painter& painter, MotionError& error) {
    // The canvas's own pixels: the frame's, or a layer's when the node sits
    // in one (REM4). The domain is worked out here from them, by the
    // evaluator's rule, so that it holds in either.
    const double frameWidth = canvas.width();
    const double frameHeight = canvas.height();
    const MotionAffine userToFrame = canvas.Transform();
    const MotionAffine nodeToFrame =
        userToFrame.After(MotionNodeTransform(node));
    const double reach =
        MotionFilterReach(node.filters) * nodeToFrame.LengthScale();
    const MotionBox bounds = MotionSubtreeBounds(node, userToFrame);
    const MotionBox domain{bounds.x - reach, bounds.y - reach,
                           bounds.width + 2.0 * reach,
                           bounds.height + 2.0 * reach};
    const double left = std::floor(std::max(domain.x, -reach));
    const double top = std::floor(std::max(domain.y, -reach));
    const double right =
        std::ceil(std::min(domain.x + domain.width, frameWidth + reach));
    const double bottom =
        std::ceil(std::min(domain.y + domain.height, frameHeight + reach));
    if (right <= left || bottom <= top) {
        return true;
    }
    const auto width = static_cast<size_t>(right - left);
    const auto height = static_cast<size_t>(bottom - top);
    if (width * height > static_cast<size_t>(16) * 4096 * 4096) {
        return Fail(error, "RenderFailed", node.path,
                    "the effects of this node cover too many pixels");
    }
    VectorCanvas layer(static_cast<int32_t>(width),
                       static_cast<int32_t>(height));
    // The node's parent space onto the layer: into frame pixels, shifted to
    // the layer's corner.
    const MotionAffine shift = Translation(-left, -top);
    layer.SetTransform(shift.After(userToFrame));
    MotionEvaluatedNode bare = node;
    bare.opacity = 1.0;
    bare.has_clip = false;
    bare.clip_shape = MotionResolvedClip{};
    bare.transition_clip = MotionResolvedClip{};
    bare.has_mask = false;
    bare.blend_plus_lighter = false;
    if (!DrawNode(layer, bare, painter, error, false)) {
        return false;
    }
    MotionLayer effected = ToLayer(layer.Pixels(), static_cast<int32_t>(width),
                                   static_cast<int32_t>(height));
    // MA7 -- the corner of the node's painted area, which the frame's left
    // or top edge may have cut off the layer.
    const auto corner = [](double at, double cut) {
        return static_cast<int64_t>(
            std::clamp(std::floor(at) - cut, -9007199254740992.0, 0.0));
    };
    effected.origin_x = corner(domain.x, left);
    effected.origin_y = corner(domain.y, top);
    // Into the layer's own pixels, as MotionEffects.h asks.
    ApplyMotionFilters(effected, node.filters, shift.After(nodeToFrame));
    const VectorImage image = FromLayer(effected);
    canvas.Save();
    TransformNode(canvas, node);
    ClipNode(canvas, node);
    if (node.has_mask) {
        MaskNode(canvas, node);
    }
    // Back to frame pixels to lay the layer where it was drawn.
    canvas.SetTransform(MotionAffine{});
    canvas.SetAlpha(node.opacity);
    if (node.blend_plus_lighter) {
        canvas.SetBlend(VectorBlend::PlusLighter);
    }
    canvas.DrawImage(image, Translation(left, top));
    canvas.Restore();
    return true;
}

// REM4 -- a node turned in depth: drawn flat, in its own plane, into a
// layer (effects, clip, mask and opacity included, since they live in that
// plane), then laid onto the canvas through the projective map of its plane
// -- each pixel covered fetched back through the inverse map, bilinear, as
// CSS flattens a transformed element.
bool DrawProjected(VectorCanvas& canvas, const MotionEvaluatedNode& node,
                   Painter& painter, MotionError& error) {
    const double contextWidth = canvas.width();
    const double contextHeight = canvas.height();
    const MotionAffine userToPixels = canvas.Transform();
    const MotionHomography plane =
        MotionHomography::FromAffine(userToPixels)
            .After(MotionPlaneHomography(node.matrix3d));
    MotionEvaluatedNode flat = node;
    flat.translate_x = flat.translate_y = 0.0;
    flat.rotate = flat.rotate_x = flat.rotate_y = 0.0;
    flat.skew_x = flat.skew_y = 0.0;
    flat.scale_x = flat.scale_y = 1.0;
    flat.has_3d = false;
    flat.blend_plus_lighter = false;
    // MA7 -- its mode is applied by DrawNode around this call, once.
    flat.blend_mode.clear();
    const MotionBox own = MotionSubtreeBounds(flat, MotionAffine{});
    const double reach = MotionFilterReach(node.filters);
    const MotionBox local{own.x - reach - 1.0, own.y - reach - 1.0,
                          own.width + 2.0 * reach + 2.0,
                          own.height + 2.0 * reach + 2.0};
    // As many layer pixels per unit as the projection stretches it most.
    double density = 1.0;
    const double xs[] = {local.x, local.x + local.width};
    const double ys[] = {local.y, local.y + local.height};
    double left = contextWidth;
    double top = contextHeight;
    double right = 0.0;
    double bottom = 0.0;
    for (const double x : xs) {
        for (const double y : ys) {
            double px = 0.0;
            double py = 0.0;
            density = std::max(density, plane.LocalScale(x, y));
            if (plane.Apply(x, y, px, py)) {
                left = std::min(left, px);
                top = std::min(top, py);
                right = std::max(right, px);
                bottom = std::max(bottom, py);
            } else {
                // A corner behind the viewer: the whole canvas may show it.
                left = top = 0.0;
                right = contextWidth;
                bottom = contextHeight;
            }
        }
    }
    density = std::min(density, 4.0);
    left = std::max(0.0, std::floor(left));
    top = std::max(0.0, std::floor(top));
    right = std::min(contextWidth, std::ceil(right));
    bottom = std::min(contextHeight, std::ceil(bottom));
    if (right <= left || bottom <= top) {
        return true;
    }
    const auto layerWidth =
        static_cast<size_t>(std::ceil(local.width * density));
    const auto layerHeight =
        static_cast<size_t>(std::ceil(local.height * density));
    if (layerWidth * layerHeight > static_cast<size_t>(16) * 4096 * 4096) {
        return Fail(error, "RenderFailed", node.path,
                    "this node turned in depth covers too many pixels");
    }
    VectorCanvas layer(static_cast<int32_t>(layerWidth),
                       static_cast<int32_t>(layerHeight));
    layer.SetTransform(
        Scaling(density, density).After(Translation(-local.x, -local.y)));
    if (!DrawNode(layer, flat, painter, error)) {
        return false;
    }
    const std::vector<uint8_t>& flatPixels = layer.Pixels();
    // Each covered pixel, fetched back into the plane.
    const MotionHomography inverse = plane.Inverse();
    const auto outWidth = static_cast<size_t>(right - left);
    const auto outHeight = static_cast<size_t>(bottom - top);
    VectorImage warped;
    warped.width = static_cast<int32_t>(outWidth);
    warped.height = static_cast<int32_t>(outHeight);
    warped.rgba.assign(outWidth * outHeight * 4, 0);
    const auto fetch = [&](int64_t x, int64_t y, int channel) -> double {
        if (x < 0 || y < 0 || x >= static_cast<int64_t>(layerWidth) ||
            y >= static_cast<int64_t>(layerHeight)) {
            return 0.0;
        }
        return flatPixels[(static_cast<size_t>(y) * layerWidth +
                           static_cast<size_t>(x)) *
                              4 +
                          static_cast<size_t>(channel)];
    };
    for (size_t row = 0; row < outHeight; ++row) {
        for (size_t column = 0; column < outWidth; ++column) {
            double u = 0.0;
            double v = 0.0;
            if (!inverse.Apply(left + column + 0.5, top + row + 0.5, u, v)) {
                continue;
            }
            const double lx = (u - local.x) * density - 0.5;
            const double ly = (v - local.y) * density - 0.5;
            const double fx = std::floor(lx);
            const double fy = std::floor(ly);
            const double tx = lx - fx;
            const double ty = ly - fy;
            const auto ix = static_cast<int64_t>(fx);
            const auto iy = static_cast<int64_t>(fy);
            uint8_t* out = &warped.rgba[(row * outWidth + column) * 4];
            for (int channel = 0; channel < 4; ++channel) {
                const double value =
                    fetch(ix, iy, channel) * (1 - tx) * (1 - ty) +
                    fetch(ix + 1, iy, channel) * tx * (1 - ty) +
                    fetch(ix, iy + 1, channel) * (1 - tx) * ty +
                    fetch(ix + 1, iy + 1, channel) * tx * ty;
                out[channel] = static_cast<uint8_t>(
                    std::lround(std::clamp(value, 0.0, 255.0)));
            }
        }
    }
    canvas.Save();
    canvas.SetTransform(MotionAffine{});
    if (node.blend_plus_lighter) {
        canvas.SetBlend(VectorBlend::PlusLighter);
    }
    canvas.DrawImage(warped, Translation(left, top));
    canvas.Restore();
    return true;
}

bool DrawNode(VectorCanvas& canvas, const MotionEvaluatedNode& node,
              Painter& painter, MotionError& error, bool effects,
              bool blended) {
    if (node.opacity <= 0.0 || node.scale_x == 0.0 || node.scale_y == 0.0) {
        return true;
    }
    // MOTION-DESIGN-2026-09 -- mix-blend-mode: the node, by whichever path
    // draws it, as one group composited onto what lies under it by its mode.
    // Not again inside an effect's layer, where there is nothing under it.
    if (effects && !blended && !node.blend_mode.empty()) {
        canvas.Save();
        canvas.SetBlend(BlendModeNamed(node.blend_mode));
        canvas.BeginLayer();
        const bool ok = DrawNode(canvas, node, painter, error, true, true);
        canvas.EndLayer();
        canvas.Restore();
        return ok;
    }
    if (node.has_3d) {
        return DrawProjected(canvas, node, painter, error);
    }
    if (effects && !node.filters.empty()) {
        return DrawFiltered(canvas, node, painter, error);
    }
    canvas.Save();
    TransformNode(canvas, node);
    // M1b, REM3 -- clip-path, a transition's wipe or iris, then the mask.
    ClipNode(canvas, node);
    if (node.has_mask) {
        MaskNode(canvas, node);
    }
    // CSS opacity composites the element and its descendants as one group;
    // so does a fade's entering scene, added onto the exiting one
    // (plus-lighter), and a series running a transition isolates the two.
    const bool group = node.opacity < 1.0 || node.blend_plus_lighter ||
                       node.transition.active || node.isolate;
    if (group) {
        canvas.SetAlpha(node.opacity);
        if (node.blend_plus_lighter) {
            canvas.SetBlend(VectorBlend::PlusLighter);
        }
        canvas.BeginLayer();
    }
    if (node.has_background) {
        canvas.FillPath(RoundedBox(node), node.background);
    }
    // REM3 -- a background gradient, over the colour, inside the rounded box.
    if (node.has_gradient) {
        canvas.Save();
        canvas.ClipPath(RoundedBox(node));
        DrawGradient(canvas, node.gradient);
        canvas.Restore();
    }
    // REM2 -- overflow: hidden clips what the box holds to its rounded box.
    if (node.overflow_hidden) {
        canvas.ClipPath(RoundedBox(node));
    }

    bool ok = true;
    if (node.type == MotionNodeType::Text && !node.text_layout.lines.empty()) {
        // MB3 -- highlighter bands under the glyphs, over the box's
        // background, each filled from its left up to its progress.
        for (const MotionHighlightBand& band : node.highlights) {
            if (band.painted <= 0.0 || band.box.height <= 0.0) {
                continue;
            }
            VectorPath rect;
            rect.AddRect(node.box.x + band.box.x, node.box.y + band.box.y,
                         band.painted, band.box.height);
            canvas.FillPath(rect, band.color);
        }
        if (node.unit_kind != MotionTextUnit::None) {
            ok = DrawUnits(canvas, node, painter, error);
        } else {
            for (const MotionTextLine& line : node.text_layout.lines) {
                ok = DrawGlyphs(canvas, painter, node.text_style, line.text,
                                node.text_style.color, node.box.x + line.x,
                                node.box.y + line.baseline, error);
                if (!ok) {
                    break;
                }
            }
        }
    } else if (node.type == MotionNodeType::Path) {
        DrawPath(canvas, node.path_paint);
    } else if (node.type == MotionNodeType::Image) {
        ok = DrawImageNode(canvas, node, painter, error);
    } else if (node.type == MotionNodeType::Video) {
        ok = DrawVideo(canvas, node, painter, error);
    } else if (node.type == MotionNodeType::Composition) {
        ok = DrawInstance(canvas, node, painter, error);
    }
    if (!ok && error.path.empty()) {
        error.path = node.path;
    }
    for (const MotionEvaluatedNode& child : node.children) {
        if (!ok) {
            break;
        }
        ok = DrawNode(canvas, child, painter, error);
    }
    if (group) {
        canvas.EndLayer();
    }
    canvas.Restore();
    return ok;
}

}  // namespace

bool AssembleMotionFrame(const MotionFrame& frame,
                         const MotionTreePainter& paint, MotionRaster& raster,
                         MotionError& error) {
    MotionRaster output;
    output.width = frame.width;
    output.height = frame.height;
    if (!paint(frame.root, output.pixels, error)) {
        return false;
    }
    const size_t bytes = output.pixels.size();
    // MOTION-DESIGN-2026-09 -- motion blur: every instant of the shutter
    // painted and averaged in premultiplied light, as film exposes it.
    if (!frame.motion_blur.empty()) {
        std::vector<uint32_t> sums(output.pixels.begin(), output.pixels.end());
        std::vector<uint8_t> instant;
        for (const MotionEvaluatedNode& root : frame.motion_blur) {
            if (!paint(root, instant, error)) {
                return false;
            }
            if (instant.size() != bytes) {
                return Fail(error, "RenderFailed", "frame",
                            "an instant of the shutter has another size");
            }
            for (size_t index = 0; index < bytes; ++index) {
                sums[index] += instant[index];
            }
        }
        const auto count = static_cast<uint32_t>(frame.motion_blur.size() + 1);
        for (size_t index = 0; index < bytes; ++index) {
            output.pixels[index] =
                static_cast<uint8_t>((sums[index] + count / 2) / count);
        }
    }
    // MOTION-DESIGN-2026-09 -- the composition's grain, once, over the
    // finished frame; its own every frame.
    if (frame.grain_amount > 0.0) {
        const double cell = std::max(1.0, frame.grain_size);
        for (int32_t y = 0; y < output.height; ++y) {
            for (int32_t x = 0; x < output.width; ++x) {
                uint8_t* pixel =
                    &output.pixels[(static_cast<size_t>(y) * output.width + x) *
                                   4];
                if (pixel[3] == 0) {
                    continue;
                }
                const double noise =
                    frame.grain_amount * pixel[3] *
                    MotionNoiseCell(static_cast<int64_t>(x / cell),
                                    static_cast<int64_t>(y / cell), frame.frame,
                                    frame.grain_seed);
                for (int channel = 0; channel < 3; ++channel) {
                    pixel[channel] = static_cast<uint8_t>(std::clamp<long>(
                        std::lround(pixel[channel] + noise), 0L, pixel[3]));
                }
            }
        }
    }
    raster = std::move(output);
    return true;
}

namespace {

// PERF11 -- the video pictures the frame shows, by file and picture: an
// invisible node's are left out.
void CollectVideos(const MotionEvaluatedNode& node,
                   const PortableTextMeasurer& measurer,
                   std::set<Painter::VideoKey>& wanted) {
    if (node.opacity <= 0.0 || node.scale_x == 0.0 || node.scale_y == 0.0) {
        return;
    }
    if (node.type == MotionNodeType::Video && node.media.state == "playing") {
        std::string path;
        MotionError ignored;
        if (measurer.MediaPath(node.media.src, node.media.media, path,
                               ignored)) {
            wanted.emplace(std::move(path), node.media.frame);
        }
    } else if (node.type == MotionNodeType::Composition &&
               !node.instance_root.empty()) {
        CollectVideos(node.instance_root.front(), measurer, wanted);
    }
    for (const MotionEvaluatedNode& child : node.children) {
        CollectVideos(child, measurer, wanted);
    }
}

// PERF11 -- the frame's video pictures, each decoded and converted once
// before anything is painted. Painting used to read a video node's picture
// every time it drew it: a frame with motion blur draws it at each instant
// of the shutter, and three bands of one rush draw it three times, so a 4K
// picture was converted up to fifty times for one frame.
//
// Decoding is done in this frame's turn, in the order of the file; the
// conversions follow once the turn is given up, so that the frames rendered
// at the same time convert together. A picture that cannot be read is left
// to DrawVideo, which reports it as it always did.
void PrepareVideos(const MotionFrame& frame, Painter& painter) {
    PortableTextMeasurer& measurer = painter.measurer;
    std::set<Painter::VideoKey> wanted;
    CollectVideos(frame.root, measurer, wanted);
    for (const MotionEvaluatedNode& root : frame.motion_blur) {
        CollectVideos(root, measurer, wanted);
    }
    MotionMediaTurns* turns = measurer.media_turns();
    std::vector<std::pair<Painter::VideoKey, MotionDecodedPicture>> decoded;
    if (!wanted.empty()) {
        size_t bytes = 0;
        std::string code;
        std::string message;
        for (const Painter::VideoKey& key : wanted) {
            MotionMediaInfo info;
            if (ProbeMotionMedia(key.first, info, code, message)) {
                bytes += static_cast<size_t>(info.width) *
                         static_cast<size_t>(info.height) * 4;
            }
        }
        if (turns != nullptr) {
            turns->Enter(measurer.media_turn());
            Budget().Acquire(bytes);
        } else {
            Budget().Charge(bytes);
        }
        painter.video_bytes += bytes;
        // Sorted by file, then by picture: each file is read forward.
        for (const Painter::VideoKey& key : wanted) {
            MotionDecodedPicture picture;
            if (DecodeMotionVideoFrame(key.first, key.second, picture, code,
                                       message)) {
                decoded.emplace_back(key, std::move(picture));
            }
        }
    }
    if (turns != nullptr) {
        turns->Leave(measurer.media_turn());
    }
    for (auto& entry : decoded) {
        MotionVideoPicture picture;
        std::string code;
        std::string message;
        if (!ConvertMotionVideoFrame(entry.second, picture, code, message)) {
            continue;
        }
        entry.second.pixels.reset();
        painter.videos.emplace(
            entry.first,
            PremultipliedImage(picture.width, picture.height,
                               std::move(picture.rgba), picture.opaque));
    }
}

bool RasterSize(int32_t width, int32_t height, size_t& bytes) {
    if (width <= 0 || height <= 0) {
        return false;
    }
    const size_t row = static_cast<size_t>(width) * 4;
    if (static_cast<size_t>(height) >
        static_cast<size_t>(std::numeric_limits<int32_t>::max()) / row) {
        return false;
    }
    bytes = row * static_cast<size_t>(height);
    return true;
}

}  // namespace

bool RenderMotionFrame(const MotionFrame& frame, PortableTextMeasurer& measurer,
                       MotionRaster& raster, MotionError& error) {
    size_t bytes = 0;
    if (!RasterSize(frame.width, frame.height, bytes)) {
        return Fail(error, "InvalidValue", "frame", "frame has no size");
    }
    Painter painter(measurer);
    PrepareVideos(frame, painter);
    return AssembleMotionFrame(
        frame,
        [&](const MotionEvaluatedNode& root, std::vector<uint8_t>& pixels,
            MotionError& paintError) {
            VectorCanvas canvas(frame.width, frame.height);
            if (!DrawNode(canvas, root, painter, paintError)) {
                return false;
            }
            pixels = canvas.TakePixels();
            return true;
        },
        raster, error);
}

bool EncodeMotionPng(const MotionRaster& raster, std::string& png,
                     MotionError& error) {
    std::string message;
    if (!EncodeRgbaPng(raster.width, raster.height, raster.pixels, png,
                       message)) {
        return Fail(error, "InvalidValue", "raster", message);
    }
    return true;
}

bool WriteMotionPng(const MotionRaster& raster, const std::string& path,
                    MotionError& error) {
    size_t bytes = 0;
    if (!RasterSize(raster.width, raster.height, bytes) ||
        raster.pixels.size() != bytes) {
        return Fail(error, "InvalidValue", "raster",
                    "raster dimensions do not match its RGBA pixels");
    }
    std::error_code status;
    const std::filesystem::path target(path);
    if (std::filesystem::exists(target, status)) {
        return Fail(error, "IoError", "image_path",
                    "refusing to overwrite existing file '" + path + "'");
    }
    const std::filesystem::path parent =
        target.has_parent_path() ? target.parent_path() : ".";
    if (!std::filesystem::is_directory(parent, status)) {
        return Fail(error, "IoError", "image_path",
                    "directory does not exist for '" + path + "'");
    }
    // Encode before opening the file. Exclusive creation also protects
    // against concurrent renders and dangling symlinks, unlike exists().
    std::string png;
    if (!EncodeMotionPng(raster, png, error)) {
        error.path = "image_path";
        error.message += " for '" + path + "'";
        return false;
    }
    const int file =
        open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (file < 0) {
        return Fail(
            error, "IoError", "image_path",
            errno == EEXIST
                ? "refusing to overwrite existing file '" + path + "'"
                : "cannot create PNG '" + path + "': " + std::strerror(errno));
    }
    size_t offset = 0;
    int failure = 0;
    while (offset < png.size()) {
        const ssize_t count =
            write(file, png.data() + offset, png.size() - offset);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            failure = count < 0 ? errno : EIO;
            break;
        }
        offset += static_cast<size_t>(count);
    }
    if (close(file) != 0 && failure == 0) {
        failure = errno;
    }
    if (failure != 0) {
        unlink(path.c_str());
        return Fail(
            error, "IoError", "image_path",
            "cannot write PNG '" + path + "': " + std::strerror(failure));
    }
    return true;
}

bool RegisterMotionFontDirectory(const std::string& directory,
                                 MotionError& error) {
    std::string message;
    if (!RegisterPortableFontDirectory(directory, message)) {
        return Fail(error, "IoError", "fonts", message);
    }
    return true;
}

std::string BundledMotionFontDirectory() {
    return PortableBundledFontDirectory();
}

bool ListMotionFontFamilies(std::vector<std::string>& families,
                            MotionError& /*error*/) {
    families = PortableFontFamilies();
    return true;
}

bool MotionFontForPostScriptName(const std::string& name, std::string& family,
                                 int& weight, bool& italic) {
    FontFaceRecord face;
    if (!FindPortableFontByPostScriptName(name, face)) {
        return false;
    }
    family = face.family;
    weight = face.weight_class;
    italic = face.italic;
    return !family.empty();
}
