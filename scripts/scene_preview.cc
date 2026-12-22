#include "scene_transition.h"
#include "calendar_render.h"
#include <fstream>
#include <string>
#include <vector>

using namespace aura::scene;
using Frame=std::vector<uint16_t>;

static Frame Read(const std::string& path) {
    Frame frame(Width*Height);
    if (!std::ifstream(path,std::ios::binary).read(reinterpret_cast<char*>(frame.data()),Bytes))
        throw std::runtime_error(path);
    return frame;
}

static void Render(const std::string& name,int a,int b,const Frame& old,const Frame& target,int steps) {
    Plan plan;
    plan.Begin(a,b,390000,true);
    if (steps) plan.count=steps;
    for (int i=0;i<=plan.count;++i) {
        Frame frame=i ? target : old;
        plan.index=i;
        if (i) for (int y=0;y<Height;++y)
            plan.Row(old.data(),target.data(),0,y,frame.data()+Width*y,Width);
        std::ofstream out(name+"-"+std::to_string(i)+".ppm",std::ios::binary);
        out<<"P6\n320 480\n255\n";
        for(auto c:frame) {
            const int r=c>>11,g=c>>5&63,blue=c&31;
            out.put(char((r<<3)|(r>>2)));
            out.put(char((g<<2)|(g>>4)));
            out.put(char((blue<<3)|(blue>>2)));
        }
        if(!out) throw std::runtime_error(name);
    }
}

int main(int argc,char** argv) {
    if(argc!=2) return 1;
    auto calendar=Read("main/boards/anime-companion-s3/web/calendar-day.rgb565");
    const aura::calendar::DateTime date{2026,11,20,5,14,37};
    aura::calendar::DrawClock(calendar.data(),date,{},false);
    aura::calendar::DrawMonth(calendar.data(),date,false);
    for(int a:{Aura,Auron}) {
        const std::string path=a==Aura?"character/purple/black/":"character/auron/black/";
        const auto full=Read(path+"full_body/base.rgb565");
        const auto half=Read(path+"half_body/base.rgb565");
        for(int steps:{0,16}) {
            const auto prefix=std::string(argv[1])+"/"+(steps?"study-":"budget-");
            const auto person=prefix+(a==Aura?"aura":"auron");
            Render(person+"-in",a,a+1,full,half,steps);
            Render(person+"-out",a+1,a,half,full,steps);
            if(a==Aura) Render(prefix+"crossfade",a,CalendarDay,full,calendar,steps);
        }
    }
}
