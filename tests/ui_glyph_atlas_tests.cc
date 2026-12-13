// TEXTE-UI-2026-12 TU1 -- the interface's glyph atlas drawn without Core Text
// (UiGlyphAtlas.h), on the repository's fonts: how a cell is laid out, the
// cascade, and the named instance a face is asked at. Portable: what Core
// Text draws for the system faces is held on the Mac
// (ui_glyph_atlas_parity_tests.mm).

#include "FontFaceIndex.h"
#include "MetalGlyphs.h"
#include "PortableTextMeasurer.h"
#include "TestSupport.h"
#include "UiGlyphAtlas.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

using ui::glyph_atlas::Cell;
using ui::glyph_atlas::DrawCells;
using ui::glyph_atlas::FaceSpec;
using ui::glyph_atlas::kPadding;

FaceSpec Spec(std::vector<PortableFaceRequest> fonts) {
    FaceSpec spec;
    spec.fonts = std::move(fonts);
    return spec;
}

size_t Covered(const Cell& cell, size_t row) {
    size_t count = 0;
    for (size_t x = 0; x < cell.width; ++x)
        if (cell.coverage[row * cell.width + x] > 0) ++count;
    return count;
}

int Darkest(const Cell& cell, size_t row) {
    int level = 0;
    for (size_t x = 0; x < cell.width; ++x)
        level = std::max(level,
                         static_cast<int>(cell.coverage[row * cell.width + x]));
    return level;
}

void TestCellLayout() {
    PortableTextMeasurer measurer;
    const PortableFaceRequest outfit{"Outfit", 500, 22.0, ""};
    std::vector<Cell> cells;
    std::string error;
    Check(DrawCells(measurer, Spec({outfit}), {U'H', U' '}, cells, error),
          "Outfit draws: " + error);
    Check(cells.size() == 2, "a cell for H and for the space");
    if (cells.size() != 2) return;
    double ascent = 0.0;
    double descent = 0.0;
    double leading = 0.0;
    MotionError failure;
    Check(measurer.FaceMetrics(outfit, ascent, descent, leading, failure),
          "Outfit's metrics");
    const Cell& h = cells[0];
    Check(
        h.height == static_cast<size_t>(std::ceil(ascent + descent + leading)) +
                        2 * kPadding,
        "the height is the face's ascent, descent and leading, rounded up, "
        "and the padding");
    Check(h.width == static_cast<size_t>(std::ceil(h.advance)) + 2 * kPadding,
          "the width is the advance, rounded up, and the padding");
    Check(h.coverage.size() == h.width * h.height, "one level a pixel");
    // H stands on the baseline, which Core Graphics puts on a whole pixel:
    // the padding and the descent rounded down, from the bottom. The row
    // above it is fully covered in H's stems, the row below bare. Outfit's
    // descent at 22 px has a fraction: a baseline not rounded, or rounded
    // up, leaves the stems' last row partly covered or the next one inked.
    Check(descent != std::floor(descent), "Outfit's descent has a fraction");
    const auto row =
        h.height - static_cast<size_t>(std::floor(kPadding + descent));
    Check(Darkest(h, row - 1) == 255,
          "H's stems cover the row above the baseline whole: " +
              std::to_string(Darkest(h, row - 1)));
    Check(Covered(h, row) == 0, "H leaves the row below the baseline bare");
    Check(Covered(h, 0) == 0 && Covered(h, h.height - 1) == 0,
          "the padding stays bare");
    const Cell& space = cells[1];
    Check(space.advance > 0.0, "the space advances");
    bool bare = true;
    for (const uint8_t level : space.coverage) bare = bare && level == 0;
    Check(bare, "the space draws nothing");
}

void TestCascade() {
    PortableTextMeasurer measurer;
    // Outfit has no ŉ and no ⌘, Fira Sans Condensed has ŉ, Inter has ⌘;
    // none has ▸.
    const FaceSpec spec = Spec({{"Outfit", 500, 22.0, ""},
                                {"Nowhere Sans", 500, 22.0, ""},
                                {"Fira Sans Condensed", 500, 22.0, ""},
                                {"Inter", 500, 22.0, ""}});
    std::vector<Cell> cells;
    std::string error;
    Check(DrawCells(measurer, spec, {U'A', U'ŉ', U'⌘', U'▸'}, cells, error),
          "a font of the cascade that is not there is passed over: " + error);
    Check(cells.size() == 3, "a character no font has gets no cell");
    if (cells.size() != 3) return;
    Check(cells[0].character == U'A' && cells[0].font == 0,
          "the base face draws what it has");
    Check(cells[1].character == U'ŉ' && cells[1].font == 2,
          "ŉ comes from the first font that has it");
    Check(cells[2].character == U'⌘' && cells[2].font == 3,
          "⌘ comes from the last");
    Check(cells[2].height == cells[0].height,
          "a cell of the cascade keeps the base face's height");
    Check(!DrawCells(measurer, Spec({{"Nowhere Sans", 500, 22.0, ""}}), {U'A'},
                     cells, error),
          "a base face that is not there is refused");
}

