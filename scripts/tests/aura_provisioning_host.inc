// IDF doubles for production ConnectToWifi, IpEventHandler and HTTP completion.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#define CONFIG_BOARD_TYPE_ANIME_COMPANION_S3 1
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define ESP_LOGE(...)
#define IP2STR(ip) 0
#define IPSTR ""
#define pdMS_TO_TICKS(ms) (ms)
constexpr int ESP_OK=0,ESP_ERR_TIMEOUT=-2,STA_STOPPED_BIT=4,STA_STARTED_BIT=8,
 WIFI_CONNECTED_BIT=1,WIFI_FAIL_BIT=2,WIFI_MODE_AP=1,WIFI_MODE_APSTA=3,WIFI_IF_STA=0,
 WIFI_ALL_CHANNEL_SCAN=0,WIFI_REASON_AUTH_FAIL=202,WIFI_REASON_HANDSHAKE_TIMEOUT=204,
 WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT=15,WIFI_REASON_NO_AP_FOUND=201,
 pdTRUE=1,pdFALSE=0,IP_EVENT_STA_GOT_IP=1,HTTPD_RESP_USE_STRLEN=-1;
using EventBits_t=int;
using esp_event_base_t=int;
struct ip_addr {unsigned addr=0;};
struct esp_netif_ip_info_t {ip_addr ip;};
struct ip_event_got_ip_t {void* esp_netif; esp_netif_ip_info_t ip_info;};
struct wifi_config_t {struct {char ssid[32],password[64];int scan_method,failure_retry_cnt;} sta;};
struct wifi_ap_record_t {char ssid[33]="Studio"; int primary=6;};
constexpr int WIFI_EVENT_STA_START=1,WIFI_EVENT_STA_STOP=2,WIFI_EVENT_STA_CONNECTED=3,WIFI_EVENT_STA_DISCONNECTED=4;
struct wifi_event_sta_disconnected_t {int reason;};
void radio_event(int,void*);
int scenario,saves,exits,connects,ip_checks,bits,elapsed;
std::string response;
struct WifiConfigurationAp {
 bool is_connecting_=false,associated_=false,stopping_=false,exit_pending_=false;
 int event_group_=0,disconnect_reason_=0,last_connected_channel_=0,scan_timer_=0;
 void* sta_netif_=this;
 char provisioned_ip_[16]{};
 const char* failure_="";
 bool ConnectToWifi(const std::string&,const std::string&);
 static void IpEventHandler(void*,esp_event_base_t,int32_t,void*);
 int Save(const std::string&,const std::string&){assert(ip_checks>0);++saves;return scenario==4?-1:0;}
} *active;
struct Request {WifiConfigurationAp* user_ctx;};
void cJSON_Delete(int){}
int httpd_resp_sendstr(Request*,const char* msg){response=msg;return scenario==6?-1:0;}
int httpd_resp_set_type(Request*,const char*){return 0;}
int httpd_resp_set_hdr(Request*,const char*,const char*){return 0;}
int esp_wifi_scan_stop(){return 0;}
int esp_wifi_set_mode(int mode){radio_event(mode==WIFI_MODE_AP?WIFI_EVENT_STA_STOP:WIFI_EVENT_STA_START,nullptr);return 0;}
int esp_wifi_set_config(int,wifi_config_t*){return 0;}
int esp_wifi_connect(){++connects;return 0;}
int esp_wifi_disconnect(){return 0;}
int esp_timer_start_once(int,int){return 0;}
int esp_wifi_sta_get_ap_info(wifi_ap_record_t*){return 0;}
int esp_netif_get_ip_info(void*,esp_netif_ip_info_t* i){i->ip.addr=42;++ip_checks;return 0;}
void esp_ip4addr_ntoa(ip_addr*,char* out,int){strcpy(out,"192.168.1.42");}
void vTaskDelay(int){}
void aura_provisioning_stage(const char*,const char*){}
void aura_return_to_station(){assert(response.find("true")!=std::string::npos);++exits;}
int xEventGroupSetBits(int,int b){return bits |= b;}
int xEventGroupClearBits(int,int b){return bits &= ~b;}
int xEventGroupWaitBits(int,int mask,int,int,int timeout){
 if(mask==STA_STARTED_BIT || mask==STA_STOPPED_BIT)return bits & mask;
 if(scenario==1 || (scenario==7 && connects==1)){
   wifi_event_sta_disconnected_t event{scenario==1?WIFI_REASON_AUTH_FAIL:WIFI_REASON_NO_AP_FOUND};
   radio_event(WIFI_EVENT_STA_DISCONNECTED,&event);return bits & mask;
 }
 radio_event(WIFI_EVENT_STA_CONNECTED,nullptr);
 assert(active->associated_ && (bits & mask)==0 && saves==0);
 if(scenario==8){ elapsed+=19000; if(elapsed>timeout) return 0; }
 // Association alone, a zero address or a stale netif cannot authorize saving.
 if(scenario==2)return 0;
 ip_event_got_ip_t event{scenario==3?nullptr:active->sta_netif_,{{scenario==5?0u:42u}}};
 active->IpEventHandler(active,0,IP_EVENT_STA_GOT_IP,&event);
 return bits & mask;
}
