#include "wifi_configuration_ap.h"
#include <cstdio>
#include <memory>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <esp_err.h>
#include <esp_event.h>
#include <esp_wifi.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <lwip/ip_addr.h>
#include <lwip/sockets.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <cJSON.h>
#if !CONFIG_IDF_TARGET_ESP32P4
#include <esp_smartconfig.h>
#endif
#include "ssid_manager.h"
#include "sdkconfig.h"

#define TAG "WifiConfigurationAp"

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1
#define STA_STOPPED_BIT    BIT2
#define STA_STARTED_BIT    BIT3

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
extern bool aura_return_to_station();
extern void aura_provisioning_stage(const char* title, const char* detail);
#endif

extern const char index_html_start[] asm("_binary_wifi_configuration_html_start");
extern const char advanced_js_start[] asm("_binary_wifi_config_group_js_start");
extern const char done_html_start[] asm("_binary_wifi_configuration_done_html_start");

WifiConfigurationAp::WifiConfigurationAp()
{
    event_group_ = xEventGroupCreate();
    language_ = "zh-CN";
    instance_any_id_ = nullptr;
    instance_got_ip_ = nullptr;
}

std::vector<wifi_ap_record_t> WifiConfigurationAp::GetAccessPoints()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return ap_records_;
}   

WifiConfigurationAp::~WifiConfigurationAp()
{
    Stop();
    if (event_group_) {
        vEventGroupDelete(event_group_);
        event_group_ = nullptr;
    }
}

void WifiConfigurationAp::SetLanguage(const std::string &&language)
{
    language_ = language;
}

void WifiConfigurationAp::SetLanguage(const std::string &language)
{
    language_ = language;
}

void WifiConfigurationAp::SetSsidPrefix(const std::string &&ssid_prefix)
{
    ssid_prefix_ = ssid_prefix;
}

void WifiConfigurationAp::SetSsidPrefix(const std::string &ssid_prefix)
{
    ssid_prefix_ = ssid_prefix;
}

void WifiConfigurationAp::Start()
{
    stopping_ = false;
    exit_pending_ = false;
    // The AP netif serves the browser. A separate station netif owns the DHCP
    // client for the router, including on the very first boot.
    sta_netif_ = esp_netif_create_default_wifi_sta();
    // Register event handlers
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &WifiConfigurationAp::WifiEventHandler,
                                                        this,
                                                        &instance_any_id_));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &WifiConfigurationAp::IpEventHandler,
                                                        this,
                                                        &instance_got_ip_));

    StartAccessPoint();
    BuildAdvancedGroups();

    
    // Start scan immediately
    // Setup periodic WiFi scan timer.
    // skip_unhandled_events = false so the timer can wake the CPU from light
    // sleep on its own; otherwise the AP-mode scan list would stop refreshing
    // whenever the user paused interacting with the config web UI. See
    // esp_timer_get_next_alarm_for_wake_up in components/esp_timer/src/esp_timer.c.
    esp_timer_create_args_t timer_args = {
        .callback = [](void* arg) {
            auto* self = static_cast<WifiConfigurationAp*>(arg);
            if (!self->is_connecting_ && !self->stopping_) {
                esp_wifi_scan_start(nullptr, false);
            }
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wifi_scan_timer",
        .skip_unhandled_events = false
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &scan_timer_));
    esp_wifi_scan_start(nullptr, false);
    StartWebServer();
}

std::string WifiConfigurationAp::GetSsid()
{
    // Get MAC and use it to generate a unique SSID
    uint8_t mac[6];
#if CONFIG_IDF_TARGET_ESP32P4
    esp_wifi_get_mac(WIFI_IF_AP, mac);
#else
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP));
#endif
    char ssid[32];
    snprintf(ssid, sizeof(ssid), "%s-%02X%02X", ssid_prefix_.c_str(), mac[4], mac[5]);
    return std::string(ssid);
}

std::string WifiConfigurationAp::GetWebServerUrl()
{
    // http://192.168.4.1
    return "http://192.168.4.1";
}

