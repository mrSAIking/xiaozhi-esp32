#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include "appearance.h"
#include "assets.h"
#include "aura_search.h"
#include "aura_music.h"
#include "aura_voice.h"
#include "application.h"
#include "aura_service.h"
#include "calendar_settings.h"
#include "aura_timer.h"
#include "image_transaction.h"
#include "display_intent.h"
#include "living_avatar.h"
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_timer.h>
#include "saver_settings.h"
#include <esp_log.h>
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "mcp_tools.h"
#include "mdns.h"
#include "wifi_manager.h"
#include "ssid_manager.h"

extern const uint8_t aura_html[] asm("_binary_aura_portal_html_gz_start");
extern const uint8_t aura_html_end[] asm("_binary_aura_portal_html_gz_end");
extern const uint8_t zones[] asm("_binary_aura_zones_json_gz_start");
extern const uint8_t zones_end[] asm("_binary_aura_zones_json_gz_end");
namespace {
std::mutex server_mu;
httpd_handle_t lan = nullptr;
bool advertise = false;
std::atomic<bool> desired{false};
int home_marker, ap_marker;
bool Home(httpd_req_t* r) { return r->user_ctx == &home_marker; }
std::string Header(httpd_req_t* r, const char* key) {
    size_t n = httpd_req_get_hdr_value_len(r, key);
    if (!n || n > 160)
        return {};
    std::string v(n + 1, '\0');
    if (httpd_req_get_hdr_value_str(r, key, v.data(), v.size()) != ESP_OK)
        return {};
    v.resize(n);
    return v;
}
std::string Address(bool home) {
    esp_netif_ip_info_t ip{};
    auto net = esp_netif_get_handle_from_ifkey(home ? "WIFI_STA_DEF" : "WIFI_AP_DEF");
    char out[20]{};
    if (net && esp_netif_get_ip_info(net, &ip) == ESP_OK)
        esp_ip4addr_ntoa(&ip.ip, out, sizeof(out));
    return out;
}
esp_err_t Deny(httpd_req_t* r, const char* status, const char* msg) {
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "text/plain");
    return httpd_resp_sendstr(r, msg);
}
esp_err_t Page(httpd_req_t* r) {
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_send(r, (const char*)aura_html, aura_html_end - aura_html);
}
struct StaticFile {
    const char* url;
    const char* asset;
    const char* content_type;
    size_t size;
};
constexpr StaticFile images[] = {
#include "aura_web_assets.inc"
};
esp_err_t Preview(httpd_req_t* r) {
    const auto& file = *static_cast<const StaticFile*>(r->user_ctx);
    auto& assets = Assets::GetInstance();
    char data[1024];
    httpd_resp_set_type(r, file.content_type);
    httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
    for (size_t offset = 0; offset < file.size;) {
        const size_t size = std::min(sizeof(data), file.size - offset);
        if (!assets.CopyAssetRange(file.asset, file.size, offset, data, size))
            return offset ? ESP_FAIL : httpd_resp_send_404(r);
        if (httpd_resp_send_chunk(r, data, size) != ESP_OK)
            return ESP_FAIL;
        offset += size;
    }
    return httpd_resp_send_chunk(r, nullptr, 0);
}
esp_err_t Zones(httpd_req_t* r) {
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
    return httpd_resp_send(r, reinterpret_cast<const char*>(zones), zones_end - zones);
}
void AddNetworkState(cJSON* state) {
    auto& app = Application::GetInstance();
    switch (app.GetCloudLink()) {
        case Application::CloudLink::Connected: cJSON_AddStringToObject(state, "cloud", "Connected"); break;
        case Application::CloudLink::OnDemand: cJSON_AddStringToObject(state, "cloud", "Connects on demand"); break;
        case Application::CloudLink::Disconnected: cJSON_AddStringToObject(state, "cloud", "Disconnected"); break;
        default: cJSON_AddStringToObject(state, "cloud", "Awaiting activation"); break;
    }
    const char* modes[] = {"Starting", "Starting", "Wi-Fi setup", "Standby", "Connecting",
                           "Listening", "Speaking", "Notification", "Updating", "Activating",
                           "Audio test", "Device error"};
    auto index = static_cast<unsigned>(app.GetDeviceState());
    if (index < sizeof(modes) / sizeof(modes[0]))
        cJSON_AddStringToObject(state, "device_state", modes[index]);
    if (aura::IsOnline()) {
        auto& wifi = WifiManager::GetInstance();
        cJSON_AddStringToObject(state, "ssid", wifi.GetSsid().c_str());
        cJSON_AddNumberToObject(state, "rssi", wifi.GetRssi());
    }
    auto* saved = cJSON_AddArrayToObject(state, "saved_networks");
    for (const auto& network : SsidManager::GetInstance().GetSsidList())
        cJSON_AddItemToArray(saved, cJSON_CreateString(network.ssid.c_str()));
}
bool PortalHost(httpd_req_t* r) {
    auto host = Header(r, "Host");
    if (host.ends_with(":80"))
        host.resize(host.size() - 3);
    return !host.empty() && (host == Address(false) || host == Address(true) || host == "project-aura.local");
}
// Explicit same-origin POSTs on the station or Settings AP server only.
namespace image_store {
using namespace aura::strip_flash;
bool Idle(bool home=true) {
    auto& app=Application::GetInstance();
    auto& audio=app.GetAudioService();
    // Settings stops the station and WakeNet. Recheck the originating mode
    // before every receive, erase, read and write, including the commit.
    const auto state=app.GetDeviceState();
    if (home ? (!desired.load() || state!=kDeviceStateIdle ||
                (voice::Wake() && !audio.IsWakeWordRunning()))
             : state!=kDeviceStateWifiConfiguring) return false;
    if (music::active || app.IsListeningStartPending() || audio.IsAudioProcessorRunning() ||
        !audio.IsPlaybackIdle() || !audio.SpeakerDrained()) return false;
    auto timer=aura::timer::Status();
    return (!home || timer.view==aura::timer::View::Ai) && timer.state!=aura::timer::Phase::Completed &&
           !(timer.state==aura::timer::Phase::Running && timer.remaining<=10);
}

struct Device {
    httpd_req_t* request;
    const esp_partition_t* part;
    int64_t deadline;
    bool Ready() const { return esp_timer_get_time()<deadline && Idle(Home(request)); }
    bool Read(uint32_t offset,uint32_t n,uint8_t* buf) {
        return n<=Sector && Allowed(offset,n) && Ready() &&
               esp_partition_read(part,offset,buf,n)==ESP_OK;
    }
    bool Receive(uint8_t* buf,uint32_t n) {
        while(n) {
            if (!Ready()) return false;
            int got=httpd_req_recv(request,reinterpret_cast<char*>(buf),n);
            if(got<=0) return false;
            n-=got;
            buf+=got;
        }
        return true;
    }
    bool Erase(uint32_t offset) {
        if(offset%Sector || !Allowed(offset,Sector) || !Ready()) return false;
        const auto err=esp_partition_erase_range(part,offset,Sector);
        vTaskDelay(1); // yield after each sector while WakeNet continues
        return err==ESP_OK;
    }
    bool Write(uint32_t offset,uint32_t n,const uint8_t* buf) {
        return n<=Sector && Allowed(offset,n) && Ready() &&
               esp_partition_write(part,offset,buf,n)==ESP_OK;
    }
};

template<class T>
bool Hex(const std::string& token, T& value) {
    for(char c : token) {
        if (c>='0' && c<='9') value=(value<<4)|(c-'0');
        else if(c>='a' && c<='f') value=(value<<4)|(c-'a'+10);
        else return false;
    }
    return true;
}

esp_err_t Handle(httpd_req_t* r, const std::string& op) {
    auto reject=[&](const char* msg) {
        httpd_resp_set_hdr(r,"Connection","close");
        Deny(r,"400 Bad Request",msg);
        return ESP_FAIL; // don't consume a rejected or incomplete body as a second request
    };
    const auto origin=Header(r,"Origin");
    const bool home=Home(r);
    auto host=Header(r,"Host");
    if(host.ends_with(":80")) host.resize(host.size()-3);
    const bool local=home ? (host=="project-aura.local" || host==Address(true))
                          : (r->user_ctx==&ap_marker && host==Address(false));
    if(!local || host.empty() || Header(r,"X-Aura-Request")!="1" ||
       origin!="http://"+host ||
       httpd_req_get_hdr_value_len(r,"Transfer-Encoding") ||
       Header(r,"Content-Type")!="application/octet-stream")
        return reject("Use the local dashboard on the connected interface");
    Action action;
    if(op=="inspect") action=Action::Inspect;
    else if(op=="upload") action=Action::Upload;
    else if(op=="delete" && Header(r,"X-Aura-Confirm")=="delete") action=Action::Delete;
    else return reject("Invalid image operation");
    if(r->content_len!=(action==Action::Upload ? Payload : 0))
        return reject("Expected a 320 x 480 RGB565 file (307200 bytes)");
    uint64_t expected=0, generation=0;
    uint32_t crc=0;
    if(action!=Action::Inspect) {
        const auto token=Header(r,"X-Aura-Generation");
        if(token.size()!=16 || !Hex(token,expected)) return reject("Check the stored image first");
    }
    if(action==Action::Upload) {
        const auto token=Header(r,"X-Aura-CRC32");
        if(token.size()!=8 || !Hex(token,crc)) return reject("Missing RGB565 checksum");
    }
    aura::strip_probe::StorageLease lease;
    if(!lease.acquired) return reject("Close the displayed image or wait for the pending operation");
    if(!Idle(home)) return reject("Wait for quiet Settings Mode or standby without music or an imminent alarm");
    struct Busy {
        Busy(){ aura::strip_probe::storage_busy=true; }
        ~Busy(){ aura::strip_probe::storage_busy=false; }
    } busy;
    auto* part=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_SPIFFS,"assets");
    if(!part || !ValidLayout(part->address,part->size,part->encrypted))
        return reject("Unexpected storage layout");
    auto* buf=static_cast<uint8_t*>(heap_caps_malloc(Sector,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
    if(!buf) return reject("Insufficient internal RAM");
    Device device{r,part,esp_timer_get_time()+60000000};
    const char* error=Execute(device,buf,action,r->content_len,crc,expected,generation);
    heap_caps_free(buf);
    if(error) {
        aura::saver::Availability("unknown");
        return reject(error);
    }
    aura::saver::Availability(generation ? "verified" : "unavailable");
    aura::strip_probe::issue=nullptr;
    char reply[17];
    snprintf(reply,sizeof reply,"%016llx",static_cast<unsigned long long>(generation));
    httpd_resp_set_type(r,"text/plain");
    return httpd_resp_sendstr(r,reply);
}
} // namespace image_store

esp_err_t Api(httpd_req_t* r) {
    bool home = Home(r);
    if (!PortalHost(r))
        return Deny(r, "403 Forbidden", "Open the device IP or project-aura.local");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    cJSON* page=nullptr;
    if (r->method == HTTP_POST) {
        if (httpd_req_get_hdr_value_len(r,"X-Aura-Image"))
            return image_store::Handle(r,Header(r,"X-Aura-Image"));
        if (Header(r, "X-Aura-Request") != "1" || Header(r, "Content-Type") != "application/json")
            return Deny(r, "403 Forbidden", "Invalid request");
        if (!r->content_len || r->content_len > 1600)
            return Deny(r, "400 Bad Request", "Invalid request size");
        std::string body(r->content_len, '\0');
        size_t n = 0;
        while (n < body.size()) {
            int got = httpd_req_recv(r, body.data() + n, body.size() - n);
            if (got <= 0)
                return ESP_FAIL;
            n += got;
        }
        auto* j = cJSON_ParseWithLength(body.c_str(), body.size());
        if (!j)
            return Deny(r, "400 Bad Request", "Invalid JSON");
        auto action = cJSON_GetObjectItemCaseSensitive(j, "action");
        const char* error = nullptr;
        if (cJSON_IsString(action) && !strcmp(action->valuestring,"living")) {
            auto* enabled=cJSON_GetObjectItemCaseSensitive(j,"enabled");
            if (!cJSON_IsBool(enabled)) error="Invalid Living Avatar switch";
            else living::enabled=cJSON_IsTrue(enabled);
        } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "strip_start")) {
            if (!image_store::Idle() || !aura::strip_probe::Start())
                error="Return to an idle character and retry";
        } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "strip_flash")) {
            error=aura::saver::Request(voice::DisplayAction::Image);
        } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "strip_exit")) {
            error=aura::saver::Request(voice::DisplayAction::Home);
        } else if(cJSON_IsString(action) && !strcmp(action->valuestring,"music_list")){
            auto s=cJSON_GetObjectItem(j,"query"),n=cJSON_GetObjectItem(j,"offset");
            page=music::List(cJSON_IsString(s)?s->valuestring:"",cJSON_IsNumber(n)?n->valueint:0,6);
        }else if(cJSON_IsString(action) && !strncmp(action->valuestring,"music_",6))error=music::Command(j);
        else if (cJSON_IsString(action) && !strcmp(action->valuestring, "voice")) error = voice::Configure(j);
        else if (cJSON_IsString(action) && !strcmp(action->valuestring, "volume")) {
            auto volume = cJSON_GetObjectItemCaseSensitive(j, "volume");
            if (!cJSON_IsNumber(volume) || volume->valuedouble != volume->valueint ||
                volume->valueint < 0 || volume->valueint > 100)
                error = "Invalid speaker volume";
            else
                aura::SetSpeakerVolume(volume->valueint);
        } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "tavily")) {
            error = aura::SearchCommand(j, home);
            if (!error)
                McpTools::RefreshTavily();
        } else if (cJSON_IsString(action) && (!strcmp(action->valuestring, "animation") ||
                                              !strcmp(action->valuestring, "preview_animation"))) {
            error = aura::ApplyAnimation(j, !strcmp(action->valuestring, "animation"));
        } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "orb"))
            error = aura::ApplyOrb(j);
        else if (cJSON_IsString(action) && !strcmp(action->valuestring, "appearance"))
            error = aura::ApplyAppearance(j);
        else if (cJSON_IsString(action) && !strcmp(action->valuestring, "calendar"))
            error = aura::calendar::Configure(j);
        else if (cJSON_IsString(action) && !strcmp(action->valuestring, "saver")) {
            error = aura::saver::Configure(j);
            if (!error && !aura::saver::Enabled()) aura::strip_probe::Cancel();
            if (!error && !aura::saver::Enabled() &&
                aura::timer::Status().view == aura::timer::View::Calendar)
                aura::timer::Select(aura::timer::View::Ai);
        } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "saver_show")) {
            error=aura::saver::Request(voice::DisplayAction::Saver);
        } else if (cJSON_IsString(action) && !strncmp(action->valuestring, "timer_", 6))
            error = aura::timer::Command(j);
        else
            error = aura::Command(j, home);
        cJSON_Delete(j);
        if (error)
            return Deny(r, "400 Bad Request", error);
    }
    auto* state = page?page:aura::Snapshot(home);
    if(!page){
    cJSON_AddItemToObject(state,"music",music::Status());

    voice::Snapshot(state);
    aura::AddAppearance(state);
    aura::calendar::Snapshot(state, aura::timer::Status().view == aura::timer::View::Calendar);
    aura::timer::AddStatus(state);
    aura::saver::Snapshot(state);
    cJSON_AddBoolToObject(state,"living",living::enabled.load());
    cJSON_AddBoolToObject(state,"custom",aura::saver::Custom());
    namespace probe = aura::strip_probe;
    if (probe::requested || probe::owned || probe::issue.load() || probe::samples[0].free) {
        int stats[17] = {probe::requested.load(), probe::rows.load(), probe::elapsed.load(),
                         probe::spi.load(), probe::prepare.load()};
        int i = 5;
        for (const auto& s : probe::samples) {
            stats[i++] = s.free.load();
            stats[i++] = s.largest.load();
            stats[i++] = s.psram.load();
        }
        stats[i++] = probe::read_us;
        stats[i++] = probe::verify_us;
        stats[i++] = probe::stored;
        if (auto* issue = probe::issue.load()) cJSON_AddStringToObject(state, "strip_issue", issue);
        cJSON_AddItemToObject(state, "strip", cJSON_CreateIntArray(stats, i));
    }
    aura::SearchSnapshot(state, false);
    AddNetworkState(state);
    }
    char* raw = cJSON_PrintUnformatted(state);
    cJSON_Delete(state);
    if (!raw)
        return ESP_ERR_NO_MEM;
    httpd_resp_set_type(r, "application/json");
    auto e = httpd_resp_sendstr(r, raw);
    cJSON_free(raw);
    return e;
}
esp_err_t Routes(httpd_handle_t s, bool home) {
    for (auto url : {"/", "/done.html", "/api/aura"}) {
        httpd_uri_t u{};
        u.uri = url;
        u.method = HTTP_GET;
        u.user_ctx = home ? &home_marker : nullptr;
        u.handler = strcmp(url, "/api/aura") == 0 ? Api : Page;
        auto e = httpd_register_uri_handler(s, &u);
        if (e != ESP_OK)
            return e;
    }
    for (const auto& file : images) {
        httpd_uri_t route{};
        route.uri = file.url;
        route.method = HTTP_GET;
        route.handler = Preview;
        route.user_ctx = const_cast<StaticFile*>(&file);
        auto result = httpd_register_uri_handler(s, &route);
        if (result != ESP_OK)
            return result;
    }
    httpd_uri_t zone_route{};
    zone_route.uri = "/aura-zones.json";
    zone_route.method = HTTP_GET;
    zone_route.handler = Zones;
    auto result = httpd_register_uri_handler(s, &zone_route);
    if (result != ESP_OK)
        return result;
    httpd_uri_t u{};
    u.uri = "/api/aura";
    u.method = HTTP_POST;
    u.handler = Api;
    u.user_ctx = home ? &home_marker : &ap_marker;
    return httpd_register_uri_handler(s, &u);
}
bool ipv4(const sockaddr_storage& s, uint32_t& addr){
    if(s.ss_family==AF_INET){addr=reinterpret_cast<const sockaddr_in*>(&s)->sin_addr.s_addr;return true;}
#if CONFIG_LWIP_IPV6
    if(s.ss_family==AF_INET6){
        auto& ip=reinterpret_cast<const sockaddr_in6*>(&s)->sin6_addr;
        if(IN6_IS_ADDR_V4MAPPED(&ip)){memcpy(&addr,&ip.s6_addr[12],4);return true;}
    }
#endif
    return false;
}
esp_err_t localSocket(httpd_handle_t,int fd){
    sockaddr_storage peer{};socklen_t n=sizeof(peer);uint32_t remote;
    if(getpeername(fd,reinterpret_cast<sockaddr*>(&peer),&n) || !ipv4(peer,remote))return ESP_FAIL;
    for(auto key:{"WIFI_STA_DEF"}){
        auto iface=esp_netif_get_handle_from_ifkey(key);esp_netif_ip_info_t ip{};
        if(iface && esp_netif_get_ip_info(iface,&ip)==ESP_OK && ip.ip.addr && ip.netmask.addr &&
           ((remote^ip.ip.addr)&ip.netmask.addr)==0)return ESP_OK;
    }
    return ESP_FAIL;
}
void Manage(void*) {
    for (;;) {
        wifi_mode_t mode = WIFI_MODE_NULL;
        const bool ready = WifiManager::GetInstance().IsConnected() &&
                           esp_wifi_get_mode(&mode) == ESP_OK && mode == WIFI_MODE_STA;
        // Reconcile missed events and retry downloads from this worker. APSTA
        // leases during setup are private to the provisioning connection test.
        music::Network(ready);
        {
            std::lock_guard lock(server_mu);
            if (ready && desired.load() && !lan) {
                httpd_config_t c = HTTPD_DEFAULT_CONFIG();
                c.stack_size = 7168;
                c.max_uri_handlers = 16;
                c.open_fn=localSocket;
                c.max_open_sockets = 3;
                c.lru_purge_enable = true;
                c.recv_wait_timeout = 4;
                c.send_wait_timeout = 4;
                if (httpd_start(&lan, &c) == ESP_OK) {
                    if (Routes(lan, true) != ESP_OK) {
                        httpd_stop(lan);
                        lan = nullptr;
                    } else if (mdns_init() == ESP_OK) {
                        advertise = true;
                        mdns_hostname_set("project-aura");
                        mdns_instance_name_set("Project Aura");
                        mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
                    }
                }
            } else if ((!ready || !desired.load()) && lan) {
                httpd_stop(lan);
                lan = nullptr;
                if (advertise) {
                    mdns_free();
                    advertise = false;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(750));
    }
}
}  // namespace
extern "C" bool aura_setup_host(httpd_req_t* r) {
    auto host = Header(r, "Host");
    if (host.ends_with(":80")) host.resize(host.size() - 3);
    return !host.empty() && host == Address(false);
}
extern "C" bool aura_allow_portal_write(httpd_req_t* r) {
    return aura_setup_host(r) && Header(r,"X-Aura-Request")=="1";
}
extern "C" void aura_register_ap(httpd_handle_t s) { ESP_ERROR_CHECK(Routes(s, false)); }
extern "C" esp_err_t aura_ap_socket(httpd_handle_t, int fd) {
    sockaddr_storage ss{};
    socklen_t n = sizeof(ss);
    if (getsockname(fd, (sockaddr*)&ss, &n) != 0)
        return ESP_FAIL;
    auto ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    esp_netif_ip_info_t ip{};
    if (!ap || esp_netif_get_ip_info(ap, &ip) != ESP_OK)
        return ESP_FAIL;
    if (ss.ss_family == AF_INET)
        return reinterpret_cast<sockaddr_in*>(&ss)->sin_addr.s_addr == ip.ip.addr ? ESP_OK
                                                                                  : ESP_FAIL;
#if CONFIG_LWIP_IPV6
    if (ss.ss_family == AF_INET6) {
        auto& a = reinterpret_cast<sockaddr_in6*>(&ss)->sin6_addr;
        return IN6_IS_ADDR_V4MAPPED(&a) && memcmp(&a.s6_addr[12], &ip.ip.addr, 4) == 0 ? ESP_OK
                                                                                       : ESP_FAIL;
    }
#endif
    return ESP_FAIL;
}
namespace aura {
void StartControl() {
    if (xTaskCreate(Manage, "aura-control", 4096, nullptr, 1, nullptr) != pdPASS)
        ESP_LOGE("AuraHTTP", "Boot: could not allocate local dashboard worker");
}
void Network(bool connected) {
    desired = connected;
    Online(connected);
    if (!connected) music::Network(false);
}
void StopHome() {
    desired = false;
    std::lock_guard lock(server_mu);
    if (lan) {
        httpd_stop(lan);
        lan = nullptr;
    }
    if (advertise) {
        mdns_free();
        advertise = false;
    }
}
}  // namespace aura
