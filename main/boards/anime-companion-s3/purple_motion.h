#pragma once

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace avatar {
struct MotionControl {
    bool on;
    int ds, intensity;
    bool Valid(int max_ds) const {
        return ds >= 20 && ds <= max_ds && intensity >= 0 && intensity <= 100;
    }
    bool operator==(const MotionControl& rhs) const {
        return on==rhs.on && ds==rhs.ds && intensity==rhs.intensity;
    }
};

struct PurpleSettings {
    MotionControl breath{true,45,50}, hands{true,60,30},
                  hair{true,60,25}, dress{true,55,20};
    using Record = std::array<uint8_t,13>;
    bool Valid() const {
        return breath.Valid(80) && hands.Valid(100) && hair.Valid(120) && dress.Valid(120);
    }
    Record Encode() const {
        Record record{2};
        unsigned offset=1;
        for(auto control:{breath,hands,hair,dress}){
            record[offset++]=control.on;
            record[offset++]=control.ds;
            record[offset++]=control.intensity;
        }
        return record;
    }
    static PurpleSettings Decode(const Record& record, PurpleSettings fallback) {
        if(record[0]!=2 || record[1]>1 || record[4]>1 || record[7]>1 || record[10]>1)
            return fallback;
        auto control=[&](int i){return MotionControl{bool(record[i]),record[i+1],record[i+2]};};
        PurpleSettings result{control(1),control(4),control(7),control(10)};
        return result.Valid() ? result : fallback;
    }
    bool operator==(const PurpleSettings& rhs) const {
        return breath==rhs.breath && hands==rhs.hands && hair==rhs.hair && dress==rhs.dress;
    }
};

inline constexpr PurpleSettings kAuronMotion{
    {true, 46, 58}, {true, 68, 36}, {true, 57, 40}, {false, 55, 0}
};

struct PurplePose {
    float breath{}, arms[2]{}, hair[2]{}, dress{};
    bool Neutral() const {
        return breath==0 && arms[0]==0 && arms[1]==0 && hair[0]==0 && hair[1]==0 && dress==0;
    }
};

class PurpleMotion {
public:
    PurplePose Step(int64_t ms, const PurpleSettings& settings) {
        const auto delta=ms-last_;
        const int elapsed=last_ < 0 || delta>1600 ? 0 : std::max<int64_t>(0,delta);
        last_=ms;
        auto breath=breath_.Step(elapsed,settings.breath);
        auto left=left_.Step(elapsed,settings.hands);
        auto right_settings=settings.hands;
        right_settings.ds=std::min(100,(settings.hands.ds*9+4)/8);
        auto right=right_.Step(elapsed,right_settings);
        auto hair=hair_.Step(elapsed,settings.hair);
        auto dress=dress_.Step(elapsed,settings.dress);
        const float inhale=breath.phase<.42f ? breath.phase/.42f : (1-breath.phase)/.58f;
        const float lift=.5f*(1-std::cos(3.14159265f*inhale))*breath.gain;
        const float drag=breath.gain*.17f*std::sin(kTau*breath.phase-.75f);
        const float delayed_arms=.5f*(left.gain*std::sin(kTau*left.phase-.6f) +
                                      right.gain*std::sin(kTau*right.phase+.12f));
        return {lift,
                {left.gain*std::sin(kTau*left.phase),right.gain*std::sin(kTau*right.phase+.72f)},
                {hair.gain*(.79f*std::sin(kTau*hair.phase)+drag),
                 hair.gain*(.79f*std::sin(kTau*hair.phase+.95f)+drag)},
                dress.gain*(.79f*std::sin(kTau*dress.phase+.4f) + .10f*delayed_arms + .5f*drag)};
    }
private:
    static constexpr float kTau=6.283185307f;
    struct Track {
        float phase=0,gain=0;
        int duration=0;
        Track Step(int elapsed,MotionControl settings) {
            if (!duration) duration=settings.ds*100;
            phase=std::fmod(phase+float(elapsed)/duration,1.f);
            duration=settings.ds*100;
            const float goal=settings.on ? settings.intensity*.01f : 0.f;
            const float limit=elapsed/625.f;
            gain+=std::clamp(goal-gain,-limit,limit);
            return *this;
        }
    };
    int64_t last_=-1;
    Track breath_,left_,right_,hair_,dress_;
};

// These contours are traced in the neutral Purple master's 724x2172 space.
// The two crops use separate inverse transforms and display-space amplitudes.
// All masks vanish continuously at their edges so the entire portrait has one
// source coordinate per pixel, including at fabric/hair/skin intersections.
struct PurpleWeights {
    float shoulder, ribcage, arm, hair, dress, side;
};
inline PurpleWeights PurpleGeometry(bool half, int x, int y) {
    const float u=half ? x*2.f+42.f : x*4.625f-378.f;
    const float v=half ? y*2.f-16.f : y*4.625f-24.f;
    const float across=std::abs(u-362.f);
    const float inward=std::min(u,724.f-u);
    auto smooth=[](float t){ t=std::clamp(t,0.f,1.f); return t*t*(3-2*t); };
    auto span=[&](float point,float center,float core,float feather){
        return 1.f-smooth((std::abs(point-center)-core)/feather);
    };

    const float neck=smooth((v-325.f)/65.f);
    const float shoulder=neck*span(inward,207,30,53)*(1-smooth((v-425.f)/117.f));
    // Uniform lift and no horizontal expansion inside the embroidered A.
    const float chest=neck*(1-smooth((v-449.f)/115.f))*span(across,0,60,79);
    const float ribs=chest*smooth((across-48.f)/48.f);
    const float reach=smooth((v-443.f)/525.f);
    const float cuff_center=180.f-78.f*reach;
    const float arm=reach*span(inward,cuff_center,35,36)*(1-smooth((v-1118.f)/48.f));
    const float tips=smooth((v-430.f)/309.f)*(1-smooth((v-768.f)/56.f));
    const float outer_hair=span(inward,163.f-98.f*smooth((v-450.f)/270.f),28,38);
    const float front_locks=span(inward,251.f-9.f*smooth((v-480.f)/195.f),10,24);
    // Constrain the hair contribution on overlapping sleeves and bodice.
    const float hair=tips*std::max(outer_hair,.57f*front_locks);
    const float skirt_reach=smooth((v-736.f)/279.f);
    const float skirt_width=92.f+126.f*smooth((v-690.f)/325.f);
    const float hem=1026.f-25.f*smooth((across-42.f)/183.f);
    const float dress=skirt_reach*(1-smooth((v-hem+6.f)/24.f))*
                      (1-smooth((across-skirt_width+14.f)/34.f));
    return {std::max(shoulder,chest*.64f),ribs,arm,hair,dress,u>=362.f ? 1.f : -1.f};
}
// Inverse registration into the supplied 1024 x 1536 artwork.
inline PurpleWeights AuronGeometry(bool half, int x, int y) {
    const float scale = half ? 1.7125f : 3.25f;
    const float u = x * scale + (half ? 238.f : -8.f);
    const float v = y * scale - 12.f;
    const float across = std::abs(u - 512.f);
    auto smooth = [](float t) { t = std::clamp(t, 0.f, 1.f); return t*t*(3.f - 2.f*t); };
    auto span = [&](float point, float center, float core, float feather) {
        return 1.f - smooth((std::abs(point - center) - core) / feather);
    };
    const float collars = smooth((v - 210.f) / 49.f) * (1.f - smooth((v - 384.f) / 181.f));
    const float shoulder = collars * span(across, 138, 60, 56);
    const float chest = collars * span(across, 0, 87, 74);
    const float ribs = chest * smooth((across - 57.f) / 55.f);
    const float swing = smooth((v - 270.f) / 382.f) * (1.f - smooth((v - 774.f) / 89.f));
    const float arm = swing * span(across, 161.f + 23.f*smooth((v - 286.f) / 274.f), 29, 45);
    // The crown and outside locks can move. Keep bangs beside the eyes and the ears pinned.
    const float crown = smooth((v + 10.f) / 27.f) * (1.f - smooth((v - 51.f) / 62.f));
    const float tips = smooth((across - 57.f) / 31.f) * (1.f - smooth((v - 94.f) / 97.f));
    const float free_fringe = std::max(smooth((100.f - v) / 24.f),
                                       smooth((across - 76.f) / 26.f));
    const float hair = free_fringe * std::max(crown, .65f*tips) * span(across, 56, 54, 28);
    return {std::max(shoulder, .85f*chest), ribs, arm, hair, 0.f, u >= 512.f ? 1.f : -1.f};
}
} // namespace avatar
