#pragma once
#include <cstdint>
#include <cstring>

namespace music {
struct Frame {
    int rate = 0, samples = 0, kbps = 0, bytes = 0;
    explicit Frame(const uint8_t* h) {
        if (h[0] != 255 || (h[1] & 0xe6) != 0xe2) return;
        int version = (h[1] >> 3) & 3, br = h[2] >> 4, sr = (h[2] >> 2) & 3;
        if (version == 1 || !br || br == 15 || sr == 3) return;
        constexpr int rates[] = {44100,48000,32000};
        constexpr int high[] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320};
        constexpr int low[] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160};
        rate = rates[sr] / (version == 3 ? 1 : version == 2 ? 2 : 4);
        samples = version == 3 ? 1152 : 576;
        kbps = version == 3 ? high[br] : low[br];
        bytes = samples * 125 * kbps / rate + ((h[2] >> 1) & 1);
    }
};
struct Mp3Clock {
    uint32_t frames = 0, declared = 0, trim = 0;
    uint64_t consumed = 0;
    int rate = 0, samples = 0, kbps = 0;
    bool variable = false, mixed = false, header = false;
    static uint32_t word(const uint8_t* p) {
        return (uint32_t(p[0])<<24) | (uint32_t(p[1])<<16) | (p[2]<<8) | p[3];
    }
    void add(const uint8_t* p, const Frame& f, uint64_t length) {
        if (!frames) {
            rate=f.rate; samples=f.samples; kbps=f.kbps;
            bool mono = p[3] >> 6 == 3;
            int side = samples==1152 ? (mono ? 17 : 32) : (mono ? 9 : 17);
            int x = 4 + side + ((p[1]&1) ? 0 : 2);
            if (x+12<=f.bytes && (!memcmp(p+x,"Xing",4) || !memcmp(p+x,"Info",4))) {
                header = true;
                auto flags = word(p+x+4);
                if (flags&1) declared = word(p+x+8);
                // Optional LAME/Lavc gapless fields follow the variable Xing fields.
                int tag=x+8+((flags&1)?4:0)+((flags&2)?4:0)+((flags&4)?100:0)+((flags&8)?4:0);
                if (tag+24<=f.bytes && (!memcmp(p+tag,"LAME",4) || !memcmp(p+tag,"Lavc",4))) {
                    auto d=p+tag+21;
                    trim=(d[0]<<4)+(d[1]>>4)+((d[1]&15)<<8)+d[2];
                }
            } else if (f.bytes>=54 && !memcmp(p+36,"VBRI",4)) {
                declared = word(p+50);
            }
            // Reject impossible frame counts and avoid bogus multi-day timestamps.
            if (declared > 86400ULL*rate/samples || (length &&
                (declared*24ULL>length || (declared+1ULL)*1441+128<length))) declared=0;
        }
        mixed |= rate!=f.rate || samples!=f.samples;
        variable |= kbps!=f.kbps;
        consumed += f.bytes;
        ++frames;
        if (frames > declared + unsigned(header)) declared=0;
    }
    // Milliseconds. Without a trustworthy frame count, wait for 16 matching
    // headers, then refine a VBR estimate as the observed byte average settles.
    int duration(uint64_t length, bool finished=false) const {
        if (!frames || mixed) return 0;
        uint64_t ms;
        if (finished || declared) {
            uint64_t count = finished ? frames - unsigned(header) : declared;
            if (count * samples <= trim) return 0;
            ms = ((count * samples - trim) * 1000 + rate/2) / rate;
        } else {
            if (!length || frames<16 || length<consumed || length>UINT32_MAX) return 0;
            ms = !variable ? length*8/kbps :
                (length * frames / consumed) * samples * 1000 / rate;
        }
        return ms > 86400000 ? 0 : int(ms);
    }
};
}  // namespace music
