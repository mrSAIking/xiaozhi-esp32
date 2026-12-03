#include "aura_orb.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace orb {
namespace {
constexpr float kTau = 6.283185307f;
constexpr float kGolden = 2.39996323f;
constexpr uint32_t kVersion = 1u << 30;
struct Tint { int r,g,b; };
constexpr Tint kViolet{147,51,234}, kBright{168,85,247}, kGlow{192,132,252},
               kHighlight{233,213,255}, kBlue{129,140,248}, kDeep{113,57,189};

float approach(float value, float goal, float dt, float seconds) {
    return value + (goal-value)*std::min(1.f,dt/(seconds+dt));
}
Tint mix(Tint a, Tint b, float t) {
    return {int(a.r+(b.r-a.r)*t),int(a.g+(b.g-a.g)*t),int(a.b+(b.b-a.b)*t)};
}

// Two small falloff tables keep the glow bounded and let the TFT retain a black
// background. The central four samples move with the fractional particle position.
constexpr int kHalo[] = {
    0,0,2,3,4,3,2,0,0,
    0,2,4,6,7,6,4,2,0,
    2,4,7,10,12,10,7,4,2,
    3,6,10,16,23,16,10,6,3,
    4,7,12,23,44,23,12,7,4,
    3,6,10,16,23,16,10,6,3,
    2,4,7,10,12,10,7,4,2,
    0,2,4,6,7,6,4,2,0,
    0,0,2,3,4,3,2,0,0
};

void add(uint16_t& pixel, Tint tint, int power) {
    const int r = std::min(31,(pixel>>11)+(tint.r*power+1024)/2048);
    const int g = std::min(63,((pixel>>5)&63)+(tint.g*power+512)/1024);
    const int b = std::min(31,(pixel&31)+(tint.b*power+1024)/2048);
    pixel = (r<<11)|(g<<5)|b;
}
void spark(uint16_t* p, float x, float y, Tint color, int core, int glow, int radius) {
    constexpr int w=Renderer::kWidth, h=Renderer::kHeight;
    const int ix = int(x), iy = int(y);
    if (ix<radius || ix+radius+1>=w || iy<radius || iy+radius+1>=h)
        return;
    auto* center=p+iy*w+ix;
    for(int v=-radius;v<=radius;++v)
        for(int u=-radius;u<=radius;++u) {
            int a=(glow*kHalo[(v+4)*9+u+4])>>6;
            if(a>=5) add(center[v*w+u],color,a);
        }
    const int u=int((x-ix)*256), v=int((y-iy)*256);
    add(center[0],color,(core*(256-u)*(256-v))>>16);
    add(center[1],color,(core*u*(256-v))>>16);
    add(center[w],color,(core*(256-u)*v)>>16);
    add(center[w+1],color,(core*u*v)>>16);
}
}  // namespace

