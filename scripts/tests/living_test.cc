#include "living_avatar.h"
#include "companion_index.h"
#include "lcd_strips.h"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace living;
    for(int width=1;width<=320;++width) {
        int live=-1,rows=0;
        avatar::Pipeline(width,91,[&](int y,int n,int slot){
            assert(live!=slot && y==rows && n*width<=avatar::kDmaPixels/2);
            assert(slot+n*width<=avatar::kDmaPixels);
        },[&](int y,int n,int slot){
            assert(live==-1 && rows==y);live=slot;rows+=n;
        },[&]{assert(live>=0);live=-1;});
        assert(live==-1 && rows==91);
    }
    for(int pixel=0;pixel<65536;++pixel) {
        assert(Mix(pixel,0,0)==pixel && Mix(0,pixel,32)==pixel);
        assert(Mix(pixel,pixel,15)==pixel);
    }
    assert(Blink(0)==0 && Blink(80)==1 && Blink(190)==0);
    const auto& bank=avatar::banks[0];
    const auto& mode=avatar::modes[3];
    std::vector<uint16_t> source(bank.stride);
    auto* fp=std::fopen(bank.pixels,"rb");
    assert(fp && std::fread(source.data(),2,source.size(),fp)==source.size());
    std::fclose(fp);
    for(int bg=0;bg<2;++bg) {
        Layers L{source.data()+(bg*bank.stride+mode.base)/2,mode};
        Rig rig;
        avatar::PurpleSettings settings;
        std::vector<uint16_t> frame(L.base,L.base+320*480),scratch(192*160),reference(200*280);
        int head=0,face=0,body=0,maxFace=0;
        float happy=0,tilt=0;
        for(int ms=40;ms<23000;ms+=40) {
            bool talk=ms>=5000 && ms<5900;
            int blink=int(Blink(ms%2660)*64);
            Rect r=rig.Advance(ms,blink,talk?1+ms/40%3:0,talk,settings);
            const auto& p=rig.pose;
            assert(std::abs(p.left)<=3 && std::abs(p.right)<=3 && p.lift<=2.11f);
            happy=std::max(happy,p.smile);tilt=std::max(tilt,std::abs(p.tilt));
            if(!r.w) continue;
            if(talk) assert(r.y==Face.y);
            assert(r.w*r.h<=int(scratch.size()) && !(r.w%8 || r.h%8));
            Draw(L,p,r,scratch.data());
            int sent=Publish(r,scratch.data(),frame.data(),[&](Rect a){
                assert(a.x>=r.x && a.y>=r.y && a.x+a.w<=r.x+r.w && a.y+a.h<=r.y+r.h);
            });
            assert(Publish(r,scratch.data(),frame.data(),[](Rect){assert(false);})==0);
            if(r.y==Face.y) {++face;maxFace=std::max(maxFace,sent);}
            else if(r.y==Head.y) ++head;
            else ++body;
            // Any missed overlap or stale expression must differ from a full recomposition.
            Draw(L,p,{48,0,200,280},reference.data());
            for(int y=0;y<280;++y)
                assert(std::memcmp(&frame[y*320+48],&reference[y*200],400)==0);
        }
        assert(head && face && body && happy>.99f && tilt>.02f);
        std::printf("Living bg=%d head=%d face=%d body=%d largest face damage=%d px rig=%zu bytes host\n",
                    bg,head,face,body,maxFace,sizeof(Rig));
    }
}
