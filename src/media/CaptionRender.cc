#include "CaptionRender.h"

#include "CaptionGeneration.h"
#include "CaptionLayout.h"
#include "CaptionRenderer.h"
#include "PngEncode.h"
#include "PortableTextMeasurer.h"
#include "VectorCanvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <tuple>
#include <utility>

namespace {

// The style a carton's text is set in by the motion measurer: its family,
// weight and size, kerned, without spacing.
MotionTextStyle TextStyle(const std::string& family, int32_t weight,
                          double size) {
    MotionTextStyle style;
    style.font_family = family;
    style.font_weight = static_cast<double>(weight);
    style.font_size = size;
    return style;
}

// The fonts of one call. A family is looked up by the motion measurer, so a
// carton and a composition naming one family draw the same face; one the
// measurer does not find is drawn in the fallback.
class Fonts {
public:
    struct Resolved {
        MotionTextStyle style;
        std::string family;
        std::string face;
        bool substituted = false;
        double ascent = 0.0;
        double descent = 0.0;
        double leading = 0.0;
    };

    bool Find(const CaptionStyle& style, double size, Resolved& resolved,
              std::string& error) {
        const std::string family = CaptionFontName(style);
        const auto key = std::make_tuple(family, style.font_weight, size);
        const auto cached = cache_.find(key);
        if (cached != cache_.end()) {
            resolved = cached->second;
            return true;
        }
        // The style's weight, matched as a composition's is: the face CSS
        // would pick, or the wght axis of a variable family
        // (MOTION-WEB-2026-10 MW7). The fallback is asked the same weight.
        resolved = {};
        resolved.family = family;
        resolved.style = TextStyle(family, style.font_weight, size);
        MotionError missing;
        if (!measurer_.FontMetrics(resolved.style, resolved.ascent,
                                   resolved.descent, resolved.leading,
                                   missing)) {
            resolved.style =
                TextStyle(kCaptionFallbackFamily, style.font_weight, size);
            MotionError fallbackMissing;
            if (!measurer_.FontMetrics(resolved.style, resolved.ascent,
                                       resolved.descent, resolved.leading,
                                       fallbackMissing)) {
                error = "caption font '" + family + "' and its fallback '" +
                        kCaptionFallbackFamily +
                        "' are both missing: " + fallbackMissing.message;
                return false;
            }
            resolved.family = kCaptionFallbackFamily;
            resolved.substituted = true;
        }
        MotionError unnamed;
        measurer_.FontPostScriptName(resolved.style, resolved.face, unnamed);
        cache_.emplace(key, resolved);
        return true;
    }

