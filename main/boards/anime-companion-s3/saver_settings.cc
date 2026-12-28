#include "saver_settings.h"

#include <atomic>
#include <cJSON.h>
#include <mutex>
#include <nvs.h>
#include "application.h"
#include "display_intent.h"
#include "aura_timer.h"
#include "calendar_settings.h"
#include "aura_music.h"
#include "aura_voice.h"
#include "strip_flash.h"
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

namespace aura::saver {
namespace {
std::atomic<uint32_t> preferences{RestorePreference(0, true)};
std::mutex save_mutex;
constexpr char kSelection[] = "selection_v3";
std::atomic<bool> custom{false};
std::atomic<const char*> active_view{"ai"};
constexpr char kNamespace[] = "aura_saver", kOptions[] = "settings_v1";
}

void InitSettings(bool legacy_calendar) {
    nvs_handle_t handle;
    uint32_t value = 0;
    custom = false;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) == ESP_OK) {
        if (nvs_get_u32(handle, kOptions, &value)!=ESP_OK) value=0;
        uint8_t choice=0;
        custom = nvs_get_u8(handle,kSelection,&choice)==ESP_OK && choice==1;
        nvs_close(handle);
    }
    preferences.store(RestorePreference(value, legacy_calendar));
}

bool Custom() { return custom.load(); }

bool Enabled() { return (preferences.load() & 1u) != 0; }

const char* Configure(const cJSON* json) {
    const auto* enabled = cJSON_GetObjectItemCaseSensitive(json, "enabled");
    if (!cJSON_IsBool(enabled))
        return "Invalid Screen Saver settings";
    const auto* selection=cJSON_GetObjectItemCaseSensitive(json,"custom");
    if (selection && !cJSON_IsBool(selection)) return "Invalid screen saver selection";
    std::unique_lock lock(save_mutex, std::try_to_lock);
    if (!lock || strip_probe::storage_busy || strip_probe::reserved)
        return "Display or storage change pending";
    const bool image=selection ? cJSON_IsTrue(selection) : Custom();
    const auto previous = preferences.load();
    const auto next = (previous & ~1u) | unsigned(cJSON_IsTrue(enabled));
    if (next == previous && image == Custom())
        return nullptr;
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK)
        return "Could not open Screen Saver settings";
    esp_err_t err = ESP_OK;
    if (next != previous) err = nvs_set_u32(handle, kOptions, next);
    if (err==ESP_OK && image!=Custom()) err=nvs_set_u8(handle,kSelection,image ? 1 : 0);
    if (err == ESP_OK)
        err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK)
        return "Could not save Screen Saver settings";
    preferences.store(next);
    custom=image;
    return nullptr;
}

namespace probe = aura::strip_probe;
using Action = voice::DisplayAction;
namespace {
std::atomic<const char*> availability{"unknown"};
std::atomic<Action> pending{Action::None};
std::atomic<bool> ready{false};
int64_t expires = 0;

const char* ValidateImage() {
    namespace f = aura::strip_flash;
    auto* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "assets");
    if (!part || !f::ValidLayout(part->address,part->size,part->encrypted))
        return "Unexpected image storage layout";
    auto* buf = static_cast<uint8_t*>(heap_caps_malloc(f::Sector, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!buf) return "Insufficient internal memory for image verification";
    f::Reader reader;
    f::Result result;
    do {
        result = reader.Verify(buf, [&](uint32_t offset, uint32_t size) {
            return probe::reserved && !music::active && size <= f::Sector && f::Allowed(offset,size) &&
                   esp_partition_read(part,offset,buf,size)==ESP_OK;
        });
    } while (result==f::Result::Checking);
    heap_caps_free(buf);
    if (result==f::Result::Io) {
        Availability("unknown");
        return "Image read interrupted or failed";
    }
    Availability(reader.verified ? "verified" : "unavailable");
    return reader.verified ? nullptr : "No valid stored image. Upload a static or animated AURA BIN first.";
}
}

void Availability(const char* state) { availability = state; }
void CancelPending() {
    probe::reserved = false;
    ready = false;
    pending = Action::None;
}

