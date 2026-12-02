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
std::mutex mu;
bool settings = false;
char code[17]{};
}
void RemoveObsoleteSettings() {
    nvs_handle_t h;
    if (nvs_open("aura_hotspot", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_erase_key(h, "v1") == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
}
void SettingsMode(bool on) {
    std::lock_guard lock(mu);
    if (on == settings) return;
    settings = on;
    if (on) snprintf(code, sizeof(code), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    else memset(code, 0, sizeof(code));
}
bool InSettings() { std::lock_guard lock(mu); return settings; }
std::string LocalInstructions() { std::lock_guard lock(mu); return code; }
bool RecoveryAuth(const std::string& s){std::lock_guard lock(mu);return settings && s.size()==16 && s==code;}
void Status(cJSON* state) {
    auto* ap = cJSON_AddObjectToObject(state, "hotspot");
    wifi_sta_list_t clients{};
    const bool active = InSettings() && esp_wifi_ap_get_sta_list(&clients) == ESP_OK;
    cJSON_AddBoolToObject(ap, "active", active);
    cJSON_AddNumberToObject(ap, "connected", clients.num);
}
}
