from pathlib import Path
import json
import unittest

ROOT = Path(__file__).resolve().parents[2]


class SceneCrops(unittest.TestCase):
    def test_transition_crops_follow_character_manifests(self):
        header = (ROOT/'main/boards/anime-companion-s3/scene_transition.h').read_text()
        for character in ('purple', 'auron'):
            for bg in ('black','white'):
                for mode in ('full_body','half_body'):
                    spec = json.loads((ROOT/'character'/character/bg/mode/'manifest.json').read_text())
                    x,y,w,h = spec["master_view_xywh"]
                    self.assertEqual(3*w,2*h)
                    self.assertIn(f'{{{x}, {y}, {w}}}',header)

    def test_display_lifecycle(self):
        from test_aura_transitions import method, build_and_run
        import shutil
        if not (shutil.which('c++') or shutil.which('cl')):
            self.skipTest('requires host compiler')
        source = r"""
#include "scene_transition.h"
#include "avatar_math.h"
#include "timer_model.h"
#include <cassert>
#include <cinttypes>
#define ESP_LOGW(...)
#define ESP_LOGI(...)
constexpr int MALLOC_CAP_INTERNAL=1,MALLOC_CAP_SPIRAM=2,MALLOC_CAP_8BIT=4,kDeviceStateIdle=0;
int64_t clock_us=0;
int64_t esp_timer_get_time(){return clock_us;}
int invalidations=0;
int lv_screen_active(){return 0;}
void lv_obj_invalidate(int){++invalidations;}
struct lv_area_t { int x1,y1,x2,y2; };
int lv_area_get_width(const lv_area_t* a){return a->x2-a->x1+1;}
int lv_area_get_height(const lv_area_t* a){return a->y2-a->y1+1;}
struct Application {
    static Application& GetInstance(){static Application app; return app;}
    int GetDeviceState(){return 0;}
};
unsigned heap_caps_get_free_size(int){return 3000000;}
unsigned heap_caps_get_largest_free_block(int){return 2000000;}
uint16_t snapshot[320*480];
bool fail=false;
void* heap_caps_aligned_alloc(int,size_t n,int){assert(n==sizeof(snapshot));return fail?nullptr:snapshot;}
struct AvatarDisplay {
    uint16_t* frame_=snapshot;
"""
        folder='main/boards/anime-companion-s3/'
        hdr=(ROOT/folder/'avatar_display.h').read_text()
        source+=hdr[hdr.index("    void Present("):hdr.index("    aura::calendar::Screen calendar_")]
        source+="};"+chr(10)
        for name in ('Present','CompositeStrip','EndScan'):
            source+=method(folder+'avatar_display.cc','void AvatarDisplay::'+name+'(')+chr(10)
        source+=r"""
int main(){
    using namespace aura::scene;
    AvatarDisplay no_memory;
    fail=true;
    no_memory.Present(Aura);
    no_memory.Present(Player);
    assert(!no_memory.motion_.plan.Active() && !no_memory.motion_.snapshot);
    fail=false;
    AvatarDisplay display;
    aura::timer::Controller timer;
    assert(timer.Start(60,0));
    auto scan=[&](int cancel_y){
        for(int y=0;y<480;y+=16){
            if(y==cancel_y) Interrupt();
            uint16_t strip[16*320]={};
            display.CompositeStrip({0,y,319,y+15},reinterpret_cast<uint8_t*>(strip),640,sizeof(strip));
            clock_us+=13000;
        }
        display.EndScan(clock_us);
    };
    display.Present(Aura);
    scan(-1);
    auto& m=display.motion_;
    assert(m.valid && m.scan_us==390000);
    display.Present(CalendarDay);
    assert(m.plan.Active());
    scan(64);
    assert(!m.plan.Active() && m.repaint && !m.valid);
    display.Present(Aura);
    scan(-1);
    display.Present(Timer);
    display.Present(Orb);
    assert(!m.plan.Active());
    scan(-1);
    display.Present(Player);
    assert(m.plan.Active());
    scan(-1);
    display.Present(Player);
    assert(m.plan.Alpha()==256);
    scan(-1);
    assert(!m.plan.Active() && m.valid);
    assert(timer.Read(clock_us).remaining_us==60000000-clock_us);
    assert(timer.TryAlarm(60000000,true,2)==aura::timer::Alarm::Chime);
}
"""
        build_and_run(source)
