#pragma once
#include <cJSON.h>
#include <atomic>
#include <cstring>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <variant>

inline int64_t mock_us = 1000000;
inline int64_t esp_timer_get_time() { return mock_us; }
inline bool fail_allocation;
inline void (*next_task)(void*) = nullptr;
inline int xTaskCreate(void(*task)(void*),const char*,int,void*,int,void*) {
    if (fail_allocation) return 0;
    next_task = task;
    return 1;
}
constexpr int pdPASS=1, ESP_OK=0;
inline int pdMS_TO_TICKS(int ms) { return ms; }
inline void vTaskDelete(void*) {}
inline void vTaskDelay(int) {}
#define ESP_LOGI(...)
#define ESP_LOGW(...)
enum { kDeviceStateIdle, kDeviceStateSpeaking, kDeviceStateListening, kDeviceStateNotifying };
struct AudioService {
    unsigned MusicTimeMs() { return 0; }
    void OwnMusicOutput(bool) {}
    bool stalled=false;
    int drains=0;
    bool IsPlaybackIdle() { return true; }
    bool SpeakerDrained() { return !stalled && ++drains>2; }
    void EnableWakeWordDetection(bool) {}
};
struct Application {
    AudioService audio;
    static Application& GetInstance(){ static Application a;return a; }
    AudioService& GetAudioService(){ return audio; }
    int GetDeviceState(){return kDeviceStateIdle;}
    int listens=0;
    std::function<void()> scheduled;
    void Schedule(std::function<void()> fn) { scheduled=std::move(fn); }
    void ListenAfterMusic() { ++listens; }
    void PrepareMusic() {}
};
using nvs_handle_t = int;
constexpr int NVS_READWRITE=1, NVS_READONLY=0;
inline std::string persisted;
inline int nvs_open(const char*,int,int*) { return 0; }
inline void nvs_close(int) {}
inline int nvs_set_str(int,const char*,const char* value){ persisted=value;return 0; }
inline int nvs_commit(int){return 0;}
inline int nvs_get_str(int,const char*,char* dst,size_t* len){
    if (persisted.size()>=*len) return 1;
    memcpy(dst,persisted.c_str(),persisted.size()+1);*len=persisted.size()+1;
    return 0;
}
constexpr int kPropertyTypeString=0,kPropertyTypeInteger=1;
struct Property {
    std::variant<std::string,int> data;
    Property(const char*,int):data(std::string{}){}
    Property(const char*,int,std::string v):data(std::move(v)){}
    Property(const char*,int,int v,int,int):data(v){}
    Property& SetMaxLength(int){return *this;}
    template<class T> T value() const{return std::get<T>(data);}
};
struct PropertyList {
    std::map<std::string,Property> overrides;
    PropertyList() = default;
    PropertyList(std::initializer_list<Property>){}
    PropertyList(std::initializer_list<std::pair<const std::string,Property>> p):overrides(p){}
    Property operator[](const char* name) const {
        if(auto i=overrides.find(name);i!=overrides.end())return i->second;
        if(!strcmp(name,"query")) return Property(name,0,std::string{});
        return Property(name,1,!strcmp(name,"limit")?6:0,0,100);
    }
};
using ToolResult=std::variant<cJSON*,bool,std::unexpected<const char*>>;
struct McpServer {
    std::map<std::string,std::function<ToolResult(const PropertyList&)>> tools;
    static McpServer& GetInstance(){static McpServer m;return m;}
    void AddTool(std::string name,const char*,PropertyList,std::function<ToolResult(const PropertyList&)> f){
        tools.emplace(std::move(name),std::move(f));
    }
};
