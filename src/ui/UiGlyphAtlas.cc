#include "UiGlyphAtlas.h"

#include "MetalGlyphs.h"
#include "VectorCanvas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <thread>
#include <utility>

namespace ui::glyph_atlas {

namespace {

// The fonts of one face, at the atlas's scale. Core Text's cascade, as
// TEXTE-UI-2026-12 TU1 read it off CTFontCreateForString for the characters
// SF and SF Mono lack: SF Mono falls back on Menlo Bold whatever its own
// weight; SF on Helvetica Neue at its weight, and, for the reversed quote
// at Medium, on the hidden face of Apple SD Gothic Neo.
FaceSpec MacFace(MetalFontFace face, bool bold, int pointSize) {
    FaceSpec spec;
    spec.face = face;
    spec.bold = bold;
    spec.point_size = pointSize;
    spec.growth = kSmoothing;
    const double size = pointSize * kScale;
    const int weight = bold ? 700 : 500;
    const std::string instance = bold ? "Bold" : "Medium";
    if (face == MetalFontFace::Mono) {
        spec.fonts = {
            {".SF NS Mono", weight, size, instance, true},
            {"Menlo", 700, size, ""},
        };
    } else {
        spec.fonts = {
            {"System Font", weight, size, instance, true},
            {"Helvetica Neue", weight, size, ""},
            {".Apple SD Gothic NeoI", weight, size, ""},
        };
    }
    return spec;
}

FaceSpec InterFace(MetalFontFace face, bool bold, int pointSize) {
    FaceSpec spec;
    spec.face = face;
    spec.bold = bold;
    spec.point_size = pointSize;
    spec.growth = kSmoothing;
    spec.fonts = {{"Inter", bold ? 700 : 500, pointSize * kScale, ""}};
    return spec;
}

// The eight faces the interface draws, from one way of making a face.
template <typename Make>
std::vector<FaceSpec> EightFaces(Make make) {
    return {
        make(MetalFontFace::Mono, false, 10),
        make(MetalFontFace::Mono, true, 10),
        make(MetalFontFace::Mono, false, 11),
        make(MetalFontFace::Mono, true, 11),
        make(MetalFontFace::Mono, true, 32),
        make(MetalFontFace::Sans, false, 11),
        make(MetalFontFace::Sans, true, 12),
        make(MetalFontFace::Sans, true, 13),
    };
}

constexpr char32_t kSoftHyphen = 0x00AD;

}  // namespace

std::vector<FaceSpec> MacFaces() { return EightFaces(MacFace); }

bool DrawCells(PortableTextMeasurer& measurer, const FaceSpec& spec,
               const std::vector<char32_t>& characters,
               std::vector<Cell>& cells, std::string& error) {
    cells.clear();
    if (spec.fonts.empty()) {
        error = "the face names no font";
        return false;
    }
    double ascent = 0.0;
    double descent = 0.0;
    double leading = 0.0;
    MotionError failure;
    if (!measurer.FaceMetrics(spec.fonts.front(), ascent, descent, leading,
                              failure)) {
        error = failure.message;
        return false;
    }
    const size_t height =
        static_cast<size_t>(std::ceil(ascent + descent + leading)) +
        kPadding * 2;
    // Rows from the top: the baseline stands the base face's descent above
    // the bottom padding, for every font of the cascade.
    const double baseline = static_cast<double>(height) -
                            std::floor(static_cast<double>(kPadding) + descent);
    std::vector<bool> present(spec.fonts.size(), true);
    for (const char32_t character : characters) {
        PortableGlyph glyph;
        size_t drawn = spec.fonts.size();
        for (size_t font = 0; font < spec.fonts.size(); ++font) {
            if (!present[font]) {
                continue;
            }
            MotionError missing;
            if (!measurer.CharacterGlyph(spec.fonts[font], character,
                                         static_cast<double>(kPadding),
                                         baseline, glyph, missing)) {
                if (font == 0) {
                    error = missing.message;
                    return false;
                }
                present[font] = false;
                continue;
            }
            if (glyph.covered) {
                drawn = font;
                break;
            }
        }
        if (drawn == spec.fonts.size()) {
            continue;
        }
        Cell cell;
        cell.character = character;
        cell.font = drawn;
        cell.advance = glyph.advance;
        cell.width =
            static_cast<size_t>(std::ceil(std::max(1.0, glyph.advance))) +
            kPadding * 2;
        cell.height = height;
        cell.coverage.assign(cell.width * cell.height, 0);
        if (!glyph.outline.Empty()) {
            VectorCanvas canvas(static_cast<int32_t>(cell.width),
                                static_cast<int32_t>(cell.height));
            // Only the coverage is kept: any opaque ink.
            const MotionColor ink;
            canvas.FillGlyphs(glyph.outline, ink, spec.growth);
            const std::vector<uint8_t>& pixels = canvas.Pixels();
            for (size_t index = 0; index < cell.coverage.size(); ++index) {
                cell.coverage[index] = pixels[index * 4 + 3];
            }
        }
        cells.push_back(std::move(cell));
    }
    return true;
}

std::vector<FaceSpec> InterFaces() { return EightFaces(InterFace); }

std::vector<FaceSpec> SystemFaces() {
#if defined(__APPLE__)
    return MacFaces();
#else
    return InterFaces();
#endif
}

bool GlyphSet::Build(const std::vector<FaceSpec>& faces, std::string& error) {
    std::vector<char32_t> characters;
    for (const char32_t point : metal_glyphs::AtlasCodePoints()) {
        if (point != kSoftHyphen) {
            characters.push_back(point);
        }
    }
    std::vector<std::vector<Cell>> cells(faces.size());
    std::vector<std::string> errors(faces.size());
    std::vector<char> drawn(faces.size(), 0);
    {
        // The faces share no measurer: each loads its own fonts. The font
        // files are found once a process, under a lock (FontFaceIndex.h).
        std::vector<std::thread> threads;
        threads.reserve(faces.size());
        for (size_t face = 0; face < faces.size(); ++face) {
            threads.emplace_back([&, face] {
                PortableTextMeasurer measurer;
                drawn[face] = DrawCells(measurer, faces[face], characters,
                                        cells[face], errors[face]);
            });
        }
        for (std::thread& thread : threads) {
            thread.join();
        }
    }
    for (size_t face = 0; face < faces.size(); ++face) {
        if (!drawn[face]) {
            error = errors[face];
            return false;
        }
    }
    faces_ = faces;
    cells_ = std::move(cells);
    index_.assign(faces_.size(), {});
    for (size_t face = 0; face < faces_.size(); ++face) {
        for (size_t cell = 0; cell < cells_[face].size(); ++cell) {
            index_[face][cells_[face][cell].character] = cell;
        }
    }
    return true;
}

std::vector<PlacedGlyph> GlyphSet::Layout(const std::string& text,
                                          MetalFontFace face, bool bold,
                                          double pointSize,
                                          double maxWidth) const {
    std::vector<PlacedGlyph> placed;
    const int size = static_cast<int>(std::lround(pointSize));
    size_t which = faces_.size();
    for (size_t candidate = 0; candidate < faces_.size(); ++candidate) {
        const FaceSpec& spec = faces_[candidate];
        if (spec.face == face && spec.bold == bold && spec.point_size == size) {
            which = candidate;
            break;
        }
    }
    if (which == faces_.size()) {
        return placed;
    }
    const std::unordered_map<char32_t, size_t>& index = index_[which];
    double pen = 0.0;
    for (const char32_t character : metal_glyphs::CodePointsOf(text)) {
        if (character == kSoftHyphen) {
            continue;
        }
        auto found = index.find(character);
        if (found == index.end()) {
            found = index.find(U'?');
        }
        if (found == index.end()) {
            continue;
        }
        const double advance = cells_[which][found->second].advance / kScale;
        if (maxWidth > 0.0 && pen + advance > maxWidth) {
            break;
        }
        placed.push_back({which, found->second, pen});
        pen += advance;
    }
    return placed;
}

std::unique_ptr<GlyphSet> DrawFirstOf(
    const std::vector<std::vector<FaceSpec>>& choices, std::string& report) {
    report.clear();
    for (const std::vector<FaceSpec>& faces : choices) {
        auto set = std::make_unique<GlyphSet>();
        std::string error;
        if (set->Build(faces, error)) {
            return set;
        }
        report += (report.empty() ? "" : "; ") + error;
    }
    return nullptr;
}

double GlyphSet::Width(const std::string& text, MetalFontFace face, bool bold,
                       double pointSize) const {
    double width = 0.0;
    for (const PlacedGlyph& glyph : Layout(text, face, bold, pointSize)) {
        width += cells_[glyph.face][glyph.cell].advance / kScale;
    }
    return width;
}

const GlyphSet* SharedGlyphSet() {
    static const std::unique_ptr<const GlyphSet> shared = [] {
        std::string report;
        std::unique_ptr<GlyphSet> set =
            DrawFirstOf({SystemFaces(), InterFaces()}, report);
        if (!report.empty()) {
            std::fprintf(stderr, "interface text: %s%s\n", report.c_str(),
                         set ? "; drawn in Inter instead" : "");
        }
        return std::unique_ptr<const GlyphSet>(std::move(set));
    }();
    return shared.get();
}

double LabelWidth(const std::string& text, MetalFontFace face, bool bold,
                  double pointSize) {
    const GlyphSet* set = SharedGlyphSet();
    return set == nullptr ? 0.0 : set->Width(text, face, bold, pointSize);
}

}  // namespace ui::glyph_atlas
