// TEXTE-UI-2026-12 TU1 -- the interface's glyph atlas drawn without Core
// Text (UiGlyphAtlas.h) against the cells Core Text draws for it, character
// by character in each of the eight faces. The Core Text side is the
// atlas's own way of drawing a cell (MetalUiAtlas.mm): the system font at
// twice the point size, the base face's ascent, descent and leading for the
// height, a glyph the face lacks from Core Text's cascade, drawn on the base
// face's baseline into an 8-bit grey context. Mac only.
//
// The layout is held identical: the same cells, the same advances to a
// thousandth of a pixel, the same cell sizes, the same face for each
// character (a fallback's by its PostScript name: Menlo Bold and Menlo
// Regular have the same advances). The grey is held close (DEC79): Core Text's
// outlines without font smoothing against the portable outlines, then its
// smoothed glyphs, the atlas's own, against the portable outlines grown by
// kSmoothing. The bounds stand about a decibel and a half below the worst face
// TU1 measured on macOS 26.
//
// With UI_GLYPH_ATLAS_DUMP set to a directory, each face is written there as
// a sheet (Core Text, portable, difference), PGM at 4x: <face>.pgm smoothed,
// <face>-outline.pgm not.
//
// The widths the timeline measured with AppKit until TU3 (sizeWithAttributes),
// against the sum of the atlas's advances (TU1, for TU3): a timecode of the
// ruler, the same to a thousandth of a point; a marker's note, measured
// wider than the atlas draws it.

#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>

#include "MetalGlyphs.h"
#include "PortableTextMeasurer.h"
#include "TestSupport.h"
#include "UiGlyphAtlas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

using ui::glyph_atlas::Cell;
using ui::glyph_atlas::FaceSpec;
using ui::glyph_atlas::kPadding;
using ui::glyph_atlas::kScale;

constexpr char32_t kSoftHyphen = 0x00AD;

NSFont* AtlasFont(MetalFontFace face, bool bold, CGFloat pointSize) {
    const NSFontWeight weight = bold ? NSFontWeightBold : NSFontWeightMedium;
    if (face == MetalFontFace::Mono)
        return [NSFont monospacedSystemFontOfSize:pointSize weight:weight];
    return [NSFont systemFontOfSize:pointSize weight:weight];
}

struct ReferenceCell {
    Cell cell;
    // The PostScript name of the face Core Text's cascade drew it with;
    // empty for the base face.
    std::string fallback;
};

// One face's cells as MetalUiAtlas.mm draws them with Core Text, in a
// context left as it leaves it; `smooth` false turns font smoothing off.
std::map<char32_t, ReferenceCell> CoreTextCells(const FaceSpec& spec,
                                                bool smooth) {
    std::map<char32_t, ReferenceCell> cells;
    NSFont* nsFont = AtlasFont(spec.face, spec.bold, spec.point_size * kScale);
    CTFontRef font = (__bridge CTFontRef)nsFont;
    const size_t height = static_cast<size_t>(std::ceil(
                              CTFontGetAscent(font) + CTFontGetDescent(font) +
                              CTFontGetLeading(font))) +
                          kPadding * 2;
    for (const char32_t point : ui::metal_glyphs::AtlasCodePoints()) {
        if (point == kSoftHyphen) continue;
        UniChar character = static_cast<UniChar>(point);
        CGGlyph glyph = 0;
        CTFontRef drawing = font;
        CTFontRef fallback = nullptr;
        if (!CTFontGetGlyphsForCharacters(font, &character, &glyph, 1) ||
            glyph == 0) {
            CFStringRef single =
                CFStringCreateWithCharacters(nullptr, &character, 1);
            fallback = CTFontCreateForString(font, single, CFRangeMake(0, 1));
            CFRelease(single);
            if (!fallback ||
                !CTFontGetGlyphsForCharacters(fallback, &character, &glyph,
                                              1) ||
                glyph == 0) {
                if (fallback) CFRelease(fallback);
                continue;
            }
            drawing = fallback;
        }
        CGSize advance = {};
        CTFontGetAdvancesForGlyphs(drawing, kCTFontOrientationHorizontal,
                                   &glyph, &advance, 1);
        ReferenceCell reference;
        reference.cell.character = point;
        reference.cell.advance = advance.width;
        reference.cell.width =
            static_cast<size_t>(std::ceil(std::max(1.0, advance.width))) +
            kPadding * 2;
        reference.cell.height = height;
        reference.cell.coverage.assign(
            reference.cell.width * reference.cell.height, 0);
        if (fallback) {
            NSString* name =
                (__bridge_transfer NSString*)CTFontCopyPostScriptName(fallback);
            reference.fallback = name.UTF8String;
        }
        CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
        CGContextRef context = CGBitmapContextCreate(
            reference.cell.coverage.data(), reference.cell.width,
            reference.cell.height, 8, reference.cell.width, gray,
            kCGImageAlphaNone);
        CGColorSpaceRelease(gray);
        CGContextSetShouldAntialias(context, true);
        if (!smooth) CGContextSetShouldSmoothFonts(context, false);
        CGContextSetGrayFillColor(context, 1.0, 1.0);
        CGContextSetTextDrawingMode(context, kCGTextFill);
        CGContextSetTextMatrix(context, CGAffineTransformIdentity);
        const CGPoint position{
            static_cast<CGFloat>(kPadding),
            static_cast<CGFloat>(kPadding) + CTFontGetDescent(font)};
        CTFontDrawGlyphs(drawing, &glyph, &position, 1, context);
        CGContextRelease(context);
        if (fallback) CFRelease(fallback);
        cells[point] = std::move(reference);
    }
    return cells;
}

