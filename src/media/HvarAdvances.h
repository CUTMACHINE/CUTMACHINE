#pragma once

// TX4 -- the advance of a glyph of a variable font, its HVAR delta kept
// whole. Core Text applies the variation of an advance without rounding (an
// Outfit "a" at 800 is 602.5 units); HarfBuzz and FreeType round it to the
// unit, which moved a line by up to 0.69 px and a break or two. The
// portable measurer gives HarfBuzz these advances instead of its own.

#include <hb.h>

#include <cstdint>
#include <string>
#include <vector>

class HvarAdvances {
public:
    // Reads hhea, hmtx and HVAR. False when the face has no HVAR table, or
    // one this reader does not understand: HarfBuzz's own advances are kept.
    bool Load(hb_face_t* face);

    // In font units, at normalized coordinates (F2Dot14, after avar, as
    // hb_font_get_var_coords_normalized gives them).
    double Advance(hb_codepoint_t glyph, const int* coordinates,
                   unsigned count) const;

private:
    struct Region {
        // Per axis: start, peak, end, in F2Dot14.
        std::vector<int16_t> start;
        std::vector<int16_t> peak;
        std::vector<int16_t> end;
    };
    struct ItemData {
        std::vector<uint16_t> regions;
        // Row-major: one row of deltas per item.
        std::vector<int32_t> deltas;
        size_t item_count = 0;
    };
    struct MapEntry {
        uint16_t outer = 0;
        uint16_t inner = 0;
    };

    double Scalar(const Region& region, const int* coordinates,
                  unsigned count) const;

    std::vector<uint16_t> advances_;
    std::vector<Region> regions_;
    std::vector<ItemData> data_;
    std::vector<MapEntry> map_;
    bool has_map_ = false;
};
