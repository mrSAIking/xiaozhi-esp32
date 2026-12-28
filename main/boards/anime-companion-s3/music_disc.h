#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace music::ui {
constexpr int Width = 320, Disc = 210, Left = 55, Top = 63;
constexpr uint16_t RGB(unsigned hex) {
    return ((hex >> 8) & 0xf800) | ((hex >> 5) & 0x7e0) | ((hex >> 3) & 31);
}
constexpr auto Background = RGB(0x0a0612);

inline unsigned U16(const uint8_t* p) { return p[0] | (unsigned(p[1]) << 8); }
inline const uint8_t* Asset(const uint8_t* base, int index) {
    auto p = base + 8 + 4 * index;
    return base + U16(p) + (U16(p+2) << 16);
}

// RGB565 interpolation with independent packed channels and 5-bit weights.
inline uint16_t Mix(uint16_t a, uint16_t b, unsigned alpha) {
    unsigned x = (a | (unsigned(a)<<16)) & 0x07e0f81f;
    unsigned y = (b | (unsigned(b)<<16)) & 0x07e0f81f;
    unsigned v = (x + (((y-x)*alpha)>>5)) & 0x07e0f81f;
    return uint16_t(v | v>>16);
}

inline uint8_t Next(std::string_view& s) {
    unsigned cp = uint8_t(s.front());
    s.remove_prefix(1);
    if (cp < 128) return cp >= 32 && cp < 127 ? cp : ' ';
    int n = cp < 192 ? 0 : cp < 224 ? 1 : cp < 240 ? 2 : 3;
    if (!n) return '?';
    cp &= 63 >> n;
    while (n--) {
        if (s.empty() || (uint8_t(s.front()) & 192) != 128) return '?';
        cp = (cp<<6) | (uint8_t(s.front()) & 63);
        s.remove_prefix(1);
    }
    if (cp>=161 && cp<=255) return cp;
    if (cp==0x2018 || cp==0x2019) return '\'';
    if (cp==0x201c || cp==0x201d) return '"';
    if (cp==0x2013 || cp==0x2014) return '-';
    if (cp==0x2026) return 133;
    return cp==160 ? ' ' : '?';
}

// The same 4-bit FreeType masks, baselines, advances and kerning are used
// on the board and in the preview. No font engine or scaling at runtime.
class Font {
    const uint8_t *table_, *pairs_, *masks_;
    int count_;
    int Kern(unsigned a, unsigned b) const {
        if (!a) return 0;
        unsigned key = (a<<8) | b;
        int lo=0, hi=count_;
        while (lo<hi) {
            int mid=(lo+hi)/2;
            auto p=pairs_+3*mid;
            unsigned pair = (unsigned(p[0])<<8) | p[1];
            if (pair==key) return int8_t(p[2])*4;
            if (pair>key) hi=mid;
            else lo=mid+1;
        }
        return 0;
    }
    const uint8_t* Glyph(int c) const { return table_+8*(c-32); }

public:
    Font(const uint8_t* base, int index) {
        table_=Asset(base,6+index);
        pairs_=table_+224*8+2;
        count_=U16(pairs_-2);
        masks_=pairs_+3*count_;
    }
    int Text(uint16_t* frame, std::string_view s, int x=0, int baseline=0,
             uint16_t color=0xffff, int limit=270) const {
        int pen=0, prev=0;
        bool shorten=false;
        if (frame && Text(nullptr,s)>limit) shorten=true;
        while (!s.empty()) {
            int c=Next(s);
            auto g=Glyph(c);
            if (!U16(g+6)) { c='?'; g=Glyph(c); }
            pen+=Kern(prev,c);
            if (shorten && pen+U16(g+6)+U16(Glyph(133)+6)>limit*64) {
                c=133;
                g=Glyph(c);
                s={};
            }
            if (frame) {
                int left=x+(pen+32)/64+int8_t(g[4]), top=baseline+int8_t(g[5]);
                auto mask=masks_+U16(g);
                for (int j=0,k=0;j<g[3];++j) {
                    for (int i=0;i<g[2];++i,++k) {
                        unsigned a=(mask[k/2]>>((k&1)*4))&15;
                        if (!a || unsigned(top+j)>=480 || unsigned(left+i)>=Width || left+i>=x+limit) continue;
                        auto& p=frame[(top+j)*Width+left+i];
                        p=Mix(p,color,(a*32+7)/15);
                    }
                }
            }
            pen+=U16(g+6);
            prev=c;
        }
        return (pen+32)/64;
    }
};

inline void Tile(uint16_t* f,const uint8_t* tile,int x,int y,int w,int h) {
    // Feather only interior edges. Keep the artwork flush at the panel corners.
    int feather = h<24 ? 4 : 13;
    for(int j=0;j<h;++j) for(int i=0;i<w;++i) {
        int edge=std::min({x ? i : feather, x+w<Width ? w-1-i : feather,
                           y ? j : feather, y+h<480 ? h-1-j : feather, feather});
        auto& p=f[(y+j)*Width+x+i];
        p=Mix(p,U16(tile+2*(j*w+i)),unsigned(32*edge/feather));
    }
}

