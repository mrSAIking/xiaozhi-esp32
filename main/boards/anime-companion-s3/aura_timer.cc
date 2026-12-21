#include "aura_timer.h"

#include "application.h"
#include "display_intent.h"
#include "calendar_settings.h"
#include "saver_settings.h"
#include "rgb_wallpaper.h"
#include "aura_music.h"
#include "mcp_server.h"
#include <atomic>
#include <cJSON.h>
#include <esp_timer.h>
#include <mutex>
#include <nvs.h>

namespace aura::timer {
namespace {
constexpr char kNamespace[] = "aura_timer";
constexpr char kPreference[] = "options_v1";
constexpr uint32_t kPreferenceVersion = 0x100;
constexpr uint32_t kAnimating = 0x20;
constexpr uint32_t kDurationMask = 0x1f;
std::mutex mutex, preferences_mutex;
Controller timer;
std::atomic<uint32_t> preferences{kPreferenceVersion | kAnimating | kDefaultAlarm};

AudioService& Audio() { return Application::GetInstance().GetAudioService(); }

int AlarmDuration() { return preferences.load() & kDurationMask; }

bool Cancel() {
    std::lock_guard lock(mutex);
    if (!timer.Cancel(esp_timer_get_time()))
        return false;
    Audio().StopTimerChime();
    return true;
}

const char* StateName(Phase phase) {
    switch (phase) {
        case Phase::Running: return "running";
        case Phase::Completed: return "completed";
        case Phase::Cancelled: return "cancelled";
        default: return "inactive";
    }
}

const char* ViewName(View view) {
    switch (view) {
        case View::Calendar: return "calendar";
        case View::Timer: return "timer";
        case View::ScreenSaver: return "screensaver";
        case View::Image: return "image";
        default: return "ai";
    }
}

void FillStatus(cJSON* obj, Snapshot status) {
    cJSON_AddStringToObject(obj, "status", StateName(status.state));
    cJSON_AddBoolToObject(obj, "running", status.state == Phase::Running);
    cJSON_AddNumberToObject(obj, "duration_seconds", status.original);
    cJSON_AddNumberToObject(obj, "remaining_seconds", status.remaining);
    cJSON_AddStringToObject(obj, "display_mode", ViewName(status.view));
}

ToolResult Report() {
    auto* obj = cJSON_CreateObject();
    if (!obj)
        return std::unexpected("Timer status unavailable");
    cJSON_AddBoolToObject(obj, "success", true);
    FillStatus(obj, Status());
    return obj;
}

bool Save(int seconds, bool animation) {
    if (seconds < 1 || seconds > kMaxAlarm)
        return false;
    std::lock_guard lock(preferences_mutex);
    const uint32_t encoded = kPreferenceVersion | (animation ? kAnimating : 0) | unsigned(seconds);
    if (preferences.load() == encoded)
        return true;
    nvs_handle_t handle;
    auto err = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK)
        return false;
    err = nvs_set_u32(handle, kPreference, encoded);
    if (err == ESP_OK)
        err = nvs_commit(handle);
    nvs_close(handle);
    if (err == ESP_OK)
        preferences.store(encoded);
    return err == ESP_OK;
}

int Integer(const cJSON* value) {
    if (!cJSON_IsNumber(value) || value->valuedouble != value->valueint)
        return -1;
    return value->valueint;
}
}  // namespace

void Init() {
    nvs_handle_t handle;
    uint32_t word = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u32(handle, kPreference, &word);
        nvs_close(handle);
    }
    const unsigned seconds = word & kDurationMask;
    if ((word & ~(kAnimating | kDurationMask)) == kPreferenceVersion &&
        seconds >= 1 && seconds <= kMaxAlarm)
        preferences.store(word);
}

bool Start(int duration) {
    std::lock_guard lock(mutex);
    if (!timer.Start(duration, esp_timer_get_time()))
        return false;
    Audio().StopTimerChime();
    return true;
}

Snapshot Status() {
    std::lock_guard lock(mutex);
    return timer.Read(esp_timer_get_time());
}

bool Select(View view) {
    if (IsSaver(view) && !saver::Enabled())
        return false;
    if ((view == View::Image && !saver::wallpaper.Ready()) ||
        (view == View::Calendar && !calendar::Available()))
        return false;
    std::lock_guard lock(mutex);
    return timer.SetView(view, esp_timer_get_time());
}

void OnWake() {
    std::lock_guard lock(mutex);
    timer.Wake();
    Audio().StopTimerChime();
}

bool Dismiss() {
    if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle || music::active)
        return false;
    std::lock_guard lock(mutex);
    if (!timer.Dismiss(esp_timer_get_time()))
        return false;
    Audio().StopTimerChime();
    return true;
}

