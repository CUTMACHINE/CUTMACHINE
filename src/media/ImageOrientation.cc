#include "ImageOrientation.h"

#include <array>
#include <cstring>
#include <fstream>

namespace {

// An Exif segment fits in one JPEG segment (64 KiB); a PNG eXIf chunk has no
// such limit, but one larger than this is not a photo's.
constexpr uint32_t kLargestExif = 1u << 20;

uint32_t Read16(const uint8_t* bytes, bool big) {
    return big ? (static_cast<uint32_t>(bytes[0]) << 8) | bytes[1]
               : (static_cast<uint32_t>(bytes[1]) << 8) | bytes[0];
}

uint32_t Read32(const uint8_t* bytes, bool big) {
    return big ? (Read16(bytes, true) << 16) | Read16(bytes + 2, true)
               : (Read16(bytes + 2, false) << 16) | Read16(bytes, false);
}

int32_t OrientationOfJpeg(std::ifstream& file) {
    // Markers after the start of image, up to the start of scan: each but
    // the restart and TEM markers carries a length that counts itself.
    for (int guard = 0; guard < 4096; ++guard) {
        int byte = file.get();
        if (byte != 0xFF) {
            return 1;
        }
        while (byte == 0xFF) {
            byte = file.get();
        }
        if (byte == EOF || byte == 0xD9 || byte == 0xDA) {
            return 1;
        }
        if (byte == 0x01 || (byte >= 0xD0 && byte <= 0xD7)) {
            continue;
        }
        std::array<uint8_t, 2> length_bytes{};
        if (!file.read(reinterpret_cast<char*>(length_bytes.data()), 2)) {
            return 1;
        }
        const uint32_t length = Read16(length_bytes.data(), true);
        if (length < 2) {
            return 1;
        }
        const uint32_t payload = length - 2;
        if (byte == 0xE1 && payload > 6) {
            std::vector<uint8_t> data(payload);
            if (!file.read(reinterpret_cast<char*>(data.data()), payload)) {
                return 1;
            }
            if (std::memcmp(data.data(), "Exif\0\0", 6) == 0) {
                return ImageOrientationInTiff(data.data() + 6, payload - 6);
            }
            continue;  // An APP1 of XMP: the Exif one may follow.
        }
        file.seekg(payload, std::ios::cur);
    }
    return 1;
}

int32_t OrientationOfPng(std::ifstream& file) {
    // Chunks after the signature: length, type, data, CRC. eXIf is meant to
    // come before the picture's data but may follow it, so the walk skips
    // IDAT without reading it and stops at IEND.
    for (int guard = 0; guard < 65536; ++guard) {
        std::array<uint8_t, 8> head{};
        if (!file.read(reinterpret_cast<char*>(head.data()), 8)) {
            return 1;
        }
        const uint32_t length = Read32(head.data(), true);
        const char* type = reinterpret_cast<const char*>(head.data() + 4);
        if (std::memcmp(type, "IEND", 4) == 0) {
            return 1;
        }
        if (std::memcmp(type, "eXIf", 4) == 0) {
            if (length > kLargestExif) {
                return 1;
            }
            std::vector<uint8_t> data(length);
            if (!file.read(reinterpret_cast<char*>(data.data()), length)) {
                return 1;
            }
            return ImageOrientationInTiff(data.data(), data.size());
        }
        file.seekg(static_cast<std::streamoff>(length) + 4, std::ios::cur);
    }
    return 1;
}

}  // namespace

int32_t ImageOrientationInTiff(const uint8_t* tiff, size_t size) {
    if (size < 8) {
        return 1;
    }
    bool big = false;
    if (tiff[0] == 'M' && tiff[1] == 'M') {
        big = true;
    } else if (tiff[0] != 'I' || tiff[1] != 'I') {
        return 1;
    }
    if (Read16(tiff + 2, big) != 42) {
        return 1;
    }
    const uint32_t directory = Read32(tiff + 4, big);
    if (directory > size - 2) {
        return 1;
    }
    const uint32_t entries = Read16(tiff + directory, big);
    for (uint32_t index = 0; index < entries; ++index) {
        const size_t entry = directory + 2 + static_cast<size_t>(index) * 12;
        if (entry + 12 > size) {
            return 1;
        }
        if (Read16(tiff + entry, big) != 0x0112) {
            continue;
        }
        // A SHORT, as the standard has it; some writers put a LONG.
        const uint32_t type = Read16(tiff + entry + 2, big);
        const uint32_t value = type == 3   ? Read16(tiff + entry + 8, big)
                               : type == 4 ? Read32(tiff + entry + 8, big)
                                           : 1;
        return value >= 1 && value <= 8 ? static_cast<int32_t>(value) : 1;
    }
    return 1;
}

int32_t ReadImageOrientation(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::array<uint8_t, 8> signature{};
    if (!file.read(reinterpret_cast<char*>(signature.data()), 2)) {
        return 1;
    }
    if (signature[0] == 0xFF && signature[1] == 0xD8) {
        return OrientationOfJpeg(file);
    }
    static constexpr std::array<uint8_t, 8> kPng = {0x89, 'P',  'N',  'G',
                                                    0x0D, 0x0A, 0x1A, 0x0A};
    if (!file.read(reinterpret_cast<char*>(signature.data()) + 2, 6) ||
        signature != kPng) {
        return 1;
    }
    return OrientationOfPng(file);
}

void OrientImage(int32_t orientation, int32_t& width, int32_t& height,
                 std::vector<uint8_t>& pixels) {
    if (orientation <= 1 || orientation > 8 || width <= 0 || height <= 0) {
        return;
    }
    const bool quarter = orientation >= 5;
    const int32_t shown_width = quarter ? height : width;
    const int32_t shown_height = quarter ? width : height;
    std::vector<uint8_t> shown(pixels.size());
    for (int32_t y = 0; y < height; ++y) {
        for (int32_t x = 0; x < width; ++x) {
            // Where the stored pixel (x, y) is shown: EXIF says which side
            // of the picture its first row and first column are seen on.
            int32_t to_x = x;
            int32_t to_y = y;
            switch (orientation) {
                case 2:  // Mirrored left to right.
                    to_x = width - 1 - x;
                    break;
                case 3:  // Upside down.
                    to_x = width - 1 - x;
                    to_y = height - 1 - y;
                    break;
                case 4:  // Mirrored top to bottom.
                    to_y = height - 1 - y;
                    break;
                case 5:  // First row on the left, first column on top.
                    to_x = y;
                    to_y = x;
                    break;
                case 6:  // A quarter turn clockwise to show.
                    to_x = height - 1 - y;
                    to_y = x;
                    break;
                case 7:  // First row on the right, first column below.
                    to_x = height - 1 - y;
                    to_y = width - 1 - x;
                    break;
                default:  // 8: a quarter turn counter-clockwise to show.
                    to_x = y;
                    to_y = width - 1 - x;
                    break;
            }
            std::memcpy(
                &shown[(static_cast<size_t>(to_y) * shown_width + to_x) * 4],
                &pixels[(static_cast<size_t>(y) * width + x) * 4], 4);
        }
    }
    pixels = std::move(shown);
    width = shown_width;
    height = shown_height;
}
