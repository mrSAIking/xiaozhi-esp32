#pragma once
#include "calendar_render.h"
#include <cmath>

namespace aura::calendar {
// Each mask is an 8x8 transparent sprite. Flip between four orientations
// along a slow sinusoid. Restore in reverse order even when two tiles overlap.
class Petals {
    static constexpr uint8_t sprites[][8] = {
        {0x00,0x18,0x3c,0x3c,0x3c,0x18,0x10,0},
        {0x00,0x0e,0x1e,0x3e,0x3c,0x70,0x40,0},
        {0,0,0x1c,0x7e,0xfe,0x38,0,0},
        {0,0x70,0x78,0x7c,0x3c,0x0e,0x02,0}
    };
    struct Tile {
        int x=0,y=0,size=0;
        uint16_t saved[64];
    } tiles_[5]{};
public:
    void Reset() { for (auto& tile:tiles_) tile.size=0; }
    template<class Dirty>
    void Restore(uint16_t* frame, Dirty dirty) {
        for(int i=4;i>=0;--i) {
            auto& t=tiles_[i];
            if(!t.size) continue;
            for(int row=0;row<t.size;++row)
                std::copy_n(t.saved+8*row,t.size,frame+(t.y+row)*kWidth+t.x);
            dirty(Rect{t.x,t.y,t.size,t.size});
            t.size=0;
        }
    }

    template<class Dirty>
    void Step(uint16_t* frame,int64_t ms,Dirty dirty) {
        Restore(frame,dirty);
        for(int i=0;i<5;++i) {
            auto& t=tiles_[i];
            const int size=6+i%3;
            const int period=14800+i*1481;
            const int y=int(((ms+i*3499)%period)*496/period)-8;
            if(y<0 || y+size>kHeight) continue;
            // Move to the outermost margins below the calendar, away from the faces.
            const float phase=float(ms%60000)*0.00104719755f+i*2.4f;
            const float spread=std::clamp((310-y)/50.f,0.f,1.f);
            const int left=1+int((1+std::sin(phase))*(1+spread*(i==4?17:8)));
            const int x=i%2 ? kWidth-size-left : left;
            const auto& mask=sprites[(int(4+3.8f*std::sin(phase*2))%4)];
            t.x=x; t.y=y; t.size=size;
            for(int row=0;row<size;++row) {
                auto* dest=frame+(y+row)*kWidth+x;
                std::copy_n(dest,size,t.saved+8*row);
                for(int col=0;col<size;++col) {
                    if(mask[row*8/size] & (128>>(col*8/size)))
                        dest[col]=Color(row+col<size ? 0xffc4ea : 0xff81c2);
                }
            }
            dirty(Rect{x,y,size,size});
        }
    }
};
}  // namespace aura::calendar
