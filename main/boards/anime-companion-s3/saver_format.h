#pragma once

#include <cstddef>
#include <cstdint>

#define AURA_FIRMWARE_ASSET_LIMIT 0x620000

namespace aura::saver {
constexpr size_t kFirmwareLimit = AURA_FIRMWARE_ASSET_LIMIT;
constexpr size_t kSector = 4096;
constexpr uint32_t kAssetOffset = 0x920000, kAssetSize = 0x6e0000;
constexpr size_t kImageSlot = 96 * 1024;
constexpr size_t kImageCapacity = kImageSlot - kSector;
constexpr size_t kFileHeader = 16, kJpegOffset = kFileHeader + 4;
constexpr size_t kMaxJpeg = kImageCapacity - kJpegOffset;
constexpr uint16_t kWidth = 320, kHeight = 480;
constexpr uint32_t kMediaMagic = 0x314d5541;  // AUM1 in little endian.
constexpr uint32_t kCommitMagic = 0x31435341;  // ASC1 in little endian.
static_assert(kFirmwareLimit % 65536 == 0 && kImageSlot % kSector == 0 &&
              kFirmwareLimit + kImageSlot <= kAssetSize);

constexpr bool ValidStorageLength(size_t size) {
    return size > kJpegOffset && size <= kImageCapacity;
}
constexpr uint16_t U16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
constexpr uint32_t U32(const uint8_t* p) { return uint32_t(U16(p)) | uint32_t(U16(p+2)) << 16; }
constexpr uint16_t BE16(const uint8_t* p) { return uint16_t(p[0]) << 8 | p[1]; }

inline bool ValidImageHeader(const uint8_t* data, size_t size) {
    return ValidStorageLength(size) && U32(data) == kMediaMagic &&
        U16(data+4) == kWidth && U16(data+6) == kHeight && U16(data+8) == 0 &&
        U16(data+10) == 1 && U32(data+12) == 0 && U32(data+kFileHeader) == size-kJpegOffset;
}

inline bool ValidJpeg(const uint8_t* jpeg, size_t size) {
    // Browser Canvas produces sequential baseline JPEG. Bound every marker before
    // admitting the frame to the decoder and reject unexpected image dimensions.
    if (size < 16 || size > kMaxJpeg || jpeg[0] != 255 || jpeg[1] != 216 ||
        jpeg[size-2] != 255 || jpeg[size-1] != 217)
        return false;
    bool sof = false;
    for (size_t i = 2; i < size - 4;) {
        if (jpeg[i++] != 255)
            return false;
        while (i < size - 3 && jpeg[i] == 255)
            ++i;
        const uint8_t marker = jpeg[i++];
        const size_t length = BE16(jpeg + i);
        if (length < 2 || length > size - i - 2)
            return false;
        if (marker == 0xc0) {
            if (sof || length != 17 || jpeg[i+2] != 8 || jpeg[i+7] != 3 ||
                BE16(jpeg+i+3) != kHeight || BE16(jpeg+i+5) != kWidth)
                return false;
            sof = true;
        } else if (marker == 0xda) {
            return sof && length == 12 && jpeg[i+2] == 3 && i + length < size-2;
        } else if (!(marker == 0xdb || marker == 0xc4 || marker == 0xdd || marker == 0xfe ||
                     (marker >= 0xe0 && marker <= 0xef))) {
            return false;
        }
        i += length;
    }
    return false;
}

inline bool ValidImage(const uint8_t* data, size_t size) {
    return ValidImageHeader(data, size) && ValidJpeg(data + kJpegOffset, size - kJpegOffset);
}

inline uint32_t ExtendCrc(uint32_t crc, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    constexpr uint32_t table[] = {0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,
        0x4db26158,0x5005713c,0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,
        0xa00ae278,0xbdbdf21c};
    for (size_t i=0; i<size; ++i) {
        crc ^= bytes[i];
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }
    return crc;
}
inline uint32_t Crc32(const void* data, size_t size) { return ~ExtendCrc(~0u, data, size); }

struct Commit {
    uint32_t magic, bytes, crc, check;
    bool Valid(size_t capacity) const {
        return magic == kCommitMagic && bytes > kJpegOffset && bytes <= capacity &&
            check == ~(magic ^ bytes ^ crc);
    }
};
}  // namespace aura::saver
