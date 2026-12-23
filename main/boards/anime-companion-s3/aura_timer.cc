#include "aura_timer.h"

#include "application.h"
#include "display_intent.h"
#include "calendar_settings.h"
#include "saver_settings.h"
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

const char* StateName(Phase phase) {
    switch (phase) {
        case Phase::Paused: return "paused";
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

bool Cancel() {
    std::lock_guard lock(mutex);
    if (!timer.Cancel(esp_timer_get_time()))
        return false;
    Audio().StopTimerChime();
    return true;
}

bool Pause() {
    std::lock_guard lock(mutex);
    return timer.Pause(esp_timer_get_time());
}

bool Resume() {
    std::lock_guard lock(mutex);
    return timer.Resume(esp_timer_get_time());
}

// Called under the timer lock. A queue-drained event can precede the last
// DMA samples. LVGL rechecks the same token on its existing 10 ms tick.
static void FinishDrainedAlarm() {
    const auto token = timer.AlarmToken();
    if (token && Audio().TimerChimeDrained(token))
        timer.CompleteAlarm(token);
}

Snapshot Status() {
    std::lock_guard lock(mutex);
    FinishDrainedAlarm();
    return timer.Read(esp_timer_get_time());
}

bool Select(View view) {
    if (view == View::Calendar && (!saver::Enabled() || !calendar::Available()))
        return false;
    std::lock_guard lock(mutex);
    return timer.SetView(view, esp_timer_get_time());
}

void OnWake() {
    std::lock_guard lock(mutex);
    timer.Wake();
    Audio().StopTimerChime();
}

bool CancelRunning() {
    std::lock_guard lock(mutex);
    const auto now = esp_timer_get_time();
    const auto phase = timer.Read(now).state;
    if (phase != Phase::Running && phase != Phase::Completed) return false;
    timer.Wake();
    Audio().StopTimerChime();
    return true;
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
    if (timer.AlarmToken()) {
        if (!standby) audio.StopTimerChime();
        FinishDrainedAlarm();
        return;
    }
    const bool ready = standby && audio.IsPlaybackIdle() && audio.SpeakerDrained();
    timer.TryAlarm(now, ready, [&audio] { return audio.QueueTimerChime(); });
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
            return "Choose 1 to 60 whole minutes";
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
        "start a countdown. Ask how many minutes if missing. Accept 1 to 60 whole minutes only. "
        "Explain the one hour maximum if exceeded. Never round. Convert to seconds (half an hour is 1800). "
        "Call the tool before answering. Aura gives a short local confirmation and returns to standby.",
        PropertyList({Property("duration_seconds", kPropertyTypeInteger, 60, kMaxDuration)}),
        [](const PropertyList& props) -> ToolResult {
            auto& app = Application::GetInstance();
            if (app.AuraDisplayActionAcknowledged(voice::DisplayAction::Limit) ||
                app.AuraDisplayActionAcknowledged(voice::DisplayAction::Invalid) ||
                app.AuraDisplayActionAcknowledged(voice::DisplayAction::Ask))
                return std::unexpected("Ask for a duration of 1 to 60 whole minutes");
            if (!app.AuraDisplayActionAcknowledged(voice::DisplayAction::Timer)) {
                if (!Start(props["duration_seconds"].value<int>()))
                    return std::unexpected("Timer duration must be 1 to 60 whole minutes");
                app.ConfirmAuraDisplayAction(voice::DisplayAction::Timer);
            }
            return Report();
        });
    const auto control = [&mcp](const char* name, const char* description,
                                voice::DisplayAction action, bool (*apply)()) {
        mcp.AddTool(name, description, PropertyList{}, [action, apply](const PropertyList&) -> ToolResult {
            auto& app = Application::GetInstance();
            if (!app.AuraDisplayActionAcknowledged(action)) {
                if (!apply()) return std::unexpected("Timer is not in the required state");
                app.ConfirmAuraDisplayAction(action);
            }
            return Report();
        });
    };
    control("self.timer.pause", "Pause the running countdown.", voice::DisplayAction::Pause, Pause);
    control("self.timer.resume", "Resume a paused timer.", voice::DisplayAction::Resume, Resume);
    control("self.timer.cancel", "Stop the timer or its alarm.", voice::DisplayAction::Cancel, Cancel);
    mcp.AddTool("self.timer.get_status",
        "Read the local countdown. Call for how much time is left and use the actual remaining seconds.",
        PropertyList{}, [](const PropertyList&) -> ToolResult { return Report(); });
    mcp.AddTool("self.display.set_mode",
        "Switch Aura's screen. Modes: ai (selected character or Orb), calendar (clock), "
        "screensaver (Calendar Showcase), timer (existing countdown). "
        "Call this tool for requests to show or turn on the screen saver. "
        "Aura confirms Calendar Showcase locally and returns to standby.",
        PropertyList({Property("mode", kPropertyTypeString).SetMaxLength(11)}),
        [](const PropertyList& props) -> ToolResult {
            const auto mode = props["mode"].value<std::string>();
            View view = View::Ai;
            if (mode == "calendar" || mode == "screensaver") view = View::Calendar;
            else if (mode == "timer") view = View::Timer;
            else if (mode != "ai")
                return std::unexpected("Choose ai, calendar, screensaver or timer");
            auto& app = Application::GetInstance();
            if (view == View::Calendar && app.AuraDisplayActionAcknowledged(voice::DisplayAction::Saver))
                return Report();
            if (!Select(view)) {
                if (view == View::Calendar && !saver::Enabled())
                    return std::unexpected("Screen Saver is disabled in the dashboard");
                if (view == View::Calendar)
                    return std::unexpected("Calendar Showcase is unavailable");
                return std::unexpected("Start a countdown before opening Timer Mode");
            }
            if (view == View::Calendar)
                app.ConfirmAuraDisplayAction(voice::DisplayAction::Saver);
            else if (view == View::Timer)
                app.ConfirmAuraDisplayAction(voice::DisplayAction::Show);
            return Report();
        });
}
}  // namespace aura::timer
