#include "PortableTextMeasurer.h"

#include "FontFaceIndex.h"
#include "HvarAdvances.h"
#include "ImageOrientation.h"
#include "MotionMedia.h"
#include "UnicodeCase.h"

#include <graphemebreak.h>
#include <hb-aat.h>
#include <hb-ot.h>
#include <hb.h>
#include <linebreak.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <tuple>

namespace {

// HarfBuzz positions in 1/4096 of a font unit, whatever the corps: kerning
// and variation deltas keep their fractions (a line of Playfair at 1/1024
// drifted 0.0008 px from Core Text), and a glyph of a few ems stays far
// within 32 bits even at 16384 units per em.
constexpr int kSubunits = 4096;

bool Fail(MotionError& error, std::string code, std::string message) {
    error = {std::move(code), "", std::move(message)};
    return false;
}

// What the engine's word cutting counts as space (IsSpaceCluster), which
// Core Text also leaves out of a line's width at its end.
bool IsTrailingSpace(char32_t code) {
    return code == 0x20 || code == 0x09 || code == 0x0A || code == 0x0D ||
           code == 0xA0 || code == 0x202F || code == 0x205F || code == 0x3000 ||
           (code >= 0x2000 && code <= 0x200A);
}

// CSS word-spacing widens these, as MotionRender.mm sets it.
bool IsWordSpace(char32_t code) { return code == 0x20 || code == 0xA0; }

struct HbDeleter {
    void operator()(hb_blob_t* blob) const { hb_blob_destroy(blob); }
    void operator()(hb_face_t* face) const { hb_face_destroy(face); }
    void operator()(hb_font_t* font) const { hb_font_destroy(font); }
    void operator()(hb_buffer_t* buffer) const { hb_buffer_destroy(buffer); }
};
template <typename T>
using HbPtr = std::unique_ptr<T, HbDeleter>;

// Which settings of a style change one of the face's own features: Core
// Text then sets the pairs at the glyph (rule 3). In GSUB, the face has the
// feature; in morx, the face has the feature type, and for figures its
// default selector is another one (Helvetica Neue's figures are tabular).
struct FeatureChanges {
    bool ligatures_off = false;
    bool lining = false;
    bool oldstyle = false;
    bool tabular = false;
    bool proportional = false;
};

// One face at one size, ready to shape.
struct LoadedFont {
    FontFaceChoice choice;
    HbPtr<hb_blob_t> blob;
    HbPtr<hb_face_t> face;
    HbPtr<hb_font_t> font;
    HvarAdvances advances;
    double upem = 1000.0;
    double size = 16.0;
    // hhea, in ems: Core Text's ascent, descent and leading.
    double ascent = 0.0;
    double descent = 0.0;
    double gap = 0.0;
    // TEXTE-UI-2026-12 TU1 -- the face's normal track at this size, in
    // pixels (trak).
    double tracking = 0.0;
    // HarfBuzz applies this face's pairs through kerx or kern, which split
    // each pair over its two glyphs (hb_kern_machine_t).
    bool split_pairs = false;
    FeatureChanges features;

