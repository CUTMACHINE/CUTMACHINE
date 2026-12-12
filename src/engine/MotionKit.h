#pragma once

// ST3 -- charter data and its allowed colours/fonts belong below the
// template library and the delivery checks that both read them.

#include "Json.h"

#include <cstdint>
#include <string>
#include <vector>

// MB4 -- docs/roadmap/MOTION-BIBLIOTHEQUE-2026-10.md. A client's charter as
// data: values for the props the pieces share by name, applied to a
// neutral piece when it is added. The shipped pieces stay neutral; a kit
// lives in the machine's library (kits/<name>.json), never in the
// repository, and a project keeps the values it was given, not the kit.
inline constexpr char kMotionKitFormat[] = "motion-kit.v1";

// The props a kit can set: the names every piece that has one of these
// gives it, with the type its prop declares.
struct MotionKitRole {
    const char* name;
    // "color" or "text", as a prop declares its type.
    const char* type;
    const char* meaning;
};

// accent, texte, fond (colors), police (text, bound to fontFamily).
const std::vector<MotionKitRole>& MotionKitRoles();

// DEC6 -- docs/roadmap/MOTION-BIBLIOTHEQUE-2026-10.md (MB4, decided on 23
// October 2026). The kit grows into a brand's charter: one file per brand,
// in the same kits/ folder and the same base, that covers the motion (its
// props, as motion-kit.v1 does), the captions (a caption style, per format
// when the sizes differ) and every colour and font the brand allows, so
// that an export can be checked against it (TimelineCheck.h, `charter`).
// A new format rather than new fields in motion-kit.v1: a binary that
// predates DEC6 refuses the file instead of applying half of it and never
// checking the rest. A motion-kit.v1 file still reads, as a charter of its
// props alone.
inline constexpr char kBrandKitFormat[] = "brand-kit.v1";

struct MotionKitInfo {
    std::string name;
    std::string description;
    // The graphic principle, in sentences, for whoever adapts the piece:
    // what no value says (a bar under every title, never a gradient...).
    std::string principle;
    // Role name to value, roles of MotionKitRoles only. Optional in a
    // brand-kit.v1 file (a charter may cover only the captions).
    mcp_json::Value props;
    std::string path;
    // MB10 -- its version in the personal base; 0 when read from a file.
    int64_t version = 0;
    // DEC6 -- kMotionKitFormat or kBrandKitFormat, as the file says.
    std::string format;
    // DEC6 -- the colours the brand allows beyond those its props and its
    // captions name, each "#rrggbb" as the file writes it.
    std::vector<std::string> palette;
    // DEC6 -- the font families the brand allows beyond props.police and
    // the captions' font_family.
    std::vector<std::string> fonts;
    // DEC6 -- the caption style, as add_caption_style takes its settings
    // (font_family, font_size, font_weight, color, position, outline_width,
    // outline_color, shadow_offset, shadow_color, background_color,
    // background_padding, vertical_position), plus `formats`: by name, a
    // width, a height and the settings that differ at that size. Null when
    // the charter says nothing of captions.
    mcp_json::Value captions;
    // DEC6 -- where the values come from (the charter's PDF and its page, a
    // delivered film), in sentences: a charter whose values cannot be traced
    // is a guess.
    std::vector<std::string> sources;
    // M5b -- docs/roadmap/MOTION-2026-09.md. By piece name, the values the
    // charter gives that piece's own props, beyond the shared roles: the
    // second line of `nom` in colour on white, the brand's logo file for
    // `logo` (the author, 6 November 2026). The shipped piece stays neutral;
    // the charter says how this brand wears it. Null when the charter names
    // none. Each value is checked against the prop it names when the piece
    // is added (ApplyMotionKit): only then are its props known.
    mcp_json::Value pieces;
    // M5b -- by piece name, why the charter does not offer that piece, in
    // the words of whoever decided it (the author on a brand's charter, 6
    // November 2026: `carton` "pas besoin", `maillage` withdrawn). Adding
    // the piece with this charter is refused with the reason; without the
    // charter, it is added knowingly. Null when the charter withdraws none.
    mcp_json::Value withdrawn;
};

// DEC6 -- every colour the charter allows, as "#rrggbb" in lower case, in
// first-seen order: its colour props, its palette, its captions' colours
// (base and formats), and (M5b) every value of `pieces` that reads as a
// colour. Alpha is not a colour: "#000000@0.5" allows #000000.
//
// DEC62/CH2 -- a value of `pieces.<p>.formats.<f>` that reads as a colour
// counts as well, where the file has its `formats`.
std::vector<std::string> MotionKitColors(const MotionKitInfo& kit);

// DEC6 -- every font family the charter allows, in first-seen order: its
// `police` prop, its fonts, its captions' font_family (base and formats),
// and (M5b) the `police` of each piece in `pieces`.
//
// DEC62/CH2 -- and the `police` of each `pieces.<p>.formats.<f>`.
std::vector<std::string> MotionKitFonts(const MotionKitInfo& kit);

// DEC6 -- "#rrggbb" in lower case for a colour of the motion format
// (#rgb, #rrggbb, #rrggbbaa, rgb(), rgba(), white, black); empty for one
// fully transparent or not a colour. What the charter check compares.
std::string MotionColorKey(const std::string& text);

// Letters, digits, '-' and '_', starting with a letter or a digit, 64 at
// most: a piece's name is its file's, so it must not be a path.
bool IsMotionPieceName(const std::string& name);
