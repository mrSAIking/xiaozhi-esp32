#include "timer_render.h"
#include <vector>
#include <cassert>
using namespace aura::timer;
int main() {
    Controller t;
    for(int m=1;m<=60;++m){
        assert(t.Start(m*60,15));
        assert(t.Read(15).remaining==m*60 && t.Read(15).view==View::Timer);
        assert(t.Read(15+m*60*kSecond-1).remaining==1);
        assert(t.Read(15+m*60*kSecond).state==Phase::Completed);
    }
    assert(t.Start(1020,0));
    for(int s:{-1,0,1,59,61,90,3599,3601,3660}) assert(!t.Start(s,0));
    assert(t.Pause(250000) && !t.Pause(kSecond));
    assert(t.Read(9999*kSecond).remaining_us==1020*kSecond-250000);
    assert(t.SetView(View::Calendar,10000*kSecond));
    assert(t.TryAlarm(10001*kSecond,true,[]{return true;})==Alarm::None);
    assert(t.Resume(10002*kSecond) && !t.Resume(10003*kSecond));
    assert(t.Read(10003*kSecond).remaining_us==1019*kSecond-250000);
    assert(t.Start(60,10004*kSecond));
    auto start=10004*kSecond;
    t.Wake();
    assert(Visible(t.Read(start),false,true)==View::Ai);
    assert(Visible(t.Read(start),true,true)==View::Ai);
    assert(t.Read(start).state==Phase::Cancelled && !t.Read(start).remaining_us && !t.Read(start).original);
    assert(t.TryAlarm(start+61*kSecond,true,[]{return true;})==Alarm::None);
    assert(t.Start(60,start));
    assert(t.SetView(View::Calendar,start+123));
    assert(t.Read(start+59*kSecond).remaining==1);
    assert(t.TryAlarm(start+60*kSecond,false,[]{return true;})==Alarm::None);
    assert(t.Read(start+61*kSecond).remaining==0);
    int queued=0;
    auto submit=[&] {++queued; return true;};
    assert(t.TryAlarm(start+61*kSecond,true,[]{return false;})==Alarm::None);
    assert(t.TryAlarm(start+61*kSecond,true,submit)==Alarm::Chime);
    assert(t.TryAlarm(start+61*kSecond+1,false,submit)==Alarm::None);
    assert(t.TryAlarm(start+62*kSecond,false,submit)==Alarm::None);
    // Queue drain alone cannot end the screen. Only this alarm's speaker tail can.
    assert(t.TryAlarm(start+63*kSecond,true,submit)==Alarm::None);
    assert(Visible(t.Read(start+63*kSecond),true,true)==View::Timer);
    assert(!t.CompleteAlarm(99) && t.CompleteAlarm(1) && !t.CompleteAlarm(1));
    assert(t.TryAlarm(start+64*kSecond,true,submit)==Alarm::None && queued==1);
    assert(t.Read(start+64*kSecond).view==View::Ai);
    assert(t.Read(start+64*kSecond).state==Phase::Inactive);
    assert(t.Start(60,0));
    assert(t.TryAlarm(60*kSecond,true,[]{return 8u;})==Alarm::Chime);
    assert(t.Start(60,61*kSecond) && !t.CompleteAlarm(8));
    assert(t.TryAlarm(121*kSecond,true,[]{return 9u;})==Alarm::Chime);
    assert(!t.CompleteAlarm(8) && t.CompleteAlarm(9));
    assert(t.Start(60,0));
    for (int retry=0;retry<3;retry++)
        t.TryAlarm((60+retry)*kSecond,true,[]{return 0u;});
    assert(t.Read(63*kSecond).state==Phase::Inactive && t.Read(63*kSecond).view==View::Ai);
    assert(t.Start(120,0) && t.Pause(1) && t.Cancel(2));
    assert(!t.Resume(3) && !t.SetView(View::Timer,3));
    assert(t.Start(60,0) && t.Dismiss(60*kSecond) && !t.Dismiss(61*kSecond));
    assert(t.Start(60,0) && t.Cancel(59*kSecond));
    assert(t.TryAlarm(61*kSecond,true,submit)==Alarm::None && queued==1);
    assert(t.Start(60,0));
    assert(t.TryAlarm(60*kSecond,true,submit)==Alarm::Chime);
    t.Wake();
    assert(t.TryAlarm(70*kSecond,true,submit)==Alarm::None && queued==2);
    assert(t.Start(60,0) && t.Start(120,59*kSecond));
    assert(t.TryAlarm(60*kSecond,true,submit)==Alarm::None && queued==2);
    std::vector<uint16_t> live(kBandBytes/2), full(live.size());
    for(int s=3600;s>=0;--s){
        int dirty=0;
        DrawBand(live.data(),s==3600?-1:s+1,s,[&](int x,int width){
            assert(x>=0 && x+width<=320); if (s!=3600) assert(width==43); ++dirty;
        });
        assert(dirty>0 && dirty<=5);
        DrawBand(full.data(),-1,s,[](int,int){});
        assert(live==full);
        DrawBand(live.data(),s,s,[](int,int){assert(false);});
    }
}
