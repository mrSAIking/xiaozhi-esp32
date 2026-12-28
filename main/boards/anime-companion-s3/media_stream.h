#pragma once
#include "strip_flash.h"
#include <memory>

// AUM1: one keyframe followed by absolute four-row patches, including
// a last-to-first delta. No previous pixels or frame directory in RAM.
namespace aura::strip_flash {
inline bool MediaHeader(const uint8_t* b, uint32_t size) {
    return AnimatedSize(size) && u32(b)==0x314d5541 && u16(b+4)==320 &&
           u16(b+6)==480 && u16(b+8)>=2 && u16(b+8)<=120 &&
           (u16(b+10)==1 || u16(b+10)==2 || u16(b+10)==4) &&
           u32(b+12)==size && Crc(0,b,20)==u32(b+20);
}

struct Animation {
    uint32_t length=0, pos=536, end=0, loop=0;
    int frames=0, scale=0, frame=0, left=0, delay=0, first_delay=0;
    int x=0, y=0, width=0;
    bool wrapped=false;

    template<class Fetch>
    bool Open(uint32_t size, uint8_t* b, Fetch read, uint16_t* palette) {
        *this={};
        if (!AnimatedSize(size) || !read(0,536) || !MediaHeader(b,size)) return false;
        length=size;
        frames=u16(b+8);
        scale=u16(b+10);
        if (palette) for (int i=0;i<256;++i) palette[i]=u16(b+24+2*i);
        return true;
    }

    // Validation and playback share all bounds checks. Scratch >=2560 bytes,
    // output >=1280 pixels. Each call advances exactly one non-overlapping span.
    template<class Fetch>
    bool Next(uint8_t* b, Fetch read, const uint16_t* palette=nullptr, uint16_t* out=nullptr) {
        wrapped=false;
        if (!length || pos>length || (out && !palette)) return false;
        if (!left) {
            if (length-pos<8 || !read(pos,8)) return false;
            pos+=8;
            delay=u16(b);
            left=u16(b+2);
            if (delay<50 || delay>60000 || !left || left>120 ||
                (!frame && left!=120) || u32(b+4)>length-pos) return false;
            if (!frame) first_delay=delay;
            if (frame==frames && delay!=first_delay) return false;
            end=pos+u32(b+4);
            y=-4;
        }
        if (end-pos<8 || !read(pos,8)) return false;
        pos+=8;
        x=u16(b);
        if (u16(b+2)<=y) return false;
        y=u16(b+2);
        width=u16(b+4);
        const uint32_t n=u16(b+6);
        if (y>476 || y%4 || !width || x+width>320 || x%scale || width%scale ||
            (!frame && width!=320) || !n || n>2560 || n>end-pos || !read(pos,n)) return false;
        pos+=n;
        const int cols=width/scale, total=cols*(4/scale);
        int decoded=0;
        for (uint32_t i=0;i<n;) {
            const int tag=b[i++], count=(tag&127)+1;
            const uint32_t take=tag>=128 ? 1 : count;
            if (count>total-decoded || take>n-i) return false;
            if (out) {
                for (int j=0;j<count;++j) {
                    const uint16_t color=palette[b[i+(tag>=128?0:j)]];
                    const int k=decoded+j;
                    if (scale==1) out[k]=color;
                    else {
                        auto* dst=out+((k/cols)*width+k%cols)*scale;
                        for (int dy=0;dy<scale;++dy)
                            for (int dx=0;dx<scale;++dx) dst[dy*width+dx]=color;
                    }
                }
            }
            decoded+=count;
            i+=take;
        }
        if (decoded!=total) return false;
        if (--left) return pos<end;
        if (pos!=end) return false;
        if (!frame) loop=pos;
        if (++frame>frames) {
            if (length-pos>3) return false;
            if (pos<length) {
                if (!read(pos,length-pos)) return false;
                for (uint32_t i=0;i<length-pos;++i) if (b[i]) return false;
            }
            frame=1;
            pos=loop;
            wrapped=true;
        }
        return true;
    }
};

struct Playback {
    Animation stream;
    uint16_t palette[256];
    int64_t due=0, started=0;
};
static_assert(sizeof(Playback)<=608);
} // namespace aura::strip_flash
