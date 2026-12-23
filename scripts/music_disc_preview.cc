// Host driver for the production RGB565 renderer. No desktop text rendering.
#include "music_disc.h"
#include <cassert>
#include <fstream>
#include <string>
#include <vector>
using namespace music::ui;
struct Song {
    std::string title,artist,state;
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
    Song song{"Evening test","Project Aura","Playing",8,2000,1};
    int full=0,disc=0,regions=0;
    auto dirty=[&](int x,int y,int w,int h){
        assert(x>=0 && y>=0 && x+w<=320 && y+h<=480);
        if(w==320) ++full;
        if(w==210) ++disc;
        ++regions;
    };
    auto draw=[&](int now,bool ram=true){
        return render.Draw(frame,assets,song,45,now,ram,dirty);
    };
    assert(Progress(2000,8)==67 && Progress(0,0)==0 && Progress(9500,8)==270);
    assert(PlayerRenderer::Interval(200)>PlayerRenderer::Interval(60));
    Font title(assets,0);
    assert(title.Text(nullptr,"AV") < title.Text(nullptr,"A")+title.Text(nullptr,"V"));
    assert(title.Text(nullptr,"…")>0 && title.Text(nullptr,"é")>0);
    std::string_view utf="—é東";
    assert(Next(utf)=='-' && Next(utf)==233 && Next(utf)=='?' && utf.empty());
    assert(draw(0));
    auto original=buffer;
    assert(!draw(10) && full==1 && disc==0 && buffer==original);
    song.ms=2100;
    assert(draw(100) && full==1 && disc==1);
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
    Rotate(frame,assets,0);
    original=buffer;
    Rotate(frame,assets,20000);
    assert(buffer==original);
    assert(buffer.front()==0x1234 && buffer.back()==0x1234);
    std::ofstream out(argv[2],std::ios::binary);
    auto save=[&]{
        assert(buffer.front()==0x1234 && buffer.back()==0x1234);
        out.write(reinterpret_cast<const char*>(frame),320*480*2);
    };
    song={"Evening test","Project Aura","Playing",8,2000,100};
    draw(0);save();
    song={"Chasing the Last Light Beyond the Horizon","Café Luna & The Midnight Orchestra","Playing",281,78200,101};
    draw(0);
    for(int y=283;y<330;y++)
        for(int x=296;x<320;x++) assert(frame[y*Width+x]==Background);
    save();
    song.state="Paused";
    draw(500); save();
    song={"Evening test","Project Aura","Playing",75,20000,102};
    draw(0);save(); // Aligned reference pose
    song={"Zoro","WUYS & KIT","Playing",282,0,103};
    for(unsigned ms=0;ms<20000;ms+=200) {
        song.ms=ms;
        assert(draw(ms));
        save();
    }
    return out ? 0 : 1;
}
