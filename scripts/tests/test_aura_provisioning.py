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
        source += method(AP, "bool WifiConfigurationAp::ConnectToWifi(")
        source += method(AP, "void WifiConfigurationAp::IpEventHandler(")
        source += "int submit(Request* req, std::string ssid_str, std::string password_str){int json=0; auto* this_=req->user_ctx;" + submit + "}"
        source += r"""
int main() {
    for (scenario=0; scenario<8; ++scenario) {
        WifiConfigurationAp ap;
        active=&ap; Request req{&ap}; saves=exits=connects=ip_checks=0;
        assert(submit(&req,"Studio","secret")== (scenario==6 ? -1 : 0));
        const bool has_ip=scenario==0 || scenario==4 || scenario==6 || scenario==7;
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
