#include "wireless.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_log.h"
#include "nvs.h"
#include <cstring>
#include <mutex>
#include <atomic>
namespace wireless {
namespace {
struct Config { char ssid[33]="Project-Aura"; char password[64]="12345678"; uint8_t clients=2,on=1; };
Config cfg;
std::mutex mu;
bool settings=false, started=false, rescue=false;
char code[17]{};
esp_err_t apply(bool initial) {
    wifi_mode_t mode=WIFI_MODE_NULL;
    esp_wifi_get_mode(&mode);
    if (!cfg.on && !settings && !initial)
        return mode==WIFI_MODE_STA ? ESP_OK : esp_wifi_set_mode(WIFI_MODE_STA);
    wifi_config_t ap{};
    memcpy(ap.ap.ssid,cfg.ssid,strlen(cfg.ssid));
    ap.ap.ssid_len=strlen(cfg.ssid);
    const char* password=rescue ? code : cfg.password;
    memcpy(ap.ap.password,password,strlen(password));
    ap.ap.authmode=WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection=cfg.clients;
    ap.ap.channel=1;
    wifi_ap_record_t sta{};
    if(esp_wifi_sta_get_ap_info(&sta)==ESP_OK) ap.ap.channel=sta.primary;
    if(mode!=WIFI_MODE_APSTA) {
        auto e=esp_wifi_set_mode(WIFI_MODE_APSTA);
        if(e!=ESP_OK)return e;
    }
    auto e=esp_wifi_set_config(WIFI_IF_AP,&ap);
    if(e!=ESP_OK || (!cfg.on && !settings)) esp_wifi_set_mode(WIFI_MODE_STA);
    return e;
}
}
void StartRadio() {
    std::lock_guard lock(mu);
    nvs_handle_t h;
    if(nvs_open("aura_hotspot",NVS_READONLY,&h)==ESP_OK){
        Config saved;size_t n=sizeof(saved);
        if(nvs_get_blob(h,"v1",&saved,&n)==ESP_OK && n==sizeof(saved) &&
           strnlen(saved.ssid,33)>0 && strnlen(saved.ssid,33)<=32 &&
           strnlen(saved.password,64)>=8 && strnlen(saved.password,64)<=63 &&
           saved.clients>=1 && saved.clients<=2) cfg=saved;
        nvs_close(h);
    }
    if(!esp_netif_get_handle_from_ifkey("WIFI_AP_DEF") && !esp_netif_create_default_wifi_ap()){
        ESP_LOGE("AuraAP","AP netif unavailable");ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));return;
    }
    auto err=apply(true);
    if(err!=ESP_OK){ESP_LOGE("AuraAP","AP setup failed: %s",esp_err_to_name(err));ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));}
    started=true;
}
void SettingsMode(bool on){
    std::lock_guard lock(mu);
    if(settings==on)return;
    bool restore=rescue;rescue=false;settings=on;
    if(on)snprintf(code,sizeof(code),"%08lx%08lx",(unsigned long)esp_random(),(unsigned long)esp_random());
    else memset(code,0,sizeof(code));
    if(started && (!cfg.on || restore)) apply(false);
}
bool InSettings(){std::lock_guard lock(mu);return settings;}
void TemporaryPassword(){
    std::lock_guard lock(mu);
    if(settings && !rescue){rescue=true;if(apply(false)!=ESP_OK)rescue=false;}
}
std::string LocalInstructions(){
    std::lock_guard lock(mu);
    return std::string("Wi-Fi: ")+cfg.ssid+"\n192.168.4.1\nDevice code: "+code+(rescue?"\nTemporary Wi-Fi key: use device code":"\nHold Settings 5s for a temporary Wi-Fi key");
}
bool RecoveryAuth(const std::string& s){std::lock_guard lock(mu);return settings && s.size()==16 && s==code;}
const char* Configure(const cJSON* j){
    std::lock_guard lock(mu);
    Config next;
    if(!cJSON_IsTrue(cJSON_GetObjectItem(j,"defaults"))){
        auto ss=cJSON_GetObjectItem(j,"ssid"),pw=cJSON_GetObjectItem(j,"password");
        auto on=cJSON_GetObjectItem(j,"on"),n=cJSON_GetObjectItem(j,"clients");
        if(!cJSON_IsString(ss)||!ss->valuestring[0]||strlen(ss->valuestring)>32||
           !cJSON_IsBool(on)||!cJSON_IsNumber(n)||n->valueint!=n->valuedouble||n->valueint<1||n->valueint>2)
            return "Invalid hotspot settings";
        next=cfg;strcpy(next.ssid,ss->valuestring);next.on=cJSON_IsTrue(on);next.clients=n->valueint;
        if(pw){
            if(!cJSON_IsString(pw)||strlen(pw->valuestring)<8||strlen(pw->valuestring)>63)return "Use 8 to 63 password bytes";
            for(const unsigned char* p=(const unsigned char*)pw->valuestring;*p;p++)if(*p<32||*p>126)return "Use printable ASCII for the hotspot password";
            memset(next.password,0,sizeof(next.password));strcpy(next.password,pw->valuestring);
        }
    }
    auto previous=cfg;cfg=next;
    if(started && apply(false)!=ESP_OK){cfg=previous;apply(false);return "Radio configuration failed";}
    nvs_handle_t h;auto e=nvs_open("aura_hotspot",NVS_READWRITE,&h);
    if(e==ESP_OK){e=nvs_set_blob(h,"v1",&cfg,sizeof(cfg));if(e==ESP_OK)e=nvs_commit(h);nvs_close(h);}
    if(e!=ESP_OK){cfg=previous;apply(false);return "Hotspot storage failed";}
    return nullptr;
}
void Status(cJSON* j){
    std::lock_guard lock(mu);
    auto a=cJSON_AddObjectToObject(j,"hotspot");
    cJSON_AddBoolToObject(a,"on",cfg.on);cJSON_AddStringToObject(a,"ssid",cfg.ssid);
    cJSON_AddNumberToObject(a,"clients",cfg.clients);cJSON_AddBoolToObject(a,"settings",settings);
    wifi_sta_list_t peers{};bool active=esp_wifi_ap_get_sta_list(&peers)==ESP_OK;
    cJSON_AddBoolToObject(a,"active",active);cJSON_AddNumberToObject(a,"connected",peers.num);
}
}
void aura_station_radio_start(){wireless::StartRadio();}
