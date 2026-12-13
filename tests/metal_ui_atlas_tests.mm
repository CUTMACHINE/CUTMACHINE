// TEXTE-UI-2026-12 TU2 -- the Metal atlas of the timeline and the monitors
// (MetalUiAtlas.mm), built as the app builds it, on the shared glyph set
// (UiGlyphAtlas.h), and asked for labels: every character of the set has a
// glyph of its own in every face, « l’image » keeps its apostrophe, an emoji
// is one « ? », quads stand at the set's advances and stop at a label's
// width. Needs a Metal device, not a window; skipped (77) without one. The
// window test checks the same in the app.

#import <Metal/Metal.h>

#include "MetalGlyphs.h"
#include "MetalUiAtlas.h"
#include "TestSupport.h"
#include "UiGlyphAtlas.h"

#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr char32_t kSoftHyphen = 0x00AD;

std::string Utf8(char32_t point) {
    std::string out;
    if (point < 0x80) {
        out += static_cast<char>(point);
    } else if (point < 0x800) {
        out += static_cast<char>(0xC0 | (point >> 6));
        out += static_cast<char>(0x80 | (point & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (point >> 12));
        out += static_cast<char>(0x80 | ((point >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (point & 0x3F));
    }
    return out;
}

std::vector<MetalAtlasQuad> Quads(const MetalUiAtlas& atlas,
                                  const std::string& text, MetalFontFace face,
                                  bool bold, double size,
                                  double maxWidth = 0.0) {
    MetalText label;
    label.text = text;
    label.x = 10.0;
    label.y = 20.0;
    label.face = face;
    label.bold = bold;
    label.point_size = size;
    label.max_width = maxWidth;
    std::vector<MetalAtlasQuad> quads;
    atlas.AppendTextQuads(label, quads);
    return quads;
}

std::pair<float, float> Where(const MetalAtlasQuad& quad) {
    return {quad.u0, quad.v0};
}

void TestAtlas(const MetalUiAtlas& atlas) {
    const ui::glyph_atlas::GlyphSet* set = ui::glyph_atlas::SharedGlyphSet();
    Check(set != nullptr, "the shared set is drawn");
    if (set == nullptr) return;
    for (const ui::glyph_atlas::FaceSpec& spec : set->Faces()) {
        const std::string name =
            std::string(spec.face == MetalFontFace::Mono ? "mono " : "sans ") +
            (spec.bold ? "bold " : "") + std::to_string(spec.point_size);
        std::set<std::pair<float, float>> places;
        size_t characters = 0;
        bool single = true;
        for (const char32_t point : ui::metal_glyphs::AtlasCodePoints()) {
            if (point == kSoftHyphen) continue;
            const auto quads = Quads(atlas, Utf8(point), spec.face, spec.bold,
                                     spec.point_size);
            single = single && quads.size() == 1;
            if (quads.size() == 1) places.insert(Where(quads[0]));
            ++characters;
        }
        Check(single, name + ": every character is one quad");
        Check(places.size() == characters,
              name + ": every character has a glyph of its own (" +
                  std::to_string(places.size()) + " places for " +
                  std::to_string(characters) + " characters)");
    }
    const auto question = Quads(atlas, "?", MetalFontFace::Sans, false, 11.0);
    const auto image =
        Quads(atlas, "l\xE2\x80\x99image", MetalFontFace::Sans, false, 11.0);
    Check(image.size() == 7 && question.size() == 1 &&
              Where(image[1]) != Where(question[0]),
          "« l’image » keeps its apostrophe");
    const auto emoji = Quads(atlas,
                             "a\xF0\x9F\x98\x80"
                             "b",
                             MetalFontFace::Sans, false, 11.0);
    Check(emoji.size() == 3 && Where(emoji[1]) == Where(question[0]),
          "an emoji is one « ? »");
    // Where the quads stand: at the label's origin, then at the set's
    // advances, each as large as its cell.
    const auto placed = set->Layout("Wave", MetalFontFace::Sans, true, 12.0);
    const auto quads = Quads(atlas, "Wave", MetalFontFace::Sans, true, 12.0);
    bool standing = placed.size() == 4 && quads.size() == 4;
    for (size_t index = 0; standing && index < quads.size(); ++index) {
        const ui::glyph_atlas::Cell& cell =
            set->Cells(placed[index].face)[placed[index].cell];
        standing = std::abs(quads[index].x - (10.0 + placed[index].x)) < 1e-9 &&
                   quads[index].y == 20.0 &&
                   std::abs(quads[index].width -
                            cell.width / ui::glyph_atlas::kScale) < 1e-9 &&
                   std::abs(quads[index].height -
                            cell.height / ui::glyph_atlas::kScale) < 1e-9;
    }
    Check(standing, "each quad at its pen, as large as its cell");
    double whole = 0.0;
    for (const auto& glyph : placed)
        whole += set->Cells(glyph.face)[glyph.cell].advance /
                 ui::glyph_atlas::kScale;
    Check(Quads(atlas, "Wave", MetalFontFace::Sans, true, 12.0, whole - 0.01)
                  .size() == 3,
          "a label stops before the glyph that would pass its width");
}

}  // namespace

int main() {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (device == nil) {
            std::printf("SKIP: no Metal device\n");
            return 77;
        }
        MetalUiAtlas atlas;
        const bool built = atlas.Initialize(device);
        Check(built && atlas.texture() != nil &&
                  atlas.texture().pixelFormat == MTLPixelFormatR8Unorm,
              "the atlas builds its texture");
        if (built) Test("labels in the Metal atlas", [&] { TestAtlas(atlas); });
    }
    return failures == 0 ? 0 : 1;
}
