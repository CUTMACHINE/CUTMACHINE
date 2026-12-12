// The characters the Metal surfaces draw (MetalGlyphs.h): Latin-1, and what
// French and the Latin-script names of a film add. The QA of 4 December
// 2026 saw a clip named « l’image » drawn « l?image » on the timeline. That
// the atlas holds a glyph for each of them in every face is the window
// test's to check, on the real atlas. Portable.

#include "MetalGlyphs.h"

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "TestSupport.h"

using namespace ui::metal_glyphs;

int main() {
    Test("the set is ordered, without a repeat, and keeps Latin-1", [] {
        const std::vector<char32_t>& points = AtlasCodePoints();
        Check(std::is_sorted(points.begin(), points.end()) &&
                  std::adjacent_find(points.begin(), points.end()) ==
                      points.end(),
              "increasing, each once");
        bool latin1 = true;
        for (char32_t point = 0x20; point <= 0x7E; ++point)
            latin1 = latin1 && AtlasHolds(point);
        for (char32_t point = 0xA0; point <= 0xFF; ++point)
            latin1 = latin1 && AtlasHolds(point);
        Check(latin1, "every printable character of Latin-1 is still held");
        Check(!AtlasHolds(0x1F) && !AtlasHolds(0x7F) && !AtlasHolds(0x85),
              "no control character");
    });

    Test("French typography and names are held", [] {
        for (const std::string& text :
             {std::string("lisible sur l’image"), std::string("Cœur Œuvre …"),
              std::string("« Oui », dit-elle !"),
              std::string("“Quote” ‘one’ – —"),
              std::string("Łódź, Dvořák, "
                          "Ştefan, Ștefan, Țara"),
              std::string("12 € → ⌘Z")}) {
            Check(AtlasHoldsAll(text), "held: " + text);
        }
        Check(!AtlasHoldsAll("a\U0001F600b") && !AtlasHolds(0x4E2D),
              "an emoji and a CJK character are not");
    });

    Test("UTF-8 is read one character a code point", [] {
        Check(CodePointsOf("l’é") == std::vector<char32_t>{'l', 0x2019, 0xE9},
              "two, three bytes");
        Check(
            CodePointsOf("a\U0001F600") == std::vector<char32_t>{'a', 0x1F600},
            "four bytes are one character");
        Check(CodePointsOf(std::string("a\xC3", 2)) ==
                      std::vector<char32_t>{'a', 0xFFFD} &&
                  CodePointsOf("\xFF\x80") ==
                      std::vector<char32_t>{0xFFFD, 0xFFFD},
              "a cut or stray byte reads as U+FFFD, one a byte");
        Check(CodePointsOf("").empty(), "nothing, nothing");
    });

    if (failures != 0) {
        std::cerr << failures << " metal glyph check(s) failed\n";
        return 1;
    }
    std::cout << "all metal glyph tests passed\n";
    return 0;
}