std::string FaceName(const FaceSpec& spec) {
    return std::string(spec.face == MetalFontFace::Mono ? "mono" : "sans") +
           (spec.bold ? "-bold-" : "-medium-") +
           std::to_string(spec.point_size);
}

std::string Code(char32_t point) {
    char text[16];
    std::snprintf(text, sizeof(text), "U+%04X", static_cast<unsigned>(point));
    return text;
}

// Three rows of cells side by side, at 4x: Core Text, portable, and their
// difference (grey 128 is equal).
void DumpSheet(const std::string& directory, const std::string& sheetName,
               const std::vector<std::pair<const Cell*, const Cell*>>& pairs) {
    constexpr size_t kZoom = 4;
    constexpr size_t kPerRow = 32;
    size_t cellWidth = 0;
    size_t cellHeight = 0;
    for (const auto& [reference, portable] : pairs) {
        cellWidth = std::max({cellWidth, reference->width, portable->width});
        cellHeight =
            std::max({cellHeight, reference->height, portable->height});
    }
    const size_t rows = (pairs.size() + kPerRow - 1) / kPerRow;
    const size_t width = kPerRow * (cellWidth + 1) * kZoom;
    const size_t height = rows * 3 * (cellHeight + 1) * kZoom;
    std::vector<uint8_t> sheet(width * height, 40);
    const auto put = [&](size_t column, size_t row, size_t band,
                         const Cell& cell, const Cell* other) {
        for (size_t y = 0; y < cellHeight; ++y) {
            for (size_t x = 0; x < cellWidth; ++x) {
                const auto level = [&](const Cell& from) -> int {
                    return x < from.width && y < from.height
                               ? from.coverage[y * from.width + x]
                               : 0;
                };
                const int value =
                    other
                        ? std::clamp(128 + level(cell) - level(*other), 0, 255)
                        : level(cell);
                for (size_t dy = 0; dy < kZoom; ++dy) {
                    for (size_t dx = 0; dx < kZoom; ++dx) {
                        const size_t sx =
                            (column * (cellWidth + 1) + x) * kZoom + dx;
                        const size_t sy =
                            ((row * 3 + band) * (cellHeight + 1) + y) * kZoom +
                            dy;
                        sheet[sy * width + sx] = static_cast<uint8_t>(value);
                    }
                }
            }
        }
    };
    for (size_t index = 0; index < pairs.size(); ++index) {
        const size_t column = index % kPerRow;
        const size_t row = index / kPerRow;
        put(column, row, 0, *pairs[index].first, nullptr);
        put(column, row, 1, *pairs[index].second, nullptr);
        put(column, row, 2, *pairs[index].second, pairs[index].first);
    }
    std::ofstream out(directory + "/" + sheetName + ".pgm", std::ios::binary);
    out << "P5\n" << width << ' ' << height << "\n255\n";
    out.write(reinterpret_cast<const char*>(sheet.data()),
              static_cast<std::streamsize>(sheet.size()));
}

struct Comparison {
    size_t cells = 0;
    double worstAdvance = 0.0;
    char32_t worstAdvanceAt = 0;
    size_t sizeMismatches = 0;
    size_t faceMismatches = 0;
    int p99 = 0;
    int worstPixel = 0;
    char32_t worstPixelAt = 0;
    double psnr = 99.0;
};