bool Settings::Valid() const {
    const auto slider=[](int v){return v>=0 && v<=10;};
    return slider(density) && slider(rotation) && slider(glow) && slider(breathing) &&
           slider(response) && slider(size) && quality>=0 && quality<=2;
}
uint32_t Settings::Encode() const {
    return kVersion | density | (rotation<<4) | (glow<<8) | (breathing<<12) |
           (response<<16) | (size<<20) | (uint32_t(quality)<<24) |
           (uint32_t(pulse)<<26) | (uint32_t(rings)<<27);
}
Settings Settings::Decode(uint32_t w) {
    Settings value{int(w&15),int((w>>4)&15),int((w>>8)&15),int((w>>12)&15),
                   int((w>>16)&15),int((w>>20)&15),int((w>>24)&3),
                   bool(w&(1u<<26)),bool(w&(1u<<27))};
    return (w>>28)==4 && value.Valid() ? value : Settings{};
}
Settings Settings::Preset(int quality) {
    Settings s;
    if (quality==0) {s.quality=0;s.density=3;s.glow=4;}
    if (quality==2) {s.quality=2;s.density=9;s.glow=8;}
    return s;
}
void Renderer::Render(uint16_t* pixels, int64_t now_us, Settings s, Signals signals) {
    if(!seeded_) {
        for(int i=0;i<kPoints;++i) {
            // A base-2 radical inverse keeps every density setting uniform.
            unsigned bits=i+1;
            float fraction=0;
            for(float bit=.5f;bits;bit*=.5f,bits>>=1)
                if(bits&1) fraction+=bit;
            const float y=1-2*fraction, r=std::sqrt(std::max(0.f,1-y*y));
            float angle=kGolden*i;
            points_[i]={r*std::cos(angle),y,r*std::sin(angle),std::fmod(angle*1.66f,kTau)};
        }
        seeded_=true;
    }
    std::memset(pixels,0,kBytes);
    const float dt=last_us_<0 ? .05f : std::clamp((now_us-last_us_)*1e-6f,0.f,.25f);
    last_us_=now_us;
    const auto state=Classify(signals);
    const float rms=state==State::Speaking ? signals.speaker :
                    state==State::Listening ? signals.mic : 0.f;
    const float noise=state==State::Listening ? .010f : .006f;
    const float drive=std::clamp((rms-noise)*(3.f+s.response*.86f),0.f,1.f);
    if(state!=state_) energy_=0;
    state_=state;
    energy_=approach(energy_,drive,dt,drive>energy_ ? .047f : .19f);
    listening_=approach(listening_,state==State::Listening,dt,.25f);
    thinking_=approach(thinking_,state==State::Thinking,dt,.27f);
    speaking_=approach(speaking_,state==State::Speaking,dt,.22f);
    phase_=std::fmod(phase_+dt*(.12f+s.rotation*.065f+.25f*thinking_+.11f*listening_),kTau);
    const float wave=std::fmod(float(now_us%30000000)*1e-6f*(kTau/30.f),kTau);
    const float wake=s.pulse && signals.wake_age>=0 && signals.wake_age<1.3f ?
        signals.wake_age/1.3f : 1.f;
    const float pulse=(1-wake)*(1-wake);
    const float expansion=1.f+.0032f*s.breathing*std::sin(wave*5)
                           +.065f*energy_+.045f*pulse-.047f*thinking_;
    // Leave a margin for the glow at peak speech and during the wake ripple.
    const float radius=std::min((98.f+2.7f*s.size)*expansion,
                               std::min(132.f,142.f/(1.074f+.045f*energy_)));
    const float activity=.89f+.24f*listening_+.23f*speaking_+.18f*thinking_+.35f*energy_+.36f*pulse;
    constexpr float mid=kWidth*.5f;
    const float a=std::cos(phase_), b=std::sin(phase_);
    const float tilt=.30f+.15f*std::sin(wave);
    const float c=std::cos(tilt), d=std::sin(tilt);
    const int count=std::min(400+25*s.density, s.quality==0 ? 500 : s.quality==1 ? 600 : kPoints);
    for(int i=0;i<count;++i) {
        const auto p=points_[i];
        const bool inner=i%5==0;
        const float counter=inner ? -1.f : 1.f;
        const float x=p.x*a+p.z*b*counter;
        const float z=p.z*a-p.x*b*counter;
        const float y=p.y*c-z*d, depth=p.y*d+z*c;
        const float front=(depth+1)*.5f;
        const float current=std::sin(p.phase+phase_*2+4*y+wave*2);
        const float ripple=std::sin(12*y-8*wave+2*x)*energy_;
        const float shell=inner ? .65f+.13f*current : 1.f;
        const float r=radius*shell*(1.f+.04f*front+.034f*current+.045f*ripple);
        const float light=(.45f+.56f*front+.20f*current)*activity;
        auto color=mix(inner ? kDeep : kViolet, inner ? kBlue : kGlow,front);
        if (i%7==0) color=mix(kBright,kHighlight,front);
        const int power=int(std::clamp(244.f*light,26.f,340.f));
        spark(pixels,mid+x*r,mid+y*r,color,power,
              int(power*(.58f+.19f*s.glow)),s.quality==0 ? 2 : front>.55f && s.quality==2 ? 4 : 3);
    }
    // Flowing paths follow the same spherical projection with a different
    // angular velocity, concentrating light without flattening the rear shell.
    const int path_steps=s.quality==0 ? 32 : 48;
    for(int layer=0;layer<3;++layer) {
        for(int i=0;i<path_steps;++i) {
            const float v=float(i)/(path_steps-1);
            const float py=1.8f*v-.90f;
            const float arc=std::sqrt(1-py*py);
            const float spin=layer*kTau/3+6*v-phase_*.85f+.18f*std::sin(5*v-wave*3);
            const float px=arc*std::cos(spin), pz=arc*std::sin(spin);
            const float depth=(py*d+pz*c+1)*.5f;
            const float weight=std::sin(v*kTau*.5f)*(.22f+.78f*depth);
            const float current=.5f+.5f*std::sin(v*18-wave*4+layer*2);
            const int light=int(155*activity*weight*(.52f+.48f*current));
            const float r=radius*(.92f+.047f*depth);
            spark(pixels,mid+px*r,mid+(py*c-pz*d)*r,mix(kViolet,kHighlight,depth),
                  light,int(light*(.5f+.16f*s.glow)),2);
        }
    }
    if (s.rings) {
        for(int band=0;band<2;++band) {
            for(int k=0;k<144;++k) {
                const float t=k*kTau/144;
                const float weight=.5f+.5f*std::sin(3*t+(band ? phase_ : -phase_));
                if(weight<.23f) continue;
                float x=std::cos(t)*(radius+7+band*7);
                float y=std::sin(t)*(radius+7+band*7)*(.23f+.09f*band);
                const float s=band?.57f:-.44f,c=band?.82f:.90f;
                spark(pixels,mid+x*c-y*s,mid+x*s+y*c,band?kBlue:kGlow,
                      int(weight*68*activity),int(weight*50),2);
            }
        }
    }
    if (wake<1.f) {
        const float ring=std::min(142.f,radius*(.71f+.44f*wake));
        for(int k=0;k<192;++k) {
            const float t=k*kTau/192.f;
            spark(pixels,mid+ring*std::cos(t),mid+ring*std::sin(t),kHighlight,
                  int(158*pulse),int(180*pulse),2);
        }
    }
}
}  // namespace orb
