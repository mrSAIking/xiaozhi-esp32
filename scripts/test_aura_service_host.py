"""Compile a desktop test with the same cJSON version resolved by ESP-IDF."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SDK = r'''
#pragma once
#include <cassert>
#include <map>
#include <semaphore>
#include <string>
#include <vector>
#include <cstring>
#include <cstdint>
#include <sys/time.h>
using esp_err_t=int;
constexpr int ESP_OK=0,ESP_FAIL=-1,HTTP_EVENT_ON_DATA=1,pdTRUE=1,pdPASS=1;
inline long long mock_us=1000000;
inline auto esp_timer_get_time(){return mock_us;}
using TaskHandle_t=void*;
inline int xTaskCreate(void(*)(void*),const char*,int,void*,int,TaskHandle_t* h){*h=(void*)1;return 1;}
inline int pdMS_TO_TICKS(int x){return x;}
inline void vTaskDelete(void*){}
inline void ulTaskNotifyTake(int,int){} inline void xTaskNotifyGive(void*){}
inline std::string saved;using nvs_handle_t=int;
constexpr int NVS_READWRITE=1,NVS_READONLY=0;
inline int nvs_open(const char*,int,int*h){*h=1;return 0;}inline void nvs_close(int){}
inline int nvs_commit(int){return 0;}
inline std::map<std::string,std::string> strings;
inline std::map<std::string,uint8_t> flags;
constexpr int ESP_ERR_NVS_NOT_FOUND=2;
inline int nvs_set_u8(int,const char*k,uint8_t v){flags[k]=v;return 0;}
inline int nvs_get_u8(int,const char*k,uint8_t*v){if(!flags.count(k))return 2;*v=flags[k];return 0;}
inline int nvs_erase_key(int,const char*k){return strings.erase(k)?0:2;}
inline int nvs_set_str(int,const char*k,const char*s){strings[k]=s;return 0;}
inline int nvs_get_str(int,const char*k,char* p,size_t*n){auto saved=strings[k];if(saved.empty()||(p && *n<saved.size()+1))return -1;if(p)memcpy(p,saved.c_str(),saved.size()+1);*n=saved.size()+1;return 0;}
struct esp_sntp_config_t{int num_of_servers;const char* servers[2];void(*sync_cb)(timeval*);};
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(s) {1,{s,nullptr},nullptr}
inline void(*sync_callback)(timeval*);
inline int esp_netif_sntp_init(esp_sntp_config_t*c){sync_callback=c->sync_cb;return 0;}
inline void esp_netif_sntp_deinit(){}
struct esp_http_client_event_t{int event_id;void* user_data;int data_len;void* data;};
struct esp_http_client_config_t{const char* url;int timeout_ms,buffer_size,buffer_size_tx;void(*crt_bundle_attach)();bool disable_auto_redirect;void* user_data;int(*event_handler)(esp_http_client_event_t*);};
inline std::binary_semaphore http_entered{0},http_resume{0};inline bool pause_http=false;
inline int calls=0,reply_code=200;inline std::vector<std::string> urls;
inline std::string geocode,observation;
inline void esp_crt_bundle_attach(){}
inline auto esp_http_client_init(esp_http_client_config_t*c){return c;}
constexpr int HTTP_METHOD_POST=1;
inline int esp_http_client_set_method(esp_http_client_config_t*,int){return 0;}
inline std::string auth;
inline int esp_http_client_set_header(esp_http_client_config_t*,const char*k,const char*v){if(std::string(k)=="Authorization")auth=v;return 0;}
inline int esp_http_client_set_post_field(esp_http_client_config_t*,const char*,int){return 0;}
#define ESP_LOGI(...)
inline int esp_http_client_perform(esp_http_client_config_t*c){assert(c->crt_bundle_attach==esp_crt_bundle_attach && c->disable_auto_redirect);if(pause_http){pause_http=false;http_entered.release();http_resume.acquire();}calls++;urls.emplace_back(c->url);auto& s=urls.back().find("/direct")!=std::string::npos?geocode:observation;esp_http_client_event_t e{1,c->user_data,(int)s.size(),s.data()};return c->event_handler(&e);}
inline int esp_http_client_get_status_code(void*){return reply_code;}
inline void esp_http_client_cleanup(void*){}
inline void psa_crypto_init(){}
#define PSA_ALG_SHA_256 1
#define PSA_SUCCESS 0
inline int psa_hash_compute(int,const uint8_t*p,size_t n,uint8_t*out,size_t len,size_t* size){for(size_t i=0;i<len;i++)out[i]=p[i%n]^0x42;*size=len;return 0;}
struct esp_netif_ip_info_t{int ip;};inline int* esp_netif_get_handle_from_ifkey(const char*){return nullptr;}
inline int esp_netif_get_ip_info(int*,esp_netif_ip_info_t*){return -1;}inline void esp_ip4addr_ntoa(int*,char*,int){}
struct App{const char* version;};inline App* esp_app_get_description(){static App a{"test"};return &a;}
'''
def main():
    import sys
    early='--preflight' in sys.argv
    cjson = Path('/usr/include/cjson/cJSON.h') if early else next((ROOT/'managed_components').rglob('cJSON.c'))
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        (d/'sdk.h').write_text(SDK)
        for name in ('esp_log esp_app_desc esp_crt_bundle esp_http_client esp_netif_sntp esp_netif esp_timer freertos/FreeRTOS freertos/task nvs psa/crypto').split():
            h = d/(name+'.h')
            h.parent.mkdir(exist_ok=True)
            h.write_text('#include "sdk.h"')
        if not early:
            subprocess.run(['gcc','-c',cjson,'-o',d/'json.o'],check=True)
        link='-lcjson' if early else d/'json.o'
        checks=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if early else []
        subprocess.run(['g++','-std=c++23','-I'+str(ROOT/'main'),'-pthread','-I'+str(d),'-I'+str(cjson.parent),
                        '-I'+str(ROOT/'main/boards/anime-companion-s3'),ROOT/'scripts/tests/aura_service_host.cc',ROOT/'main/boards/anime-companion-s3/aura_search.cc',link,'-o',d/'check'],check=True)
        subprocess.run([d/'check'],check=True)
        # The Xtensa binary codec runs on the device. Use deterministic codec/I2S
        # adapters to exercise the actual concurrent streaming loop on Linux.
        shims=d/'music'
        shims.mkdir()
        for header in ('audio_service esp_heap_caps esp_crt_bundle esp_http_client esp_mp3_dec esp_log esp_timer').split():
            (shims/(header+'.h')).write_text('#include "music_host_sdk.h"')
        board=ROOT/'main/boards/anime-companion-s3'
        subprocess.run(['g++',*checks,'-std=c++23','-pthread','-I'+str(shims),'-I'+str(ROOT/'scripts/tests'),
                        '-I'+str(board),'-I'+str(cjson.parent),ROOT/'scripts/tests/music_stream_host.cc',
                        link,'-o',d/'stream-test'],check=True)
        subprocess.run([d/'stream-test',board/'examples/aura-music/songs'],check=True,timeout=30)
        for header in ('application mcp_server nvs esp_timer esp_log audio_service').split():
            (shims/(header+'.h')).write_text('#include "music_lifecycle_sdk.h"')
        subprocess.run(['g++',*checks,'-std=c++23','-pthread','-I'+str(shims),'-I'+str(ROOT/'scripts/tests'),
                        '-I'+str(board),'-I'+str(cjson.parent),ROOT/'scripts/tests/music_lifecycle_host.cc',
                        link,'-o',d/'music-lifecycle'],check=True)
        subprocess.run([d/'music-lifecycle'],cwd=ROOT,check=True,timeout=10)
        print('Music playback, MCP tools, station recovery and GitHub retry tests passed')
if __name__=='__main__':
    main()

