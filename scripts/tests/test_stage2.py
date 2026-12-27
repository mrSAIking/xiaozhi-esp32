from pathlib import Path
import unittest
import shutil
from test_aura_transitions import method, build_and_run
ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT/'main/boards/anime-companion-s3'


class StageTwo(unittest.TestCase):
    def test_hotspot_only(self):
        http = (BOARD/'aura_http.cc').read_text()
        for old in ('httpd_start(', 'mdns_', 'localSocket', 'project-aura.local'):
            self.assertNotIn(old,http)
        self.assertIn('music::Network(ready)',http)
        ap = (ROOT/'components/78__esp-wifi-connect/wifi_configuration_ap.cc').read_text(encoding='utf8')
        self.assertIn('config.open_fn = aura_ap_socket',ap)
        self.assertIn('httpd_stop(server_)',ap)
        self.assertNotIn('project-aura.local',(BOARD/'web/portal.html').read_text(encoding='utf8'))

    def test_activation_gate(self):
        app=(ROOT/'main/application.cc').read_text(encoding='utf8')
        self.assertIn('if (!CheckNewVersion())',app)
        ota=(ROOT/'main/ota.cc').read_text(encoding='utf8')
        self.assertNotIn('Activation payload: %s',ota)
        self.assertNotIn('Failed to activate, code: %d, body:',ota)

    @unittest.skipUnless(shutil.which('c++'), 'native activation tests in Actions')
    def test_binding_cycle(self):
        source = r"""
#include <cassert>
#include <cstdio>
#include <string>
#include <algorithm>
#define CONFIG_BOARD_TYPE_ANIME_COMPANION_S3 1
#define ESP_LOGE(...)
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define pdMS_TO_TICKS(v) v
using esp_err_t=int;
constexpr int ESP_OK=0,ESP_ERR_TIMEOUT=1,kDeviceStateIdle=1;
namespace aura { bool online=true; bool IsOnline(){return online;} }
namespace Lang::Strings { constexpr auto ACTIVATION="", ERROR="", CHECKING_NEW_VERSION="", CHECK_NEW_VERSION_FAILED="%d%s"; }
namespace Lang::Sounds {int OGG_EXCLAMATION=0;}
struct Board { static Board& GetInstance(){static Board b;return b;} Board* GetDisplay(){return this;} void SetStatus(const char*){} };
void vTaskDelay(int){}
struct Check {bool ok; operator bool()const{return ok;} Check error(){return *this;}
 std::string ToString()const{return "offline";}const char* Message()const{return "offline";}};
struct Ota {
 bool bound=false,offline=false,challenge=true,disconnect=false;
 int checks=0,polls=0,result=0;
 Check CheckVersion(){++checks;return {!offline};}
 bool HasNewVersion(){return false;}int GetFirmwareUrl(){return 1;}int GetFirmwareVersion(){return 1;}
 void MarkCurrentVersionValid(){}bool HasActivationCode(){return !bound;}
 bool HasActivationChallenge(){return challenge&&!bound;}
 std::string GetActivationCode(){return "001234";}std::string GetActivationMessage(){return "";}
 int Activate(){++polls;if(disconnect)aura::online=false;bound=result==0;return result;}
};
struct Application {
 Ota* ota_;int prompts=0;
 void ShowActivationCode(std::string c,std::string){assert(c=="001234");++prompts;}
 void Alert(const char*,const char*,const char*,int){}int GetDeviceState(){return 2;}
 bool UpgradeFirmware(int,int){return false;}bool CheckNewVersion();
};
"""
        source += method('main/application.cc','bool Application::CheckNewVersion()')
        source += r"""
int main(){
 Ota o;Application a{&o};
 assert(a.CheckNewVersion() && a.prompts==1 && o.checks==2 && o.polls==1);
 Application reboot{&o};assert(reboot.CheckNewVersion() && !reboot.prompts);
 o={};o.offline=true;assert(!a.CheckNewVersion() && o.checks==4 && !o.polls);
 o={};o.result=2;assert(!a.CheckNewVersion() && o.polls==4);
 o={};o.challenge=false;assert(!a.CheckNewVersion() && !o.polls);
 o={};o.result=1;assert(!a.CheckNewVersion() && o.polls==40);
 o.disconnect=true;assert(!a.CheckNewVersion() && o.polls==41);
 aura::online=true;o.disconnect=false;o.result=0;assert(reboot.CheckNewVersion() && o.bound);
}
"""
        build_and_run(source)

    def test_ap_interface_and_input_guards(self):
        self.assertIn('config.if_name = &ap_interface', (ROOT/'components/78__esp-wifi-connect/wifi_configuration_ap.cc').read_text(encoding='utf8'))
        for event in ('HandleStartListeningEvent','HandleToggleChatEvent','HandleWakeWordDetectedEvent'):
            body=method("main/application.cc", "void Application::"+event+"()")
            self.assertIn('#if !CONFIG_BOARD_TYPE_ANIME_COMPANION_S3',body.split('state == kDeviceStateActivating')[1].split('}')[0])

    @unittest.skipUnless(shutil.which('c++'), 'native frame checks in Actions')
    def test_websocket_audio(self):
        build_and_run(r"""
#include "../../protocols/audio_frame.h"
#include <cassert>
int main(){
    const char v2[18]={0,2,0,0,0,0,0,0,0,0,0,13,0,0,0,2,5,6};
    const char v3[6]={0,0,0,2,5,6};
    for(int i=0;i<18;i++) assert(!AudioFrame(2,v2,i).length);
    for(int i=0;i<6;i++) assert(!AudioFrame(3,v3,i).length);
    auto f=AudioFrame(2,v2,18);
    assert(f.length==2 && f.stamp==13 && f.data[1]==6);
    assert(AudioFrame(3,v3,6).length==2 && AudioFrame(1,v3,6).length==6);
    assert(!AudioFrame(2,nullptr,9).length);
}
""")
