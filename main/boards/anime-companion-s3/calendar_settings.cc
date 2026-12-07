#include "calendar_settings.h"

#include <atomic>
#include <cJSON.h>
#include <esp_log.h>
#include <mutex>
#include <nvs.h>

namespace aura::calendar {
namespace {
constexpr char kNamespace[] = "aura_calendar";
constexpr char kKey[] = "settings_v1";
constexpr uint32_t kSettings = 0x1f, kSelected = 0x100, kFailed = 0x200;
std::atomic<uint32_t> state{Settings{}.Encode()};
std::mutex save_mutex;

esp_err_t Save(uint32_t value) {
    nvs_handle_t handle;
    auto err = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK)
        return err;
    err = nvs_set_u32(handle, kKey, value);
    if (err == ESP_OK)
        err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}
}  // namespace

void Restore() {
    nvs_handle_t handle;
    uint32_t value = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u32(handle, kKey, &value);
        nvs_close(handle);
    }
    state.store(Settings::Decode(value).Encode());
}

Settings Current() { return Settings::Decode(state.load() & kSettings); }

bool Available() {
    const auto value = state.load();
    return !(value & kFailed) && Settings::Decode(value & kSettings).enabled;
}

bool Selected() {
    const auto value = state.load();
    return (value & (kSelected | kFailed)) == kSelected &&
           Settings::Decode(value & kSettings).enabled;
}

void Select() {
    auto value = state.load();
    while (!(value & kFailed) && Settings::Decode(value & kSettings).enabled) {
        if (state.compare_exchange_weak(value, value | kSelected))
            return;
    }
}

void Leave() { state.fetch_and(~kSelected); }
void Failed() { state.fetch_or(kFailed); }

const char* Configure(const cJSON* input) {
    auto enabled = cJSON_GetObjectItemCaseSensitive(input, "enabled");
    auto sync = cJSON_GetObjectItemCaseSensitive(input, "sync");
    auto night = cJSON_GetObjectItemCaseSensitive(input, "night");
    auto h24 = cJSON_GetObjectItemCaseSensitive(input, "h24");
    if (!cJSON_IsBool(enabled) || !cJSON_IsBool(sync) || !cJSON_IsBool(night) || !cJSON_IsBool(h24))
        return "Invalid Calendar Showcase settings";
    const Settings next{bool(cJSON_IsTrue(enabled)), bool(cJSON_IsTrue(sync)),
                        bool(cJSON_IsTrue(night)), bool(cJSON_IsTrue(h24))};
    const auto encoded = next.Encode();
    std::lock_guard lock(save_mutex);
    auto value = state.load();
    if ((value & kSettings) != encoded) {
        auto err = Save(encoded);
        if (err != ESP_OK) {
            ESP_LOGW("AuraCalendar", "NVS write failed: %s", esp_err_to_name(err));
            return "Could not save Calendar Showcase settings";
        }
    }
    do {
        const auto selected = next.enabled && !(value & kFailed) ? value & kSelected : 0u;
        if (state.compare_exchange_weak(value, encoded | selected))
            break;
    } while (true);
    return nullptr;
}

void Snapshot(cJSON* state_json) {
    const auto settings = Current();
    auto* json = cJSON_AddObjectToObject(state_json, "calendar");
    if (!json)
        return;
    cJSON_AddBoolToObject(json, "enabled", settings.enabled);
    cJSON_AddBoolToObject(json, "sync", settings.sync);
    cJSON_AddBoolToObject(json, "night", settings.night);
    cJSON_AddBoolToObject(json, "h24", settings.h24);
    cJSON_AddBoolToObject(json, "showing", Selected());
}
}  // namespace aura::calendar
