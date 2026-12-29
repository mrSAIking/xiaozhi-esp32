#include "aura_timer.h"

#include "application.h"
#include "display_intent.h"
#include "saver_tool.h"
#include "calendar_settings.h"
#include "saver_settings.h"
#include "aura_music.h"
#include "mcp_server.h"
#include <cJSON.h>
#include <esp_timer.h>
#include <esp_log.h>
#include <mutex>

namespace aura::timer {
namespace {
std::mutex mutex;
Controller timer;

AudioService& Audio() { return Application::GetInstance().GetAudioService(); }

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

}  // namespace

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

void RegisterTools() {
    auto& mcp = McpServer::GetInstance();
    saver::RegisterDisplayTool(mcp, [](voice::DisplayAction action) -> ToolResult {
        using A=voice::DisplayAction;
        auto& app=Application::GetInstance();
        ESP_LOGI("AuraSaver","MCP display request action=%d",int(action));
        if (app.AuraConfirmationPending() || app.AuraDisplayActionAcknowledged(action))
            return std::unexpected("Request already handled for this turn. Do not repeat.");
        if (action==A::Show) {
            if (!Select(View::Timer)) return std::unexpected("Start a timer first");
            app.ConfirmAuraDisplayAction(action);
            return Report();
        }
        const auto state=app.GetDeviceState();
        if (state!=kDeviceStateListening && state!=kDeviceStateSpeaking)
            return std::unexpected("No active conversation. Ask again after waking Aura.");
        if (auto error=saver::Request(action,true)) return std::unexpected(error);
        app.ConfirmAuraDisplayAction(action);
        return std::string("Request accepted. Aura will switch after the local confirmation.");
    });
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

}
}  // namespace aura::timer
