#include "MetalGlyphs.h"

#include <algorithm>

namespace ui::metal_glyphs {

namespace {

void AddRange(std::vector<char32_t>& points, char32_t first, char32_t last) {
    for (char32_t point = first; point <= last; ++point)
        points.push_back(point);
}

std::vector<char32_t> BuildCodePoints() {
    std::vector<char32_t> points;
    // Basic Latin and Latin-1, printable: what the atlas always held.
    AddRange(points, 0x20, 0x7E);
    AddRange(points, 0xA0, 0xFF);
    // Latin Extended-A: œ Œ, and the Polish, Czech, Turkish, Hungarian...
    // letters of names.
    AddRange(points, 0x100, 0x17F);
    // Romanian's comma letters (Ș ș Ț ț).
    AddRange(points, 0x218, 0x21B);
    // General punctuation: thin and hair spaces, hyphens and dashes,
    // quotes (’ above all), daggers, bullet, ellipsis, French's narrow
    // no-break space, per mille, single guillemets.
    AddRange(points, 0x2009, 0x200A);
    AddRange(points, 0x2010, 0x2015);
    AddRange(points, 0x2018, 0x201E);
    AddRange(points, 0x2020, 0x2022);
    points.push_back(0x2026);
    points.push_back(0x202F);
    points.push_back(0x2030);
    AddRange(points, 0x2039, 0x203A);
    points.push_back(0x20AC);          // €
    points.push_back(0x2122);          // ™
    AddRange(points, 0x2190, 0x2193);  // ← ↑ → ↓
    points.push_back(0x21E7);          // ⇧
    points.push_back(0x2212);          // −
    points.push_back(0x2318);          // ⌘
    points.push_back(0x2325);          // ⌥
    points.push_back(0x25B8);          // ▸
    points.push_back(0x2713);          // ✓
    return points;
}

}  // namespace

const std::vector<char32_t>& AtlasCodePoints() {
    static const std::vector<char32_t> points = BuildCodePoints();
    return points;
}

bool AtlasHolds(char32_t codePoint) {
    const std::vector<char32_t>& points = AtlasCodePoints();
    return std::binary_search(points.begin(), points.end(), codePoint);
}

std::vector<char32_t> CodePointsOf(const std::string& text) {
    std::vector<char32_t> points;
    size_t index = 0;
    while (index < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[index]);
        size_t length = 0;
        char32_t point = 0;
        if (lead < 0x80) {
            length = 1;
            point = lead;
        } else if ((lead & 0xE0) == 0xC0) {
            length = 2;
            point = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            point = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            point = lead & 0x07;
        }
        bool valid = length != 0 && index + length <= text.size();
        for (size_t next = 1; valid && next < length; ++next) {
            const unsigned char byte =
                static_cast<unsigned char>(text[index + next]);
            valid = (byte & 0xC0) == 0x80;
            point = (point << 6) | (byte & 0x3F);
        }
        if (!valid) {
            points.push_back(0xFFFD);
            ++index;
            continue;
        }
        points.push_back(point);
        index += length;
    }
    return points;
}

bool AtlasHoldsAll(const std::string& text) {
    const std::vector<char32_t> points = CodePointsOf(text);
    return std::all_of(points.begin(), points.end(), AtlasHolds);
}

}  // namespace ui::metal_glyphs
