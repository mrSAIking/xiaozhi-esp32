"""Exercise production join, IP handler and submit completion with deterministic radio events."""
import shutil
import unittest

from test_aura_transitions import ROOT, build_and_run, method

AP = "components/78__esp-wifi-connect/wifi_configuration_ap.cc"


@unittest.skipUnless(shutil.which("c++") or shutil.which("cl"), "requires host C++")
class Provisioning(unittest.TestCase):
    def test_radio_http_handoff(self):
        submit = (ROOT / AP).read_text(encoding="utf-8").split('auto *this_ = static_cast<WifiConfigurationAp *>(req->user_ctx);')
        submit = next(part.split("return sent;")[0] + "return sent;" for part in submit[1:] if part.lstrip().startswith("if (this_->exit_pending_"))
        source = (ROOT / "scripts/tests/aura_provisioning_host.inc").read_text()
        # Dispatch real station lifecycle branches (the other branches serve AP clients and scan lists).
        handler = method(AP,"void WifiConfigurationAp::WifiEventHandler(")
        station = handler.split("} else if (event_id == WIFI_EVENT_STA_STOP)",1)[1].split("} else if (event_id == WIFI_EVENT_SCAN_DONE)",1)[0]
        source += "void radio_event(int event_id,void* event_data){auto* self=active;if(event_id==WIFI_EVENT_STA_STOP)" + station + "}}"
        source += method(AP, "bool WifiConfigurationAp::ConnectToWifi(")
        source += method(AP, "void WifiConfigurationAp::IpEventHandler(")
        source += "int submit(Request* req, std::string ssid_str, std::string password_str){int json=0; auto* this_=req->user_ctx;" + submit + "}"
        source += r"""
int main() {
    for (scenario=0; scenario<9; ++scenario) {
        WifiConfigurationAp ap;
        active=&ap; Request req{&ap}; saves=exits=connects=ip_checks=elapsed=bits=0;
        assert(submit(&req,"Studio","secret")== (scenario==6 ? -1 : 0));
        const bool has_ip=scenario==0 || scenario==4 || scenario==6 || scenario==7 || scenario==8;
        assert(saves==int(has_ip));
        assert(exits==int(has_ip && scenario!=4));
        if(exits){
            assert(response.find("192.168.1.42")!=std::string::npos);
            assert(ap.exit_pending_);
            submit(&req,"Studio","secret");assert(saves==1 && exits==1);
        }else{
            assert(!ap.exit_pending_);
            assert(response.find("false")!=std::string::npos);
        }
        assert(connects<=2);
        if (scenario==1) assert(connects==1);
        if (scenario==7) assert(connects==2);
        if (scenario==8) assert(elapsed==19000 && saves==1);
    }
}
"""
        build_and_run(source)

    def test_new_and_legacy_credential_persistence(self):
        directory = ROOT / "components/78__esp-wifi-connect"
        header = (directory/"include/ssid_manager.h").read_text().replace("#include <esp_err.h>", "")
        code = (directory/"ssid_manager.cc").read_text()
        for file in ('"ssid_manager.h"', "<esp_log.h>", "<nvs_flash.h>"):
            code = code.replace("#include " + file, "")
        source = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#define CONFIG_BOARD_TYPE_ANIME_COMPANION_S3 1
