#pragma once
#include "asset_boundary.h"
#include "strip_probe.h"

// ARV3 v1, see docs/aura-stage2.md. Addresses are derived, never supplied by metadata.
namespace aura::strip_flash {
constexpr uint32_t Sector = 4096, Payload = 320 * 480 * 2;
constexpr uint32_t A = AURA_FIRMWARE_ASSET_LIMIT, B = A + Sector + Payload;
constexpr uint32_t Spare = B + Sector + Payload;
static_assert(A == 0x620000 && B == 0x66c000 && Spare == 0x6b8000);
constexpr bool ValidLayout(uint32_t addr, uint32_t size, bool encrypted) {
    return addr == 0x920000 && size == 0x6e0000 && !encrypted;
}
constexpr bool Allowed(uint32_t off, uint32_t length) {
    return off >= A && off < Spare && length && length <= Spare-off;
}
inline uint16_t u16(const uint8_t* p) { return p[0] | (p[1]<<8); }
inline uint32_t u32(const uint8_t* p) { return u16(p) | (uint32_t(u16(p+2))<<16); }
inline uint64_t u64(const uint8_t* p) { return u32(p) | (uint64_t(u32(p+4))<<32); }

// IEEE CRC32, chain the previous result starting from zero.
inline uint32_t Crc(uint32_t crc, const uint8_t* p, uint32_t n) {
    constexpr uint32_t table[] = {
        0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c
    };
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc>>4) ^ table[crc & 15];
        crc = (crc>>4) ^ table[crc & 15];
    }
    return ~crc;
}

constexpr bool AnimatedSize(uint32_t n) {
    return n>=536 && n<Payload && n%4==0;
}
enum class Result { Checking, Ready, Invalid, Io };
struct Record {
    uint64_t generation = 0;
    uint32_t checksum = 0, size = 0;
    void Parse(const uint8_t* p) {
        if (u32(p)!=0x33565241 || u16(p+6)!=32 ||
            u16(p+8)!=320 || u16(p+10)!=480 || !((u16(p+4)==1 && u32(p+12)==Payload) ||
            (u16(p+4)==2 && AnimatedSize(u32(p+12)))) ||
            !u64(p+16) || u32(p+28)!=Crc(0,p,28) || u32(p+32)!=0x454e4f44 ||
            u32(p+36)!=u32(p+28) || u64(p+40)!=u64(p+16)) return;
        for (uint32_t i=48; i<Sector; ++i) if (p[i]!=255) return;
        generation=u64(p+16);
        checksum=u32(p+24);
        size=u32(p+12);
    }
};

struct Reader {
    Record slots[2]{};
    uint32_t base=0, offset=0, crc=0;
    int headers=0;
    bool verified=false;
    uint32_t Size() const { return slots[base==A?0:1].size; }

    // At most one bounded read per call. Never display a partially verified slot.
    template<class Fetch>
    Result Verify(const uint8_t* scratch, Fetch fetch) {
        if (verified) return Result::Ready;
        if (headers<2) {
            if (!fetch(headers==0 ? A : B,Sector)) return Result::Io;
            slots[headers++].Parse(scratch);
            return Result::Checking;
        }
        if (slots[0].generation==slots[1].generation) return Result::Invalid;
        const int i=slots[0].generation>slots[1].generation ? 0 : 1;
        base=i==0 ? A : B;
        const uint32_t left=Size()-offset;
        const uint32_t n=left<strip_probe::Bytes ? left : strip_probe::Bytes;
        if (!fetch(base+Sector+offset,n)) return Result::Io;
        crc=Crc(crc,scratch,n);
        offset+=n;
        if (offset==Size()) {
            if (crc==slots[i].checksum) {
                verified=true;
                return Result::Ready;
            }
            slots[i].generation=0; // try the other committed slot
            offset=crc=0;
        }
        return Result::Checking;
    }

    template<class Fetch>
    bool Load(int row, Fetch fetch) const {
        return verified && Size()==Payload && (base==A || base==B) && row>=0 &&
               row<=strip_probe::Height-strip_probe::Rows && row%strip_probe::Rows==0 &&
               fetch(base+Sector+row*strip_probe::Width*2,strip_probe::Bytes);
    }
};
}  // namespace aura::strip_flash
