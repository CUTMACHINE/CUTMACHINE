#include "HvarAdvances.h"

namespace {

// A table's bytes, read big-endian with bounds checked: a short read leaves
// `ok` false and returns 0.
class Reader {
public:
    explicit Reader(hb_blob_t* blob) : blob_(blob) {
        unsigned length = 0;
        const char* data = hb_blob_get_data(blob, &length);
        data_ = reinterpret_cast<const uint8_t*>(data);
        size_ = data != nullptr ? length : 0;
    }
    ~Reader() { hb_blob_destroy(blob_); }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    size_t size() const { return size_; }
    bool ok() const { return ok_; }

    uint32_t Unsigned(size_t offset, size_t bytes) {
        if (offset + bytes > size_ || offset + bytes < offset) {
            ok_ = false;
            return 0;
        }
        uint32_t value = 0;
        for (size_t at = 0; at < bytes; ++at) {
            value = (value << 8) | data_[offset + at];
        }
        return value;
    }
    uint16_t U16(size_t offset) {
        return static_cast<uint16_t>(Unsigned(offset, 2));
    }
    uint32_t U32(size_t offset) { return Unsigned(offset, 4); }
    int16_t I16(size_t offset) { return static_cast<int16_t>(U16(offset)); }
    int8_t I8(size_t offset) {
        return static_cast<int8_t>(static_cast<uint8_t>(Unsigned(offset, 1)));
    }
    int32_t I32(size_t offset) { return static_cast<int32_t>(U32(offset)); }

private:
    hb_blob_t* blob_;
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    bool ok_ = true;
};

}  // namespace

bool HvarAdvances::Load(hb_face_t* face) {
    advances_.clear();
    regions_.clear();
    data_.clear();
    map_.clear();
    has_map_ = false;
    Reader hvar(hb_face_reference_table(face, HB_TAG('H', 'V', 'A', 'R')));
    Reader hhea(hb_face_reference_table(face, HB_TAG('h', 'h', 'e', 'a')));
    Reader hmtx(hb_face_reference_table(face, HB_TAG('h', 'm', 't', 'x')));
    if (hvar.size() < 20 || hvar.U16(0) != 1 || hhea.size() < 36) {
        return false;
    }
    // hmtx: numberOfHMetrics advances; the glyphs after the last take its.
    const unsigned metrics = hhea.U16(34);
    const unsigned glyphs = hb_face_get_glyph_count(face);
    if (metrics == 0 || hmtx.size() < static_cast<size_t>(metrics) * 4) {
        return false;
    }
    advances_.resize(glyphs);
    for (unsigned glyph = 0; glyph < glyphs; ++glyph) {
        advances_[glyph] =
            hmtx.U16(size_t{4} * (glyph < metrics ? glyph : metrics - 1));
    }

    const size_t store = hvar.U32(4);
    const size_t mapOffset = hvar.U32(8);
    // ItemVariationStore: its region list, then its item variation data.
    if (hvar.U16(store) != 1) {
        return false;
    }
    const size_t regionList = store + hvar.U32(store + 2);
    const unsigned dataCount = hvar.U16(store + 6);
    const unsigned axisCount = hvar.U16(regionList);
    const unsigned regionCount = hvar.U16(regionList + 2);
    for (unsigned region = 0; region < regionCount; ++region) {
        Region read;
        for (unsigned axis = 0; axis < axisCount; ++axis) {
            const size_t at =
                regionList + 4 + (size_t{region} * axisCount + axis) * 6;
            read.start.push_back(hvar.I16(at));
            read.peak.push_back(hvar.I16(at + 2));
            read.end.push_back(hvar.I16(at + 4));
        }
        regions_.push_back(std::move(read));
    }
    for (unsigned index = 0; index < dataCount; ++index) {
        const size_t at = store + hvar.U32(store + 8 + size_t{4} * index);
        ItemData data;
        data.item_count = hvar.U16(at);
        const unsigned wordCount = hvar.U16(at + 2);
        const bool longWords = (wordCount & 0x8000) != 0;
        const unsigned words = wordCount & 0x7FFF;
        const unsigned regionIndexes = hvar.U16(at + 4);
        if (words > regionIndexes) {
            return false;
        }
        for (unsigned region = 0; region < regionIndexes; ++region) {
            data.regions.push_back(hvar.U16(at + 6 + size_t{2} * region));
        }
        const size_t wordSize = longWords ? 4 : 2;
        const size_t smallSize = longWords ? 2 : 1;
        const size_t rowSize =
            words * wordSize + (regionIndexes - words) * smallSize;
        size_t row = at + 6 + size_t{2} * regionIndexes;
        data.deltas.reserve(data.item_count * regionIndexes);
        for (size_t item = 0; item < data.item_count; ++item, row += rowSize) {
            size_t cell = row;
            for (unsigned region = 0; region < regionIndexes; ++region) {
                int32_t delta = 0;
                if (region < words) {
                    delta = longWords ? hvar.I32(cell) : hvar.I16(cell);
                    cell += wordSize;
                } else {
                    delta = longWords ? hvar.I16(cell) : hvar.I8(cell);
                    cell += smallSize;
                }
                data.deltas.push_back(delta);
            }
        }
        data_.push_back(std::move(data));
    }
    // DeltaSetIndexMap: glyph to (outer, inner); absent, the glyph id is
    // the inner index of the first data.
    if (mapOffset != 0) {
        const unsigned format = hvar.Unsigned(mapOffset, 1);
        const unsigned entryFormat = hvar.Unsigned(mapOffset + 1, 1);
        const size_t count =
            format == 0 ? hvar.U16(mapOffset + 2) : hvar.U32(mapOffset + 2);
        const size_t first = mapOffset + (format == 0 ? 4 : 6);
        const size_t entrySize = ((entryFormat & 0x30) >> 4) + 1;
        const unsigned innerBits = (entryFormat & 0x0F) + 1;
        if (format > 1) {
            return false;
        }
        for (size_t entry = 0; entry < count; ++entry) {
            const uint32_t value =
                hvar.Unsigned(first + entry * entrySize, entrySize);
            map_.push_back(
                {static_cast<uint16_t>(value >> innerBits),
                 static_cast<uint16_t>(value & ((1u << innerBits) - 1u))});
        }
        has_map_ = !map_.empty();
    }
    return hvar.ok() && hhea.ok() && hmtx.ok();
}

