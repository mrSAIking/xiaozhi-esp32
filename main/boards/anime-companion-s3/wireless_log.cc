#include "wireless.h"
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <algorithm>
namespace wireless {
namespace {
struct Record { uint32_t seq, seconds; char level, tag[19], msg[228]; };
static_assert(sizeof(Record)==256);
constexpr unsigned slots=128;
Record* ring=nullptr;
unsigned head=0;
std::atomic<unsigned> dropped{0};
std::mutex mu;
vprintf_like_t uart=vprintf;
void append(char level,const char* tag,const char* message){
    if(!ring)return;
    std::unique_lock lock(mu,std::try_to_lock);
    if(!lock){++dropped;return;}
    auto& r=ring[head%slots];
    r.seq=++head;r.seconds=esp_timer_get_time()/1000000;
    r.level=level;snprintf(r.tag,sizeof(r.tag),"%s",tag);snprintf(r.msg,sizeof(r.msg),"%s",message);
}
// Export only audited firmware templates. Substitution arguments may contain
// credentials, transcripts, network names or URLs and never enter the ring.
struct Event {const char* literal;const char* tag;char severity;};
constexpr Event events[]={
 {"Audio codec started","AudioCodec",'I'},{"Successfully load srmodels","MODEL_LOADER",'I'},
 {"Network connected","Application",'I'},{"WiFi disconnected","WifiBoard",'W'},
 {"Activation done","Application",'I'},{"Failed to initialize audio engine","AudioService",'E'},
 {"AFE fetch failed:","AfeAudioEngine",'W'},{"Could not create %s","CustomWakeWord",'E'},
 {"Grammar rejected %s","CustomWakeWord",'E'},{"Grammar update failed","CustomWakeWord",'E'},
 {"Command word detection timeout","CustomWakeWord",'D'},{"Policy rejected %s","CustomWakeWord",'W'},
 {"Initialized FD AFE","AfeAudioEngine",'I'},{"Starting WiFi connection attempt","WifiBoard",'I'},
 {"First I2S write returned","AudioService",'I'},{"WiFi scanning","WifiBoard",'I'},
 {"ESP heap and LVGL allocator integrity checks passed","AnimeBoard",'I'}};
int capture(const char* fmt,va_list args){
    if(!xPortInIsrContext() && fmt){
        for(auto& e:events) if(*e.tag && strstr(fmt,e.literal)){append(e.severity,e.tag,e.literal);break;}
    }
    return uart(fmt,args);
}
}
void InitLog(){
    ring=static_cast<Record*>(heap_caps_calloc(slots,sizeof(Record),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(ring){uart=esp_log_set_vprintf(capture);append('I',"Diagnostics","Wireless log started");}
}
void VoiceLog(const char* text){append('I',"AuraVoice",text);}
cJSON* Logs(unsigned after){
    auto j=cJSON_CreateObject();auto a=cJSON_AddArrayToObject(j,"logs");
    unsigned end,start;
    {std::lock_guard lock(mu);end=head;start=end>slots?end-slots:0;}
    if(after>end)after=0;
    unsigned cursor=std::max(start,after);
    while(cursor<end && cJSON_GetArraySize(a)<8){
        Record row{};
        {std::lock_guard lock(mu);if(ring)row=ring[cursor%slots];}
        ++cursor;if(row.seq!=cursor)continue;
        auto o=cJSON_CreateObject();cJSON_AddItemToArray(a,o);
        cJSON_AddNumberToObject(o,"seq",row.seq);cJSON_AddNumberToObject(o,"s",row.seconds);
        char level[]={row.level,0};cJSON_AddStringToObject(o,"level",level);
        cJSON_AddStringToObject(o,"tag",row.tag);cJSON_AddStringToObject(o,"text",row.msg);
    }
    cJSON_AddNumberToObject(j,"cursor",cursor);cJSON_AddNumberToObject(j,"total",end);
    cJSON_AddNumberToObject(j,"overwritten",start);cJSON_AddNumberToObject(j,"dropped",dropped.load());
    cJSON_AddNumberToObject(j,"uptime",esp_timer_get_time()/1000000);
    return j;
}
}
