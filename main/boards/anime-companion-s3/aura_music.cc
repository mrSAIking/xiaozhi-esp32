#include "aura_music.h"
#include <ctime>
#include <mutex>
#include "application.h"
#include "aura_service.h"
#include "mcp_server.h"
#include "music_catalog.h"
#include "music_stream.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_timer.h"
namespace music {
std::atomic<bool> active{false}, speaker_claimed{false};
namespace {
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
std::mutex mu;
bool enabled = false, refresh = false, fetching = false, worker_running = false, network = false;
int64_t refresh_due = 0;
unsigned failures = 0;
std::atomic<bool> cancel{false}, cancel_manifest{false};
uint32_t generation = 0, catalog_revision = 0, play_id = 0;
std::string url, library = "Unconfigured", state = "Idle", error;
std::vector<Song> songs;
Song selected;
bool pending = false, follow_up = false;
time_t synced = 0;
unsigned position = 0;
AudioService& audio() { return Application::GetInstance().GetAudioService(); }
void update(const char* value) {
    std::lock_guard lock(mu);
    if (active && !cancel)
        state = value;
}
void stopLocked() {
    follow_up = false;
    if (active) {
        cancel = true;
        state = "Stopping";
        active = false;
        position = speaker_claimed ? audio().MusicTimeMs() : 0;
        speaker_claimed = false;
        audio().OwnMusicOutput(false);
    }
}
void run(void*);
bool kickLocked() {
    if (worker_running)
        return true;
    worker_running = xTaskCreate(run, "aura-music", 24576, nullptr, 2, nullptr) == pdPASS;
    return worker_running;
}
void retryLocked(const char* reason) {
    constexpr int kRetrySeconds[] = {5, 15, 45};
    library = reason;
    refresh = failures < std::size(kRetrySeconds);
    ESP_LOGW("AuraMusic", "Catalog attempt failed: %s; retry %s", reason,
             refresh ? "scheduled" : "limit reached");
    if (refresh)
        refresh_due = esp_timer_get_time() + 1000000LL * kRetrySeconds[failures++];
}
bool startRefreshLocked() {
    if (!enabled || !network || !refresh || esp_timer_get_time() < refresh_due)
        return true;
    if (kickLocked())
        return true;
    retryLocked("Music task allocation failed");
    return false;
}
void queueRefreshLocked() {
    refresh = enabled && network;
    refresh_due = 0;
    if (refresh) {
        failures = 0;
        library = "Refresh queued";
    }
}
const char* configure(bool on, const std::string& path) {
    if ((on || !path.empty()) && (root(path).empty() || !path.ends_with(".json")))
        return "Use a raw.githubusercontent.com JSON manifest URL";
    std::lock_guard lock(mu);
    if (enabled == on && url == path)
        return nullptr;  // Re-saving the same source must not discard its verified songs.
    nvs_handle_t h;
    if (nvs_open("aura_music", NVS_READWRITE, &h) != ESP_OK)
        return "Cannot open music settings";
    std::string record = (on ? "1" : "0") + path;
    auto e = nvs_set_str(h, "library", record.c_str());
    if (e == ESP_OK)
        e = nvs_commit(h);
    nvs_close(h);
    if (e != ESP_OK)
        return "Cannot save music settings";
    stopLocked();
    ++generation;
    ++catalog_revision;
    enabled = on;
    url = path;
    failures = 0;
    songs.clear();
    synced = 0;
    cancel_manifest = true;
    library = on ? "Awaiting home Wi-Fi" : "Disabled";
    queueRefreshLocked();
    startRefreshLocked();  // The NVS write succeeded even if the worker needs to retry.
    return nullptr;
}
const char* play(const std::string& name) {
    std::lock_guard lock(mu);
    if (!enabled || url.empty() || !network)
        return "Music unavailable";
    auto device = Application::GetInstance().GetDeviceState();
    if (device != kDeviceStateIdle && device != kDeviceStateSpeaking &&
        device != kDeviceStateListening && device != kDeviceStateNotifying)
        return "Complete device setup before playback";
    if (active || state == "Stopping" || pending)
        return "Stop current playback first";
    const Song* match = nullptr;
    for (auto& s : songs)
        if (s.id == name) {
            match = &s;
            break;
        }
    if (!match) {
        const auto query = fold(name);
        for (const auto& s : songs)
            if (fold(s.title) == query) {
                if (match)
                    return "Multiple matching titles. Use the song ID";
                match = &s;
            }
        if (!match)
            for (const auto& s : songs)
                if (matchesStem(s, query)) {
                    if (match)
                        return "Multiple matching files. Use the song ID";
                    match = &s;
                }
    }
    if (!match)
        return "Song unavailable. Search the catalog for a title or ID";
    if (!kickLocked())
        return "Music task unavailable";
    follow_up = false;
    selected = *match;
    error.clear();
    position = 0;
    pending = true;
    cancel = false;
    active = true;
    state = "Connecting";
    ++play_id;
    Application::GetInstance().Schedule([id = play_id] {
        if (PlaybackId() == id) audio().EnableWakeWordDetection(true);
    });
    return nullptr;
}
void run(void*) {
    for (;;) {
        std::unique_lock lock(mu);
        if (pending) {
            auto track = selected;
            auto id = play_id;
            pending = false;
            if (Application::GetInstance().GetDeviceState() == kDeviceStateSpeaking) {
                lock.unlock();
                // Give already-playing confirmation audio a bounded chance to finish.
                for (int i = 0; i < 45 && !cancel && !audio().IsPlaybackIdle(); i++)
                    vTaskDelay(pdMS_TO_TICKS(20));
                lock.lock();
            }
            if (!cancel) {
                speaker_claimed = true;
                audio().OwnMusicOutput(true);
                Application::GetInstance().Schedule([id] {
                    {
                        std::lock_guard guard(mu);
                        if (!active || play_id != id)
                            return;
                    }
                    Application::GetInstance().PrepareMusic();
                });
            }
            lock.unlock();
            auto err = cancel ? nullptr : Stream(track.url, audio(), cancel, update);
            if (!err && !cancel) {
                // Wait for the output task and the final accepted I2S descriptor.
                while (!cancel && (!audio().IsPlaybackIdle() || !audio().SpeakerDrained()))
                    vTaskDelay(pdMS_TO_TICKS(10));
            }
            lock.lock();
            if (!cancel)
                position = audio().MusicTimeMs();
            audio().OwnMusicOutput(false);
            active = false;
            speaker_claimed = false;
            state = cancel ? "Idle" : err ? "Error" : "Completed";
            error = cancel || !err ? "" : err;
            follow_up = !cancel && !err;
            Application::GetInstance().Schedule([id] {
                bool listen;
                {
                    std::lock_guard guard(mu);
                    if (active || play_id != id) return;
                    listen = follow_up && network;
                    follow_up = false;
                }
                auto& app = Application::GetInstance();
                if (app.GetDeviceState() != kDeviceStateIdle) return;
                if (listen) app.ListenAfterMusic();
                else app.GetAudioService().EnableWakeWordDetection(true);
            });
        } else if (enabled && network && refresh && esp_timer_get_time() >= refresh_due) {
            auto target = url;
            auto version = generation;
            refresh = false;
            fetching = true;
            cancel_manifest = false;
            library = "Fetching library";
            lock.unlock();
            std::string bytes;
            auto err = Manifest(target, bytes, cancel_manifest);
            std::vector<Song> found;
            if (!err) {
                Json j(cJSON_ParseWithLengthOpts(bytes.c_str(), bytes.size() + 1, nullptr, true),
                       cJSON_Delete);
                if (bytes.find(char(0)) != std::string::npos || !j ||
                    !catalog(target, j.get(), found))
                    err = "Invalid catalog or song path";
            }
            lock.lock();
            fetching = false;
            if (generation == version && network) {
                if (err) {
                    retryLocked(err);
                } else {
                    library = "Verified";
                    failures = 0;
                    songs.swap(found);
                    ++catalog_revision;
                    auto t = time(nullptr);
                    synced = t > 1700000000 ? t : 0;
                    ESP_LOGI("AuraMusic", "GitHub catalog verified: %zu song(s)", songs.size());
                }
            }
        } else {
            worker_running = false;
            break;
        }
    }
    vTaskDelete(nullptr);
}
}  // namespace
uint32_t PlaybackId() {
    std::lock_guard lock(mu);
    return active ? play_id : 0;
}
bool StopPlayback(uint32_t id) {
    std::lock_guard lock(mu);
    if (!active || !id || play_id != id) return false;
    stopLocked();
    return true;
}
bool Stop() {
    std::lock_guard lock(mu);
    bool was = active;
    stopLocked();
    return was;
}
void Network(bool on) {
    std::lock_guard lock(mu);
    if (network != on) {
        network = on;
        ++generation;
        cancel_manifest = true;
        if (!on)
            stopLocked();
        if (enabled && !on)
            library = "Awaiting home Wi-Fi";
        queueRefreshLocked();
        ESP_LOGI("AuraMusic", "Station IPv4 %s", on ? "ready" : "unavailable");
    }
    startRefreshLocked();
}
View Player() {
    std::lock_guard lock(mu);
    return {selected.title, selected.artist, state, selected.duration,
            speaker_claimed ? audio().MusicTimeMs() : position, play_id};
}
cJSON* Status() {
    std::lock_guard lock(mu);
    auto j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "enabled", enabled);
    cJSON_AddBoolToObject(j, "station_ready", network);
    cJSON_AddBoolToObject(j, "fetching", fetching);
    cJSON_AddBoolToObject(j, "refresh_failed", enabled && failures != 0);
    cJSON_AddBoolToObject(j, "verified", enabled && network && library == "Verified");
    cJSON_AddBoolToObject(j, "retry_pending", refresh && refresh_due != 0);
    cJSON_AddBoolToObject(j, "active", active.load());
    cJSON_AddStringToObject(j, "url", url.c_str());
    cJSON_AddStringToObject(j, "library", library.c_str());
    cJSON_AddStringToObject(j, "state", state.c_str());
    cJSON_AddStringToObject(j, "error", error.c_str());
    cJSON_AddStringToObject(j, "title", selected.title.c_str());
    cJSON_AddStringToObject(j, "artist", selected.artist.c_str());
    cJSON_AddNumberToObject(j, "duration", selected.duration);
    cJSON_AddNumberToObject(j, "ms", speaker_claimed ? audio().MusicTimeMs() : position);
    cJSON_AddNumberToObject(j, "count", songs.size());
    cJSON_AddNumberToObject(j, "revision", catalog_revision);
    cJSON_AddNumberToObject(j, "synced", synced);
    return j;
}
cJSON* List(const std::string& query, int offset, int limit) {
    std::lock_guard lock(mu);
    auto* j = page(songs, query, offset, limit);
    cJSON_AddStringToObject(j, "status", enabled ? library.c_str() : "Music unavailable");
    return j;
}
const char* Command(const cJSON* j) {
    std::string a = stringField(j, "action");
    if (a == "music_save") {
        auto e = cJSON_GetObjectItemCaseSensitive(j, "enabled");
        if (!cJSON_IsBool(e))
            return "Invalid music setting";
        return configure(cJSON_IsTrue(e), stringField(j, "url"));
    }
    if (a == "music_stop") {
        Stop();
        return nullptr;
    }
    if (a == "music_play")
        return play(stringField(j, "song"));
    if (a == "music_refresh") {
        std::lock_guard lock(mu);
        if (!enabled || !network)
            return "Enable music and connect to home Wi-Fi";
        if (!fetching) {
            queueRefreshLocked();
            startRefreshLocked();
        }
        return nullptr;
    }
    return "Unknown music action";
}
void Init() {
    nvs_handle_t h;
    if (nvs_open("aura_music", NVS_READONLY, &h) == ESP_OK) {
        char record[560]{};
        size_t n = sizeof(record);
        if (nvs_get_str(h, "library", record, &n) == ESP_OK && n >= 2) {
            url = record + 1;
            enabled = record[0] == '1' && !root(url).empty();
            library = enabled ? "Awaiting home Wi-Fi" : "Disabled";
        }
        nvs_close(h);
    }

    auto& m = McpServer::GetInstance();
    m.AddTool(
        "self.music.list_songs",
        "Announce only song titles. Never read artists or IDs. Preview six by default. Continue with "
        "next_offset until absent.",
        PropertyList({Property("query", kPropertyTypeString, std::string("")).SetMaxLength(128),
                      Property("offset", kPropertyTypeInteger, 0, 0, 256),
                      Property("limit", kPropertyTypeInteger, 6, 1, 12)}),
        [](const PropertyList& p) -> ToolResult {
            std::lock_guard lock(mu);
            auto* result = page(songs, p["query"].value<std::string>(), p["offset"].value<int>(),
                                p["limit"].value<int>(), true);
            cJSON_AddStringToObject(result, "status", enabled ? library.c_str() : "Music unavailable");
            return result;
        });
    m.AddTool("self.music.play", "Play a configured GitHub library song by exact title or ID. Confirm by title only.",
              PropertyList({Property("song", kPropertyTypeString).SetMaxLength(128)}),
              [](const PropertyList& p) -> ToolResult {
                  if (auto e = play(p["song"].value<std::string>()))
                      return std::unexpected(e);
                  return true;
              });
    m.AddTool("self.music.stop", "Stop the local music player.", PropertyList(),
              [](const PropertyList&) -> ToolResult {
                  Stop();
                  return true;
              });
    m.AddTool("self.music.status", "Report actual local library playback and elapsed milliseconds.",
              PropertyList(), [](const PropertyList&) -> ToolResult {
                  auto* result = Status();
                  cJSON_DeleteItemFromObject(result, "artist");
                  return result;
              });
}
}  // namespace music
