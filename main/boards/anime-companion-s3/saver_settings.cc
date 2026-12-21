#include "saver_settings.h"
#include "rgb_wallpaper.h"

#include <atomic>
#include <cJSON.h>
#include <mutex>
#include <nvs.h>

namespace aura::saver {
namespace {
std::atomic<uint32_t> preferences{RestorePreference(0, true)};
std::mutex save_mutex;
std::atomic<const char*> active_view{"ai"};
constexpr char kNamespace[] = "aura_saver", kOptions[] = "settings_v1";
}

void InitSettings(bool legacy_calendar) {
    nvs_handle_t handle;
    uint32_t value = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u32(handle, kOptions, &value);
        nvs_close(handle);
    }
    preferences.store(RestorePreference(value, legacy_calendar));
}

bool Enabled() { return (preferences.load() & 1u) != 0; }

const char* Configure(const cJSON* json) {
    const auto* enabled = cJSON_GetObjectItemCaseSensitive(json, "enabled");
    if (!cJSON_IsBool(enabled))
        return "Invalid Screen Saver settings";
    std::lock_guard lock(save_mutex);
    const auto previous = preferences.load();
    const auto next = (previous & ~1u) | unsigned(cJSON_IsTrue(enabled));
    if (next == previous)
        return nullptr;
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK)
        return "Could not open Screen Saver settings";
    auto err = nvs_set_u32(handle, kOptions, next);
    if (err == ESP_OK)
        err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK)
        return "Could not save Screen Saver settings";
    preferences.store(next);
    return nullptr;
}

void SetActive(const char* active) { active_view.store(active); }

void Snapshot(cJSON* result) {
    if (auto* saver = cJSON_AddObjectToObject(result, "saver")) {
        cJSON_AddBoolToObject(saver, "enabled", Enabled());
        cJSON_AddBoolToObject(saver, "image", wallpaper.Ready());
        cJSON_AddNumberToObject(saver, "style", ImageSelected() ? 2 : 0);
        cJSON_AddStringToObject(saver, "active", active_view.load());
    }
}
}  // namespace aura::saver