#define ESP_LOGW(...)
#define ESP_LOGI(...)
using esp_err_t=int;using nvs_handle_t=int;
constexpr int ESP_OK=0,ESP_ERR_INVALID_ARG=-1,NVS_READONLY=0,NVS_READWRITE=1;
int failure=0;bool legacy=false;
std::vector<uint8_t> stored,pending;
int nvs_open(const char*,int,int*){return 0;} void nvs_close(int){pending.clear();}
int nvs_get_blob(int,const char*,void* data,size_t* size){
    if(stored.empty())return -1;
    if(data)memcpy(data,stored.data(),stored.size());*size=stored.size();return 0;
}
int nvs_set_blob(int,const char*,const void* data,size_t len){
    if(failure==1)return -1;
    auto p=static_cast<const uint8_t*>(data);pending.assign(p,p+len);return 0;
}
int nvs_commit(int){if(failure==2)return -1; stored=pending;return 0;}
int nvs_get_str(int,const char* key,char* out,size_t*){
    if(!legacy)return -1;
    if(!strcmp(key,"ssid"))strcpy(out,"old");
    else if(!strcmp(key,"password"))strcpy(out,"x");else return -1;
    return 0;
}
int nvs_get_u8(int,const char*,uint8_t*){return -1;}
"""
        source += header.replace("private:", "public:") + code + r"""
int main(){
 SsidManager fresh; assert(fresh.GetSsidList().empty());
 legacy=true;
 SsidManager manager;assert(manager.GetSsidList().front().ssid=="old");
 for(failure=1;failure<=2;++failure){
   assert(manager.AddSsid("new","candidate",6)!=0);
   SsidManager reboot;assert(reboot.GetSsidList().size()==1);
   assert(manager.GetSsidList().size()==1 && reboot.GetSsidList().front().ssid=="old");
 }
 failure=0;assert(manager.AddSsid("new","candidate",6)==0);
 SsidManager reboot;auto list=reboot.GetSsidList();
 assert(list.size()==2 && list[0].ssid=="new" && list[0].channel==6 && list[1].ssid=="old");
 failure=2;assert(reboot.AddSsid("new","bad",0)!=0);
 assert(reboot.GetSsidList()[0].password=="candidate");
 failure=0;reboot.Clear();SsidManager empty;assert(empty.GetSsidList().empty());
}
"""
        build_and_run(source)

    def test_station_lease_to_activation_and_standby(self):
        # The router/activation server and LVGL are doubles. Exercise the firmware's
        # second lease filter, application events and idle/wake actions together.
        source = (ROOT / "main/device_state.h").read_text() + r"""
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#define CONFIG_BOARD_TYPE_ANIME_COMPANION_S3 1
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define ESP_LOGE(...)
#define WIFI_EVENT_CONNECTED 1
using esp_event_base_t=int;
struct ip_event_got_ip_t {void* esp_netif;struct {struct {unsigned addr;} ip;} ip_info;};
void esp_ip4addr_ntoa(void*,char* out,int){out[0]='1';out[1]=0;}
void xEventGroupSetBits(int,int){}
struct wifi_ap_record_t{int primary=6;};
constexpr int ESP_OK=0;int esp_wifi_sta_get_ap_info(wifi_ap_record_t*){return 0;}
struct SsidManager {static SsidManager& GetInstance(){static SsidManager s;return s;}
 void UpdateSsidChannel(std::string,int){}};