void WifiConfigurationAp::StartAccessPoint()
{
    // Note: esp_netif_init() and esp_wifi_init() should be called once before calling this method
    // WiFi driver is initialized by WifiManager::Initialize() and kept alive
    
    // Create the default WiFi AP interface
    ap_netif_ = esp_netif_create_default_wifi_ap();

    // Set the router IP address to 192.168.4.1
    esp_netif_ip_info_t ip_info;
    IP4_ADDR(&ip_info.ip, 192, 168, 4, 1);
    IP4_ADDR(&ip_info.gw, 192, 168, 4, 1);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);
    esp_netif_dhcps_stop(ap_netif_);
    esp_netif_set_ip_info(ap_netif_, &ip_info);
    esp_netif_dhcps_start(ap_netif_);

    // Start the DNS server
    dns_server_ = std::make_unique<DnsServer>();
    dns_server_->Start(ip_info.gw);

    // Get the SSID
    std::string ssid = GetSsid();

    // Set the WiFi configuration
    wifi_config_t wifi_config = {};
    strcpy((char *)wifi_config.ap.ssid, ssid.c_str());
    wifi_config.ap.ssid_len = ssid.length();
    wifi_config.ap.max_connection = 4;
    wifi_config.ap.authmode = WIFI_AUTH_OPEN;

    // Start the WiFi Access Point
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_start());

#ifdef CONFIG_SOC_WIFI_SUPPORT_5G
    ESP_ERROR_CHECK(esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO));
#else
    ESP_ERROR_CHECK(esp_wifi_set_band_mode(WIFI_BAND_MODE_2G_ONLY));
