#include "scene_transition.h"
#include <cassert>
#include <vector>

using namespace aura::scene;
int main() {
    static_assert(Blend(0xf800,0x001f,0)==0xf800);
    static_assert(Blend(0xf800,0x001f,256)==0x001f);
    static_assert(Blend(0,0xffff,128)==0x8410);
    static_assert(Frames(0)==1 && Frames(530000)==1 && Frames(390000)==2 && Frames(90000)==5);
    static_assert(!EnoughMemory(256000,200000) && EnoughMemory(3000000,1000000));
    for (auto first:{Aura,Auron}) {
        assert(Zoom(first,first+1) && Zoom(first+1,first));
        assert(!Zoom(first,Orb) && !Zoom(first,CalendarDay));
    }
    assert(!Zoom(Aura,Auron));
    for(int a=Aura;a<=Player;++a) for(int b=Aura;b<=Player;++b) {
        Plan p;
        p.Begin(a,b,390000,true);
        assert(p.Active()==(a!=b));
        if(a==b) continue;
        assert(p.Alpha()==128);
        p.Advance(390000);
        assert(p.Active() && p.Alpha()==256);
        p.Advance(390000);
        assert(!p.Active());
    }
    std::vector<uint16_t> src(320*480);
    for(int i=0;i<320*480;++i)src[i]=uint16_t(i*13);
    for(int mode:{Aura,Auron}) {
        for(int t:{32,128,192,240}) {
            Plan in,out;
            in.Begin(mode,mode+1,80000,true);
            out.Begin(mode+1,mode,80000,true);
            in.count=out.count=256;
            in.index=t; out.index=256-t;
            for(int y=0;y<480;++y) {
                uint16_t line[322]={};
                in.Row(src.data(),nullptr,0,y,line+1,320);
                assert(!line[0] && !line[321]);
                uint16_t part[29];
                out.Row(nullptr,src.data(),91,y,part,29);
                assert(std::equal(part,part+29,line+92));
            }
        }
    }
    Plan p;
    p.Begin(Aura,Player,390000,true);
    uint16_t strip[320]={};
    p.Row(src.data(),nullptr,0,42,strip,320);
    for (int x=0;x<320;++x) assert(strip[x]==Blend(src[42*320+x],0,128));
    for(int i=0;i<100;++i) {
        p.Begin(Aura,CalendarNight,90000,true);
        assert(p.Active());
        p.Cancel();
        assert(!p.Active());
        p.Begin(CalendarDay,Player,90000,false);
        assert(!p.Active());
    }
}
