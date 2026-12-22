#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace aura::scene {
// Character ids match avatar::ResolveCharacterMode. None excludes boot and recovery.
enum Id { None=0, Aura=2, Auron=4, Orb=6, CalendarDay, CalendarNight, Timer, Player };
constexpr int Width=320, Height=480;
constexpr unsigned Bytes=Width*Height*sizeof(uint16_t);

// Only this cancellation signal crosses task boundaries.
inline std::atomic<unsigned> interruption{0};
inline void Interrupt() { interruption.fetch_add(1,std::memory_order_relaxed); }

constexpr bool EnoughMemory(unsigned free, unsigned largest) {
    return free >= Bytes+1536*1024 && largest >= Bytes+128*1024;
}

constexpr bool Zoom(int from,int to) {
    return from>=Aura && from<Orb && (from^1)==to;
}

// Count includes the exact destination. At 10 MHz a single RGB666 scan takes
// at least 369 ms. Permit one midpoint, or cut if even one scan exceeds 500 ms.
constexpr int Frames(int scan_us) {
    if(scan_us<=0 || scan_us>500000) return 1;
    return std::clamp(450000/scan_us,2,6);
}

constexpr unsigned Ease(unsigned t) {
    return (t*t*(768-2*t)+32768)>>16;
}

constexpr uint16_t Blend(uint16_t a,uint16_t b,unsigned weight) {
    // The red and blue fields have enough separation for 8 fractional bits
    // only after expansion. Compute independently to avoid carry between fields.
    const auto mix=[=](unsigned shift,unsigned mask) {
        return (((((a>>shift)&mask)*(256-weight)+((b>>shift)&mask)*weight+128)>>8)<<shift);
    };
    return mix(11,31)|mix(5,63)|mix(0,31);
}

struct Crop { int x,y,width; };
constexpr Crop Views[]={{-378, -24, 1480},{42, -16, 640},{-8, -12, 1040},{238, -12, 548}};

// Inverse mapping in Q16. Both directions sample the full-body view, then
// publish the true destination asset on the final scan. Master crops are 2:3.
struct Camera {
    int x0,y0,step;
    Camera(int mode,unsigned half) {
        const auto full=Views[(mode-Aura)&2], close=Views[((mode-Aura)&2)+1];
        step=65536-int(int64_t(full.width-close.width)*half*256/full.width);
        const auto offset=[&](int delta) {
            return int(int64_t(delta)*Width*half*256/full.width)+(step-65536)/2;
        };
        x0=offset(close.x-full.x);
        y0=offset(close.y-full.y);
    }
    void Row(const uint16_t* full,int x,int y,uint16_t* dest,int count) const {
        const int v=std::clamp(y0+y*step,0,(Height-1)<<16);
        const auto* row=full+(v>>16)*Width;
        const auto* below=(v>>16)==Height-1 ? row : row+Width;
        const unsigned fy=(v>>8)&255;
        int u=x0+x*step;
        for(int i=0;i<count;++i,u+=step) {
            const int pos=std::clamp(u,0,(Width-1)<<16);
            const int l=pos>>16, r=std::min(l+1,Width-1);
            const unsigned fx=(pos>>8)&255;
            dest[i]=Blend(Blend(row[l],row[r],fx),Blend(below[l],below[r],fx),fy);
        }
    }
};

struct Plan {
    int from=None,to=None,index=0,count=0;
    void Begin(int a,int b,int scan_us,bool ready) {
        from=a; to=b;
        count=ready && a!=None && b!=None && a!=b ? Frames(scan_us) : 1;
        index=count>1 ? 1 : 0;
    }
    bool Active() const { return index!=0; }
    unsigned Alpha() const { return Active() ? Ease(256*index/count) : 256; }
    void Cancel() { index=0; }
    void Advance(int cost_us) {
        if(!Active()) return;
        if(index==count) Cancel();
        else if(cost_us>500000 || cost_us*count>1000000) index=count;
        else ++index;
    }
    void Row(const uint16_t* previous,const uint16_t* target,int x,int y,
             uint16_t* pixels,int width) const {
        const unsigned weight=Alpha();
        if(weight==256) return; // LVGL supplied the exact, fully composited destination
        if(Zoom(from,to)) {
            const bool outward=from&1;
            Camera(from,outward ? 256-weight : weight).Row(
                outward ? target : previous,x,y,pixels,width);
        } else {
            const auto* source=previous+y*Width+x;
            for(int i=0;i<width;++i) pixels[i]=Blend(source[i],pixels[i],weight);
        }
    }
};
}  // namespace aura::scene