void PollAlarm(bool standby) {
    std::lock_guard lock(mutex);
    const auto now = esp_timer_get_time();
    if (timer.Read(now).state != Phase::Completed)
        return;
    auto& audio = Audio();
    if (!standby)
        audio.StopTimerChime();
    const bool ready = standby && audio.IsPlaybackIdle() && audio.SpeakerDrained();
    switch (timer.TryAlarm(now, ready, AlarmDuration())) {
        case Alarm::Chime: audio.QueueTimerChime(); break;
        case Alarm::Stop: audio.StopTimerChime(); break;
        default: break;
    }
}

bool Animate() { return (preferences.load() & kAnimating) != 0; }

void AddStatus(cJSON* response) {
    if (auto* obj = cJSON_AddObjectToObject(response, "timer")) {
        FillStatus(obj, Status());
        cJSON_AddNumberToObject(obj, "alarm_seconds", AlarmDuration());
        cJSON_AddBoolToObject(obj, "animate", Animate());
    }
}

const char* Command(const cJSON* input) {
    const auto* action = cJSON_GetObjectItemCaseSensitive(input, "action");
    if (!cJSON_IsString(action))
        return "Invalid timer action";
    const std::string_view name(action->valuestring);
    if (name == "timer_start") {
        if (!Start(Integer(cJSON_GetObjectItemCaseSensitive(input, "duration_seconds"))))
            return "Timer duration must be a whole number of seconds from 1 to 3600";
        Application::GetInstance().ShowAuraDisplayFromDashboard();
        return nullptr;
    }
    if (name == "timer_cancel") {
        Cancel();
        return nullptr;
    }
    if (name == "timer_preferences") {
        const auto* animated = cJSON_GetObjectItemCaseSensitive(input, "animate");
        int seconds = Integer(cJSON_GetObjectItemCaseSensitive(input, "alarm_seconds"));
        if (!cJSON_IsBool(animated) || seconds < 1 || seconds > kMaxAlarm)
            return "Alarm duration must be 1 to 30 seconds";
        return Save(seconds, cJSON_IsTrue(animated)) ? nullptr : "Could not save timer settings";
    }
    return "Unknown timer action";
}

void RegisterTools() {
    auto& mcp = McpServer::GetInstance();
    mcp.AddTool("self.timer.start",
        "Start or replace Aura's local countdown and show Timer Mode. Call for set a timer or "
        "start a countdown. Convert spoken hours and minutes to total seconds (half an hour is 1800). "
        "Call the tool before answering. Aura gives a short local confirmation and returns to standby.",
        PropertyList({Property("duration_seconds", kPropertyTypeInteger, 1, kMaxDuration)}),
        [](const PropertyList& props) -> ToolResult {
            auto& app = Application::GetInstance();
            if (!app.AuraDisplayActionAcknowledged(voice::DisplayAction::Timer)) {
                if (!Start(props["duration_seconds"].value<int>()))
                    return std::unexpected("Timer duration must be between 1 second and 1 hour");
                app.ConfirmAuraDisplayAction(voice::DisplayAction::Timer);
            }
            return Report();
        });
    mcp.AddTool("self.timer.cancel",
        "Cancel Aura's timer or stop its completion alarm and return to the character. "
        "Call when asked to stop or cancel the timer.",
        PropertyList{}, [](const PropertyList&) -> ToolResult {
            if (!Cancel())
                return std::unexpected("There is no active timer or completion alarm");
            return Report();
        });
    mcp.AddTool("self.timer.get_status",
        "Read the local countdown. Call for how much time is left and use the actual remaining seconds.",
        PropertyList{}, [](const PropertyList&) -> ToolResult { return Report(); });
    mcp.AddTool("self.display.set_mode",
        "Switch Aura's screen. Modes: ai (selected character or Orb), calendar (clock), "
        "screensaver (session selection), image (wallpaper), timer "
        "(existing countdown). Call this tool for requests to show or turn on the screen saver. "
        "Aura confirms the screen saver locally and returns to standby. The session selection stays in effect.",
        PropertyList({Property("mode", kPropertyTypeString).SetMaxLength(11)}),
        [](const PropertyList& props) -> ToolResult {
            const auto mode = props["mode"].value<std::string>();
            View view = View::Ai;
            if (mode == "calendar") view = View::Calendar;
            else if (mode == "screensaver") view = View::ScreenSaver;
            else if (mode == "image") view = View::Image;
            else if (mode == "timer") view = View::Timer;
            else if (mode != "ai")
                return std::unexpected("Choose ai, calendar, screensaver, image or timer");
            auto& app = Application::GetInstance();
            if (IsSaver(view) && app.AuraDisplayActionAcknowledged(voice::DisplayAction::Saver))
                return Report();
            if (!Select(view)) {
                if (IsSaver(view) && !saver::Enabled())
                    return std::unexpected("Screen Saver is disabled in the dashboard");
                if (view == View::Image)
                    return std::unexpected("Upload a valid Screen Saver image first");
                if (view == View::Calendar)
                    return std::unexpected("Calendar Showcase is unavailable");
                return std::unexpected("Start a countdown before opening Timer Mode");
            }
            if (IsSaver(view))
                app.ConfirmAuraDisplayAction(voice::DisplayAction::Saver);
            return Report();
        });
}
}  // namespace aura::timer