    double Pixels(double subunits) const {
        return subunits / kSubunits * size / upem;
    }
};

// Rule 5 -- HVAR advances without rounding, in place of HarfBuzz's.
void ExactAdvances(hb_font_t* font, void* data, unsigned count,
                   const hb_codepoint_t* first_glyph, unsigned glyph_stride,
                   hb_position_t* first_advance, unsigned advance_stride,
                   void* /*user_data*/) {
    const auto* loaded = static_cast<const LoadedFont*>(data);
    unsigned length = 0;
    const int* coordinates = hb_font_get_var_coords_normalized(font, &length);
    int scaleX = 0;
    int scaleY = 0;
    hb_font_get_scale(font, &scaleX, &scaleY);
    for (unsigned index = 0; index < count; ++index) {
        const double advance =
            loaded->advances.Advance(*first_glyph, coordinates, length);
        *first_advance = static_cast<hb_position_t>(
            std::lround(advance * scaleX / loaded->upem));
        first_glyph = reinterpret_cast<const hb_codepoint_t*>(
            reinterpret_cast<const char*>(first_glyph) + glyph_stride);
        first_advance = reinterpret_cast<hb_position_t*>(
            reinterpret_cast<char*>(first_advance) + advance_stride);
    }
}

hb_font_funcs_t* ExactAdvanceFuncs() {
    static hb_font_funcs_t* funcs = [] {
        hb_font_funcs_t* made = hb_font_funcs_create();
        hb_font_funcs_set_glyph_h_advances_func(made, ExactAdvances, nullptr,
                                                nullptr);
        hb_font_funcs_make_immutable(made);
        return made;
    }();
    return funcs;
}

int ReadS16(const std::string& table, size_t offset) {
    if (offset + 2 > table.size()) {
        return 0;
    }
    return static_cast<int16_t>(
        (static_cast<unsigned char>(table[offset]) << 8) |
        static_cast<unsigned char>(table[offset + 1]));
}

std::string TableBytes(hb_face_t* face, hb_tag_t tag) {
    hb_blob_t* blob = hb_face_reference_table(face, tag);
    unsigned length = 0;
    const char* data = hb_blob_get_data(blob, &length);
    std::string bytes = data != nullptr ? std::string(data, length) : "";
    hb_blob_destroy(blob);
    return bytes;
}

// Rule 5 -- the normalized coordinates of a variable face, as Core Text
// computes them: each axis normalized and mapped through avar in double,
// then rounded once to F2Dot14. HarfBuzz rounds through 16.16 on the way
// (wght 700 of a 400-900 axis is 9831/16384 there, 9830 here).
std::vector<int> NormalizedCoordinates(
    hb_face_t* face, const std::vector<hb_ot_var_axis_info_t>& axes,
    const std::map<hb_tag_t, double>& values) {
    const std::string avar = TableBytes(face, HB_TAG('a', 'v', 'a', 'r'));
    const auto u16 = [&](size_t offset) {
        return offset + 2 <= avar.size()
                   ? (static_cast<unsigned char>(avar[offset]) << 8) |
                         static_cast<unsigned char>(avar[offset + 1])
                   : 0;
    };
    const bool mapped = avar.size() >= 8 && u16(0) == 1 &&
                        u16(6) == static_cast<int>(axes.size());
    size_t segment = 8;
    std::vector<int> coordinates;
    for (const hb_ot_var_axis_info_t& axis : axes) {
        const auto found = values.find(axis.tag);
        double value =
            found != values.end() ? found->second : axis.default_value;
        value = std::clamp(value, static_cast<double>(axis.min_value),
                           static_cast<double>(axis.max_value));
        double normalized = 0.0;
        if (value < axis.default_value) {
            normalized = (value - axis.default_value) /
                         (axis.default_value - axis.min_value);
        } else if (value > axis.default_value) {
            normalized = (value - axis.default_value) /
                         (axis.max_value - axis.default_value);
        }
        if (mapped) {
            const int pairs = u16(segment);
            const auto from = [&](int at) {
                return ReadS16(avar,
                               segment + 2 + static_cast<size_t>(at) * 4) /
                       16384.0;
            };
            const auto to = [&](int at) {
                return ReadS16(avar,
                               segment + 4 + static_cast<size_t>(at) * 4) /
                       16384.0;
            };
            for (int at = 1; at < pairs; ++at) {
                if (normalized <= from(at)) {
                    const double span = from(at) - from(at - 1);
                    normalized =
                        span > 0.0
                            ? to(at - 1) + (normalized - from(at - 1)) / span *
                                               (to(at) - to(at - 1))
                            : to(at);
                    break;
                }
            }
            segment += 2 + static_cast<size_t>(pairs) * 4;
        }
        coordinates.push_back(
            static_cast<int>(std::lround(normalized * 16384.0)));
    }
    return coordinates;
}

// TEXTE-UI-2026-12 TU1 -- the design coordinates of the named instance whose
// subfamily, in English, is `name`, axis by axis into `values`. False when
// the face has no such instance.
bool InstanceCoordinates(hb_face_t* face,
                         const std::vector<hb_ot_var_axis_info_t>& axes,
                         const std::string& name,
                         std::map<hb_tag_t, double>& values) {
    const unsigned count = hb_ot_var_get_named_instance_count(face);
    for (unsigned instance = 0; instance < count; ++instance) {
        const hb_ot_name_id_t id =
            hb_ot_var_named_instance_get_subfamily_name_id(face, instance);
        char text[128] = {};
        unsigned length = sizeof(text);
        hb_ot_name_get_utf8(face, id, hb_language_from_string("en", -1),
                            &length, text);
        if (name != text) {
            continue;
        }
        std::vector<float> coordinates(axes.size());
        unsigned axisCount = static_cast<unsigned>(coordinates.size());
        hb_ot_var_named_instance_get_design_coords(face, instance, &axisCount,
                                                   coordinates.data());
        for (unsigned axis = 0; axis < axisCount && axis < axes.size();
             ++axis) {
            values[axes[axis].tag] = coordinates[axis];
        }
        return true;
    }
    return false;
}

// TEXTE-UI-2026-12 TU1 -- the normal track (0) of an AAT trak table at
// `size`, in font units: linear between the sizes the table lists, held at
// its ends; 0 without one. Core Text adds it to every advance of the system
// font (-24 units at 22, 6 at 24, 17 at 26 for SF).
double NormalTracking(const std::string& trak, double size) {
    const auto u16 = [&](size_t at) -> unsigned {
        return at + 2 <= trak.size()
                   ? (static_cast<unsigned char>(trak[at]) << 8) |
                         static_cast<unsigned char>(trak[at + 1])
                   : 0;
    };
    const auto fixed = [&](size_t at) {
        return static_cast<int32_t>((u16(at) << 16) | u16(at + 2)) / 65536.0;
    };
    const size_t horizontal = u16(6);
    if (trak.size() < 12 || horizontal == 0) {
        return 0.0;
    }
    const unsigned tracks = u16(horizontal);
    const unsigned sizes = u16(horizontal + 2);
    const size_t sizeTable =
        (static_cast<size_t>(u16(horizontal + 4)) << 16) | u16(horizontal + 6);
    for (unsigned track = 0; track < tracks && sizes > 0; ++track) {
        const size_t entry = horizontal + 8 + static_cast<size_t>(track) * 8;
        if (fixed(entry) != 0.0) {
            continue;
        }
        const size_t values = u16(entry + 6);
        const auto sizeAt = [&](unsigned at) {
            return fixed(sizeTable + static_cast<size_t>(at) * 4);
        };
        const auto valueAt = [&](unsigned at) {
            return static_cast<double>(
                ReadS16(trak, values + static_cast<size_t>(at) * 2));
        };
        if (size <= sizeAt(0)) {
            return valueAt(0);
        }
        for (unsigned at = 1; at < sizes; ++at) {
            if (size <= sizeAt(at)) {
                const double low = sizeAt(at - 1);
                const double high = sizeAt(at);
                return valueAt(at - 1) + (size - low) / (high - low) *
                                             (valueAt(at) - valueAt(at - 1));
            }
        }
        return valueAt(sizes - 1);
    }
    return 0.0;
}

// The feature tags of an OpenType layout table.
std::vector<hb_tag_t> FeatureTags(hb_face_t* face, hb_tag_t table) {
    std::vector<hb_tag_t> tags;
    hb_tag_t page[64];
    unsigned offset = 0;
    unsigned count = 64;
    while (count == 64) {
        count = 64;
        hb_ot_layout_table_get_feature_tags(face, table, offset, &count, page);
        tags.insert(tags.end(), page, page + count);
        offset += count;
    }
    return tags;
}

bool HasTag(const std::vector<hb_tag_t>& tags, hb_tag_t tag) {
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
}

// Which path HarfBuzz takes for the pairs (hb-ot-shape.cc): kerx unless the
// face has GSUB and a GPOS with kern, then GPOS, then the old kern table.
bool SplitsPairs(hb_face_t* face) {
    const bool kerx = hb_aat_layout_has_positioning(face) != 0;
    const bool gsub = hb_ot_layout_has_substitution(face) != 0;
    const bool gposKern =
        HasTag(FeatureTags(face, HB_OT_TAG_GPOS), HB_TAG('k', 'e', 'r', 'n'));
    if (kerx) {
        return !(gsub && gposKern);
    }
    return !gposKern && !TableBytes(face, HB_TAG('k', 'e', 'r', 'n')).empty();
}

// FeatureChanges, from the face's GSUB or morx.
FeatureChanges ChangeableFeatures(hb_face_t* face) {
    const std::vector<hb_tag_t> gsub = FeatureTags(face, HB_OT_TAG_GSUB);
    std::vector<hb_aat_layout_feature_type_t> types(
        hb_aat_layout_get_feature_types(face, 0, nullptr, nullptr));
    unsigned count = static_cast<unsigned>(types.size());
    hb_aat_layout_get_feature_types(face, 0, &count, types.data());
    const auto has = [&](hb_aat_layout_feature_type_t type) {
        return std::find(types.begin(), types.end(), type) != types.end();
    };
    // An exclusive feature type set by default to another selector.
    const auto otherDefault = [&](hb_aat_layout_feature_type_t type,
                                  hb_aat_layout_feature_selector_t wanted) {
        if (!has(type)) {
            return false;
        }
        std::vector<hb_aat_layout_feature_selector_info_t> selectors(
            hb_aat_layout_feature_type_get_selector_infos(
                face, type, 0, nullptr, nullptr, nullptr));
        unsigned found = static_cast<unsigned>(selectors.size());
        unsigned fallback = HB_AAT_LAYOUT_NO_SELECTOR_INDEX;
        hb_aat_layout_feature_type_get_selector_infos(
            face, type, 0, &found, selectors.data(), &fallback);
        return fallback >= found || selectors[fallback].enable != wanted;
    };
    FeatureChanges changes;
    changes.ligatures_off = HasTag(gsub, HB_TAG('l', 'i', 'g', 'a')) ||
                            HasTag(gsub, HB_TAG('c', 'l', 'i', 'g')) ||
                            has(HB_AAT_LAYOUT_FEATURE_TYPE_LIGATURES);
    changes.lining =
        HasTag(gsub, HB_TAG('l', 'n', 'u', 'm')) ||
        otherDefault(HB_AAT_LAYOUT_FEATURE_TYPE_NUMBER_CASE,
                     HB_AAT_LAYOUT_FEATURE_SELECTOR_UPPER_CASE_NUMBERS);
    changes.oldstyle =
        HasTag(gsub, HB_TAG('o', 'n', 'u', 'm')) ||
        otherDefault(HB_AAT_LAYOUT_FEATURE_TYPE_NUMBER_CASE,
                     HB_AAT_LAYOUT_FEATURE_SELECTOR_LOWER_CASE_NUMBERS);
    changes.tabular =
        HasTag(gsub, HB_TAG('t', 'n', 'u', 'm')) ||
        otherDefault(HB_AAT_LAYOUT_FEATURE_TYPE_NUMBER_SPACING,
                     HB_AAT_LAYOUT_FEATURE_SELECTOR_MONOSPACED_NUMBERS);
    changes.proportional =
        HasTag(gsub, HB_TAG('p', 'n', 'u', 'm')) ||
        otherDefault(HB_AAT_LAYOUT_FEATURE_TYPE_NUMBER_SPACING,
                     HB_AAT_LAYOUT_FEATURE_SELECTOR_PROPORTIONAL_NUMBERS);
    return changes;
}

// A paragraph shaped once, per character: `offsets[i]` is where character
// i starts in the line of all its glyphs, spacing included; `spacing[i]`
// what letter and word spacing add after it; `kerning[i]` what the font's
// pairs add to the cluster it ends; `origin[i]` where the first glyph of
// the cluster it starts is drawn, NaN inside a cluster.
struct Shaped {
    std::vector<double> offsets;
    std::vector<double> spacing;
    std::vector<double> kerning;
    std::vector<double> origin;
    char32_t missing = 0;
    bool covered = true;
};

struct GlyphRun {
    std::vector<hb_glyph_info_t> infos;
    std::vector<hb_glyph_position_t> positions;
};

std::vector<hb_feature_t> Features(const MotionTextStyle& style, bool kern) {
    std::vector<hb_feature_t> features;
    const auto add = [&](hb_tag_t tag, uint32_t value) {
        features.push_back(
            {tag, value, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
    };
    add(HB_TAG('k', 'e', 'r', 'n'), kern ? 1 : 0);
    // M1b -- a text cut into characters is laid out without the optional
    // ligatures it could not split.
    if (!style.ligatures) {
        add(HB_TAG('l', 'i', 'g', 'a'), 0);
        add(HB_TAG('c', 'l', 'i', 'g'), 0);
    }
    if (style.numeric_figures == "lining") {
        add(HB_TAG('l', 'n', 'u', 'm'), 1);
    } else if (style.numeric_figures == "oldstyle") {
        add(HB_TAG('o', 'n', 'u', 'm'), 1);
    }
    if (style.numeric_spacing == "tabular") {
        add(HB_TAG('t', 'n', 'u', 'm'), 1);
    } else if (style.numeric_spacing == "proportional") {
        add(HB_TAG('p', 'n', 'u', 'm'), 1);
    }
    return features;
}

GlyphRun Shape(const LoadedFont& font, const std::u32string& text,
               const std::vector<hb_feature_t>& features) {
    HbPtr<hb_buffer_t> buffer(hb_buffer_create());
    hb_buffer_add_utf32(
        buffer.get(), reinterpret_cast<const uint32_t*>(text.data()),
        static_cast<int>(text.size()), 0, static_cast<int>(text.size()));
    hb_buffer_guess_segment_properties(buffer.get());
    // Core Text is given no language: no locl forms, whatever the machine's
    // locale (which HarfBuzz would otherwise read).
    hb_buffer_set_language(buffer.get(), HB_LANGUAGE_INVALID);
    hb_shape(font.font.get(), buffer.get(), features.data(),
             static_cast<unsigned>(features.size()));
    unsigned count = 0;
    const hb_glyph_info_t* infos =
        hb_buffer_get_glyph_infos(buffer.get(), &count);
    const hb_glyph_position_t* positions =
        hb_buffer_get_glyph_positions(buffer.get(), &count);
    GlyphRun run;
    run.infos.assign(infos, infos + count);
    run.positions.assign(positions, positions + count);
    // TX2 -- Core Text sets a kerx pair whole on its first glyph; HarfBuzz
    // gives half to the second glyph's advance and moves it back by an
    // offset. Put that half back on the first.
    if (font.split_pairs) {
        for (size_t index = 1; index < run.positions.size(); ++index) {
            hb_glyph_position_t& position = run.positions[index];
            if (position.x_offset == 0 || position.x_advance == 0) {
                continue;
            }
            run.positions[index - 1].x_advance += position.x_offset;
            position.x_advance -= position.x_offset;
            position.x_offset = 0;
        }
    }
    return run;
}

struct ClusterTotals {
    double advance = 0.0;
    unsigned glyphs = 0;
    hb_codepoint_t glyph = 0;
    // From the pen at the cluster's start to its leftmost glyph.
    double first = std::numeric_limits<double>::infinity();
};

std::map<size_t, ClusterTotals> Totals(const GlyphRun& run) {
    std::map<size_t, ClusterTotals> totals;
    for (size_t index = 0; index < run.infos.size(); ++index) {
        ClusterTotals& cluster = totals[run.infos[index].cluster];
        cluster.first = std::min(
            cluster.first, cluster.advance + run.positions[index].x_offset);
        cluster.advance += run.positions[index].x_advance;
        if (cluster.glyphs++ == 0) {
            cluster.glyph = run.infos[index].codepoint;
        }
    }
    return totals;
}

Shaped ShapeParagraph(const LoadedFont& font, const std::u32string& text,
                      const MotionTextStyle& style) {
    const size_t count = text.size();
    Shaped shaped;
    shaped.offsets.assign(count + 1, 0.0);
    shaped.spacing.assign(count, 0.0);
    shaped.kerning.assign(count, 0.0);
    shaped.origin.assign(count, std::numeric_limits<double>::quiet_NaN());
    if (count == 0) {
        return shaped;
    }
    const GlyphRun run = Shape(font, text, Features(style, true));
    for (const hb_glyph_info_t& info : run.infos) {
        if (info.codepoint == 0 && shaped.covered) {
            shaped.covered = false;
            shaped.missing = info.cluster < count ? text[info.cluster] : 0;
        }
    }
    // What the pairs add, cluster by cluster: the same text without them.
    const std::map<size_t, ClusterTotals> totals = Totals(run);
    const std::map<size_t, ClusterTotals> plain =
        Totals(Shape(font, text, Features(style, false)));
    std::vector<double> advance(count, 0.0);
    for (auto it = totals.begin(); it != totals.end(); ++it) {
        const size_t start = it->first;
        const auto next = std::next(it);
        const size_t end = next != totals.end() ? next->first : count;
        if (start >= end || end > count) {
            continue;
        }
        const auto unkerned = plain.find(start);
        if (unkerned != plain.end()) {
            shaped.kerning[end - 1] =
                font.Pixels(it->second.advance - unkerned->second.advance);
        }
        // Rule 2 -- once per glyph, after the cluster's last character; a
        // space takes the word spacing on top.
        double extra = style.letter_spacing * it->second.glyphs;
        if (std::any_of(text.begin() + static_cast<std::ptrdiff_t>(start),
                        text.begin() + static_cast<std::ptrdiff_t>(end),
                        IsWordSpace)) {
            extra += style.word_spacing;
        }
        shaped.spacing[end - 1] = extra;
        // Core Text's carets inside a ligature: where GDEF puts them, from
        // the glyph's start; without them its characters share its whole
        // advance, spacing and pairs included, in equal parts.
        const size_t length = end - start;
        const double whole = font.Pixels(it->second.advance) + extra;
        std::vector<hb_position_t> carets(length - 1);
        unsigned found = 0;
        if (length > 1 && it->second.glyphs == 1) {
            found = static_cast<unsigned>(carets.size());
            hb_ot_layout_get_ligature_carets(font.font.get(), HB_DIRECTION_LTR,
                                             it->second.glyph, 0, &found,
                                             carets.data());
        }
        if (length > 1 && found == length - 1) {
            double previous = 0.0;
            for (size_t step = 1; step < length; ++step) {
                const double at = font.Pixels(carets[step - 1]);
                advance[start + step - 1] = at - previous;
                previous = at;
            }
            advance[end - 1] = whole - previous;
        } else {
            for (size_t index = start; index < end; ++index) {
                advance[index] = whole / static_cast<double>(length);
            }
        }
    }
    for (size_t index = 0; index < count; ++index) {
        shaped.offsets[index + 1] = shaped.offsets[index] + advance[index];
    }
    for (const auto& [start, cluster] : totals) {
        if (start < count) {
            shaped.origin[start] =
                shaped.offsets[start] + font.Pixels(cluster.first);
        }
    }
    return shaped;
}

// TX5 -- a glyph's outline into a path, from HarfBuzz's units (y up) to
// pixels (y down) at its pen.
struct OutlineSink {
    VectorPath* path = nullptr;
    const LoadedFont* font = nullptr;
    double x = 0.0;
    double y = 0.0;

    double X(float value) const { return x + font->Pixels(value); }
    double Y(float value) const { return y - font->Pixels(value); }
};

void OutlineMove(hb_draw_funcs_t* /*funcs*/, void* data,
                 hb_draw_state_t* /*state*/, float x, float y, void* /*user*/) {
    const auto* sink = static_cast<OutlineSink*>(data);
    sink->path->MoveTo(sink->X(x), sink->Y(y));
}

void OutlineLine(hb_draw_funcs_t* /*funcs*/, void* data,
                 hb_draw_state_t* /*state*/, float x, float y, void* /*user*/) {
    const auto* sink = static_cast<OutlineSink*>(data);
    sink->path->LineTo(sink->X(x), sink->Y(y));
}

void OutlineQuad(hb_draw_funcs_t* /*funcs*/, void* data,
                 hb_draw_state_t* /*state*/, float cx, float cy, float x,
                 float y, void* /*user*/) {
    const auto* sink = static_cast<OutlineSink*>(data);
    sink->path->QuadTo(sink->X(cx), sink->Y(cy), sink->X(x), sink->Y(y));
}

void OutlineCubic(hb_draw_funcs_t* /*funcs*/, void* data,
                  hb_draw_state_t* /*state*/, float c1x, float c1y, float c2x,
                  float c2y, float x, float y, void* /*user*/) {
    const auto* sink = static_cast<OutlineSink*>(data);
    sink->path->CubicTo(sink->X(c1x), sink->Y(c1y), sink->X(c2x), sink->Y(c2y),
                        sink->X(x), sink->Y(y));
}

void OutlineClose(hb_draw_funcs_t* /*funcs*/, void* data,
                  hb_draw_state_t* /*state*/, void* /*user*/) {
    static_cast<OutlineSink*>(data)->path->Close();
}

hb_draw_funcs_t* OutlineFuncs() {
    static hb_draw_funcs_t* funcs = [] {
        hb_draw_funcs_t* made = hb_draw_funcs_create();
        hb_draw_funcs_set_move_to_func(made, OutlineMove, nullptr, nullptr);
        hb_draw_funcs_set_line_to_func(made, OutlineLine, nullptr, nullptr);
        hb_draw_funcs_set_quadratic_to_func(made, OutlineQuad, nullptr,
                                            nullptr);
        hb_draw_funcs_set_cubic_to_func(made, OutlineCubic, nullptr, nullptr);
        hb_draw_funcs_set_close_path_func(made, OutlineClose, nullptr, nullptr);
        hb_draw_funcs_make_immutable(made);
        return made;
    }();
    return funcs;
}

size_t TrimmedEnd(const std::u32string& text, size_t start, size_t end) {
    while (end > start && IsTrailingSpace(text[end - 1])) {
        --end;
    }
    return end;
}

// Rule 4 -- greedy UAX #14 breaking, trailing spaces hanging; a word wider
// than the line is cut between grapheme clusters, at least one per line.
std::vector<std::pair<size_t, size_t>> BreakParagraph(
    const std::u32string& text, const Shaped& shaped, double max_width) {
    const size_t count = text.size();
    if (count == 0) {
        return {{0, 0}};
    }
    if (max_width < 0.0) {
        return {{0, count}};
    }
    std::vector<char> lineBreaks(count);
    std::vector<char> graphemeBreaks(count);
    set_linebreaks_utf32(reinterpret_cast<const utf32_t*>(text.data()), count,
                         nullptr, lineBreaks.data());
    set_graphemebreaks_utf32(reinterpret_cast<const utf32_t*>(text.data()),
                             count, nullptr, graphemeBreaks.data());
    const auto width = [&](size_t start, size_t end) {
        return shaped.offsets[end] - shaped.offsets[start];
    };
    // TX7 -- a line a few ten-thousandths of a pixel wider than the box
    // still fits: a text sized to its content gets its box back from Yoga
    // in single precision, just under the width it was measured at. Core
    // Text, measured, kept "HIH" in Outfit Black at 200 px on one line in
    // a box 0.0001 px too narrow and broke it in a box 0.0005 px too
    // narrow; 0.00025 sits between and covers the float rounding of any
    // width under 4096 px.
    const double limit = max_width + 2.5e-4;
    std::vector<std::pair<size_t, size_t>> lines;
    size_t start = 0;
    while (start < count) {
        size_t best = 0;
        for (size_t index = start; index < count; ++index) {
            // The paragraph's end is a break, whatever libunibreak calls it
            // (INDETERMINATE: its input could go on).
            const char kind =
                index + 1 == count ? LINEBREAK_MUSTBREAK : lineBreaks[index];
            if (kind != LINEBREAK_ALLOWBREAK && kind != LINEBREAK_MUSTBREAK) {
                continue;
            }
            const size_t bound = index + 1;
            if (width(start, TrimmedEnd(text, start, bound)) > limit) {
                break;
            }
            best = bound;
            if (kind == LINEBREAK_MUSTBREAK) {
                break;
            }
        }
        if (best == 0) {
            for (size_t index = start; index < count; ++index) {
                if (index + 1 < count &&
                    graphemeBreaks[index] != GRAPHEMEBREAK_BREAK) {
                    continue;
                }
                const size_t bound = index + 1;
                if (best != 0 && width(start, bound) > limit) {
                    break;
                }
                best = bound;
            }
        }
        if (best == 0) {
            best = count;
        }
        lines.emplace_back(start, best);
        start = best;
    }
    return lines;
}

}  // namespace

struct PortableTextMeasurer::Impl {
    std::string media_directory;
    std::map<std::string, std::string> media_paths;
    MotionMediaTurns* turns = nullptr;
    size_t turn = 0;
    // Image sources by resolved path, decoded once.
    std::map<std::string, std::shared_ptr<const VectorImage>> images;
    std::shared_ptr<SharedMotionImages> shared_images;

    std::string Resolve(const std::string& source) const {
        std::filesystem::path path(source);
        if (path.is_relative() && !media_directory.empty()) {
            path = std::filesystem::path(media_directory) / path;
        }
        return path.lexically_normal().string();
    }
    // The family as named, the weight, the size, the slant and a named
    // instance (TU1).
    using FontKey = std::tuple<std::string, int, double, bool, std::string>;
    std::map<FontKey, std::unique_ptr<LoadedFont>> fonts;
    uint64_t generation = 0;

    const LoadedFont* Font(const MotionTextStyle& style, MotionError& error) {
        return Face(style.font_family,
                    static_cast<int>(std::lround(style.font_weight)),
                    style.font_size, style.italic, {}, error);
    }

    const LoadedFont* Face(const std::string& named, int weight, double size,
                           bool italic, const std::string& instance,
                           MotionError& error) {
        const uint64_t now = PortableFontGeneration();
        if (now != generation) {
            // Faces chosen before these files were there would stay chosen.
            fonts.clear();
            generation = now;
        }
        const FontKey key{named, weight, size, italic, instance};
        const auto cached = fonts.find(key);
        if (cached != fonts.end()) {
            return cached->second.get();
        }
        // DEC73 -- the family of a text that names none is Inter, which the
        // engine carries, on every system.
        const std::string family = named == "system-ui" ? "Inter" : named;
        auto loaded = std::make_unique<LoadedFont>();
        if (!ChoosePortableFontFace(family, weight, italic, loaded->choice)) {
            Fail(error, "FontMissing",
                 "font family '" + named + "'" +
                     (italic ? " has no italic face installed or "
                               "registered; refusing to slant another"
                             : " is not installed or registered; "
                               "refusing to substitute another font"));
            return nullptr;
        }
        const FontFaceRecord& record = loaded->choice.face;
        loaded->blob.reset(OpenFontBlob(record.file));
        if (!loaded->blob) {
            Fail(error, "FontMissing",
                 "cannot read font file '" + record.file + "'");
            return nullptr;
        }
        loaded->face.reset(hb_face_create(loaded->blob.get(), record.index));
        loaded->upem = hb_face_get_upem(loaded->face.get());
        loaded->size = size;
        HbPtr<hb_font_t> parent(hb_font_create(loaded->face.get()));
        const int scale = static_cast<int>(loaded->upem) * kSubunits;
        hb_font_set_scale(parent.get(), scale, scale);
        // MW7 -- the weight drawn on the wght axis; rule 6 -- opsz follows
        // the corps, bounded by the axis.
        unsigned axisCount = hb_ot_var_get_axis_count(loaded->face.get());
        std::vector<hb_ot_var_axis_info_t> axes(axisCount);
        hb_ot_var_get_axis_infos(loaded->face.get(), 0, &axisCount,
                                 axes.data());
        std::map<hb_tag_t, double> values{
            {HB_OT_TAG_VAR_AXIS_WEIGHT,
             static_cast<double>(loaded->choice.weight)}};
        // TU1 -- a named instance stands in for the weight, on every axis
        // it sets.
        if (!instance.empty() &&
            !InstanceCoordinates(loaded->face.get(), axes, instance, values)) {
            Fail(error, "FontMissing",
                 "font family '" + named + "' has no instance '" + instance +
                     "'");
            return nullptr;
        }
        values[HB_OT_TAG_VAR_AXIS_OPTICAL_SIZE] = size;
        if (axisCount > 0) {
            const std::vector<int> coordinates =
                NormalizedCoordinates(loaded->face.get(), axes, values);
            hb_font_set_var_coords_normalized(parent.get(), coordinates.data(),
                                              axisCount);
        }
        if (axisCount > 0 && loaded->advances.Load(loaded->face.get())) {
            loaded->font.reset(hb_font_create_sub_font(parent.get()));
            hb_font_set_funcs(loaded->font.get(), ExactAdvanceFuncs(),
                              loaded.get(), nullptr);
        } else {
            loaded->font = std::move(parent);
        }
        // Rule 7 -- hhea's ascent, descent and line gap, whatever
        // USE_TYPO_METRICS says, in ems rounded to 16.16 fixed point as Core
        // Text keeps them (exact for 2048 units per em, not for 1000).
        const std::string hhea =
            TableBytes(loaded->face.get(), HB_TAG('h', 'h', 'e', 'a'));
        const auto fixedEm = [&](int units) {
            return std::round(units * 65536.0 / loaded->upem) / 65536.0;
        };
        loaded->ascent = fixedEm(ReadS16(hhea, 4));
        loaded->descent = fixedEm(-ReadS16(hhea, 6));
        loaded->gap = fixedEm(ReadS16(hhea, 8));
        loaded->tracking =
            NormalTracking(
                TableBytes(loaded->face.get(), HB_TAG('t', 'r', 'a', 'k')),
                size) *
            size / loaded->upem;
        loaded->split_pairs = SplitsPairs(loaded->face.get());
        loaded->features = ChangeableFeatures(loaded->face.get());
        return fonts.emplace(key, std::move(loaded)).first->second.get();
    }
};

PortableTextMeasurer::PortableTextMeasurer(std::string media_directory)
    : impl_(std::make_unique<Impl>()) {
    impl_->media_directory = std::move(media_directory);
}

PortableTextMeasurer::~PortableTextMeasurer() = default;

void PortableTextMeasurer::SetMediaPaths(
    std::map<std::string, std::string> paths) {
    impl_->media_paths = std::move(paths);
}

void PortableTextMeasurer::SetMediaTurns(MotionMediaTurns* turns,
                                         size_t ordinal) {
    impl_->turns = turns;
    impl_->turn = ordinal;
}

MotionMediaTurns* PortableTextMeasurer::media_turns() const {
    return impl_->turns;
}

size_t PortableTextMeasurer::media_turn() const { return impl_->turn; }

bool PortableTextMeasurer::MediaPath(const std::string& src,
                                     const std::string& media,
                                     std::string& path,
                                     MotionError& error) const {
    if (media.empty()) {
        path = impl_->Resolve(src);
        return true;
    }
    const auto found = impl_->media_paths.find(media);
    if (found == impl_->media_paths.end()) {
        return Fail(error, "MediaMissing",
                    "the project has no media '" + media + "'");
    }
    path = impl_->Resolve(found->second);
    return true;
}

std::shared_ptr<const VectorImage> PortableTextMeasurer::Image(
    const std::string& source, MotionError& error) {
    const std::string path = impl_->Resolve(source);
    const auto cached = impl_->images.find(path);
    if (cached != impl_->images.end()) {
        return cached->second;
    }
    if (impl_->shared_images) {
        std::lock_guard<std::mutex> lock(impl_->shared_images->mutex);
        const auto shared = impl_->shared_images->images.find(path);
        if (shared != impl_->shared_images->images.end()) {
            impl_->images.emplace(path, shared->second);
            return shared->second;
        }
    }
    MotionVideoPicture picture;
    std::string code;
    std::string message;
    if (!ReadMotionVideoFrame(path, 0, picture, code, message)) {
        Fail(error, "MediaMissing",
             "cannot read image '" + path + "'" +
                 (message.empty() ? std::string() : ": " + message));
        return nullptr;
    }
    // REM6 -- a phone photo stored on its side is drawn, and measured for
    // objectFit, upright.
    OrientImage(ReadImageOrientation(path), picture.width, picture.height,
                picture.rgba);
    std::shared_ptr<const VectorImage> image =
        std::make_shared<const VectorImage>(
            PremultipliedImage(picture.width, picture.height,
                               std::move(picture.rgba), picture.opaque));
    if (impl_->shared_images) {
        std::lock_guard<std::mutex> lock(impl_->shared_images->mutex);
        image = impl_->shared_images->images.emplace(path, image).first->second;
    }
    impl_->images.emplace(path, image);
    return image;
}

void PortableTextMeasurer::ShareImages(
    std::shared_ptr<SharedMotionImages> shared) {
    impl_->shared_images = std::move(shared);
}

bool PortableTextMeasurer::LayoutText(const std::string& text,
                                      const MotionTextStyle& style,
                                      double max_width,
                                      MotionTextLayout& layout,
                                      MotionError& error) {
    const LoadedFont* font = impl_->Font(style, error);
    if (font == nullptr) {
        return false;
    }
    std::u32string decoded;
    if (!DecodeUtf8(text, decoded)) {
        return Fail(error, "InvalidValue", "text is not valid UTF-8");
    }
    if (style.text_transform == "uppercase") {
        decoded = UnicodeUppercase(decoded);
    } else if (style.text_transform == "lowercase") {
        decoded = UnicodeLowercase(decoded);
    } else if (style.text_transform == "capitalize") {
        decoded = UnicodeCapitalize(decoded);
    }

    // CSS line model, as MotionRender.mm: every line box is line-height
    // tall, the font's ascent plus descent in its middle.
    const double ascent = font->ascent * style.font_size;
    const double descent = font->descent * style.font_size;
    const double lineHeight =
        style.line_height > 0.0
            ? style.line_height
            : ascent + descent + font->gap * style.font_size;
    const double baselineOffset =
        (lineHeight - (ascent + descent)) / 2.0 + ascent;

    layout = MotionTextLayout{};
    layout.drawn_weight = font->choice.weight;
    std::vector<MotionTextLine> lines;
    size_t paragraphStart = 0;
    while (paragraphStart <= decoded.size()) {
        const size_t newline = decoded.find(U'\n', paragraphStart);
        const size_t paragraphEnd =
            newline == std::u32string::npos ? decoded.size() : newline;
        const std::u32string paragraph =
            decoded.substr(paragraphStart, paragraphEnd - paragraphStart);
        const Shaped shaped = ShapeParagraph(*font, paragraph, style);
        if (!shaped.covered) {
            char code[16];
            std::snprintf(code, sizeof(code), "U+%04X",
                          static_cast<unsigned>(shaped.missing));
            return Fail(error, "FontMissing",
                        "font family '" + style.font_family +
                            "' does not cover this text (" + code +
                            "); refusing glyph substitution");
        }
        // Rule 3 -- a caret stands in the middle of the spacing and kerning
        // before its character, the line's end before all of it. When the
        // style changes one of the face's own features (ligatures off where
        // it has them, figures it has), Core Text leaves the kerning out:
        // the caret stands at the glyph.
        const FeatureChanges& can = font->features;
        const bool changed =
            (can.ligatures_off && !style.ligatures) ||
            (can.lining && style.numeric_figures == "lining") ||
            (can.oldstyle && style.numeric_figures == "oldstyle") ||
            (can.tabular && style.numeric_spacing == "tabular") ||
            (can.proportional && style.numeric_spacing == "proportional");
        const auto caret = [&](size_t start, size_t end, size_t index) {
            double x = shaped.offsets[index] - shaped.offsets[start];
            if (index > start) {
                const double before =
                    shaped.spacing[index - 1] +
                    (changed ? 0.0 : shaped.kerning[index - 1]);
                x -= index == end ? before : before / 2.0;
            }
            return x;
        };
        std::vector<char> graphemeBreaks(paragraph.size());
        if (!paragraph.empty()) {
            set_graphemebreaks_utf32(
                reinterpret_cast<const utf32_t*>(paragraph.data()),
                paragraph.size(), nullptr, graphemeBreaks.data());
        }
        for (const auto& [start, end] :
             BreakParagraph(paragraph, shaped, max_width)) {
            MotionTextLine placed;
            placed.text = EncodeUtf8(paragraph.substr(start, end - start));
            placed.width = shaped.offsets[TrimmedEnd(paragraph, start, end)] -
                           shaped.offsets[start];
            size_t byte = 0;
            size_t first = start;
            for (size_t index = start; index < end; ++index) {
                if (index + 1 < end &&
                    graphemeBreaks[index] != GRAPHEMEBREAK_BREAK) {
                    continue;
                }
                MotionTextCluster cluster;
                cluster.start = byte;
                cluster.length =
                    EncodeUtf8(paragraph.substr(first, index + 1 - first))
                        .size();
                cluster.x = caret(start, end, first);
                cluster.width = caret(start, end, index + 1) - cluster.x;
                // TX3 -- where its first glyph is drawn: below a millionth
                // of a pixel the caret and the glyph are the same place.
                double origin = std::numeric_limits<double>::quiet_NaN();
                for (size_t at = first; at <= index; ++at) {
                    if (!std::isnan(shaped.origin[at]) &&
                        (std::isnan(origin) || shaped.origin[at] < origin)) {
                        origin = shaped.origin[at];
                    }
                }
                if (!std::isnan(origin)) {
                    const double offset =
                        origin - shaped.offsets[start] - cluster.x;
                    if (std::fabs(offset) > 1e-6) {
                        cluster.glyph_offset = offset;
                    }
                }
                placed.clusters.push_back(cluster);
                byte += cluster.length;
                first = index + 1;
            }
            layout.width = std::max(layout.width, placed.width);
            lines.push_back(std::move(placed));
        }
        if (newline == std::u32string::npos) {
            break;
        }
        paragraphStart = paragraphEnd + 1;
    }

    const double frame = max_width >= 0.0 ? max_width : layout.width;
    for (size_t index = 0; index < lines.size(); ++index) {
        MotionTextLine& line = lines[index];
        line.height = lineHeight;
        line.y = lineHeight * static_cast<double>(index);
        line.baseline = line.y + baselineOffset;
        line.x = style.text_align == "center"  ? (frame - line.width) / 2.0
                 : style.text_align == "right" ? frame - line.width
                                               : 0.0;
    }
    layout.lines = std::move(lines);
    layout.height = lineHeight * static_cast<double>(layout.lines.size());
    return true;
}

bool PortableTextMeasurer::ImageSize(const std::string& source, double& width,
                                     double& height, MotionError& error) {
    const std::shared_ptr<const VectorImage> image = Image(source, error);
    if (image == nullptr) {
        return false;
    }
    width = static_cast<double>(image->width);
    height = static_cast<double>(image->height);
    return true;
}

bool PortableTextMeasurer::MediaInfo(const std::string& src,
                                     const std::string& media,
                                     MotionMediaInfo& info,
                                     MotionError& error) {
    std::string path;
    if (!MediaPath(src, media, path, error)) {
        return false;
    }
    std::string code;
    std::string message;
    if (!ProbeMotionMedia(path, info, code, message)) {
        return Fail(error, code, message);
    }
    return true;
}

bool PortableTextMeasurer::MediaSound(const std::string& src,
                                      const std::string& media,
                                      std::shared_ptr<const MotionPcm>& pcm,
                                      MotionError& error) {
    std::string path;
    if (!MediaPath(src, media, path, error)) {
        return false;
    }
    std::string code;
    std::string message;
    if (!ReadMotionAudio(path, pcm, code, message)) {
        return Fail(error, code, message);
    }
    return true;
}

bool PortableTextMeasurer::FontPostScriptName(const MotionTextStyle& style,
                                              std::string& name,
                                              MotionError& error) {
    const LoadedFont* font = impl_->Font(style, error);
    if (font == nullptr) {
        return false;
    }
    name = font->choice.postscript;
    return true;
}

bool PortableTextMeasurer::FontVariableWeight(const MotionTextStyle& style,
                                              int& weight, bool& named) {
    MotionError error;
    const LoadedFont* font = impl_->Font(style, error);
    if (font == nullptr || !font->choice.face.variable) {
        return false;
    }
    weight = font->choice.weight;
    named = font->choice.named;
    return true;
}

bool PortableTextMeasurer::NumericVariantChanges(const std::string& text,
                                                 const MotionTextStyle& style) {
    if (style.numeric_figures.empty() && style.numeric_spacing.empty()) {
        return false;
    }
    if (std::none_of(text.begin(), text.end(),
                     [](char c) { return c >= '0' && c <= '9'; })) {
        return false;
    }
    MotionError error;
    const LoadedFont* font = impl_->Font(style, error);
    std::u32string decoded;
    if (font == nullptr || !DecodeUtf8(text, decoded)) {
        return true;
    }
    MotionTextStyle plain = style;
    plain.numeric_figures.clear();
    plain.numeric_spacing.clear();
    const GlyphRun with = Shape(*font, decoded, Features(style, true));
    const GlyphRun without = Shape(*font, decoded, Features(plain, true));
    if (with.infos.size() != without.infos.size()) {
        return true;
    }
    for (size_t index = 0; index < with.infos.size(); ++index) {
        if (with.infos[index].codepoint != without.infos[index].codepoint ||
            with.positions[index].x_advance !=
                without.positions[index].x_advance) {
            return true;
        }
    }
    return false;
}

bool PortableTextMeasurer::UseFontDirectories(
    const std::vector<std::string>& directories, MotionError& error) {
    for (const std::string& written : directories) {
        std::filesystem::path path(written);
        if (path.is_relative() && !impl_->media_directory.empty()) {
            path = std::filesystem::path(impl_->media_directory) / path;
        }
        std::error_code status;
        if (!std::filesystem::is_directory(path, status)) {
            Fail(error, "FontDirectoryMissing",
                 "font directory '" + written + "' is not there (" +
                     path.lexically_normal().string() +
                     "): relink it with edit_motion_composition "
                     "set_font_dirs");
            error.path = "fontDirs";
            return false;
        }
        const std::string canonical =
            std::filesystem::weakly_canonical(path, status).string();
        if (PortableFontDirectoryRegistered(canonical)) {
            continue;
        }
        std::string message;
        if (!RegisterPortableFontDirectory(canonical, message)) {
            return Fail(error, "IoError", message);
        }
    }
    return true;
}

bool PortableTextMeasurer::TextOutlines(const std::string& text,
                                        const MotionTextStyle& style, double x,
                                        double baseline,
                                        std::vector<VectorPath>& glyphs,
                                        MotionError& error) {
    glyphs.clear();
    const LoadedFont* font = impl_->Font(style, error);
    if (font == nullptr) {
        return false;
    }
    std::u32string decoded;
    if (!DecodeUtf8(text, decoded)) {
        return Fail(error, "InvalidValue", "text is not valid UTF-8");
    }
    if (decoded.empty()) {
        return true;
    }
    const GlyphRun run = Shape(*font, decoded, Features(style, true));
    double pen = 0.0;
    for (size_t index = 0; index < run.infos.size(); ++index) {
        const hb_glyph_info_t& info = run.infos[index];
        const hb_glyph_position_t& position = run.positions[index];
        if (info.codepoint == 0) {
            char code[16];
            std::snprintf(code, sizeof(code), "U+%04X",
                          static_cast<unsigned>(info.cluster < decoded.size()
                                                    ? decoded[info.cluster]
                                                    : 0));
            return Fail(error, "FontMissing",
                        "font family '" + style.font_family +
                            "' does not cover this text (" + code +
                            "); refusing glyph substitution");
        }
        VectorPath outline;
        OutlineSink sink;
        sink.path = &outline;
        sink.font = font;
        sink.x = x + pen + font->Pixels(position.x_offset);
        sink.y = baseline - font->Pixels(position.y_offset);
        hb_font_draw_glyph(font->font.get(), info.codepoint, OutlineFuncs(),
                           &sink);
        glyphs.push_back(std::move(outline));
        // Rule 2 -- the spacing Core Text adds after the glyph; a space's
        // carries the word spacing too.
        pen += font->Pixels(position.x_advance) + style.letter_spacing;
        if (info.cluster < decoded.size() &&
            IsWordSpace(decoded[info.cluster])) {
            pen += style.word_spacing;
        }
    }
    return true;
}

bool PortableTextMeasurer::CharacterGlyph(const PortableFaceRequest& face,
                                          char32_t character, double x,
                                          double baseline, PortableGlyph& glyph,
                                          MotionError& error) {
    glyph = PortableGlyph{};
    const LoadedFont* font = impl_->Face(face.family, face.weight, face.size,
                                         false, face.instance, error);
    if (font == nullptr) {
        return false;
    }
    hb_codepoint_t id = 0;
    if (!hb_font_get_nominal_glyph(font->font.get(), character, &id) ||
        id == 0) {
        return true;
    }
    glyph.covered = true;
    glyph.advance =
        font->Pixels(hb_font_get_glyph_h_advance(font->font.get(), id)) +
        (face.system_tracking ? font->tracking : 0.0);
    OutlineSink sink;
    sink.path = &glyph.outline;
    sink.font = font;
    sink.x = x;
    sink.y = baseline;
    hb_font_draw_glyph(font->font.get(), id, OutlineFuncs(), &sink);
    return true;
}

bool PortableTextMeasurer::FaceMetrics(const PortableFaceRequest& face,
                                       double& ascent, double& descent,
                                       double& leading, MotionError& error) {
    const LoadedFont* font = impl_->Face(face.family, face.weight, face.size,
                                         false, face.instance, error);
    if (font == nullptr) {
        return false;
    }
    ascent = font->ascent * face.size;
    descent = font->descent * face.size;
    leading = font->gap * face.size;
    return true;
}

bool PortableTextMeasurer::FacePostScriptName(const PortableFaceRequest& face,
                                              std::string& name,
                                              MotionError& error) {
    const LoadedFont* font = impl_->Face(face.family, face.weight, face.size,
                                         false, face.instance, error);
    if (font == nullptr) {
        return false;
    }
    name = font->choice.postscript;
    return true;
}

bool PortableTextMeasurer::FontMetrics(const MotionTextStyle& style,
                                       double& ascent, double& descent,
                                       double& leading, MotionError& error) {
    const LoadedFont* font = impl_->Font(style, error);
    if (font == nullptr) {
        return false;
    }
    ascent = font->ascent * style.font_size;
    descent = font->descent * style.font_size;
    leading = font->gap * style.font_size;
    return true;
}

bool PortableTextMeasurer::ResolveFontFile(const MotionTextStyle& style,
                                           std::string& file,
                                           MotionError& error) {
    const LoadedFont* font = impl_->Font(style, error);
    if (font == nullptr) {
        return false;
    }
    file = font->choice.face.file;
    return true;
}