double HvarAdvances::Scalar(const Region& region, const int* coordinates,
                            unsigned count) const {
    double scalar = 1.0;
    for (size_t axis = 0; axis < region.peak.size(); ++axis) {
        const int peak = region.peak[axis];
        if (peak == 0) {
            continue;
        }
        const int start = region.start[axis];
        const int end = region.end[axis];
        const int coordinate = axis < count ? coordinates[axis] : 0;
        if (start > peak || peak > end || (start < 0 && end > 0)) {
            continue;
        }
        if (coordinate == peak) {
            continue;
        }
        if (coordinate <= start || coordinate >= end) {
            return 0.0;
        }
        scalar *= coordinate < peak
                      ? static_cast<double>(coordinate - start) / (peak - start)
                      : static_cast<double>(end - coordinate) / (end - peak);
    }
    return scalar;
}

double HvarAdvances::Advance(hb_codepoint_t glyph, const int* coordinates,
                             unsigned count) const {
    if (glyph >= advances_.size()) {
        return 0.0;
    }
    double advance = advances_[glyph];
    MapEntry entry{0, static_cast<uint16_t>(glyph)};
    if (has_map_) {
        entry = map_[glyph < map_.size() ? glyph : map_.size() - 1];
    } else if (glyph > 0xFFFF) {
        return advance;
    }
    if (entry.outer >= data_.size()) {
        return advance;
    }
    const ItemData& data = data_[entry.outer];
    if (entry.inner >= data.item_count) {
        return advance;
    }
    const size_t row = static_cast<size_t>(entry.inner) * data.regions.size();
    for (size_t region = 0; region < data.regions.size(); ++region) {
        const uint16_t index = data.regions[region];
        if (index >= regions_.size()) {
            continue;
        }
        const double scalar = Scalar(regions_[index], coordinates, count);
        if (scalar != 0.0) {
            advance += scalar * data.deltas[row + region];
        }
    }
    return advance;
}
