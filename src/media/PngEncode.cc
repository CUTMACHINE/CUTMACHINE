#include "PngEncode.h"

#include <zlib.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {

void PutBigEndian(std::string& out, uint32_t value) {
    out.push_back(static_cast<char>((value >> 24U) & 0xFFU));
    out.push_back(static_cast<char>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<char>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<char>(value & 0xFFU));
}

// One chunk: its length, its type, its data and the CRC of type and data.
void PutChunk(std::string& out, const char type[4], const uint8_t* data,
              size_t size) {
    PutBigEndian(out, static_cast<uint32_t>(size));
    const size_t start = out.size();
    out.append(type, 4);
    if (size > 0) {
        out.append(reinterpret_cast<const char*>(data), size);
    }
    const uLong crc =
        crc32(0L, reinterpret_cast<const Bytef*>(out.data() + start),
              static_cast<uInt>(out.size() - start));
    PutBigEndian(out, static_cast<uint32_t>(crc));
}

// ImageIO's rounding, measured on every premultiplied pair: the nearest
// straight value, 0 where nothing covers.
uint8_t Straight(uint8_t value, uint8_t alpha) {
    if (alpha == 0) {
        return 0;
    }
    const unsigned straight = (value * 510U + alpha) / (2U * alpha);
    return static_cast<uint8_t>(straight > 255U ? 255U : straight);
}

uint8_t Paeth(uint8_t left, uint8_t up, uint8_t upLeft) {
    const int estimate = left + up - upLeft;
    const int toLeft = std::abs(estimate - left);
    const int toUp = std::abs(estimate - up);
    const int toUpLeft = std::abs(estimate - upLeft);
    if (toLeft <= toUp && toLeft <= toUpLeft) {
        return left;
    }
    return toUp <= toUpLeft ? up : upLeft;
}

// The row filtered by `type` into `out` (its filter byte first).
void FilterRow(int type, const std::vector<uint8_t>& row,
               const std::vector<uint8_t>& previous,
               std::vector<uint8_t>& out) {
    constexpr size_t kPixel = 4;
    out[0] = static_cast<uint8_t>(type);
    for (size_t at = 0; at < row.size(); ++at) {
        const uint8_t left = at >= kPixel ? row[at - kPixel] : 0;
        const uint8_t up = previous[at];
        const uint8_t upLeft = at >= kPixel ? previous[at - kPixel] : 0;
        uint8_t predicted = 0;
        switch (type) {
            case 1:
                predicted = left;
                break;
            case 2:
                predicted = up;
                break;
            case 3:
                predicted = static_cast<uint8_t>((left + up) / 2);
                break;
            case 4:
                predicted = Paeth(left, up, upLeft);
                break;
            default:
                break;
        }
        out[at + 1] = static_cast<uint8_t>(row[at] - predicted);
    }
}

// What the heuristic minimises: the filtered bytes read as signed.
uint64_t Cost(const std::vector<uint8_t>& filtered) {
    uint64_t sum = 0;
    for (size_t at = 1; at < filtered.size(); ++at) {
        const auto value = static_cast<int8_t>(filtered[at]);
        sum += static_cast<uint64_t>(value < 0 ? -value : value);
    }
    return sum;
}

class Deflater {
public:
    Deflater() { std::memset(&stream_, 0, sizeof stream_); }
    ~Deflater() {
        if (open_) {
            deflateEnd(&stream_);
        }
    }
    Deflater(const Deflater&) = delete;
    Deflater& operator=(const Deflater&) = delete;

    bool Open() {
        open_ = deflateInit(&stream_, Z_BEST_SPEED) == Z_OK;
        return open_;
    }

    bool Add(const uint8_t* data, size_t size, bool last) {
        stream_.next_in = const_cast<Bytef*>(data);
        stream_.avail_in = static_cast<uInt>(size);
        std::array<uint8_t, 1 << 16> buffer{};
        while (true) {
            stream_.next_out = buffer.data();
            stream_.avail_out = static_cast<uInt>(buffer.size());
            const int status = deflate(&stream_, last ? Z_FINISH : Z_NO_FLUSH);
            if (status == Z_STREAM_ERROR) {
                return false;
            }
            out_.append(reinterpret_cast<const char*>(buffer.data()),
                        buffer.size() - stream_.avail_out);
            if (last ? status == Z_STREAM_END : stream_.avail_in == 0) {
                return true;
            }
        }
    }

    const std::string& out() const { return out_; }

private:
    z_stream stream_{};
    bool open_ = false;
    std::string out_;
};

}  // namespace

bool EncodeRgbaPng(int32_t width, int32_t height,
                   const std::vector<uint8_t>& premultiplied, std::string& png,
                   std::string& error) {
    if (width <= 0 || height <= 0) {
        error = "the picture has no size";
        return false;
    }
    const auto columns = static_cast<size_t>(width);
    const auto rows = static_cast<size_t>(height);
    if (columns > std::numeric_limits<size_t>::max() / 4 / rows ||
        premultiplied.size() != columns * rows * 4) {
        error = "the picture's size does not match its RGBA pixels";
        return false;
    }
    const size_t stride = columns * 4;
    if (stride > std::numeric_limits<uInt>::max()) {
        error = "the picture is too wide for a PNG";
        return false;
    }
    Deflater deflater;
    if (!deflater.Open()) {
        error = "cannot start the PNG's compression";
        return false;
    }
    std::vector<uint8_t> row(stride);
    std::vector<uint8_t> previous(stride, 0);
    std::vector<uint8_t> trial(stride + 1);
    std::vector<uint8_t> best(stride + 1);
    for (size_t y = 0; y < rows; ++y) {
        const uint8_t* source = premultiplied.data() + y * stride;
        for (size_t x = 0; x < stride; x += 4) {
            const uint8_t alpha = source[x + 3];
            row[x] = Straight(source[x], alpha);
            row[x + 1] = Straight(source[x + 1], alpha);
            row[x + 2] = Straight(source[x + 2], alpha);
            row[x + 3] = alpha;
        }
        uint64_t bestCost = std::numeric_limits<uint64_t>::max();
        for (int type = 0; type <= 4; ++type) {
            FilterRow(type, row, previous, trial);
            const uint64_t cost = Cost(trial);
            if (cost < bestCost) {
                bestCost = cost;
                best.swap(trial);
            }
        }
        if (!deflater.Add(best.data(), best.size(), y + 1 == rows)) {
            error = "cannot compress the PNG";
            return false;
        }
        previous.swap(row);
    }
    const std::string& compressed = deflater.out();
    if (compressed.size() >
        static_cast<size_t>(std::numeric_limits<int32_t>::max())) {
        error = "the PNG is too large";
        return false;
    }
    png.clear();
    png.reserve(compressed.size() + 64);
    static constexpr std::array<uint8_t, 8> kSignature = {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png.append(reinterpret_cast<const char*>(kSignature.data()),
               kSignature.size());
    std::string header;
    PutBigEndian(header, static_cast<uint32_t>(width));
    PutBigEndian(header, static_cast<uint32_t>(height));
    // 8 bits, RGBA, deflate, adaptive filtering, not interlaced.
    header.append({'\x08', '\x06', '\x00', '\x00', '\x00'});
    PutChunk(png, "IHDR", reinterpret_cast<const uint8_t*>(header.data()),
             header.size());
    const uint8_t perceptual = 0;
    PutChunk(png, "sRGB", &perceptual, 1);
    PutChunk(png, "IDAT", reinterpret_cast<const uint8_t*>(compressed.data()),
             compressed.size());
    PutChunk(png, "IEND", nullptr, 0);
    return true;
}
