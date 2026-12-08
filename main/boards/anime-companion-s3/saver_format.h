#pragma once

#include <cstddef>
#include <cstdint>

#define AURA_FIRMWARE_ASSET_LIMIT 0x620000

namespace aura::saver {
constexpr size_t kFirmwareLimit = AURA_FIRMWARE_ASSET_LIMIT;
constexpr size_t kSector = 4096;
constexpr uint32_t kAssetOffset = 0x920000, kAssetSize = 0x6e0000;
constexpr size_t kMediaBytes = kAssetSize - kFirmwareLimit;
constexpr size_t kImageSlot = 96 * 1024;
constexpr size_t kVideoSlot = kMediaBytes - kImageSlot;
constexpr size_t kFileHeader = 16, kMaxJpeg = 94208;
constexpr uint32_t kMediaMagic = 0x314d5541;  // AUM1 in little endian.
constexpr uint32_t kCommitMagic = 0x31435341;  // ASC1 in little endian.

enum class Kind : uint8_t { Image, Video };

constexpr size_t Offset(Kind kind) { return kFirmwareLimit + (kind == Kind::Video ? kImageSlot : 0); }
constexpr size_t Slot(Kind kind) { return kind == Kind::Image ? kImageSlot : kVideoSlot; }
constexpr size_t Capacity(Kind kind) { return Slot(kind) - kSector; }
constexpr bool ValidStorageLength(Kind kind, size_t size) {
    return size > kFileHeader && size <= Capacity(kind);
}
static_assert(kFirmwareLimit % 65536 == 0 && (kImageSlot % kSector == 0) && (kVideoSlot % kSector == 0));

constexpr uint16_t U16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
constexpr uint32_t U32(const uint8_t* p) { return uint32_t(U16(p)) | uint32_t(U16(p+2)) << 16; }
constexpr uint16_t BE16(const uint8_t* p) { return uint16_t(p[0]) << 8 | p[1]; }

struct Info {
    uint16_t w = 0, h = 0, fps = 0, frames = 0;
    uint32_t duration_ms = 0, bytes = 0;
};

inline Info ParseHeader(const uint8_t* data, size_t size, Kind kind) {
    if (!ValidStorageLength(kind, size) || U32(data) != kMediaMagic)
        return {};
    Info info{U16(data+4), U16(data+6), U16(data+8), U16(data+10), U32(data+12), uint32_t(size)};
    const bool dimensions = (info.w == 160 && info.h == 240) ||
        (info.w == 240 && info.h == 360) || (info.w == 320 && info.h == 480);
    if (kind == Kind::Image)
        return info.w == 320 && info.h == 480 && info.frames == 1 && info.fps == 0 &&
            info.duration_ms == 0 ? info : Info{};
    if (!dimensions || info.fps < 1 || info.fps > 10 || info.duration_ms < 1 ||
        info.duration_ms > 60000 || info.frames != (info.duration_ms * info.fps + 999)/1000)
        return {};
    return info;
}

inline bool ValidJpeg(const uint8_t* jpeg, size_t size, Info info) {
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
                BE16(jpeg+i+3) != info.h || BE16(jpeg+i+5) != info.w)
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

inline Info Validate(const uint8_t* data, size_t size, Kind kind) {
    const auto info = ParseHeader(data, size, kind);
    size_t offset = kFileHeader + 4 * info.frames;
    if (info.frames == 0 || offset > size)
        return {};
    for (unsigned i = 0; i < info.frames; ++i) {
        const auto bytes = U32(data + kFileHeader + 4*i);
        if (bytes > size - offset || !ValidJpeg(data + offset, bytes, info))
            return {};
        offset += bytes;
    }
    return offset == size ? info : Info{};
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
    bool Valid(Kind kind) const {
        return magic == kCommitMagic && ValidStorageLength(kind, bytes) && check == ~(magic ^ bytes ^ crc);
    }
};

inline unsigned FrameAt(Info info, uint64_t elapsed_us, bool loop) {
    if (!info.fps || !info.duration_ms || !info.frames)
        return 0;
    const uint64_t elapsed_ms = elapsed_us / 1000;
    const auto duration = info.duration_ms;
    const auto ms = loop ? elapsed_ms % duration : elapsed_ms < duration ? elapsed_ms : duration - 1;
    return unsigned(ms * info.fps / 1000);
}

template<class Pixel>
void Scale565(const uint16_t* src, Info info, Pixel put) {
    for (unsigned y=0; y<480; ++y) {
        const auto* row = src + (y * info.h / 480) * info.w;
        for (unsigned x=0; x<320; ++x)
            put(x, y, row[x * info.w / 320]);
    }
}
}  // namespace aura::saver
