#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <cstring>

namespace orb {
enum class Visual : uint8_t { Classic, Purple, Orb };
constexpr Visual RestoreVisual(int stored, bool purple) {
    return stored >= 0 && stored <= int(Visual::Orb)
        ? static_cast<Visual>(stored) : purple ? Visual::Purple : Visual::Classic;
}
inline constexpr const char* kVisualNames[] = {"classic","purple","orb"};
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
