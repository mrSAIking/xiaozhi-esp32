#pragma once

#include <array>
#include <cstring>
#include "avatar_pose.h"

namespace avatar {
constexpr int kPurpleWidth=320;
constexpr int PurpleTop(int mode) { return mode >= 4 ? 0 : mode == 3 ? 152 : 72; }
constexpr int PurpleBottom(int mode) { return mode & 1 ? 480 : mode >= 4 ? 280 : 264; }
constexpr int PurpleSourceTop(int mode) { return std::max(0, PurpleTop(mode)-8); }
constexpr int PurpleSourceRows(int mode) { return mode >= 4 ? PurpleBottom(mode) : mode == 3 ? 336 : 208; }
constexpr size_t PurpleSourceBytes(int mode) { return 4*kPurpleWidth*PurpleSourceRows(mode); }
constexpr size_t PurpleBackPixels(int mode) { return kPurpleWidth*(PurpleBottom(mode)-PurpleTop(mode)); }

inline uint16_t SampleForeground(const uint8_t* rgba,int mode,int qx,int qy,bool white) {
    qx=std::clamp(qx,0,319*256);
    qy=std::clamp(qy-PurpleSourceTop(mode)*256,0,(PurpleSourceRows(mode)-1)*256);
    const int fx=qx&255, fy=qy&255;
    const auto* p=rgba+4*((qy>>8)*320+(qx>>8));
    const int east=fx ? 4 : 0, south=fy ? 4*320 : 0;
    const int weights[]={ (256-fx)*(256-fy), fx*(256-fy), (256-fx)*fy, fx*fy };
    auto interpolate=[&](int channel){
        return (weights[0]*p[channel]+weights[1]*p[east+channel]+weights[2]*p[south+channel]+
                weights[3]*p[east+south+channel]+32768)>>16;
    };
    const int a=interpolate(3);
    const int backdrop=white ? 255-a : 0;
    const int red=std::min(a,interpolate(0))+backdrop;
    const int green=std::min(a,interpolate(1))+backdrop;
    const int blue=std::min(a,interpolate(2))+backdrop;
    return ((red>>3)<<11)|((green>>2)<<5)|(blue>>3);
}

// Computing a row band here cannot invalidate LVGL or touch the live image.
inline void ComposePurpleBand(const uint16_t* neutral,const uint8_t* foreground,uint16_t* back,
                              int mode,const Pose& pose,Rect strip,bool white) {
    for(int x=strip.x;x<strip.x+strip.w;x+=8) {
        const auto a=Offset(pose,mode,x,strip.y), b=Offset(pose,mode,x+8,strip.y);
        const auto c=Offset(pose,mode,x,strip.y+8), d=Offset(pose,mode,x+8,strip.y+8);
        for(int j=0;j<strip.h;++j) {
            const int y=strip.y+j;
            const int lx=8*a.x+j*(c.x-a.x), ly=8*a.y+j*(c.y-a.y);
            const int sx=8*b.x+j*(d.x-b.x)-lx, sy=8*b.y+j*(d.y-b.y)-ly;
            auto* dst=back+(y-PurpleTop(mode))*320+x;
            const auto* base=neutral+y*320+x;
            for(int i=0;i<8;++i) {
                // Ignore mesh changes smaller than 1/32 of a panel pixel.
                const int dx=(8*lx+i*sx)>>6, dy=(8*ly+i*sy)>>6;
                dst[i]=std::abs(dx)<8 && std::abs(dy)<8 ? base[i] :
                    SampleForeground(foreground,mode,256*(x+i)+dx,256*y+dy,white);
            }
        }
    }
}

// An overlapping silhouette sweep retains the facial patches applied to the live frame.
inline void RetainFacePatch(uint16_t* back, const uint16_t* front, int mode, Rect rect) {
    const int top = PurpleTop(mode);
    for (int y = std::max(top, rect.y); y < std::min(PurpleBottom(mode), rect.y + rect.h); ++y)
        std::memcpy(back + (y - top) * kPurpleWidth + rect.x, front + y * kPurpleWidth + rect.x,
                    rect.w * sizeof(*front));
}

inline int PixelCount(Rect r) { return r.w*r.h; }
inline Rect Union(Rect a,Rect b) {
    if (!a.w) return b;
    if (!b.w) return a;
    const int x=std::min(a.x,b.x),y=std::min(a.y,b.y);
    return {x,y,std::max(a.x+a.w,b.x+b.w)-x,std::max(a.y+a.h,b.y+b.h)-y};
}

// Each tile stores tight, local changed bounds. Split at tile boundaries
// only when it pays for an additional window. All leaves are disjoint.
class PurpleDamage {
public:
    static constexpr int kLimit=20;
    void Build(uint16_t* back,const uint16_t* front,int mode) {
        rows_=(PurpleBottom(mode)-PurpleTop(mode))/8;
        top_=PurpleTop(mode);
        count_=0;
        different_=0;
        for(int ty=0;ty<rows_;++ty) {
            for(int tx=0;tx<kColumns;++tx) {
                Tile tile{};
                const int x=tx*16,y=ty*8;
                for(int j=0;j<8;++j) {
                    const auto* old=front+(top_+y+j)*320+x;
                    const auto* next=back+(y+j)*320+x;
                    if (!std::memcmp(old,next,16*sizeof(*old))) continue;
                    for(int i=0;i<16;++i) if (old[i]!=next[i]) {
                        tile.x1=std::min(tile.x1,uint8_t(i));
                        tile.y1=std::min(tile.y1,uint8_t(j));
                        tile.x2=std::max(tile.x2,uint8_t(i+1));
                        tile.y2=std::max(tile.y2,uint8_t(j+1));
                        ++different_;
                    }
                }
                tiles_[ty*kColumns+tx]=tile;
            }
        }
        if (!different_) return;
        Add({0,0,kColumns,rows_},Bounds({0,0,kColumns,rows_}));
        while(count_<kLimit) {
            int best=-1;
            for(int i=0;i<count_;++i)
                if (areas_[i].gain>0 && (best<0 || areas_[i].gain>areas_[best].gain))
                    best=i;
            if(best<0) break;
            const auto parent=areas_[best];
            const auto child=Divide(parent.tiles,parent.vertical,parent.cut);
            areas_[best]=Make(child[0],parent.first);
            Add(child[1],parent.second);
        }
    }
    int Different() const { return different_; }
    int SentPixels() const {
        int n=0;
        for(int i=0;i<count_;++i) n+=PixelCount(areas_[i].dirty);
        return n;
    }
    int Count() const { return count_; }
    template<class Publish>
    void Commit(const uint16_t* back,uint16_t* front,Publish invalidate) const {
        for(int i=0;i<count_;++i) {
            const auto r=areas_[i].dirty;
            for(int y=r.y;y<r.y+r.h;++y)
                std::memcpy(front+y*320+r.x,back+(y-top_)*320+r.x,r.w*sizeof(*front));
        }
        // The caller holds the LVGL port lock across the complete commit.
        for(int i=0;i<count_;++i) invalidate(areas_[i].dirty);
    }
private:
    static constexpr int kColumns=20,kRows=60;
    struct Tile { uint8_t x1=16,y1=8,x2=0,y2=0; };
    struct Area {Rect tiles,dirty,first,second; int gain=0,cut=0; bool vertical=false;};
    std::array<Tile,kColumns*kRows> tiles_{};
    std::array<Area,kLimit> areas_{};
    std::array<Rect,kRows> lines_{},tail_{};  // Shared scratch in the PSRAM planner.
    int rows_=0,top_=0,count_=0,different_=0;

