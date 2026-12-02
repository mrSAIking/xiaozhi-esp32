#pragma once
#include <cstring>
namespace wireless {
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
inline const Event* AllowedEvent(const char* format) {
    if(format) for(const auto& event:events) if(std::strstr(format,event.literal)) return &event;
    return nullptr;
}
}
