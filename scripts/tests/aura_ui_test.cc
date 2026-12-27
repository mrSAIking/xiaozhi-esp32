#include "light_model.h"
#include "caption_clock.h"
#include "aura_ui.h"
#include <cassert>
int main() {
    assert(aura::Dialogue(u8"Hi \U0001f469\U0001f3ff\u200d\U0001f680 world \u2764\ufe0f!")=="Hi world!");
    assert(aura::Dialogue(u8"1\ufe0f\u20e3\U0001f1ee\U0001f1f3").empty());
    assert(aura::Dialogue(u8"42 # * \u4e2d\U00020000 \u0915\u094d\u200d\u0937")==u8"42 # * \u4e2d\U00020000 \u0915\u094d\u200d\u0937");
    assert(aura::Dialogue("a\xf0\x80")==u8"a\ufffd");
    aura::Captions c;
    auto width = [](const char*, size_t bytes) { return int(bytes * 9); };
    aura::Light light;
    assert(light.rainbow && light.enabled);
    unsigned colors[]={0xff0000,0x00ff00,0x0000ff,0xffff00,0xffffff,0x8000ff,0xff69b4,0xff8000};
    int i=0;
    for(auto name:{"red","green","blue","yellow","white","purple","pink","orange"}){
        assert(light.Apply("off",0) && !light.enabled);
        assert(light.Apply(name,0) && !light.rainbow && light.enabled && light.color==colors[i++]);
        assert(light.Apply("off",0) && light.Apply("on",0) && light.color==colors[i-1]);
    }
    assert(light.Apply("brightness",50) && light.Apply("brighter",0) && light.level==60);
    assert(light.Apply("dimmer",0) && light.level==50);
    assert(!light.Apply("invalid",0) && !light.Apply("brightness",101));
    assert(light.Apply("rainbow",0) && light.rainbow);
    for(int ms=0;ms<6000;++ms){
        auto rgb=light.Pixel(ms,12);
        for(int shift:{0,8,16}) assert(((rgb>>shift)&255)<=6);
    }
    aura::CaptionClock clock;
    clock.Publish(1,1000,60);
    assert(clock.Read(999)==0 && clock.Read(1030)==31 && clock.Read(1800)==60);
    clock.Publish(61,2000,60);
    assert(clock.Read(1900)==60 && clock.Read(2020)==81);
    c.Enable(true);
    c.Submit(false,"Question?",0);
    auto tick=[&](int t,unsigned pos){c.Tick(t,true,width,pos);};
    c.Sentence(100,"Hello! Today is a beautiful day.");
    c.Sentence(2400,"Would you like to listen to some music?");
    c.Seal(5400);
    tick(500,0); assert(c.text=="Question?");
    tick(600,100);assert(c.text=="Hello! Today is a beautiful day.");
    tick(660,160);assert(c.Opacity(660)>0 && c.Opacity(660)<255);
    tick(900,400);assert(c.Opacity(900)==255);
    tick(3000,400);assert(c.text=="Hello! Today is a beautiful day.");
    tick(3200,2340);assert(c.Opacity(3200)<255);
    tick(3300,2400);assert(c.text=="Would you like to listen");
    tick(5300,4500);assert(c.text=="to some music?");
    c.Enable(false); tick(5310,4510);assert(!c.Visible());
    c.Enable(true);tick(5350,4550);assert(c.Visible());
    tick(6400,5400);assert(!c.Visible());
    c.Sentence(5500,"Yes.");c.Sentence(6000,"Yes.");
    tick(6500,5500);assert(c.text=="Yes.");
    tick(7000,6000);assert(c.text=="Yes.");
    c.Clear(); tick(7001,6001);assert(!c.Visible());
    std::string many;
    for(int j=0;j<6000;++j) many+="\xe7\x95\x8c";
    c.Sentence(7000,many.c_str());tick(7500,7000);
    assert(c.Visible() && c.text.size()%3==0 && c.Buffered()<=8192);
    c.Clear();assert(!c.Visible());
    c.Sentence(8000,"One two three four five six seven.");
    c.Seal(10100);
    c.Tick(8000,true,[](const char*,size_t n){return int(n*15);},8000);
    assert(c.text=="One two three four\nfive six seven.");
    c.Finish();
    c.Tick(10101,false,width,10099);
    assert(!c.Visible());
    assert(!aura::Listening(true, false, false) && !aura::Listening(true, true, true));
    static_assert(aura::HomeDot(true,true)==0x22ff66);
    static_assert(aura::HomeDot(false,true)==0x8b5cf6);
    static_assert(aura::HomeDot(false,false)==0);
    assert(aura::Listening(true, true, false) && !aura::Listening(false, true, false));
    assert(aura::ScrollX(100, 0) == 100 && aura::ScrollX(500, 1500) < 0);
    for (bool speaking : {false, true}) {
        int count = 0;
        aura::BodyBudget budget(10, speaking);
        while (budget.Available()) {
            budget.Charge(320, 500);
            ++count;
        }
        assert(count > 0 && count <= 32);
    }
}