    Rect Bounds(Rect area) const {
        Rect box{};
        for(int y=area.y;y<area.y+area.h;++y)
            for(int x=area.x;x<area.x+area.w;++x) {
                const auto t=tiles_[y*kColumns+x];
                if (t.x2) box=Union(box,{16*x+t.x1,top_+8*y+t.y1,t.x2-t.x1,t.y2-t.y1});
            }
        return box;
    }
    static std::array<Rect,2> Divide(Rect r,bool vertical,int at) {
        auto rest=r;
        if (vertical) {r.w=at;rest.x+=at;rest.w-=at;}
        else {r.h=at;rest.y+=at;rest.h-=at;}
        return {r,rest};
    }
    Area Make(Rect tiles,Rect bounds) {
        Area best{tiles,bounds,{},{},0,0,false};
        for(bool vertical:{false,true}) {
            const int count=vertical ? tiles.w : tiles.h;
            for(int i=count-1;i>=0;--i) {
                auto line=tiles;
                if (vertical) {line.x+=i;line.w=1;}
                else {line.y+=i;line.h=1;}
                lines_[i]=Bounds(line);
                tail_[i]=i+1<count ? Union(lines_[i],tail_[i+1]) : lines_[i];
            }
            Rect front{};
            for(int i=0;i<count-1;++i) {
                front=Union(front,lines_[i]);
                const auto back=tail_[i+1];
                if(!front.w || !back.w) continue;
                const int gain=PixelCount(bounds)-PixelCount(front)-PixelCount(back)-48;
                if(gain>best.gain) best={tiles,bounds,front,back,gain,i+1,vertical};
            }
        }
        return best;
    }
    void Add(Rect tiles,Rect dirty) { areas_[count_++]=Make(tiles,dirty); }
};
}  // namespace avatar
