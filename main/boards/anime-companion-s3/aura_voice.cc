#include "aura_voice.h"
#include "application.h"
#include "settings.h"
#if CONFIG_AURA_HEY_AURA_WAKE_WORD
#include "micro_wake.h"
#include "micro_wake_score.h"
#endif
#include <atomic>
#include <mutex>

namespace voice {
namespace {
constexpr int defaults = 1 | 4 | 8;
#if CONFIG_AURA_HEY_AURA_WAKE_WORD
constexpr auto kSettingsKey = "tflite_v1";
#else
constexpr auto kSettingsKey = "wakenet_v1";
#endif
std::atomic<int>& controls() {
#if CONFIG_AURA_HEY_AURA_WAKE_WORD
    // Preserve the shared behavior toggles. Keep the stable WakeNet threshold
    // and prior settings intact for rollback.
    static const int previous_flags = Settings("aura_voice").GetInt("wakenet_v1", defaults) & 0xff;
    static std::atomic<int> value{Settings("aura_voice").GetInt(kSettingsKey, previous_flags)};
#else
    static std::atomic<int> value{Settings("aura_voice").GetInt(kSettingsKey, defaults)};
#endif
    return value;
}
}
bool Wake() { return controls().load() & 1; }
unsigned NativeThreshold() {
    const auto saved = static_cast<unsigned>(controls().load()) >> 8;
#if CONFIG_AURA_HEY_AURA_WAKE_WORD
    return saved ? saved : micro_wake::kDefaultThreshold;
#else
    return saved;
#endif
}
bool SingleTurn() { return controls().load() & 2; }
bool MusicCommands() { return controls().load() & 4; }
bool Acknowledge() { return controls().load() & 8; }

void Snapshot(cJSON* state) {
    auto* v = cJSON_AddObjectToObject(state, "voice");
    cJSON_AddStringToObject(v, "phrase", WakePhrase());
#if CONFIG_AURA_HEY_AURA_WAKE_WORD
    cJSON_AddStringToObject(v, "engine", "Experimental microWakeWord");
    cJSON_AddStringToObject(v, "engine_status", micro_wake::Status());
#else
    cJSON_AddStringToObject(v, "engine", "Official WakeNet9");
#endif
    cJSON_AddNumberToObject(v, "native_threshold", NativeThreshold());
    cJSON_AddBoolToObject(v, "wake", Wake());
    cJSON_AddBoolToObject(v, "single", SingleTurn());
    cJSON_AddBoolToObject(v, "interrupt", MusicCommands());
    cJSON_AddBoolToObject(v, "ack", Acknowledge());
}
const char* Configure(const cJSON* request) {
    int value = defaults;
    if (!cJSON_IsTrue(cJSON_GetObjectItem(request, "defaults"))) {
        const auto* wake = cJSON_GetObjectItem(request, "wake");
        const auto* single = cJSON_GetObjectItem(request, "single");
        const auto* interrupt = cJSON_GetObjectItem(request, "interrupt");
        const auto* ack = cJSON_GetObjectItem(request, "ack");
        if (!cJSON_IsBool(wake) || !cJSON_IsBool(single) || !cJSON_IsBool(interrupt) || !cJSON_IsBool(ack))
            return "Invalid voice settings";
        const auto* threshold = cJSON_GetObjectItem(request, "native_threshold");
        if (!cJSON_IsNumber(threshold) || threshold->valuedouble != threshold->valueint ||
            (threshold->valueint != 0 && (threshold->valueint < 4000 || threshold->valueint > 9999)))
            return "Use the model default or a threshold from 0.4 to 0.9999";
        value = (threshold->valueint << 8) | (cJSON_IsTrue(wake) ? 1 : 0) | (cJSON_IsTrue(single) ? 2 : 0) |
                (cJSON_IsTrue(interrupt) ? 4 : 0) | (cJSON_IsTrue(ack) ? 8 : 0);
    }
    static std::mutex save_mutex;
    std::lock_guard lock(save_mutex);
    nvs_handle_t h;
    if (nvs_open("aura_voice", NVS_READWRITE, &h) != ESP_OK) return "Cannot open voice settings";
    auto err = nvs_set_i32(h, kSettingsKey, value);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) return "Cannot save voice settings";
    controls() = value;
    Application::GetInstance().Schedule([] {
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() == kDeviceStateIdle) app.GetAudioService().EnableWakeWordDetection(true);
    });
    return nullptr;
}
}