    PortableTextMeasurer& measurer() { return measurer_; }

private:
    PortableTextMeasurer measurer_;
    std::map<std::tuple<std::string, int32_t, double>, Resolved> cache_;
};

// One line of a carton as the measurer sets it: its advance, its trailing
// spaces left out (they put no ink on the picture and centre nothing), and
// the caret before each of its characters.
struct SetLine {
    std::string text;
    double advance = 0.0;
    std::vector<MotionTextCluster> clusters;
};

bool SetText(Fonts& fonts, const Fonts::Resolved& resolved,
             const std::string& text, SetLine& line, std::string& error) {
    MotionTextLayout layout;
    MotionError failure;
    if (!fonts.measurer().LayoutText(text, resolved.style, -1.0, layout,
                                     failure)) {
        error = failure.code == "InvalidValue" ? "caption text is not UTF-8"
                                               : failure.message;
        return false;
    }
    line.text = text;
    line.advance = 0.0;
    line.clusters.clear();
    if (!layout.lines.empty()) {
        line.advance = std::max(0.0, layout.lines.front().width);
        line.clusters = layout.lines.front().clusters;
    }
    return true;
}

bool Measure(const CaptionStyle& style, const std::vector<std::string>& lines,
             std::vector<double>& advances, std::string& error) {
    advances.clear();
    Fonts fonts;
    Fonts::Resolved resolved;
    if (!fonts.Find(style, std::max(1, style.font_size), resolved, error)) {
        return false;
    }
    for (const std::string& text : lines) {
        SetLine line;
        if (!SetText(fonts, resolved, text, line, error)) {
            return false;
        }
        advances.push_back(line.advance);
    }
    return true;
}

bool ReadColour(const std::string& text, double opacity, MotionColor& colour,
                std::string& error) {
    std::array<uint8_t, 4> rgba{};
    if (!ParseCaptionColor(text, rgba)) {
        error = "caption colour cannot be read: " + text;
        return false;
    }
    colour = {rgba[0] / 255.0, rgba[1] / 255.0, rgba[2] / 255.0,
              (rgba[3] / 255.0) * opacity};
    return true;
}

// PA4 -- the words of one line, as
// CaptionWordCount counts them: byte ranges between spaces and tabs.
struct WordSpan {
    size_t begin = 0;
    size_t end = 0;
};

std::vector<WordSpan> WordsOf(const std::string& line) {
    std::vector<WordSpan> words;
    size_t index = 0;
    while (index < line.size()) {
        const auto space = [&](size_t at) {
            return line[at] == ' ' || line[at] == '\t' || line[at] == '\r';
        };
        while (index < line.size() && space(index)) {
            ++index;
        }
        if (index >= line.size()) {
            break;
        }
        WordSpan word;
        word.begin = index;
        while (index < line.size() && !space(index)) {
            ++index;
        }
        word.end = index;
        words.push_back(word);
    }
    return words;
}

// Where the pen stands in `line` before byte `byte` of its text: a piece of
// the line drawn from there falls on the glyphs the whole line would have
// drawn, the kerning before it included.
double PenAt(const SetLine& line, size_t byte) {
    for (const MotionTextCluster& cluster : line.clusters) {
        if (cluster.start >= byte) {
            return cluster.x;
        }
    }
    return line.clusters.empty()
               ? 0.0
               : line.clusters.back().x + line.clusters.back().width;
}

// What one carton draws of its text: the lines, and the pieces of the line
// that holds the word being said.
struct Piece {
    std::string text;
    double x = 0.0;
    bool lit = false;
};

// The glyphs of `text` set from (x, baseline), filled and, with a stroke,
// stroked one glyph after the other, as Core Text drew a line in the
// context's text drawing mode.
bool DrawText(VectorCanvas& canvas, Fonts& fonts,
              const Fonts::Resolved& resolved, const std::string& text,
              double x, double baseline, const MotionColor* fill,
              const MotionColor* stroke, const VectorStroke& pen,
              std::string& error) {
    std::vector<VectorPath> glyphs;
    MotionError failure;
    if (!fonts.measurer().TextOutlines(text, resolved.style, x, baseline,
                                       glyphs, failure)) {
        error = failure.message;
        return false;
    }
    for (const VectorPath& glyph : glyphs) {
        if (fill != nullptr) {
            canvas.FillGlyphs(glyph, *fill);
        }
        if (stroke != nullptr) {
            canvas.StrokePath(glyph, *stroke, pen);
        }
    }
    return true;
}

// One carton onto `canvas`, whose origin is the picture's top left.
bool DrawCarton(VectorCanvas& canvas, const CaptionDrawing& drawing,
                const CaptionCarton& carton, Fonts& fonts,
                CaptionCartonLayout& layout, std::string& error) {
    const CaptionStyle& style = carton.style;
    const double size =
        caption_layout::FontSize(style, drawing.width, drawing.sequence_width);
    Fonts::Resolved resolved;
    if (!fonts.Find(style, size, resolved, error)) {
        return false;
    }
    layout.family = resolved.family;
    layout.face = resolved.face;
    layout.substituted = resolved.substituted;

    // The whole lines place the carton, animated or not: a carton that
    // fills word by word stands where it will stand full.
    const std::vector<std::string> texts =
        caption_layout::SplitLines(carton.text);
    std::vector<SetLine> whole(texts.size());
    std::vector<double> advances;
    for (size_t index = 0; index < texts.size(); ++index) {
        if (!SetText(fonts, resolved, texts[index], whole[index], error)) {
            return false;
        }
        advances.push_back(whole[index].advance);
    }
    // PA4 -- what is drawn of them. "reveal" draws each line up to its
    // last word started; "highlight" draws every line, and the word being
    // said a second time over the letters, in its own colour, cut out of
    // the line so that no edge is drawn twice.
    const bool animated =
        carton.words_spoken >= 0 && !style.word_animation.empty();
    const bool reveal =
        animated && style.word_animation == kCaptionWordAnimationReveal;
    const bool highlight =
        animated && style.word_animation == kCaptionWordAnimationHighlight;
    std::vector<std::string> lines;
    // The pieces of the line that holds the word being said; `litLine` is
    // that line, or texts.size() when no word is lit.
    std::vector<Piece> pieces;
    size_t litLine = texts.size();
    int32_t counted = 0;
    for (size_t index = 0; index < texts.size(); ++index) {
        const std::string& text = texts[index];
        const std::vector<WordSpan> words = WordsOf(text);
        if (reveal) {
            const int32_t started =
                std::clamp<int32_t>(carton.words_spoken - counted, 0,
                                    static_cast<int32_t>(words.size()));
            const size_t end =
                started == 0 ? 0 : words[static_cast<size_t>(started) - 1].end;
            lines.push_back(text.substr(0, end));
        } else {
            lines.push_back(text);
        }
        const int32_t said = carton.words_spoken - counted;
        if (highlight && said >= 1 &&
            said <= static_cast<int32_t>(words.size())) {
            const WordSpan word = words[static_cast<size_t>(said) - 1];
            litLine = index;
            const auto piece = [&](size_t begin, size_t end, bool lit) {
                pieces.push_back({text.substr(begin, end - begin),
                                  PenAt(whole[index], begin), lit});
            };
            piece(0, word.begin, false);
            piece(word.begin, word.end, true);
            piece(word.end, text.size(), false);
        }
        counted += static_cast<int32_t>(words.size());
    }
    caption_layout::FontMetrics metrics;
    metrics.ascent = resolved.ascent;
    metrics.descent = resolved.descent;
    metrics.leading = resolved.leading;
    layout.placement =
        caption_layout::Place(style, drawing.width, drawing.height,
                              drawing.sequence_width, metrics, advances);
    const caption_layout::Placement& placement = layout.placement;

    double opacity = 1.0;
    if (carton.opacity.den > 0) {
        opacity = std::clamp(
            static_cast<double>(carton.opacity.num) / carton.opacity.den, 0.0,
            1.0);
    }
    // The outline is a stroke twice its width, centred on the glyph edge:
    // the letters drawn over it hide the inner half, as drawtext's are
    // drawn over its border. Round joins, as FreeType's stroker draws it.
    VectorStroke pen;
    pen.width = 2.0 * placement.outline;
    pen.join = VectorStroke::Join::Round;
    const auto drawLines = [&](double dx, double dy, const MotionColor* fill,
                               const MotionColor* stroke) {
        for (size_t index = 0; index < lines.size(); ++index) {
            const caption_layout::Line& line = placement.lines[index];
            if (!DrawText(canvas, fonts, resolved, lines[index], line.x + dx,
                          line.baseline + dy, fill, stroke, pen, error)) {
                return false;
            }
        }
        return true;
    };

    if (drawing.glyphs_only) {
        const MotionColor white{1.0, 1.0, 1.0, 1.0};
        return drawLines(0.0, 0.0, &white, nullptr);
    }
    // drawtext's order: the box, the shadow, the outline, the letters.
    if (placement.box) {
        MotionColor box;
        if (!ReadColour(style.background_color, opacity, box, error)) {
            return false;
        }
        const caption_layout::Rect& rect = placement.box_rect;
        VectorPath path;
        path.AddRect(rect.x, rect.y, rect.width, rect.height);
        canvas.FillPath(path, box);
    }
    if (placement.shadow > 0.0) {
        MotionColor shadow;
        if (!ReadColour(style.shadow_color, opacity, shadow, error) ||
            !drawLines(placement.shadow, placement.shadow, &shadow,
                       placement.outline > 0.0 ? &shadow : nullptr)) {
            return false;
        }
    }
    if (placement.outline > 0.0) {
        MotionColor outline;
        if (!ReadColour(style.outline_color, opacity, outline, error) ||
            !drawLines(0.0, 0.0, nullptr, &outline)) {
            return false;
        }
    }
    MotionColor fill;
    if (!ReadColour(style.color, opacity, fill, error)) {
        return false;
    }
    if (litLine == texts.size()) {
        return drawLines(0.0, 0.0, &fill, nullptr);
    }
    // PA4 -- the letters of the line being said, piece by piece.
    MotionColor lit;
    if (!ReadColour(style.highlight_color, opacity, lit, error)) {
        return false;
    }
    for (size_t index = 0; index < lines.size(); ++index) {
        const caption_layout::Line& line = placement.lines[index];
        if (index != litLine) {
            if (!DrawText(canvas, fonts, resolved, lines[index], line.x,
                          line.baseline, &fill, nullptr, pen, error)) {
                return false;
            }
            continue;
        }
        for (const Piece& piece : pieces) {
            if (!DrawText(canvas, fonts, resolved, piece.text, line.x + piece.x,
                          line.baseline, piece.lit ? &lit : &fill, nullptr, pen,
                          error)) {
                return false;
            }
        }
    }
    return true;
}

bool Draw(const CaptionDrawing& drawing,
          const std::vector<std::vector<CaptionCarton>>& images,
          const std::function<bool(size_t, CaptionImage&)>& sink,
          std::string& error) {
    if (drawing.width <= 0 || drawing.height <= 0 ||
        drawing.sequence_width <= 0) {
        error = "caption picture has no size";
        return false;
    }
    const size_t row = static_cast<size_t>(drawing.width) * 4;
    if (static_cast<size_t>(drawing.height) >
        static_cast<size_t>(std::numeric_limits<int32_t>::max()) / row) {
        error = "caption picture is too large";
        return false;
    }
    // The colours are written as they are given: a caption colour is a
    // code value of the delivered signal.
    Fonts fonts;
    for (size_t index = 0; index < images.size(); ++index) {
        CaptionImage image;
        image.width = drawing.width;
        image.height = drawing.height;
        VectorCanvas canvas(drawing.width, drawing.height);
        for (const CaptionCarton& carton : images[index]) {
            CaptionCartonLayout layout;
            if (!DrawCarton(canvas, drawing, carton, fonts, layout, error)) {
                return false;
            }
            image.cartons.push_back(std::move(layout));
        }
        image.pixels = canvas.TakePixels();
        if (!sink(index, image)) {
            return true;
        }
    }
    return true;
}

bool HasFamily(const std::string& family) {
    PortableTextMeasurer measurer;
    double ascent = 0.0;
    double descent = 0.0;
    double leading = 0.0;
    MotionError missing;
    return measurer.FontMetrics(TextStyle(family, 400, 12.0), ascent, descent,
                                leading, missing);
}

bool EncodePng(const CaptionImage& image, std::string& png,
               std::string& error) {
    return EncodeRgbaPng(image.width, image.height, image.pixels, png, error);
}

const CaptionRenderer kRenderer{&Measure, &Draw, &HasFamily, &EncodePng};

}  // namespace

void InstallCaptionRenderer() { SetCaptionRenderer(&kRenderer); }
