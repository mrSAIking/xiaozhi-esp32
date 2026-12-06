#include "aura_orb.h"
#include "orb_input_meter.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <vector>

int main(int argc, const char* const* argv) {
    using R=orb::Renderer;
    assert(argc==2);
    for (int k=0;k<3;++k) {
        auto s=orb::Settings::Preset(k);
        assert(s.Valid() && orb::Settings::Decode(s.Encode()).quality==k);
    }
    assert(orb::Settings::Decode(0xffffffff).quality==1);
    assert(orb::RestoreVisual(-1) == orb::Visual::Aura);
    assert(orb::RestoreVisual(0) == orb::Visual::Aura);
    assert(orb::RestoreVisual(2) == orb::Visual::Orb);
    assert(orb::RestoreVisual(3) == orb::Visual::Auron);
    assert(orb::Classify({})==orb::State::Standby);
    assert(orb::Classify({true,true})==orb::State::Thinking);
    assert(orb::Classify({true,true,true})==orb::State::Speaking);

    OrbInputMeter input;
    std::array<int16_t,320> pcm{};
    input.Enable(true);
    for(int i=0;i<320;i+=2){pcm[i]=16384;pcm[i+1]=32767;}
    input.Publish(pcm.data(),pcm.size(),2,0xfffffe);
    assert(std::abs(input.Read(0x1000050)-.5f)<.01f);
    assert(input.Read(0x1000100)==0);
    input.Enable(false);
    assert(input.Read(0xfffffe)==0);

    std::ofstream out(argv[1],std::ios::binary);
    assert(out);
    std::vector<uint16_t> buffer(R::kWidth*R::kHeight+2,0xefaf);
    std::vector<uint16_t> frame(320*480);
    R sphere;
    using namespace std::chrono;
    uint64_t elapsed=0;
    unsigned most=0;
    uint64_t dirty_pixels=0;
    // Same timestamp cadence and signals as the device. The demo's microphone
    // and speaker envelopes come from synthetic PCM at known amplitudes.
    for(int i=0;i<210;++i) {
        const int64_t ms=i*70;
        float rms=0;
        for(int n=0;n<160;++n) {
            const float sample=std::sin(n*.145f+float(i)*.21f)*
                   (.015f+.27f*std::pow(std::sin(i*.27f),4));
            rms+=sample*sample;
        }
        rms=std::sqrt(rms/160);
        orb::Signals s;
        s.wake_age=ms<2100 ? -1 : (ms-2100)*.001f;
        s.capture=ms>=4000 && ms<9300;
        s.awaiting_reply=ms>=7000 && ms<9300;
        s.output=(ms>=2350 && ms<3950) || (ms>=9300 && ms<12700);
        s.speaker=s.output ? rms : 0;
        s.mic=s.capture ? rms : 0;
        auto stamp=steady_clock::now();
        sphere.Render(buffer.data()+1,1000000+ms*1000,orb::Settings{},s);
        elapsed+=duration_cast<microseconds>(steady_clock::now()-stamp).count();
        assert(buffer.front()==0xefaf && buffer.back()==0xefaf);
        R::Publish(buffer.data()+1,frame.data(),[&](int x,int y,int w,int h) {
            assert(x>=R::kX && x+w<=R::kX+R::kWidth);
            assert(y>=R::kY && y+h<=R::kY+R::kHeight);
            dirty_pixels+=w*h;
        });
        int repeated=0;
        R::Publish(buffer.data()+1,frame.data(),[&](int,int,int,int) {++repeated;});
        assert(!repeated);
        unsigned count=0;
        for(int y=0;y<R::kHeight;++y) {
            auto* src=buffer.data()+1+y*R::kWidth;
            auto* dst=frame.data()+(R::kY+y)*320+R::kX;
            count+=std::count_if(src,src+R::kWidth,[](uint16_t v){return v!=0;});
            assert(std::equal(src,src+R::kWidth,dst));
        }
        assert(count>1500 && count<45000);
        most=std::max(most,count);
        out.write(reinterpret_cast<const char*>(frame.data()),frame.size()*2);
    }
    auto max=orb::Settings::Preset(2);
    max.size=max.glow=max.breathing=max.response=10;
    sphere.Render(buffer.data()+1,17000000,max,{true,false,false,1,0,.1f});
    assert(buffer.front()==0xefaf && buffer.back()==0xefaf);
    for (int i=0;i<R::kWidth;++i) {
        assert(buffer[1+i]==0 && buffer[1+(R::kHeight-1)*R::kWidth+i]==0);
    }
    assert(out);
    std::cout<<"Aura Orb host: "<<elapsed/210.0<<" us per raster, peak "
             <<most<<" lit pixels, "<<R::kBytes+sizeof(R)<<" bytes of renderer and scratch, "
             <<dirty_pixels/210.0<<" pixels/frame in dirty bands"<<std::endl;
}
