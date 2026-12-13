#pragma once

// The characters the Metal surfaces (timeline, monitors' overlays, Trim
// Monitor) can draw: the glyphs the atlas draws once a process
// (UiGlyphAtlas.h). Latin-1 alone drew a clip named « l’image » as « l?image »
// (QA of 4 December 2026, capture 12-inspector-curves): the typographic
// apostrophe, œ, the ellipsis and French's narrow no-break space are not in it.
// The set adds what French and the Latin-script names of a film's credits need:
// Latin Extended-A, Romanian's comma letters, the quotes, dashes and spaces
// of general punctuation, the euro, a few arrows and the Mac's modifier
// keys. The atlas (UiGlyphAtlas.h) draws the few the system faces lack from
// the faces Core Text's cascade would pick (Menlo for SF Mono, Helvetica
// Neue for SF), and the soft hyphen as nothing. A character outside the set
// is drawn as one « ? ».

#include <cstddef>
#include <string>
#include <vector>

namespace ui::metal_glyphs {

// Every code point the atlas holds, in increasing order.
const std::vector<char32_t>& AtlasCodePoints();

// Whether the atlas holds `codePoint`.
bool AtlasHolds(char32_t codePoint);

// The code points of UTF-8 `text`, one per character the atlas lays out; a
// malformed byte is read as U+FFFD.
std::vector<char32_t> CodePointsOf(const std::string& text);

// Whether every character of UTF-8 `text` is in the atlas.
bool AtlasHoldsAll(const std::string& text);

}  // namespace ui::metal_glyphs
