#include "saver_settings.h"
#include "saver_store.h"
#include <atomic>
#include <cJSON.h>
#include <mutex>
#include <nvs.h>

namespace aura::saver {
namespace {
std::atomic<uint32_t> preferences{Settings{}.Encode()};
std::mutex save_mutex;
std::atomic<const char*> active_style{"ai"};
constexpr char kNamespace[] = "aura_saver", kOptions[] = "settings_v1";
int Number(const cJSON* obj) {
    return cJSON_IsNumber(obj) && obj->valuedouble == obj->valueint ? obj->valueint : -1;
}
}

void InitSettings(bool legacy) {
    nvs_handle_t handle;
    uint32_t value = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u32(handle, kOptions, &value);
        nvs_close(handle);
    }
    preferences.store(Settings::Decode(value, legacy).Encode());
}

Settings Current() { return Settings::Decode(preferences.load(), true); }

Style EffectiveStyle(Style style) {
    if ((style == Style::Image && !Has(Kind::Image)) || (style == Style::Video && !Has(Kind::Video)))
        return Style::Calendar;
    return style;
}

const char* Configure(const cJSON* json) {
    const auto field = [json](const char* key) { return cJSON_GetObjectItemCaseSensitive(json, key); };
    const auto *on = field("enabled"), *loop = field("loop");
    const int style = Number(field("style")), quality = Number(field("quality")),
        fps = Number(field("fps")), jpeg = Number(field("jpeg"));
    if (!cJSON_IsBool(on) || !cJSON_IsBool(loop) || style < 0 || style > 2 ||
        quality < 0 || quality > 2 || fps < 1 || fps > 10 || jpeg < 20 || jpeg > 90)
        return "Invalid Screen Saver settings";
    const Settings s{bool(cJSON_IsTrue(on)), bool(cJSON_IsTrue(loop)), static_cast<Style>(style),
                     uint8_t(quality), uint8_t(fps), uint8_t(jpeg)};
    const auto encoded = s.Encode();
    std::lock_guard lock(save_mutex);
    if (preferences.load() == encoded)
        return nullptr;
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK)
        return "Could not open Screen Saver settings";
    auto err = nvs_set_u32(handle, kOptions, encoded);
    if (err == ESP_OK)
        err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK)
        return "Could not save Screen Saver settings";
    preferences.store(encoded);
    return nullptr;
}

void SetActive(const char* active) { active_style.store(active); }

void Snapshot(cJSON* result) {
    auto* obj = cJSON_AddObjectToObject(result, "saver");
    if (!obj)
        return;
    const auto s = Current();
    cJSON_AddBoolToObject(obj, "enabled", s.enabled);
    cJSON_AddBoolToObject(obj, "loop", s.loop);
    cJSON_AddNumberToObject(obj, "style", unsigned(s.style));
    cJSON_AddNumberToObject(obj, "quality", s.quality);
    cJSON_AddNumberToObject(obj, "fps", s.fps);
    cJSON_AddNumberToObject(obj, "jpeg", s.jpeg);
    cJSON_AddStringToObject(obj, "active", active_style.load());
    cJSON_AddBoolToObject(obj, "storage", StorageAvailable());
    for (const auto kind : {Kind::Image, Kind::Video}) {
        const auto record = StoredInfo(kind);
        auto* slot = cJSON_AddObjectToObject(obj, kind == Kind::Video ? "video" : "image");
        if (!slot) continue;
        cJSON_AddNumberToObject(slot, "bytes", record.info.bytes);
        cJSON_AddNumberToObject(slot, "capacity", StorageAvailable() ? Capacity(kind) : 0);
        cJSON_AddNumberToObject(slot, "duration_ms", record.info.duration_ms);
        cJSON_AddNumberToObject(slot, "revision", record.revision);
    }
}
}  // namespace aura::saver
