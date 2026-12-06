#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <cstring>

namespace orb {
// Keep the existing Aura and Orb NVS values. Zero was the retired Classic.
enum class Visual : uint8_t { Aura = 1, Orb = 2, Auron = 3 };
constexpr Visual RestoreVisual(int stored) {
    switch (stored) {
        case int(Visual::Orb): return Visual::Orb;
        case int(Visual::Auron): return Visual::Auron;
        default: return Visual::Aura;
    }
}
inline constexpr const char* VisualName(Visual visual) {
    switch (visual) {
        case Visual::Auron: return "auron";
        case Visual::Orb: return "orb";
        default: return "aura";
    }
}
constexpr int MotionIndex(Visual visual) { return visual == Visual::Auron ? 1 : 0; }
enum class State { Standby, Listening, Thinking, Speaking };
struct Signals {
    bool capture = false, awaiting_reply = false, output = false;
    float mic = 0, speaker = 0, wake_age = -1;
};
constexpr State Classify(Signals s) {
    if (s.output) return State::Speaking;
    if (s.awaiting_reply) return State::Thinking;
    return s.capture ? State::Listening : State::Standby;
}

struct Settings {
    int density=6, rotation=5, glow=6, breathing=5, response=6, size=9, quality=1;
    bool pulse=true, rings=true;
    bool Valid() const;
    uint32_t Encode() const;
    static Settings Decode(uint32_t word);
    static Settings Preset(int quality);
};

class Renderer {
public:
    static constexpr int kWidth=296, kHeight=296, kX=12, kY=78;
    static constexpr size_t kBytes=kWidth*kHeight*sizeof(uint16_t);
    static constexpr int kPoints=650;
    void Render(uint16_t* pixels, int64_t now_us, Settings settings, Signals signals);

    // Front buffer belongs to LVGL and its display lock. Copy unchanged
    // background back as well, so moving particles leave no trails.
    template<class Draw>
    static void Publish(const uint16_t* orb, uint16_t* front, Draw draw) {
        for(int y=0;y<kHeight;y+=16) {
            int left=kWidth,right=-1;
            const int rows=std::min(16,kHeight-y);
            for(int row=y;row<y+rows;++row) {
                auto* dst=front+(kY+row)*320+kX;
                auto* src=orb+row*kWidth;
                if (std::memcmp(dst,src,kWidth*sizeof(*src))==0)
                    continue;
                int l=0,r=kWidth-1;
                while(dst[l]==src[l]) ++l;
                while(dst[r]==src[r]) --r;
                left=std::min(left,l);
                right=std::max(right,r);
                std::memcpy(dst+l,src+l,(r-l+1)*sizeof(*src));
            }
            if (right>=left) draw(kX+left,kY+y,right-left+1,rows);
        }
    }

private:
    struct Point { float x, y, z, phase; };
    std::array<Point,kPoints> points_{};
    bool seeded_ = false;
    State state_ = State::Standby;
    int64_t last_us_ = -1;
    float phase_ = 0, energy_ = 0, listening_ = 0, thinking_ = 0, speaking_ = 0;
};
}  // namespace orb