#endif

    ESP_LOGI(TAG, "Access Point started with SSID %s", ssid.c_str());

    nvs_handle_t nvs;
    remember_bssid_ = false;
    esp_wifi_get_max_tx_power(&max_tx_power_);
    if (nvs_open("wifi", NVS_READONLY, &nvs) == ESP_OK) {
        int8_t power;
        if (nvs_get_i8(nvs, "max_tx_power", &power) == ESP_OK &&
            esp_wifi_set_max_tx_power(power) == ESP_OK) {
            max_tx_power_ = power;
        }
        uint8_t remember = 0;
        nvs_get_u8(nvs, "remember_bssid", &remember);
        remember_bssid_ = remember != 0;
        nvs_close(nvs);
    }
}

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
extern "C" bool aura_setup_host(httpd_req_t*);
extern "C" bool aura_allow_portal_write(httpd_req_t*);
extern "C" esp_err_t aura_ap_socket(httpd_handle_t,int);
extern "C" void aura_register_ap(httpd_handle_t);
#endif
void WifiConfigurationAp::StartWebServer()
{
    // Start the web server
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    // HTTPD retains the config pointer. Only one AP server exists at a time.
    static struct ifreq ap_interface{};
    if (!ap_netif_ || esp_netif_get_netif_impl_name(ap_netif_, ap_interface.ifr_name) != ESP_OK) {
        ESP_LOGE(TAG, "Settings listener unavailable without AP interface");
        return;
    }
    config.if_name = &ap_interface;
    config.open_fn = aura_ap_socket;
    config.stack_size = 7168;
#endif
    config.max_uri_handlers = 32;
    config.uri_match_fn = httpd_uri_match_wildcard;
    // 5G Network takes longer to connect
    config.recv_wait_timeout = 15;
    config.send_wait_timeout = 15;
    ESP_ERROR_CHECK(httpd_start(&server_, &config));

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    aura_register_ap(server_);
#endif
    // Register the index.html file
    httpd_uri_t index_html = {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        .uri = "/network",
#else
        .uri = "/",
#endif
        .method = HTTP_GET,
        .handler = [](httpd_req_t *req) -> esp_err_t {
            httpd_resp_set_hdr(req, "Connection", "close");
            httpd_resp_send(req, index_html_start, strlen(index_html_start));
            return ESP_OK;
        },
        .user_ctx = NULL
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &index_html));

    // Register the /saved/list URI
    httpd_uri_t saved_list = {
        .uri = "/saved/list",
        .method = HTTP_GET,
        .handler = [](httpd_req_t *req) -> esp_err_t {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_setup_host(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,"Invalid setup host");
#endif
            auto ssid_list = SsidManager::GetInstance().GetSsidList();
            auto* list = cJSON_CreateArray();
            for (const auto& item : ssid_list) cJSON_AddItemToArray(list,cJSON_CreateString(item.ssid.c_str()));
            char* encoded = cJSON_PrintUnformatted(list);
            cJSON_Delete(list);
            if (!encoded) return ESP_ERR_NO_MEM;
            httpd_resp_set_type(req,"application/json");
            httpd_resp_set_hdr(req,"Connection","close");
            httpd_resp_sendstr(req,encoded);
            cJSON_free(encoded);
            return ESP_OK;
        },
        .user_ctx = NULL
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &saved_list));

    // Register the /saved/set_default URI
    httpd_uri_t saved_set_default = {
        .uri = "/saved/set_default",
        #if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        .method = HTTP_POST,
#else
        .method = HTTP_GET,
#endif
        .handler = [](httpd_req_t *req) -> esp_err_t {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_allow_portal_write(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid provisioning request");
#endif

            std::string uri = req->uri;
            auto pos = uri.find("?index=");
            if (pos != std::string::npos) {
                int index = -1;
                sscanf(&req->uri[pos+7], "%d", &index);
                ESP_LOGI(TAG, "Set default item %d", index);
                SsidManager::GetInstance().SetDefaultSsid(index);
            }
            // send {}
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Connection", "close");
            httpd_resp_send(req, "{}", HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        },
        .user_ctx = NULL
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &saved_set_default));

    // Register the /saved/delete URI
    httpd_uri_t saved_delete = {
        .uri = "/saved/delete",
        #if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        .method = HTTP_POST,
#else
        .method = HTTP_GET,
#endif
        .handler = [](httpd_req_t *req) -> esp_err_t {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_allow_portal_write(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid provisioning request");
#endif

            std::string uri = req->uri;
            auto pos = uri.find("?index=");
            if (pos != std::string::npos) {
                int index = -1;
                sscanf(&req->uri[pos+7], "%d", &index);
                ESP_LOGI(TAG, "Delete saved list item %d", index);
                SsidManager::GetInstance().RemoveSsid(index);
            }
            // send {}
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Connection", "close");
            httpd_resp_send(req, "{}", HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        },
        .user_ctx = NULL
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &saved_delete));

    // Register the /scan URI
    httpd_uri_t scan = {
        .uri = "/scan",
        .method = HTTP_GET,
        .handler = [](httpd_req_t *req) -> esp_err_t {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_setup_host(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,"Invalid setup host");
#endif
            auto *this_ = static_cast<WifiConfigurationAp *>(req->user_ctx);
            std::lock_guard<std::mutex> lock(this_->mutex_);

            // Check if 5G is supported
            bool support_5g = false;
#ifdef CONFIG_SOC_WIFI_SUPPORT_5G
            support_5g = true;
#endif

            // Send the scan results as JSON
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Connection", "close");
            httpd_resp_sendstr_chunk(req, "{\"support_5g\":");
            httpd_resp_sendstr_chunk(req, support_5g ? "true" : "false");
            httpd_resp_sendstr_chunk(req, ",\"aps\":[");
            for (int i = 0; i < this_->ap_records_.size(); i++) {
                ESP_LOGI(TAG, "SSID: %s, RSSI: %d, Authmode: %d",
                    (char *)this_->ap_records_[i].ssid, this_->ap_records_[i].rssi, this_->ap_records_[i].authmode);
                auto* item=cJSON_CreateObject();
                cJSON_AddStringToObject(item,"ssid",reinterpret_cast<const char*>(this_->ap_records_[i].ssid));
                cJSON_AddNumberToObject(item,"rssi",this_->ap_records_[i].rssi);
                cJSON_AddNumberToObject(item,"authmode",this_->ap_records_[i].authmode);
                char* encoded=cJSON_PrintUnformatted(item);
                cJSON_Delete(item);
                if(!encoded) return ESP_ERR_NO_MEM;
                httpd_resp_sendstr_chunk(req,encoded);
                cJSON_free(encoded);
                if (i < this_->ap_records_.size() - 1) {
                    httpd_resp_sendstr_chunk(req, ",");
                }
            }
            httpd_resp_sendstr_chunk(req, "]}");
            httpd_resp_sendstr_chunk(req, NULL);
            return ESP_OK;
        },
        .user_ctx = this
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &scan));

    // Register the form submission
    httpd_uri_t form_submit = {
        .uri = "/submit",
        .method = HTTP_POST,
        .handler = [](httpd_req_t *req) -> esp_err_t {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_allow_portal_write(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid provisioning request");
#endif

            char *buf;
            size_t buf_len = req->content_len;
            if (buf_len > 1024) { // 限制最大请求体大小
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Payload too large");
                return ESP_FAIL;
            }

            buf = (char *)malloc(buf_len + 1);
            if (!buf) {
                httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to allocate memory");
                return ESP_FAIL;
            }

            size_t received = 0;
            int ret = 0;
            while (received < buf_len) {
                ret = httpd_req_recv(req, buf+received, buf_len-received);
                if (ret <= 0) break;
                received += ret;
            }
            if (ret <= 0) {
                free(buf);
                if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
                    httpd_resp_send_408(req);
                } else {
                    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to receive request");
                }
                return ESP_FAIL;
            }
            buf[received] = '\0';

            // 解析 JSON 数据
            cJSON *json = cJSON_Parse(buf);
            free(buf);
            if (!json) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
                return ESP_FAIL;
            }

            cJSON *ssid_item = cJSON_GetObjectItemCaseSensitive(json, "ssid");
            cJSON *password_item = cJSON_GetObjectItemCaseSensitive(json, "password");

            if (!cJSON_IsString(ssid_item) || (ssid_item->valuestring == NULL) || (!*ssid_item->valuestring || strlen(ssid_item->valuestring) >= 33)) {
                cJSON_Delete(json);
                httpd_resp_send(req, "{\"success\":false,\"error\":\"Invalid SSID\"}", HTTPD_RESP_USE_STRLEN);
                return ESP_OK;
            }

            std::string ssid_str = ssid_item->valuestring;
            if (password_item && (!cJSON_IsString(password_item) || strlen(password_item->valuestring)>64)) {
                cJSON_Delete(json);
                return httpd_resp_sendstr(req,"{\"success\":false,\"error\":\"Invalid Wi-Fi password length.\"}");
            }
            std::string password_str = "";
            if (cJSON_IsString(password_item) && (password_item->valuestring != NULL) && (strlen(password_item->valuestring) < 65)) {
                password_str = password_item->valuestring;
            }

            // 获取当前对象
            auto *this_ = static_cast<WifiConfigurationAp *>(req->user_ctx);
            if (this_->exit_pending_ || this_->stopping_) {
                cJSON_Delete(json);
                return httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"Already switching networks.\"}");
            }
            if (!this_->ConnectToWifi(ssid_str, password_str)) {
                cJSON_Delete(json);
                char reply[192];
                snprintf(reply,sizeof(reply),"{\"success\":false,\"error\":\"%s\"}",this_->failure_);
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                aura_provisioning_stage("Wi-Fi setup",this_->failure_);
#endif
                httpd_resp_sendstr(req,reply);
                return ESP_OK;
            }

            auto err = this_->Save(ssid_str, password_str);
            if (err != ESP_OK) {
                cJSON_Delete(json);
                ESP_LOGE(TAG,"Saving credentials failed: %s",esp_err_to_name(err));
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                aura_provisioning_stage("Wi-Fi setup","Could not save credentials. Try again.");
#endif
                return httpd_resp_sendstr(req,"{\"success\":false,\"error\":\"Could not save Wi-Fi credentials. Try again.\"}");
            }
            ESP_LOGI(TAG,"Credentials saved successfully");
            cJSON_Delete(json);
            // 设置成功响应
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Connection", "close");
            char reply[80];
            snprintf(reply,sizeof(reply),"{\"success\":true,\"ip\":\"%s\"}",this_->provisioned_ip_);
            auto sent = httpd_resp_sendstr(req,reply);
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            this_->exit_pending_ = true;
            aura_provisioning_stage("Wi-Fi Connected","Switching to your home network");
            // Success is device-owned even if the browser lost the AP during a channel change.
            vTaskDelay(pdMS_TO_TICKS(750));
            if (!this_->stopping_) {
                ESP_LOGI(TAG,"Provisioning exit scheduled");
                aura_return_to_station();
            }
#endif
            return sent;
        },
        .user_ctx = this
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &form_submit));

    // Register the done.html page
    httpd_uri_t done_html = {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        .uri = "/legacy-done.html",
#else
        .uri = "/done.html",
#endif
        .method = HTTP_GET,
        .handler = [](httpd_req_t *req) -> esp_err_t {
            httpd_resp_set_hdr(req, "Connection", "close");
            httpd_resp_send(req, done_html_start, strlen(done_html_start));
            return ESP_OK;
        },
        .user_ctx = NULL
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &done_html));

    // Register the exit endpoint - exits config mode without rebooting
    httpd_uri_t exit_config = {
        .uri = "/exit",
        .method = HTTP_POST,
        .handler = [](httpd_req_t *req) -> esp_err_t {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_allow_portal_write(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid provisioning request");
#endif

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            extern bool aura_return_to_station();
            if (!aura_return_to_station())
                return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Save a Wi-Fi network first");
            return httpd_resp_sendstr(req, "{\"success\":true}");
#else
            auto* this_ = static_cast<WifiConfigurationAp*>(req->user_ctx);
            
            // 设置响应头，防止浏览器缓存
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            httpd_resp_set_hdr(req, "Connection", "close");
            // 发送响应
            httpd_resp_send(req, "{\"success\":true}", HTTPD_RESP_USE_STRLEN);
            
            // 延迟调用回调，确保HTTP响应完全发送
            ESP_LOGI(TAG, "Exiting config mode...");
            xTaskCreate([](void *ctx) {
                // 等待200ms确保HTTP响应完全发送
                vTaskDelay(pdMS_TO_TICKS(200));
                
                auto* self = static_cast<WifiConfigurationAp*>(ctx);
                // 通知回调退出配网模式
                if (self->on_exit_requested_) {
                    self->on_exit_requested_();
                }
                vTaskDelete(NULL);
            }, "exit_config_task", 4096, this_, 5, NULL);
            
            return ESP_OK;
#endif
        },
        .user_ctx = this
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &exit_config));

    auto captive_portal_handler = [](httpd_req_t *req) -> esp_err_t {
        auto *this_ = static_cast<WifiConfigurationAp *>(req->user_ctx);
        std::string url = this_->GetWebServerUrl() + "/?lang=" + this_->language_ + "&_=" + std::to_string(esp_timer_get_time());
        // Set content type to prevent browser warnings
        httpd_resp_set_type(req, "text/html");
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", url.c_str());
        httpd_resp_set_hdr(req, "Connection", "close");
        httpd_resp_send(req, NULL, 0);
        return ESP_OK;
    };

    // Register all common captive portal detection endpoints
    const char* captive_portal_urls[] = {
        "/hotspot-detect.html",    // Apple
        "/generate_204*",           // Android
        "/mobile/status.php",      // Android
        "/check_network_status.txt", // Windows
        "/ncsi.txt",              // Windows
        "/fwlink/",               // Microsoft
        "/connectivity-check.html", // Firefox
        "/success.txt",           // Various
        "/portal.html",           // Various
        "/library/test/success.html" // Apple
    };

    for (const auto& url : captive_portal_urls) {
        httpd_uri_t redirect_uri = {
            .uri = url,
            .method = HTTP_GET,
            .handler = captive_portal_handler,
            .user_ctx = this
        };
        ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &redirect_uri));
    }

    const httpd_uri_t advanced_script = {
        .uri = "/advanced.js", .method = HTTP_GET,
        .handler = [](httpd_req_t* req) {
            httpd_resp_set_type(req, "application/javascript");
            return httpd_resp_sendstr(req, advanced_js_start);
        },
        .user_ctx = nullptr,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &advanced_script));
    const httpd_uri_t advanced_config = {
        .uri = "/advanced/config", .method = HTTP_GET,
        .handler = [](httpd_req_t* req) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_setup_host(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,"Invalid setup host");
#endif
            return static_cast<WifiConfigurationAp*>(req->user_ctx)->GetAdvancedConfig(req);
        },
        .user_ctx = this,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &advanced_config));
    const httpd_uri_t advanced_submit = {
        .uri = "/advanced/submit", .method = HTTP_POST,
        .handler = [](httpd_req_t* req) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura_allow_portal_write(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid provisioning request");
#endif

            return static_cast<WifiConfigurationAp*>(req->user_ctx)->SaveAdvancedConfig(req);
        },
        .user_ctx = this,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server_, &advanced_submit));

    ESP_LOGI(TAG, "Web server started");
}