// The portable cells of a face against Core Text's.
Comparison Compare(PortableTextMeasurer& measurer, const std::string& name,
                   const FaceSpec& spec, const std::vector<Cell>& cells,
                   const std::map<char32_t, ReferenceCell>& reference,
                   const char* dump, const std::string& sheet) {
    Comparison result;
    result.cells = cells.size();
    Check(cells.size() == reference.size(),
          name + ": as many cells as Core Text draws (" +
              std::to_string(cells.size()) + " and " +
              std::to_string(reference.size()) + ")");
    std::vector<int> differences;
    double squared = 0.0;
    std::vector<std::pair<const Cell*, const Cell*>> pairs;
    // The PostScript name of each fallback the portable side loads.
    std::vector<std::string> fallbacks(spec.fonts.size());
    for (size_t font = 1; font < spec.fonts.size(); ++font) {
        MotionError missing;
        measurer.FacePostScriptName(spec.fonts[font], fallbacks[font], missing);
    }
    for (const Cell& cell : cells) {
        const auto found = reference.find(cell.character);
        Check(found != reference.end(),
              name + ": " + Code(cell.character) + " drawn by Core Text too");
        if (found == reference.end()) continue;
        const Cell& expected = found->second.cell;
        const std::string face = fallbacks[cell.font];
        if (face != found->second.fallback) {
            ++result.faceMismatches;
            std::fprintf(stderr, "%s %s: from '%s', Core Text '%s'\n",
                         name.c_str(), Code(cell.character).c_str(),
                         face.c_str(), found->second.fallback.c_str());
        }
        const double advance = std::abs(cell.advance - expected.advance);
        if (advance > result.worstAdvance) {
            result.worstAdvance = advance;
            result.worstAdvanceAt = cell.character;
        }
        if (cell.width != expected.width || cell.height != expected.height) {
            ++result.sizeMismatches;
            std::fprintf(stderr, "%s %s: cell %zux%zu, Core Text %zux%zu\n",
                         name.c_str(), Code(cell.character).c_str(), cell.width,
                         cell.height, expected.width, expected.height);
            continue;
        }
        pairs.emplace_back(&expected, &cell);
        for (size_t index = 0; index < cell.coverage.size(); ++index) {
            const int difference =
                std::abs(static_cast<int>(cell.coverage[index]) -
                         static_cast<int>(expected.coverage[index]));
            differences.push_back(difference);
            squared += static_cast<double>(difference) * difference;
            if (difference > result.worstPixel) {
                result.worstPixel = difference;
                result.worstPixelAt = cell.character;
            }
        }
    }
    std::sort(differences.begin(), differences.end());
    if (!differences.empty()) {
        result.p99 = differences[differences.size() * 99 / 100];
        const double mse = squared / differences.size();
        if (mse > 0.0) result.psnr = 10.0 * std::log10(255.0 * 255.0 / mse);
    }
    std::printf("%-22s %3zu cells, advance off by %.4f px at most (%s), "
                "%zu sizes and %zu faces differ, pixels p99 %d, worst %d (%s), "
                "PSNR %.1f dB\n",
                sheet.c_str(), result.cells, result.worstAdvance,
                Code(result.worstAdvanceAt).c_str(), result.sizeMismatches,
                result.faceMismatches, result.p99, result.worstPixel,
                Code(result.worstPixelAt).c_str(), result.psnr);
    if (dump != nullptr) DumpSheet(dump, sheet, pairs);
    return result;
}

std::vector<char32_t> Characters() {
    std::vector<char32_t> characters;
    for (const char32_t point : ui::metal_glyphs::AtlasCodePoints())
        if (point != kSoftHyphen) characters.push_back(point);
    return characters;
}