struct WifiStation {
 void* station_netif_=this;std::string ip_address_,ssid_="Studio";
 int event_group_=0,reconnect_count_=1,scan_current_interval_microseconds_=0,scan_min_interval_microseconds_=1;
 bool was_connected_=false,use_saved_channels_scan_=false;
 std::vector<int> connect_queue_;
 std::function<void(std::string)> on_connected_;
 static void IpEventHandler(void*,int,int32_t,void*);
};
namespace Lang::Strings {const char* ERROR="Error",*VERSION="Version",*STANDBY="Standby";}
namespace Lang::Sounds {int OGG_SUCCESS=1;}
namespace SystemInfo {void PrintHeapStats(){}}
namespace aura {
 bool online=false;
 bool IsOnline(){return online;}
}
enum class PowerSaveLevel {LOW_POWER};
struct Board {
 static Board& GetInstance(){static Board b;return b;} Board* GetDisplay(){return this;}
 std::string status="Settings";void UpdateStatusBar(bool){}void ShowNotification(const char*){}
 void SetChatMessage(const char*,const char*){}void SetPowerSaveLevel(PowerSaveLevel){}
 void SetStatus(const char* s){status=s;}void SetConversationState(DeviceState){status="Standby";}void ClearChatMessages(){}void SetEmotion(const char*){}
};
struct Ota {bool HasServerTime(){return true;}std::string GetCurrentVersion(){return "2.6.0";}};
void vTaskDelete(void*){}
constexpr int pdPASS=1;
bool fail_activation_task=false;
int xTaskCreate(void(*f)(void*),const char*,int,void* arg,int,void** handle){
 if(fail_activation_task)return 0;
 *handle=arg;f(arg);return pdPASS;
}
struct Application {
 DeviceState state=kDeviceStateWifiConfiguring;int activations=0;void* protocol_=nullptr,*activation_task_handle_=nullptr;
 std::unique_ptr<Ota> ota_;bool has_server_time_=false,startup_completed_=false,pending_startup_wake_word_hint_=false;
 bool local_ack_=false,finish_voice_turn_=false;std::string last_error_message_;
 struct Audio {bool wake=false,mic=true;void EnableVoiceProcessing(bool v){mic=v;}
 void EnableWakeWordDetection(bool v){wake=v;}void PlaySound(int){}} audio_service_;
 void Schedule(std::function<void()> f){f();}DeviceState GetDeviceState(){return state;}
 void SetDeviceState(DeviceState s){state=s;if(s==kDeviceStateIdle) Idle();}
 int clock_ticks_=0,activation_retry_tick_=0;
 void HandleNetworkConnectedEvent();void HandleActivationDoneEvent();void Idle();
 void PollActivationRetry();
 void ActivationTask(){++activations;ota_=std::make_unique<Ota>();HandleActivationDoneEvent();}
};
"""
        app = "main/application.cc"
        source += method("components/78__esp-wifi-connect/wifi_station.cc","void WifiStation::IpEventHandler(")
        source += method(app,"void Application::HandleNetworkConnectedEvent()")
        source += method(app,"void Application::HandleActivationDoneEvent()")
        source += method(app,"void Application::PollActivationRetry()")
        changed = method(app,"void Application::HandleStateChangedEvent()")
        idle = changed.split("case kDeviceStateIdle:",1)[1].split("            break;",1)[0]
        source += "void Application::Idle(){auto display=Board::GetInstance().GetDisplay();" + idle + "}"
        source += r"""
int main(){
 Application app; WifiStation station; station.on_connected_=[&](auto){aura::online=true;app.HandleNetworkConnectedEvent();};
 ip_event_got_ip_t event{nullptr,{{42}}};
 station.IpEventHandler(&station,0,0,&event);assert(app.activations==0);
 event.esp_netif=&station;event.ip_info.ip.addr=0;
 station.IpEventHandler(&station,0,0,&event);assert(app.activations==0);
 fail_activation_task=true;
 event.ip_info.ip.addr=42;station.IpEventHandler(&station,0,0,&event);
 assert(app.state==kDeviceStateActivating && app.activations==0 && !app.activation_task_handle_);
 ++app.clock_ticks_;
 app.PollActivationRetry();assert(app.activations==0);
 fail_activation_task=false;aura::online=false;app.clock_ticks_=10;
 app.PollActivationRetry();assert(app.activations==0);
 aura::online=true;app.PollActivationRetry();
 app.ota_.reset();app.state=kDeviceStateActivating;app.HandleActivationDoneEvent();
 assert(app.activation_retry_tick_>app.clock_ticks_ && app.state==kDeviceStateActivating);
 app.ota_=std::make_unique<Ota>();app.HandleActivationDoneEvent();
 assert(station.was_connected_ && app.activations==1 && app.state==kDeviceStateIdle);
 assert(app.audio_service_.wake && !app.audio_service_.mic && Board::GetInstance().status=="Standby");
}
"""
        build_and_run(source)
