#pragma once
#include "avatar_math.h"
#include "purple_motion.h"
#include "living_emotion.h"
#include <atomic>
#include <cstring>

namespace living {
using avatar::Rect;
// Session-only switch. No NVS or partition changes.
inline std::atomic<bool> enabled{true};
struct Layout {
    Rect head,face,body;
    int eyes,lip;
    float scale;
};
constexpr Layout layouts[] = {
    {{104,0,112,72},{128,24,64,48},{112,72,96,80},44,57,.46f},
    {{48,0,192,160},{104,80,112,72},{72,160,176,120},100,130,1.f},
    {{120,0,80,72},{128,24,64,48},{96,72,128,80},44,56,.50f},
    {{88,0,144,136},{112,56,96,80},{64,136,192,120},84,112,.84f}
};
constexpr int Pitch=320;
inline float Ease(float t) {
    t=std::clamp(t,0.f,1.f);
    return t*t*(3-2*t);
}
inline float Mask(float x,float center,float radius) {
    return Ease(1-std::abs(x-center)/radius);
}
inline float Blink(int ms) {
    if (ms<0 || ms>=190) return 0;
    return ms<72 ? Ease(ms/72.f) : Ease((190-ms)/94.f);
}
struct Spring {
    float x=0,v=0;
    void Step(float target,float dt) {
        // Semi-implicit damped spring, with bounded steps even after a long pause.
        while (dt>0) {
            float h=std::min(.012f,dt);
            v+=((target-x)*49.f-8.5f*v)*h;
            x=std::clamp(x+v*h,-3.f,3.f);
            dt-=h;
        }
    }
};
struct Pose {
    int mode=3;
    float tilt=0,lift=0,left=0,right=0,nod=0,sway=0;
    float smile=0,sad=0,anger=0,surprise=0;
    int blink=0,mouth=0;
    const Layout& Geometry() const { return layouts[mode-2]; }
};
struct Offset { int x,y; };
inline float Edge(Rect r,int x,int y) {
    return Ease(std::min({x-r.x,r.x+r.w-x,y-r.y,r.y+r.h-y})/12.f);
}
// Inverse skinning. Every independently published mesh has fixed borders.
inline Offset Vertex(const Pose& p,int x,int y) {
    const auto& g=p.Geometry();
    const float s=g.scale,side=std::abs(x-160),neck=g.body.y;
    float dx=0,dy=0;
    if(y<neck) {
        const float w=Edge(g.head,x,y)*Ease((neck-y)/(24*s));
        dx=(y-neck+16*s)*p.tilt*w;
        dy=((159-x)*p.tilt+p.nod*s)*w;
        if(p.mode>=4) { // Short fringe, anchored above the eyes.
            dx+=w*Mask(y,g.eyes-26*s,24*s)*Mask(side,34*s,30*s)*(x<160?p.left:p.right)*.55f;
        }
        const float face=Edge(g.face,x,y)*s;
        if(face>0) {
            float corner=Mask(side,10*s,10*s+2)*Mask(y,g.lip,14*s+2);
            float brow=Mask(y,g.eyes-12*s,12*s+2)*Mask(side,20*s,20*s);
            float inner=std::clamp((22*s-side)/(10*s),-1.f,1.f);
            dy+=face*((p.smile*2.6f-p.sad*2.2f)*corner+
                      (p.sad*inner*2.3f-p.anger*inner*2.8f+2*p.surprise)*brow+
                      p.smile*Mask(side,24*s,16*s)*Mask(y,g.eyes+12*s,14*s));
            dy-=face*p.surprise*(y-g.eyes)*.28f*Mask(y,g.eyes,14*s)*Mask(side,21*s,18*s);
            dx-=face*p.smile*(x-160)*.08f*corner;
        }
    } else {
        float w=Edge(g.body,x,y)*Mask(y,neck+g.body.h*.52f,g.body.h*.52f);
        dx=w*p.sway;
        if(p.mode<4) dx+=w*(p.left*Mask(x,160-48*s,40*s)+p.right*Mask(x,160+48*s,40*s));
        dy=p.lift*w*Mask(x,160,g.body.w*.5f);
    }
    return {int(std::round(dx*256)),int(std::round(dy*256))};
}
inline uint16_t Mix(uint16_t a,uint16_t b,int t) {
    // Red and blue have enough separation for five fractional bits.
    unsigned rb=((a&0xf81fu)*(32-t)+(b&0xf81fu)*t+0x8010u)>>5;
    unsigned g=((a&0x7e0u)*(32-t)+(b&0x7e0u)*t+0x200u)>>5;
    return (rb&0xf81f)|(g&0x7e0);
}
struct Layers {
    const uint16_t* base;
    const avatar::Mode& mode;
    uint16_t Texel(int x,int y,const Pose& p) const {
        const auto& e=mode.eyes;
        if(p.blink && unsigned(x-e.x)<unsigned(e.w) && unsigned(y-e.y)<unsigned(e.h)) {
            int i=(y-e.y)*e.w+x-e.x;
            int a=p.blink>32;
            return Mix(base[(mode.eye_offsets[a]-mode.base)/2+i],
                       base[(mode.eye_offsets[a+1]-mode.base)/2+i],p.blink-32*a);
        }
        const auto& m=mode.mouth;
        if(unsigned(x-m.x)<unsigned(m.w) && unsigned(y-m.y)<unsigned(m.h)) {
            const auto index=(y-m.y)*m.w+x-m.x;
            if(p.mouth) return base[(mode.mouth_offsets[p.mouth]-mode.base)/2+index];
            if(p.surprise>0) return Mix(base[y*Pitch+x],
                base[(mode.mouth_offsets[1]-mode.base)/2+index],int(p.surprise*32));
        }
        return base[y*Pitch+x];
    }
    uint16_t Sample(int u,int v,const Pose& p) const {
        int x=u>>8,y=v>>8,fx=(u&255)>>3,fy=(v&255)>>3;
        const uint16_t a=Texel(x,y,p);
        if(!(fx|fy)) return a;
        return Mix(Mix(a,Texel(x+1,y,p),fx),
                   Mix(Texel(x,y+1,p),Texel(x+1,y+1,p),fx),fy);
    }
};
// All boxes are aligned to the same 8-pixel grid. The immutable, precomposited
// backgrounds supply the disoccluded samples. Never warp a previous pose.
inline void Draw(const Layers& layers,const Pose& p,Rect r,uint16_t* out) {
    for(int y=r.y;y<r.y+r.h;y+=8) {
        auto a=Vertex(p,r.x,y),c=Vertex(p,r.x,y+8);
        for(int x=r.x;x<r.x+r.w;x+=8) {
            auto b=Vertex(p,x+8,y),d=Vertex(p,x+8,y+8);
            for(int j=0;j<8;++j) {
                auto* dst=out+(y+j-r.y)*r.w+x-r.x;
                int l=8*a.x+j*(c.x-a.x),t=8*a.y+j*(c.y-a.y);
                int sx=8*b.x+j*(d.x-b.x)-l,sy=8*b.y+j*(d.y-b.y)-t;
                for(int i=0;i<8;++i)
                    dst[i]=layers.Sample(256*(x+i)+((8*l+i*sx+32)>>6),
                                         256*(y+j)+((8*t+i*sy+32)>>6),p);
            }
            a=b;c=d;
        }
    }
}
// Commit only after every vertex and texel for the selected region is ready.
template<class Dirty>
int Publish(Rect r,const uint16_t* back,uint16_t* frame,Dirty dirty) {
    int pixels=0;
    for(int band=0;band<r.h;band+=24) {
        int left=r.w,right=-1,top=r.h,bottom=-1;
        for(int j=band;j<std::min(band+24,r.h);++j) {
            auto* dst=frame+(r.y+j)*Pitch+r.x;
            auto* src=back+j*r.w;
            int lo=0,hi=r.w-1;
            while(lo<=hi && src[lo]==dst[lo]) ++lo;
            if(lo>hi) continue;
            while(src[hi]==dst[hi]) --hi;
            std::memcpy(dst+lo,src+lo,2*(hi-lo+1));
            left=std::min(lo,left);right=std::max(hi,right);
            top=std::min(top,j);bottom=j;
        }
        if(right>=left) {
            Rect area{r.x+left,r.y+top,right-left+1,bottom-top+1};
            dirty(area);
            pixels+=area.w*area.h;
        }
    }
    return pixels;
}

struct Rig {
    Pose pose{};
    Spring locks[2]{};
    int64_t last=0,next=0;
    float clock=0,hair_phase=0,breath_phase=0;
    unsigned turn=0;
    bool active=false;
    // One region per presentation. Visemes and eyelids preempt idle motion.
    Rect Advance(int64_t ms,int blink,int mouth,bool busy,const avatar::PurpleSettings& settings,Mood mood) {
        constexpr float tau=6.2831853f;
        float dt=last ? std::clamp((ms-last)*.001f,0.f,.12f) : 0;
        last=ms;
        if(!busy && !blink) clock=std::fmod(clock+dt,16.f);
        hair_phase=std::fmod(hair_phase+dt*10/settings.hair.ds,1.f);
        breath_phase=std::fmod(breath_phase+dt*10/settings.breath.ds,1.f);
        for(int i=0;i<2;++i) {
            float drive=std::sin(tau*hair_phase+i*.83f)*settings.hair.intensity*.065f;
            locks[i].Step(settings.hair.on ? drive+pose.tilt*36 : 0,dt);
        }
        const bool changed=blink!=pose.blink || mouth!=pose.mouth;
        pose.blink=blink;pose.mouth=mouth;
        const auto& g=pose.Geometry();
        bool moving=false;
        auto blend=[&](float& value,Mood target) {
            const float old=value,goal=mood==target ? 1.f : 0.f;
            value+=(goal-value)*std::min(1.f,dt*8);
            if(std::abs(goal-value)<.015f) value=goal;
            moving|=old!=value;
        };
        blend(pose.smile,Mood::Happy);
        blend(pose.sad,Mood::Sad);
        blend(pose.anger,Mood::Angry);
        blend(pose.surprise,Mood::Surprised);
        if(changed || moving || blink) return changed || moving ? g.face : Rect{};
        if(busy && mood==Mood::Neutral && pose.nod==0) return {};
        float tilt=.021f*(Ease((clock-7)/1.65f)*Ease((11-clock)/1.65f)
                          -Ease((clock-11)/1.8f)*Ease((15.8f-clock)/1.8f));
        float nod=pose.sad*1.6f-pose.surprise*1.3f+pose.anger*.8f-pose.smile*.7f;
        if(busy && nod==pose.nod && pose.sway==nod*.22f) return {};
        if((tilt!=pose.tilt || nod!=pose.nod || pose.mode>=4) && turn++%2==0) {
            pose.tilt=tilt;
            pose.nod+=std::clamp(nod-pose.nod,-.35f,.35f);
            if(pose.mode>=4) {pose.left=locks[0].x;pose.right=locks[1].x;}
            return g.head;
        }
        if(pose.mode<4) {pose.left=locks[0].x*g.scale;pose.right=locks[1].x*g.scale;}
        float phase=breath_phase<.42f ? breath_phase/.42f : (1-breath_phase)/.58f;
        pose.lift=settings.breath.on ? Ease(phase)*settings.breath.intensity*.042f*g.scale : 0;
        pose.sway=(busy ? 0.f : pose.lift*.24f*std::sin(tau*breath_phase))+pose.nod*.22f;
        return g.body;
    }
};
} // namespace living