// The layout, and the smoothed grey: the atlas as it will be drawn.
void TestFaces() {
    PortableTextMeasurer measurer;
    const char* dump = std::getenv("UI_GLYPH_ATLAS_DUMP");
    const std::vector<char32_t> characters = Characters();
    for (const FaceSpec& spec : ui::glyph_atlas::MacFaces()) {
        const std::string name = FaceName(spec);
        std::vector<Cell> cells;
        std::string error;
        Check(ui::glyph_atlas::DrawCells(measurer, spec, characters, cells,
                                         error),
              name + ": the portable atlas draws the face: " + error);
        const Comparison result = Compare(
            measurer, name, spec, cells, CoreTextCells(spec, true), dump, name);
        Check(result.worstAdvance <= 0.001,
              name + ": every advance is Core Text's to 0.001 px");
        Check(result.sizeMismatches == 0,
              name + ": every cell is Core Text's size");
        Check(result.faceMismatches == 0,
              name + ": every character comes from Core Text's face");
        const double bound = spec.face == MetalFontFace::Mono ? 30.5 : 36.0;
        Check(result.psnr >= bound, name + ": smoothed glyphs within " +
                                        std::to_string(bound) +
                                        " dB of Core Text's");
    }
}

// The outlines and their placement, without font smoothing.
void TestOutlines() {
    PortableTextMeasurer measurer;
    const char* dump = std::getenv("UI_GLYPH_ATLAS_DUMP");
    const std::vector<char32_t> characters = Characters();
    for (FaceSpec spec : ui::glyph_atlas::MacFaces()) {
        const std::string name = FaceName(spec);
        spec.growth = {};
        std::vector<Cell> cells;
        std::string error;
        Check(ui::glyph_atlas::DrawCells(measurer, spec, characters, cells,
                                         error),
              name + ": the portable atlas draws the face: " + error);
        const Comparison result =
            Compare(measurer, name, spec, cells, CoreTextCells(spec, false),
                    dump, name + "-outline");
        Check(result.psnr >= 38.5 && result.p99 <= 4,
              name + ": outlines within 38.5 dB and p99 4 of Core Text's");
    }
}

// What AppKit measures a label at, against the sum of the atlas's advances,
// in points.
void TestWidths() {
    PortableTextMeasurer measurer;
    const auto atlasWidth = [&](MetalFontFace face, bool bold, int size,
                                NSString* text) {
        for (const FaceSpec& spec : ui::glyph_atlas::MacFaces()) {
            if (spec.face != face || spec.bold != bold ||
                spec.point_size != size)
                continue;
            std::vector<char32_t> characters;
            for (NSUInteger index = 0; index < text.length; ++index)
                characters.push_back([text characterAtIndex:index]);
            std::vector<Cell> cells;
            std::string error;
            ui::glyph_atlas::DrawCells(measurer, spec, characters, cells,
                                       error);
            double width = 0.0;
            for (const Cell& cell : cells) width += cell.advance / kScale;
            return width;
        }
        return -1.0;
    };
    // The ruler, as rulerLabelWidth (main.mm) measured it until TU3.
    NSFont* ruler = [NSFont monospacedSystemFontOfSize:10
                                                weight:NSFontWeightBold];
    for (NSString* timecode in @[ @"00:00:12:05", @"01:23:45:12" ]) {
        const double appKit =
            [timecode sizeWithAttributes:@{NSFontAttributeName : ruler}].width;
        const double atlas =
            atlasWidth(MetalFontFace::Mono, true, 10, timecode);
        std::printf("ruler %-36s AppKit %8.3f  atlas %8.3f\n",
                    timecode.UTF8String, appKit, atlas);
        Check(std::abs(appKit - atlas) <= 0.001,
              std::string("a timecode measures what the atlas draws: ") +
                  timecode.UTF8String);
    }
    // A marker's note, as markerNoteWidth (main.mm) measured it until TU3.
    NSFont* note = [NSFont systemFontOfSize:11 weight:NSFontWeightMedium];
    for (NSString* text in
         @[ @"Plan de coupe", @"Respiration ici, garder le silence" ]) {
        const double appKit =
            [text sizeWithAttributes:@{NSFontAttributeName : note}].width;
        const double atlas = atlasWidth(MetalFontFace::Sans, false, 11, text);
        std::printf("note  %-36s AppKit %8.3f  atlas %8.3f  (%+.1f %%)\n",
                    text.UTF8String, appKit, atlas,
                    100.0 * (atlas - appKit) / appKit);
        Check(
            atlas > 0.0 && atlas < appKit,
            std::string("AppKit measured a note, its box until TU3, wider than "
                        "the atlas draws it: ") +
                text.UTF8String);
    }
}

}  // namespace

int main() {
    @autoreleasepool {
        Test("the portable atlas lays the faces out as Core Text", TestFaces);
        Test("the portable atlas's outlines are Core Text's", TestOutlines);
        Test("the widths AppKit measures against the atlas's", TestWidths);
    }
    return failures == 0 ? 0 : 1;
}