void TestNamedInstance() {
    PortableTextMeasurer measurer;
    std::vector<Cell> bold;
    std::vector<Cell> weighted;
    std::string error;
    // The weight chooses the face; the instance sets its axes.
    Check(DrawCells(measurer, Spec({{"Outfit", 400, 22.0, "Bold"}}), {U'W'},
                    bold, error),
          "Outfit's Bold instance: " + error);
    Check(DrawCells(measurer, Spec({{"Outfit", 700, 22.0, ""}}), {U'W'},
                    weighted, error),
          "Outfit at 700: " + error);
    Check(bold.size() == 1 && weighted.size() == 1, "W drawn twice");
    if (bold.size() == 1 && weighted.size() == 1) {
        Check(bold[0].advance == weighted[0].advance &&
                  bold[0].coverage == weighted[0].coverage,
              "the Bold instance is wght 700, as drawn at 700");
    }
    std::vector<Cell> regular;
    DrawCells(measurer, Spec({{"Outfit", 400, 22.0, ""}}), {U'W'}, regular,
              error);
    Check(regular.size() == 1 && bold.size() == 1 &&
              regular[0].advance != bold[0].advance,
          "the instance moves the glyph off the weight that chose the face");
    Check(!DrawCells(measurer, Spec({{"Outfit", 400, 22.0, "Wide"}}), {U'W'},
                     bold, error) &&
              error.find("Wide") != std::string::npos,
          "an instance the face does not have is refused by its name");
}

// TEXTE-UI-2026-12 TU2 -- the faces off the Mac: Inter for all eight, every
// character of the atlas but the two Inter lacks.
void TestInterFaces() {
    ui::glyph_atlas::GlyphSet set;
    std::string error;
    Check(set.Build(ui::glyph_atlas::InterFaces(), error),
          "the eight faces drawn in Inter: " + error);
    if (set.Faces().size() != 8) {
        Check(false, "eight faces");
        return;
    }
    const size_t held = ui::metal_glyphs::AtlasCodePoints().size() - 1;
    for (size_t face = 0; face < set.Faces().size(); ++face) {
        const std::vector<Cell>& cells = set.Cells(face);
        Check(cells.size() == held - 2,
              "Inter draws all but ŉ and ▸: " + std::to_string(cells.size()) +
                  " cells");
        const bool lacks =
            std::none_of(cells.begin(), cells.end(), [](const Cell& cell) {
                return cell.character == 0x0149 || cell.character == 0x25B8;
            });
        Check(lacks, "ŉ and ▸ have no cell in Inter");
    }
}

// A label as the Metal surfaces lay it out (MetalUiAtlas.mm).
void TestLayout() {
    ui::glyph_atlas::GlyphSet set;
    std::string error;
    if (!set.Build(ui::glyph_atlas::InterFaces(), error)) {
        Check(false, "Inter's faces: " + error);
        return;
    }
    const auto advance = [&](const ui::glyph_atlas::PlacedGlyph& glyph) {
        return set.Cells(glyph.face)[glyph.cell].advance /
               ui::glyph_atlas::kScale;
    };
    const auto character = [&](const ui::glyph_atlas::PlacedGlyph& glyph) {
        return set.Cells(glyph.face)[glyph.cell].character;
    };
    const auto placed = set.Layout("AV", MetalFontFace::Sans, true, 12.0);
    Check(placed.size() == 2 && placed[0].x == 0.0 &&
              placed[1].x == advance(placed[0]),
          "glyph after glyph at its advance, without kerning");
    Check(set.Faces()[placed[0].face].point_size == 12 &&
              set.Faces()[placed[0].face].bold,
          "the face asked for");
    Check(set.Layout("a", MetalFontFace::Sans, true, 12.4).size() == 1 &&
              set.Faces()[set.Layout("a", MetalFontFace::Sans, true, 12.4)[0]
                              .face]
                      .point_size == 12 &&
              set.Layout("a", MetalFontFace::Sans, false, 12.0).empty(),
          "the size rounded to a whole point; a face the set lacks draws "
          "nothing");
    // co­ordinate, with a soft hyphen; a character outside the set; a
    // malformed byte.
    const auto soft = set.Layout(
        "co\xC2\xAD"
        "o",
        MetalFontFace::Mono, false, 11.0);
    Check(soft.size() == 3, "a soft hyphen draws nothing");
    const auto unknown = set.Layout(
        "a\xF0\x9F\x98\x80"
        "b\xFF",
        MetalFontFace::Mono, false, 11.0);
    Check(unknown.size() == 4 && character(unknown[1]) == U'?' &&
              character(unknown[3]) == U'?',
          "an emoji and a malformed byte draw one « ? » each");
    const auto whole = set.Layout("abcdef", MetalFontFace::Mono, false, 11.0);
    double width = 0.0;
    for (const auto& glyph : whole) width += advance(glyph);
    const auto cut =
        set.Layout("abcdef", MetalFontFace::Mono, false, 11.0, width - 0.01);
    Check(whole.size() == 6 && cut.size() == 5,
          "a label stops before the glyph that would end past its width");
    Check(
        set.Layout("abcdef", MetalFontFace::Mono, false, 11.0, width).size() ==
            6,
        "a glyph ending on the width is drawn");
}