inline void BackgroundArt(uint16_t* f,const uint8_t* data) {
    std::fill_n(f,Width*480,Background);
    Tile(f,Asset(data,2),0,0,92,64);
    Tile(f,Asset(data,3),222,452,98,28);
    const uint8_t* logo=Asset(data,1);
    for(int i=0;i<138*46;i++) {
        f[(7+i/138)*Width+91+i%138]=U16(logo+2*i);
    }
    Tile(f,Asset(data,4),231,394,27,19);
    Tile(f,Asset(data,5),24,395,17,17);
    // Static, dithered halo. The disc never samples from a previous frame.
    constexpr int dither[]{0,2,3,1};
    for (int y=53;y<288;y++) for (int x=20;x<300;x++) {
        int dx=x-160,dy=y-168;
        int dist=dx*dx+dy*dy;
        if (dist<10500 || dist>18769) continue;
        int glow=std::max(0,136-int(std::sqrt(float(dist))));
        glow=std::min(32,glow)*std::min({8,y-53,288-y})/8;
        int v=(glow*glow+16*dither[(x&1)+2*(y&1)])/44;
        f[y*Width+x]=RGB(((10+v)<<16)|((6+v/5)<<8)|(18+v*2));
    }
    constexpr auto footer="Press BOOT or say wake word to stop";
    Font small(data,4);
    small.Text(f,footer,(Width-small.Text(nullptr,footer))/2,448,RGB(0xb5acbf),310);
}

// Keep the unrotated metallic artwork in the existing player surface.
inline void DrawDisc(uint16_t* frame, const uint8_t* data) {
    const auto* tex = Asset(data, 0);
    for (int y = 0; y < Disc; ++y) {
        for (int x = 0; x < Disc; ++x) {
            const int dx = 2 * x - 209, dy = 2 * y - 209;
            if (dx * dx + dy * dy <= 208 * 208)
                frame[(Top + y) * Width + Left + x] = U16(tex + 2 * (y * Disc + x));
        }
    }
}

// The two orbits from the original player, with subpixel falloff. Both
// patches lie entirely inside the disc and never intersect the center logo.
template<class Dirty>
inline void MoveHighlights(uint16_t* frame, const uint8_t* data, unsigned before,
                           unsigned after, bool first, Dirty dirty) {
    const auto* tex = Asset(data, 0);
    struct Patch { int x, y, w, h; } patches[2];
    constexpr float radians = 6.283185307f / 20000;
    for (int i = 0; i < 2; ++i) {
        const int orbit = i ? 48 : 78, radius = i ? 3 : 6;
        const float offset = i * 2.45f;
        const float prev = before * radians + offset, next = after * radians + offset;
        const int old_x = std::lround(orbit * std::cos(prev));
        const int old_y = std::lround(orbit * std::sin(prev));
        const float cx = orbit * std::cos(next), cy = orbit * std::sin(next);
        const int nx = std::lround(cx), ny = std::lround(cy);
        const int left = std::min(old_x, nx) - radius, right = std::max(old_x, nx) + radius;
        const int top = std::min(old_y, ny) - radius, bottom = std::max(old_y, ny) + radius;
        const uint16_t tint = i ? RGB(0xdebaff) : 0xffff;
        for (int y = top; y <= bottom; ++y) {
            for (int x = left; x <= right; ++x) {
                // Restore from the immutable source and blend in one write.
                const int index = (105 + y) * Disc + 105 + x;
                const auto base = U16(tex + 2 * index);
                const float dx = x - cx, dy = y - cy;
                const float glow = std::max(0.f, 1.f - (dx * dx + dy * dy) /
                                                        ((radius + .5f) * (radius + .5f)));
                frame[(168 + y) * Width + 160 + x] =
                    Mix(base, tint, unsigned(31 * glow * glow + .5f));
            }
        }
        patches[i] = {160 + left, 168 + top, right - left + 1, bottom - top + 1};
    }
    if (!first) {
        for (const auto& p : patches) dirty(p.x, p.y, p.w, p.h);
    }
}

inline int Progress(unsigned ms,int duration) {
    return duration>0 ? int(std::min<uint64_t>(270,270ULL*ms/(1000ULL*duration))) : 0;
}
inline void Bar(uint16_t* f,int length) {
    for(int y=0;y<6;y++) for(int x=0;x<270;x++) {
        const int inset=(y==0 || y==5) ? 2 : 0;
        auto& p=f[(349+y)*Width+25+x];
        auto coverage=[&](int width) -> unsigned {
            int edge=std::min(x,width-1-x);
            if (edge<0) return 0;
            if (inset) return edge==0 ? 0 : edge==1 ? 17 : 31;
            if (edge==0) return y==1 || y==4 ? 17 : 31;
            return 32;
        };
        auto track=Mix(Background,RGB(0x40334e),coverage(270));
        p=Mix(track,RGB(0xce59fa),coverage(length));
    }
}