bool WifiConfigurationAp::ConnectToWifi(const std::string &ssid, const std::string &password)
{
    if (ssid.empty()) {
        ESP_LOGE(TAG, "SSID cannot be empty");
        return false;
    }
    
    if (ssid.length() > 32) {  // WiFi SSID 最大长度
        ESP_LOGE(TAG, "SSID too long");
        return false;
    }

    if (password.length() > 64) {
        ESP_LOGE(TAG, "Password too long");
        return false;
    }
    
    is_connecting_ = false;
    last_connected_channel_ = 0;
    provisioned_ip_[0] = 0;
    failure_ = "Could not connect. Check the 2.4 GHz network and signal.";
    ESP_LOGI(TAG,"Provisioning started");
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    aura_provisioning_stage("Connecting to Wi-Fi","Authenticating with the router");
#endif
    esp_wifi_scan_stop();
    // Cycle only the station interface. STA_STOP and STA_START delimit attempts
    // on the IDF event loop. The browser's AP and its DHCP server stay alive.
    for (int attempt = 0; attempt < 2 && !stopping_; ++attempt) {
        xEventGroupClearBits(event_group_, STA_STARTED_BIT | STA_STOPPED_BIT);
        auto err = esp_wifi_set_mode(WIFI_MODE_AP);
        if (err == ESP_OK && !(xEventGroupWaitBits(event_group_,STA_STOPPED_BIT,pdTRUE,pdFALSE,
                                                    pdMS_TO_TICKS(2000)) & STA_STOPPED_BIT))
            err = ESP_ERR_TIMEOUT;
        // Restore APSTA even after a timeout so the next submission can recover.
        auto start_err = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (err == ESP_OK) err = start_err;
        if (err == ESP_OK && !(xEventGroupWaitBits(event_group_,STA_STARTED_BIT,pdTRUE,pdFALSE,
                                                    pdMS_TO_TICKS(2000)) & STA_STARTED_BIT))
            err = ESP_ERR_TIMEOUT;
        associated_ = false;
        disconnect_reason_ = 0;
        xEventGroupClearBits(event_group_, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
        wifi_config_t config{};
        memcpy(config.sta.ssid,ssid.data(),ssid.size());
        memcpy(config.sta.password,password.data(),password.size());
        config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        config.sta.failure_retry_cnt = 1;
        if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_STA,&config);
        is_connecting_ = err == ESP_OK && !stopping_;
        if (is_connecting_) err = esp_wifi_connect();
        EventBits_t bits = 0;
        if (err == ESP_OK && !stopping_)
            bits = xEventGroupWaitBits(event_group_,WIFI_CONNECTED_BIT|WIFI_FAIL_BIT,pdTRUE,pdFALSE,
                                       pdMS_TO_TICKS(20000));
        is_connecting_ = false;
        wifi_ap_record_t ap{};
        esp_netif_ip_info_t ip{};
        if (!stopping_ && (bits & WIFI_CONNECTED_BIT) && !(bits & WIFI_FAIL_BIT) &&
            associated_ && esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
            ssid == reinterpret_cast<const char*>(ap.ssid) &&
            esp_netif_get_ip_info(sta_netif_, &ip) == ESP_OK && ip.ip.addr) {
            esp_ip4addr_ntoa(&ip.ip,provisioned_ip_,sizeof(provisioned_ip_));
            last_connected_channel_ = ap.primary;
            ESP_LOGI(TAG,"Valid provisioning IP acquired: %s",provisioned_ip_);
            return true;
        }
        const int reason = disconnect_reason_;
        const bool dhcp_timeout = !bits && associated_;
        if (dhcp_timeout) failure_ = "Router associated but DHCP timed out. Check router DHCP and retry.";
        if (reason == WIFI_REASON_NO_AP_FOUND) failure_ = "Router unavailable. Check the 2.4 GHz network and signal.";
        const bool auth = reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                          reason == WIFI_REASON_HANDSHAKE_TIMEOUT;
        if (auth) failure_ = "Authentication failed. Check the Wi-Fi password.";
        ESP_LOGW(TAG,"Provisioning %s failed, attempt=%d reason=%d err=%s",
                 dhcp_timeout ? "DHCP" : "connection",attempt+1,reason,
                 esp_err_to_name(err == ESP_OK && !bits ? ESP_ERR_TIMEOUT : err));
        esp_wifi_disconnect();
        if (auth || stopping_) break;
        if (attempt == 0) vTaskDelay(pdMS_TO_TICKS(1500));
    }
    if (!stopping_) esp_timer_start_once(scan_timer_,1000000);
    return false;
}

