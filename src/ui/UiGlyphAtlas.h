#pragma once

// TEXTE-UI-2026-12 TU1 -- the glyphs of the interface's Metal atlas, drawn
// without Core Text: each character the atlas holds (MetalGlyphs.h), in each
// face the timeline and the monitor draw, as a cell of coverage and an
// advance. A cell is laid out as MetalUiAtlas.mm laid out Core Text's until
// TU2:
//
// - the atlas draws at twice the point size, in pixels;
// - a padding of two pixels all round; the base face's ascent, descent and
//   leading, rounded up, for the height; the advance, rounded up and at
//   least one pixel, for the width;
// - the glyph's pen at the left padding, on a baseline the base face's
//   descent above the bottom padding, rows from the top;
// - a character the base face lacks is drawn by the first face of its
//   cascade that has it, at its own advance, on the same baseline; one no
//   face has is left out, and the atlas draws « ? » in its place.
//
// The faces are Core Text's on the Mac: SF and SF Mono at their named
// instances, the optical size on the size, and the faces Core Text's cascade
// picks for the characters they lack (measured in TU1). Two rules of Core
// Graphics, measured in TU1, place and weigh the glyph:
//
// - the glyph's origin falls to the whole pixel below it (y up): the
//   baseline is the padding and the descent, rounded down;
// - the atlas's context smooths fonts, which grows white glyphs on black by
//   0.3 pixel on either side and 0.6 pixel upwards, none downwards, the same
//   from 20 to 64 pixels. The rectangle sweep reproduces it to 32 dB for SF
//   Mono and 38 for SF; the layout, not the grey, is held identical
//   (DEC79).

#include "PortableTextMeasurer.h"
#include "RenderData.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui::glyph_atlas {

inline constexpr double kScale = 2.0;
inline constexpr size_t kPadding = 2;
// How Core Graphics grows a glyph it smooths, white on black.
inline constexpr GlyphGrowth kSmoothing{0.3, 0.3, 0.6, 0.0};

// One face of the atlas: the face and size the interface names, and the
// fonts that draw it, base face first, at the atlas's scale.
struct FaceSpec {
    MetalFontFace face = MetalFontFace::Mono;
    bool bold = false;
    int point_size = 11;
    std::vector<PortableFaceRequest> fonts;
    // How each glyph's outline is grown before it is filled.
    GlyphGrowth growth;
};

struct Cell {
    char32_t character = 0;
    size_t width = 0;
    size_t height = 0;
    // In pixels at the atlas's scale, unrounded.
    double advance = 0.0;
    // Which of FaceSpec::fonts drew it.
    size_t font = 0;
    // width * height levels of coverage, rows from the top.
    std::vector<uint8_t> coverage;
};

// The eight faces the interface draws, with Core Text's fonts on the Mac.
std::vector<FaceSpec> MacFaces();

// The cells of `characters` in `spec`, in their order; a character no font
// covers has no cell. False with the reason when the base face cannot be
// loaded; a font of the cascade that is not there is passed over.
bool DrawCells(PortableTextMeasurer& measurer, const FaceSpec& spec,
               const std::vector<char32_t>& characters,
               std::vector<Cell>& cells, std::string& error);

// TEXTE-UI-2026-12 TU2 -- the faces off the Mac, where neither SF nor its
// cascade is: Inter, which the engine carries, for both faces (DEC79), at
// Medium and Bold, grown as on the Mac so that the atlas is drawn the same
// everywhere but for its fonts. Inter has neither ŉ nor ▸, which draw « ? »
// there.
std::vector<FaceSpec> InterFaces();

// The faces of this system: MacFaces() on the Mac, InterFaces() elsewhere.
std::vector<FaceSpec> SystemFaces();

// One character of a label as the atlas lays it out: which face's cell,
// and its pen from the label's start, in points.
struct PlacedGlyph {
    size_t face = 0;
    size_t cell = 0;
    double x = 0.0;
};

// Every face's cells, drawn once, and the layout of a label in them.
class GlyphSet {
public:
    // Draws the atlas's characters (MetalGlyphs.h, the soft hyphen aside)
    // in each of `faces`, one thread a face, each with its own measurer.
    // False with the reason when a face's base font is missing.
    bool Build(const std::vector<FaceSpec>& faces, std::string& error);

    const std::vector<FaceSpec>& Faces() const { return faces_; }
    const std::vector<Cell>& Cells(size_t face) const { return cells_[face]; }

    // UTF-8 `text` in `face`, `bold`, `pointSize` rounded to a whole point,
    // as the Metal surfaces lay a label out:
    // - glyph after glyph, at each one's advance, without kerning;
    // - a soft hyphen draws nothing: these labels never break;
    // - a character the face has no cell for, or a malformed byte, draws
    //   one « ? »;
    // - the label stops before the first glyph that would end past
    //   `maxWidth` points, when it is above 0.
    // Empty when the set has no such face.
    std::vector<PlacedGlyph> Layout(const std::string& text, MetalFontFace face,
                                    bool bold, double pointSize,
                                    double maxWidth = 0.0) const;
    // TU3 -- the width of `text` laid out whole, in points: the sum of its
    // glyphs' advances, what the atlas draws it over.
    double Width(const std::string& text, MetalFontFace face, bool bold,
                 double pointSize) const;

private:
    std::vector<FaceSpec> faces_;
    std::vector<std::vector<Cell>> cells_;
    // Face by face, a character's cell.
    std::vector<std::unordered_map<char32_t, size_t>> index_;
};

// The first of `choices` whose faces can all be drawn, and in `report` why
// each one before it could not; null when none can.
std::unique_ptr<GlyphSet> DrawFirstOf(
    const std::vector<std::vector<FaceSpec>>& choices, std::string& report);

// The set of SystemFaces(), drawn on first use, once a process, for every
// surface that draws the interface's text; InterFaces() when those cannot
// be drawn (SF not found on a Mac), rather than no text, with the reason
// written to standard error. Null when neither can be drawn.
const GlyphSet* SharedGlyphSet();

// TEXTE-UI-2026-12 TU3 -- the one measure of the interface's labels (the
// ruler, a marker's note, a clip's badges): their width in the shared set,
// in points, as the atlas will draw them. 0 when no set could be drawn,
// or the face and size are not one of the atlas's eight (Layout draws
// nothing there), and for no text.
double LabelWidth(const std::string& text, MetalFontFace face, bool bold,
                  double pointSize);

}  // namespace ui::glyph_atlas