const char* Request(Action target, bool confirm) {
    std::unique_lock lock(save_mutex, std::try_to_lock);
    if (!lock || probe::storage_busy) return "Image storage is busy";
    if (!voice::IsScreen(target)) return "Unknown screen";
    if (target==Action::Saver) target=Custom() ? Action::Image : Action::Calendar;
    if (target!=Action::Home && !Enabled()) return "Screen Saver is disabled";
    auto& app = Application::GetInstance();
    auto state = app.GetDeviceState();
    if (confirm ? (state!=kDeviceStateListening && state!=kDeviceStateSpeaking)
                : (state!=kDeviceStateIdle || app.IsListeningStartPending()))
        return "Display busy. Wait for standby.";
    if (music::active || music::speaker_claimed || timer::Status().state==timer::Phase::Completed)
        return "Music or timer alarm has priority";
    if (target==Action::Home) {
        CancelPending();
        probe::Cancel();
        probe::issue = nullptr;
        timer::Select(timer::View::Ai);
        return nullptr;
    }
    if (!confirm) {
        auto& audio=app.GetAudioService();
        if (audio.IsAudioProcessorRunning() || !audio.IsPlaybackIdle() || !audio.SpeakerDrained())
            return "Wait for audio standby";
    }
    if (target==Action::Calendar && !calendar::Available()) return "Calendar is unavailable";
    if (target==Action::Image && probe::requested && probe::stored)
        return "Custom Image already active or rendering";
    if (target==Action::Calendar && (probe::owned || probe::requested)) {
        if (!timer::Select(timer::View::Calendar)) return "Calendar is unavailable";
        probe::Cancel();
        return nullptr;
    }
    probe::StorageLease lease;
    if (!lease.acquired) return "Another display or storage request is in progress";
    ready = false;
    pending = target;
    probe::reserved = true;
    probe::issue = nullptr;
    if (target==Action::Image) {
        if (auto error=ValidateImage()) {
            CancelPending();
            probe::issue=error;
            return error;
        }
    }
    if (!probe::reserved || app.GetDeviceState()!=state || music::active ||
        timer::Status().state==timer::Phase::Completed) {
        CancelPending();
        return "Display request interrupted";
    }
    expires = esp_timer_get_time()+12000000;
    ready = !confirm;
    return nullptr;
}

void Finish(bool drained) {
    if (!drained) CancelPending();
    else if (probe::reserved) ready=true;
}

// Called on the LVGL owner. A confirmation never competes with the image for
// the screen. The strip path may start only after the character is active.
void Pump(bool character_active) {
    if (!probe::reserved) return;
    std::unique_lock lock(save_mutex, std::try_to_lock);
    if (!lock || !probe::reserved) return;
    auto& app=Application::GetInstance();
    const auto t=timer::Status();
    if (!Enabled() || music::active || music::speaker_claimed || t.state==timer::Phase::Completed ||
        esp_timer_get_time()>=expires) {
        probe::issue="Display request interrupted or timed out";
        CancelPending();
        return;
    }
    if (!ready || app.GetDeviceState()!=kDeviceStateIdle || app.IsListeningStartPending() ||
        (voice::Wake() && !app.GetAudioService().IsWakeWordRunning())) return;
    if (pending==Action::Image && !character_active) {
        if (t.view!=timer::View::Ai) timer::Select(timer::View::Ai);
        return;
    }
    if (pending==Action::Calendar && probe::reserved.exchange(false)) {
        if (!timer::Select(timer::View::Calendar)) probe::issue="Calendar unavailable";
    } else if (pending==Action::Image && probe::reserved) {
        timer::Select(timer::View::Ai);
        probe::stored=true;
        probe::rows=0;
        probe::requested=true;
        if (!probe::reserved.exchange(false)) probe::requested=false;
    }
    CancelPending();
}

void SetActive(const char* active) { active_view.store(active); }

void Snapshot(cJSON* result) {
    if (auto* saver = cJSON_AddObjectToObject(result, "saver")) {
        cJSON_AddBoolToObject(saver, "enabled", Enabled());
        cJSON_AddStringToObject(saver, "selection", Custom() ? "image" : "calendar");
        cJSON_AddStringToObject(saver, "availability", availability.load());
        cJSON_AddBoolToObject(saver,"pending",probe::reserved.load());
        cJSON_AddBoolToObject(saver,"busy",probe::storage_busy.load());
        cJSON_AddBoolToObject(saver,"rendering",probe::requested && probe::rows<probe::Height);
        if (auto* issue=probe::issue.load()) cJSON_AddStringToObject(saver,"error",issue);
        cJSON_AddStringToObject(saver, "active", active_view.load());
    }
}
}  // namespace aura::saver
