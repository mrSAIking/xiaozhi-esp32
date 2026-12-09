#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <memory>
#include "appearance.h"
#include "assets.h"
#include "aura_search.h"
#include "aura_music.h"
#include "aura_voice.h"
#include "application.h"
#include "aura_service.h"
#include "calendar_settings.h"
#include "aura_timer.h"
#include "saver_diagnostics.h"
#include "saver_settings.h"
#include "saver_store.h"
#include <esp_heap_caps.h>
#include <esp_log.h>
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_timer.h"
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
std::atomic<bool> restore_media{false}, standby_reached{false};
std::mutex media_upload;
int home_marker;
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
esp_err_t Api(httpd_req_t* r) {
    bool home = Home(r);
    if (!PortalHost(r))
        return Deny(r, "403 Forbidden", "Open the device IP or project-aura.local");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    cJSON* page=nullptr;
    if (r->method == HTTP_POST) {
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
        if(cJSON_IsString(action) && !strcmp(action->valuestring,"music_list")){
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
            if (!error && !aura::saver::Current().enabled &&
                aura::timer::IsSaver(aura::timer::Status().view))
                aura::timer::Select(aura::timer::View::Ai);
        } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "saver_show")) {
            if (!aura::timer::Select(aura::timer::View::ScreenSaver))
                error = "Enable Screen Saver before opening it";
            else
                Application::GetInstance().ShowAuraDisplayFromDashboard();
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
esp_err_t Media(httpd_req_t* r) {
    using namespace aura::saver;
    if (!PortalHost(r))
        return Deny(r, "403 Forbidden", "Open the local Aura dashboard");
    if (r->method != HTTP_GET && Header(r, "X-Aura-Request") != "1")
        return Deny(r, "403 Forbidden", "Invalid media request");
    char query[48]{}, type[8]{}, preview[4]{};
    if (httpd_req_get_url_query_str(r, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "kind", type, sizeof(type)) != ESP_OK ||
        std::strcmp(type, "image") != 0)
        return httpd_resp_send_404(r);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    if (r->method == HTTP_DELETE) {
        if (!DeleteImage())
            return Deny(r, "500 Internal Server Error", "Media deletion failed");
        return httpd_resp_sendstr(r, "{}");
    }
    if (r->method == HTTP_POST) {
        if (Header(r, "Content-Type") != "application/octet-stream")
            return Deny(r, "400 Bad Request", "Expected processed Aura media");
        if (!StorageAvailable())
            return Deny(r, "503 Service Unavailable", "Media storage is unavailable");
        const size_t size = r->content_len;
        if (!ValidStorageLength(size))
            return Deny(r, "413 Content Too Large", "Media exceeds the flash slot");
        std::unique_lock upload(media_upload, std::try_to_lock);
        if (!upload)
            return Deny(r, "409 Conflict", "Another image upload is active");
        const auto started = esp_timer_get_time();
        LogMediaStage("upload started", started, size);
        std::unique_ptr<uint8_t, decltype(&heap_caps_free)> data(
            static_cast<uint8_t*>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), heap_caps_free);
        if (!data) {
            LogMediaStage("upload allocation failed", started, size);
            return Deny(r, "503 Service Unavailable", "Not enough PSRAM to receive this media");
        }
        constexpr int64_t kUploadBudgetUs = 20 * 1000000;
        for (size_t done = 0; done < size;) {
            const auto count = httpd_req_recv(r, reinterpret_cast<char*>(data.get()) + done,
                                             std::min<size_t>(4096, size-done));
            if (count <= 0 || esp_timer_get_time() - started > kUploadBudgetUs) {
                data.reset();
                LogMediaStage("upload interrupted", started, done);
                return ESP_FAIL;
            }
            done += count;
        }
        LogMediaStage("upload received", started, size);
        const char* error = SaveImage(data.get(), size);
        data.reset();
        LogMediaStage(error ? "upload rejected" : "upload complete", started, size);
        if (error)
            return Deny(r, "400 Bad Request", error);
        return httpd_resp_sendstr(r, "{}");
    }

    const auto record = StoredInfo();
    if (!record.bytes)
        return httpd_resp_send_404(r);
    size_t offset = 0, remaining = record.bytes;
    if (httpd_query_key_value(query, "preview", preview, sizeof(preview)) == ESP_OK &&
        std::strcmp(preview, "1") == 0) {
        offset = kJpegOffset;
        remaining -= offset;
        httpd_resp_set_type(r, "image/jpeg");
    } else {
        httpd_resp_set_type(r, "application/octet-stream");
        httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=aura-image.aura");
    }
    char chunk[768];
    while (remaining) {
        const auto count = std::min(remaining, sizeof(chunk));
        if (!ReadImage(record.revision, offset, chunk, count) ||
            httpd_resp_send_chunk(r, chunk, count) != ESP_OK)
            return ESP_FAIL;
        offset += count;
        remaining -= count;
    }
    return httpd_resp_send_chunk(r, nullptr, 0);
}

esp_err_t Routes(httpd_handle_t s, bool home) {
    for (const auto method : {HTTP_GET, HTTP_POST, HTTP_DELETE}) {
        httpd_uri_t media{};
        media.uri = "/aura-media";
        media.method = method;
        media.handler = Media;
        auto err = httpd_register_uri_handler(s, &media);
        if (err != ESP_OK)
            return err;
    }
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
    u.user_ctx = home ? &home_marker : nullptr;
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
        const auto state = Application::GetInstance().GetDeviceState();
        if ((state == kDeviceStateWifiConfiguring ||
             (state == kDeviceStateIdle && standby_reached.load())) &&
            restore_media.exchange(false))
            aura::saver::InitStorage();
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
void RestoreMediaAfterNetworkStart() { restore_media = true; }
void AllowMediaRestoreAfterStandby() { standby_reached = true; }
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