class PlayerRenderer {
    uint32_t track_=0, last_position_=0;
    int seconds_=-1, duration_=-1, progress_=-1, volume_=-1;
    int64_t last_advance_=0;
    char status_[20]{};
    bool opened_=false, frozen_=false;
    unsigned phase_ms_=0;
public:
    void Reset(){*this={};}
    bool Frozen() const {return frozen_;}
    // Use completed disc refreshes only. Smooth scheduling jitter and
    // leave two LVGL ticks free at the nominal cadence.
    static int FilterCost(int previous, int sample) {
        return previous ? (3 * previous + sample + 2) / 4 : sample;
    }
    static int Interval(int cost_ms) {
        return std::clamp(((cost_ms + 29) / 10) * 10, 60, 450);
    }

    template<class Dirty>
    void UpdateVolume(uint16_t* f, const uint8_t* data, int volume, Dirty dirty) {
        volume = std::clamp(volume, 0, 100);
        if (volume_ == volume) return;
        volume_ = volume;
        constexpr int left = 258;
        for (int row = 392; row < 416; ++row)
            std::fill_n(f + row * Width + left, Width - left, Background);
        char text[8];
        std::snprintf(text, sizeof(text), "%d%%", volume);
        Font medium(data, 3);
        // Keep the existing alignment except when 100% would cross the icon.
        int x = std::max(left, 294 - medium.Text(nullptr, text));
        medium.Text(f, text, x, 408, 0xffff, Width - x);
        dirty(left, 392, Width - left, 24);
    }

    template<class View,class Dirty>
    bool Draw(uint16_t* f,const uint8_t* data,const View& song,int volume,
              int64_t now,bool headroom,Dirty dirty) {
        const bool first=!opened_ || track_!=song.id;
        if(first) {
            Reset();
            opened_=true;
            track_=song.id;
            last_advance_=now;
            BackgroundArt(f,data);
            Font title(data,0);
            std::string_view text(song.title);
            size_t split=0;
            if (title.Text(nullptr,text)>270) {
                for (size_t i=1;i<text.size();++i) {
                    if (text[i]!=' ' && text[i]!='-' && text[i]!='_') continue;
                    if (title.Text(nullptr,text.substr(0,i))>270) break;
                    split=i;
                }
            }
            if (split) {
                title.Text(f,text.substr(0,split),24,301);
                title.Text(f,text.substr(split+(text[split]==' ')),24,330);
            } else title.Text(f,text,24,315);
        }
        bool moving=song.state=="Playing";
        bool advanced=song.ms>last_position_;
        if (advanced || !moving) last_advance_=now;
        const bool stalled=(moving && !advanced && now-last_advance_>=350) ||
                           (song.state=="Buffering" && last_position_>0);
        // Only advance on played samples. Drop time spent under pressure
        // rather than jumping to a different angle when rendering resumes.
        const bool resuming = frozen_;
        frozen_=!headroom || stalled || !moving;
        const bool animate = first || (advanced && !frozen_);
        if (animate) {
            const auto previous = phase_ms_;
            if (first) DrawDisc(f, data);
            if (first) phase_ms_=moving ? song.ms%20000 : 0;
            else {
                const uint32_t step = std::min<uint32_t>(resuming ? 120 : 450,
                                                         song.ms - last_position_);
                phase_ms_ = (phase_ms_ + step) % 20000;
            }
            MoveHighlights(f, data, first ? phase_ms_ : previous, phase_ms_, first, dirty);
        }
        last_position_=song.ms;
        int pos=Progress(song.ms,song.duration);
        if(progress_!=pos) {
            Bar(f,pos);
            progress_=pos;
            if (!first) dirty(25,349,270,6);
        }
        int seconds=int(song.ms/1000);
        char buf[24];
        auto clear=[&](int x,int y,int w,int h){
            for(int row=0;row<h;row++) std::fill_n(f+(y+row)*Width+x,w,Background);
            if (!first) dirty(x,y,w,h);
        };
        if (seconds_!=seconds) {
            seconds_=seconds;
            Font times(data,2);
            clear(23,359,78,18);
            std::snprintf(buf,sizeof(buf),"%02d:%02d",seconds/60,seconds%60);
            times.Text(f,buf,25,373,RGB(0xbdb4c6));
        }
        if (duration_!=song.duration) {
            duration_=song.duration;
            clear(217,359,80,18);
            Font times(data,2);
            if(song.duration>0) std::snprintf(buf,sizeof(buf),"%02d:%02d",song.duration/60,song.duration%60);
            else std::strcpy(buf,"--:--");
            times.Text(f,buf,295-times.Text(nullptr,buf),373,RGB(0xbdb4c6));
        }
        Font medium(data,3);
        const char* state=stalled?"Buffering":song.state.c_str();
        if(std::strcmp(status_,state)) {
            std::snprintf(status_,sizeof(status_),"%s",state);
            clear(44,392,170,24);
            medium.Text(f,status_,46,408,RGB(0xe1a0ff),165);
        }
        UpdateVolume(f, data, volume, [&](int x, int y, int w, int h) {
            if (!first) dirty(x, y, w, h);
        });
        if(first) dirty(0,0,320,480);
        return animate;
    }
};
} // namespace music::ui