esp_err_t WifiConfigurationAp::Save(const std::string &ssid, const std::string &password)
{
    uint8_t channel = last_connected_channel_;
    if (channel == 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& rec : ap_records_) {
            if (ssid == reinterpret_cast<const char*>(rec.ssid)) {
                channel = rec.primary;
                break;
            }
        }
    }
    ESP_LOGI(TAG, "Save SSID %s channel %u", ssid.c_str(), channel);
    return SsidManager::GetInstance().AddSsid(ssid, password, channel);
}

void WifiConfigurationAp::OnExitRequested(std::function<void()> callback)
{
    on_exit_requested_ = callback;
}

void WifiConfigurationAp::WifiEventHandler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data)
{
    WifiConfigurationAp* self = static_cast<WifiConfigurationAp*>(arg);
    if (event_id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t* event = (wifi_event_ap_staconnected_t*) event_data;
        ESP_LOGI(TAG, "Station " MACSTR " joined, AID=%d", MAC2STR(event->mac), event->aid);
    } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t* event = (wifi_event_ap_stadisconnected_t*) event_data;
        ESP_LOGI(TAG, "Station " MACSTR " left, AID=%d", MAC2STR(event->mac), event->aid);
    } else if (event_id == WIFI_EVENT_STA_STOP) {
        xEventGroupSetBits(self->event_group_,STA_STOPPED_BIT);
    } else if (event_id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(self->event_group_,STA_STARTED_BIT);
    } else if (event_id == WIFI_EVENT_STA_CONNECTED && self->is_connecting_) {
        self->associated_ = true;
        ESP_LOGI(TAG,"Wi-Fi association successful; awaiting DHCP");
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        aura_provisioning_stage("Obtaining IP address","Waiting for router DHCP");
#endif
    } else if (event_id == WIFI_EVENT_STA_DISCONNECTED && self->is_connecting_) {
        self->associated_ = false;
        self->disconnect_reason_ = static_cast<wifi_event_sta_disconnected_t*>(event_data)->reason;
        xEventGroupSetBits(self->event_group_, WIFI_FAIL_BIT);
    } else if (event_id == WIFI_EVENT_SCAN_DONE) {
        std::lock_guard<std::mutex> lock(self->mutex_);
        uint16_t ap_num = 0;
        esp_wifi_scan_get_ap_num(&ap_num);

        self->ap_records_.resize(ap_num);
        esp_wifi_scan_get_ap_records(&ap_num, self->ap_records_.data());

        // 扫描完成，等待10秒后再次扫描
        if (self->scan_timer_ && !self->stopping_) esp_timer_start_once(self->scan_timer_, 10 * 1000000);
    }
}

