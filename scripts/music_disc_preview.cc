// Host driver for the production RGB565 renderer. No desktop text rendering.
#include "music_disc.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
using namespace music::ui;
struct Song {
    std::string title,state;
    int duration;
    // Exercise different integer types for SDK clock values and literals.
    unsigned long ms;
    unsigned id;
};

int main(int argc,char** argv) {
    if(argc!=3) return 2;
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(input)),{});
    assert(data.size()>=100000 && !std::memcmp(data.data(),"AURAMUS1",8));
    auto assets=data.data();
    std::vector<uint16_t> buffer(320*480+2,0x1234);
    auto frame=buffer.data()+1;
    PlayerRenderer render;
    Song song{"Evening test","Playing",8,2000,1};
    int full=0,disc=0,regions=0;
    int pixels=0;
    std::vector<unsigned char> covered(Disc*Disc);
    auto prepared=buffer;
    auto dirty=[&](int x,int y,int w,int h){
        assert(x>=0 && y>=0 && x+w<=320 && y+h<=480);
        if(w==320) ++full;
        if (pixels>=0 && y>=Top && y<Top+Disc) {
            assert(x>=Left && x+w<=Left+Disc && y+h<=Top+Disc && w*h<=512);
            for (int row=Top;row<Top+Disc;row++)
                assert(std::equal(frame+row*Width+Left,frame+row*Width+Left+Disc,
                                  prepared.data()+1+row*Width+Left));
            ++disc;
            pixels+=w*h;
            for(int j=y;j<y+h;j++) for(int i=x;i<x+w;i++)
                assert(++covered[(j-Top)*Disc+i-Left]==1);
        }
        ++regions;
    };
    auto draw=[&](int now,bool ram=true){
        return render.Draw(frame,assets,song,45,now,ram,dirty);
    };
    assert(Progress(2000,8)==67 && Progress(0,0)==0 && Progress(9500,8)==270);
    assert(PlayerRenderer::Interval(200)>PlayerRenderer::Interval(60));
    int cost=95;
    for(int i=0;i<100;i++) {
        cost=PlayerRenderer::FilterCost(cost, i%2 ? 99 : 91);
        assert(PlayerRenderer::Interval(cost)==120);
    }
    assert(PlayerRenderer::Interval(800)==450);
    Font title(assets,0);
    assert(title.Text(nullptr,"AV") < title.Text(nullptr,"A")+title.Text(nullptr,"V"));
    assert(title.Text(nullptr,"…")>0 && title.Text(nullptr,"é")>0);
    std::string_view utf="—é東";
    assert(Next(utf)=='-' && Next(utf)==233 && Next(utf)=='?' && utf.empty());
    assert(draw(0));
    auto original=buffer;
    assert(!draw(10) && full==1 && disc==0 && buffer==original);
    song.ms=2100;
    prepared=buffer;
    auto prepare=[&](unsigned ms) {
        PlayerRenderer fresh;
        Song expected=song;
        expected.ms=ms;
        fresh.Draw(prepared.data()+1,assets,expected,45,0,true,[](int,int,int,int){});
    };
    prepare(song.ms);
    assert(draw(100) && full==1 && disc==2 && pixels<=600 && buffer==prepared);
    assert(buffer!=original);
    pixels=-1;
    // Incremental changes must exactly match a freshly opened player at every
    // level, including the former stale leading digit after 100 -> 99.
    auto reference=buffer;
    auto check_volume=[&](int level) {
        PlayerRenderer fresh;
        fresh.Draw(reference.data()+1,assets,song,level,100,true,[](int,int,int,int){});
        int writes=0;
        auto changed=[&](int x,int y,int w,int h){
            ++writes;
            assert(x==258 && y==392 && w==62 && h==24);
        };
        render.UpdateVolume(frame,assets,level,changed);
        assert(buffer==reference && writes==1);
        render.UpdateVolume(frame,assets,level,changed);
        assert(writes==1);
        for(int y=392;y<416;y++)
            assert(std::equal(frame+y*Width+231,frame+y*Width+258,
                              original.data()+1+y*Width+231));
    };
    for(int v=0;v<=100;++v) check_volume(v);
    for(int v=99;v>=0;--v) check_volume(v);
    check_volume(100);
    check_volume(0);
    check_volume(45);
    std::cout<<"Volume 0..100..0 and 100 -> 0 passed\n";
    song.state="Paused";
    assert(!draw(200));
    regions=0;
    assert(!draw(1000) && !regions);
    song.state="Buffering";
    assert(!draw(1300));
    auto buffering=buffer;
    song.ms+=50;
    assert(!draw(1500));
    for (int y=Top;y<Top+Disc;y++)
        assert(std::equal(frame+y*Width+Left,frame+y*Width+Left+Disc,
                          buffering.data()+1+y*Width+Left));
    song.state="Playing";
    song.ms=2300;
    assert(!draw(1600,false) && render.Frozen());
    song.ms=3600;
    assert(draw(3300) && !render.Frozen());
    // A late callback after buffering cannot skip 1.3 seconds of rotation.
    prepare(2220);
    for(int y=Top;y<Top+Disc;y++)
        assert(std::equal(frame+y*Width+Left,frame+y*Width+Left+Disc,
                          prepared.data()+1+y*Width+Left));
    render.Reset();
    assert(draw(0) && !render.Frozen());
    for (int j=0;j<2;++j){
        assert(!draw(500+j*700));
        song.ms+=100;
        draw(600+j*700);
    }
    assert(!render.Frozen());
    for(int i=0;i<32;++i){
        render.Reset();
        song.id++;
        assert(draw(i));
        assert(!render.Frozen());
    }
    // Compare every incremental frame with a fresh render. Model the panel
    // by publishing only the dirty pixels, checking both circles for trails.
    song={"Zoro","Playing",282,0,99};
    render.Reset();
    assert(draw(0));
    const int opens=full;
    int peak=0,total=0,frames=0;
    auto panel=buffer;
    assert(PlayerRenderer::Interval(5)==60);
    for(unsigned ms=60;ms<=20100;ms+=60) {
        song.ms=ms;
        pixels=disc=0;
        std::fill(covered.begin(),covered.end(),0);
        prepare(ms);
        assert(draw(ms));
        assert(full==opens && disc==2 && pixels<=400);
        for(int y=0;y<Disc;y++) for(int x=0;x<Disc;x++){
            int offset=1+(Top+y)*Width+Left+x;
            if(covered[y*Disc+x]) panel[offset]=buffer[offset];
            assert(panel[offset]==prepared[offset]);
        }
        peak=std::max(peak,pixels);
        total+=pixels;
        ++frames;
    }
    std::cout<<"Highlight frames "<<frames<<", pixels mean "<<double(total)/frames
             <<", peak "<<peak<<", peak wire us "<<peak*2.4<<"\n";
    pixels=-1;
    assert(buffer.front()==0x1234 && buffer.back()==0x1234);
    std::ofstream out(argv[2],std::ios::binary);
    auto save=[&]{
        assert(buffer.front()==0x1234 && buffer.back()==0x1234);
        out.write(reinterpret_cast<const char*>(frame),320*480*2);
    };
    song={"Aasa Kooda","Playing",0,73000,100};
    draw(0);
    const int priorFull=full;
    song.duration=229;
    draw(10);
    prepare(song.ms);
    assert(buffer==prepared && full==priorFull);
    save();
    song={"Chasing the Last Light Beyond the Horizon","Playing",281,78200,101};
    draw(0);
    for(int y=283;y<330;y++)
        for(int x=296;x<320;x++) assert(frame[y*Width+x]==Background);
    save();
    song.state="Paused";
    draw(500); save();
    song={"Evening test","Playing",75,20000,102};
    draw(0);save(); // Aligned reference pose
    song={"Zoro","Playing",282,0,103};
    for(unsigned ms=0;ms<20000;ms+=200) {
        song.ms=ms;
        assert(draw(ms));
        save();
    }
    return out ? 0 : 1;
}