// The set every surface shares: drawn once.
void TestSharedSet() {
    const ui::glyph_atlas::GlyphSet* shared = ui::glyph_atlas::SharedGlyphSet();
    Check(shared != nullptr && shared == ui::glyph_atlas::SharedGlyphSet() &&
              shared->Faces().size() == 8,
          "one set a process, of the eight faces");
}

// Inter's own advances, read off Inter-Medium.otf and Inter-Bold.otf
// (hmtx, 2048 units an em) at twice the point size; its faces grown as on
// the Mac.
void TestInterAdvances() {
    ui::glyph_atlas::GlyphSet set;
    std::string error;
    if (!set.Build(ui::glyph_atlas::InterFaces(), error)) {
        Check(false, "Inter's faces: " + error);
        return;
    }
    const auto advanceOf = [&](MetalFontFace face, bool bold, double size,
                               const char* text) {
        const auto placed = set.Layout(text, face, bold, size);
        return placed.size() == 1
                   ? set.Cells(placed[0].face)[placed[0].cell].advance
                   : -1.0;
    };
    const auto near = [](double left, double right) {
        return std::abs(left - right) < 1e-6;
    };
    Check(near(advanceOf(MetalFontFace::Mono, false, 10, "0"),
               1322 * 20.0 / 2048) &&
              near(advanceOf(MetalFontFace::Mono, true, 10, "0"),
                   1381 * 20.0 / 2048),
          "« 0 » at 10 points: Inter Medium, then Inter Bold, wider");
    Check(near(advanceOf(MetalFontFace::Sans, false, 11, "W"),
               2054 * 22.0 / 2048) &&
              near(advanceOf(MetalFontFace::Sans, true, 12, "W"),
                   2125 * 24.0 / 2048),
          "« W » at 11 points Medium and 12 points Bold");
    for (const FaceSpec& spec : set.Faces()) {
        const GlyphGrowth& growth = spec.growth;
        Check(spec.fonts.size() == 1 && spec.fonts[0].family == "Inter" &&
                  spec.fonts[0].weight == (spec.bold ? 700 : 500) &&
                  growth.left == ui::glyph_atlas::kSmoothing.left &&
                  growth.right == ui::glyph_atlas::kSmoothing.right &&
                  growth.up == ui::glyph_atlas::kSmoothing.up &&
                  growth.down == ui::glyph_atlas::kSmoothing.down,
              "every face is Inter at its weight, grown as on the Mac");
    }
}

// Faces that cannot be drawn give way to the next ones, as SF missing on a
// Mac gives way to Inter.
void TestFallback() {
    FaceSpec missing = Spec({{"Nowhere Sans", 500, 22.0, ""}});
    std::string report;
    const auto set = ui::glyph_atlas::DrawFirstOf(
        {{missing}, ui::glyph_atlas::InterFaces()}, report);
    Check(set != nullptr && set->Faces().size() == 8 &&
              set->Faces()[0].fonts[0].family == "Inter",
          "the second choice drawn");
    Check(report.find("Nowhere Sans") != std::string::npos,
          "the first one's failure reported: " + report);
    Check(ui::glyph_atlas::DrawFirstOf({{missing}}, report) == nullptr,
          "nothing when no choice can be drawn");
}

}  // namespace

int main() {
    std::string error;
    Check(RegisterPortableFontDirectory(FONT_FIXTURES_DIR, error) &&
              RegisterPortableFontDirectory(
                  std::string(FONT_FIXTURES_DIR) + "/outfit", error),
          "the fixture fonts register: " + error);
    Test("a cell is laid out as the atlas lays out Core Text's",
         TestCellLayout);
    Test("a character the face lacks comes from its cascade", TestCascade);
    Test("a named instance sets the face's axes", TestNamedInstance);
    Test("the eight faces in Inter, off the Mac", TestInterFaces);
    Test("a label laid out as the Metal surfaces lay it", TestLayout);
    Test("one set of glyphs a process", TestSharedSet);
    Test("Inter's advances, weights and growth", TestInterAdvances);
    Test("faces that cannot be drawn give way", TestFallback);
    return failures == 0 ? 0 : 1;
}