void WifiConfigurationAp::IpEventHandler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data)
{
    WifiConfigurationAp* self = static_cast<WifiConfigurationAp*>(arg);
    if (event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        if (!self->is_connecting_ || !self->associated_ || event->esp_netif != self->sta_netif_ || !event->ip_info.ip.addr) return;
        ESP_LOGI(TAG, "Got IP:" IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(self->event_group_, WIFI_CONNECTED_BIT);
    }
}

#if !CONFIG_IDF_TARGET_ESP32P4
void WifiConfigurationAp::StartSmartConfig()
{
    // 注册SmartConfig事件处理器
    ESP_ERROR_CHECK(esp_event_handler_instance_register(SC_EVENT, ESP_EVENT_ANY_ID,
                                                        &WifiConfigurationAp::SmartConfigEventHandler, this, &sc_event_instance_));

    // 初始化SmartConfig配置
    smartconfig_start_config_t cfg = SMARTCONFIG_START_CONFIG_DEFAULT();
    // cfg.esp_touch_v2_enable_crypt = true;
    // cfg.esp_touch_v2_key = "1234567890123456"; // 设置16字节加密密钥

    // 启动SmartConfig服务
    ESP_ERROR_CHECK(esp_smartconfig_start(&cfg));
    ESP_LOGI(TAG, "SmartConfig started");
}

void WifiConfigurationAp::SmartConfigEventHandler(void *arg, esp_event_base_t event_base,
                                                  int32_t event_id, void *event_data)
{
    WifiConfigurationAp *self = static_cast<WifiConfigurationAp *>(arg);

    if (event_base == SC_EVENT){
        switch (event_id){
        case SC_EVENT_SCAN_DONE:
            ESP_LOGI(TAG, "SmartConfig scan done");
            break;
        case SC_EVENT_FOUND_CHANNEL:
            ESP_LOGI(TAG, "Found SmartConfig channel");
            break;
        case SC_EVENT_GOT_SSID_PSWD:{
            ESP_LOGI(TAG, "Got SmartConfig credentials");
            smartconfig_event_got_ssid_pswd_t *evt = (smartconfig_event_got_ssid_pswd_t *)event_data;

            char ssid[33] = {0};
            char password[65] = {0};
            memcpy(ssid, evt->ssid, sizeof(evt->ssid));
            memcpy(password, evt->password, sizeof(evt->password));
            ESP_LOGI(TAG, "SmartConfig credentials received");
            // 尝试连接WiFi会失败，故不连接
            self->Save(ssid, password);
            // 延迟退出配网模式
            xTaskCreate([](void *ctx){
                ESP_LOGI(TAG, "Exiting config mode in 1 second");
                vTaskDelay(pdMS_TO_TICKS(1000));
                auto* self = static_cast<WifiConfigurationAp*>(ctx);
                if (self->on_exit_requested_) {
                    self->on_exit_requested_();
                }
                vTaskDelete(NULL);
            }, "exit_config_task", 4096, self, 5, NULL);
            break;
        }
        case SC_EVENT_SEND_ACK_DONE:
            ESP_LOGI(TAG, "SmartConfig ACK sent");
            esp_smartconfig_stop();
            break;
        }
    }
}
#endif // !CONFIG_IDF_TARGET_ESP32P4

void WifiConfigurationAp::Stop() {
    stopping_ = true;
    xEventGroupSetBits(event_group_,WIFI_FAIL_BIT);
#if !CONFIG_IDF_TARGET_ESP32P4
    // 停止SmartConfig服务
    if (sc_event_instance_) {
        esp_event_handler_instance_unregister(SC_EVENT, ESP_EVENT_ANY_ID, sc_event_instance_);
        sc_event_instance_ = nullptr;
    }
    esp_smartconfig_stop();
#endif

    // 停止Web服务器
    if (server_) {
        httpd_stop(server_);
        server_ = nullptr;
    }

    // 停止DNS服务器
    if (dns_server_) {
        dns_server_->Stop();
        dns_server_.reset();
    }

    // 注销事件处理器
    if (instance_any_id_) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id_);
        instance_any_id_ = nullptr;
    }
    if (instance_got_ip_) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, instance_got_ip_);
        instance_got_ip_ = nullptr;
    }

    // 停止定时器
    if (scan_timer_) {
        esp_timer_stop(scan_timer_);
        esp_timer_delete(scan_timer_);
        scan_timer_ = nullptr;
    }

    // 停止WiFi（但不 deinit，WiFi 驱动由 WifiManager 管理）
    esp_wifi_stop();
    
    // 销毁网络接口
    if (sta_netif_) {
        esp_netif_destroy_default_wifi(sta_netif_);
        sta_netif_ = nullptr;
    }
    if (ap_netif_) {
        esp_netif_destroy_default_wifi(ap_netif_);
        ap_netif_ = nullptr;
    }

    ESP_LOGI(TAG, "Wifi configuration AP stopped");
}
