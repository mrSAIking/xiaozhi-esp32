#include "aura_voice.h"
#include "micro_wake.h"
#include "application.h"
#include "settings.h"
#include "wireless.h"
#include <esp_timer.h>
#include <atomic>
#include <cmath>
#include <algorithm>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <mutex>

namespace voice {
namespace {
constexpr int defaults = (3 << 16) | (85 << 8) | 13;
std::atomic<int>& controls() {
    static std::atomic<int> value{Settings("aura_voice").GetInt("micro_v1", (defaults & ~5) | (Settings("aura_voice").GetInt("controls", 5) & 5))};
    return value;
}
std::atomic<int> last{0}, score{0};
std::atomic<unsigned> last_time{0};
std::atomic<bool> ready{false};
struct Meter {
    std::atomic<unsigned> frames{0}, peak{0}, rms{0}, interval_peak{0};
    // Only the respective producer task writes these accumulators.
    unsigned window = 0, max_sample = 0;
    uint64_t energy = 0;
    void add(const int16_t* pcm, size_t count) {
        ++frames;
        for (size_t i = 0; i < count; ++i) {
            const int s = pcm[i];
            max_sample = std::max(max_sample, unsigned(std::abs(s)));
            energy += unsigned(s * s);
        }
        window += count;
        if (window >= 3200) {
            peak = max_sample;
            auto previous = interval_peak.load();
            while (previous < max_sample && !interval_peak.compare_exchange_weak(previous, max_sample)) {}

            rms = unsigned(std::sqrt(double(energy) / window));
            window = max_sample = 0;
            energy = 0;
        }
    }
};
Meter microphone, inference;
std::atomic<unsigned> timeouts{0}, rejected{0}, detections{0};
constexpr const char* phrases[] = {"None", "Hey Aura", "Stop the song", "Stop music", "Stop playing"};
}
bool Wake() { return controls().load() & 1; }
bool SingleTurn() { return controls().load() & 2; }
bool MusicCommands() { return controls().load() & 4; }
int Confidence() { return (controls().load() >> 8) & 255; }
bool Acknowledge() { return controls().load() & 8; }
unsigned Window() { return std::clamp(controls().load() >> 16, 1, 12); }
void Ready(bool value) { ready = value; }
void Detected(int id, float confidence) {
    if (id >= 1 && id <= 4) { last = id; score=int(confidence*100); last_time=esp_timer_get_time()/1000000; ++detections; wireless::VoiceLog(phrases[id]); }
}
void Measure(const int16_t* data, size_t count, bool detector) {
    (detector ? inference : microphone).add(data, count);
}
void Timeout() { ++timeouts; }
void Rejected() { ++rejected; }
void Report(bool monitoring) {
    char line[144];
    snprintf(line, sizeof(line), "microWakeWord ready=%d monitoring=%d mic_blocks=%u rms=%u peak=%u accepted=%u",
             ready.load(), monitoring, microphone.frames.load(), microphone.rms.load(),
             microphone.interval_peak.exchange(0), detections.load());
    ESP_LOGI("AuraVoice", "%s", line);
    wireless::VoiceLog(line);
}
void Snapshot(cJSON* state) {
    auto* v = cJSON_AddObjectToObject(state, "voice");
    const bool input = Application::GetInstance().GetAudioService().IsWakeWordRunning() ||
                       Application::GetInstance().GetAudioService().IsAudioProcessorRunning();
    micro_wake::Snapshot(v);
    cJSON_AddStringToObject(v,"model","hey_aura.tflite · 0455a8fc");
    cJSON_AddStringToObject(v,"engine","microWakeWord");
    cJSON_AddBoolToObject(v,"ack", Acknowledge());
    cJSON_AddNumberToObject(v,"window", Window());
    cJSON_AddNumberToObject(v,"blocks",microphone.frames.load());
    cJSON_AddNumberToObject(v,"timeouts",timeouts.load());
    cJSON_AddNumberToObject(v,"rejected",rejected.load());
    cJSON_AddNumberToObject(v,"last_confidence",score.load());
    cJSON_AddNumberToObject(v,"last_seconds",last_time.load());
    cJSON_AddNumberToObject(v, "mic_rms", input ? microphone.rms.load() : 0);
    cJSON_AddNumberToObject(v, "mic_peak", input ? microphone.peak.load() : 0);
    cJSON_AddNumberToObject(v, "frames", inference.frames.load());
    cJSON_AddNumberToObject(v, "detections", detections.load());
    cJSON_AddBoolToObject(v, "wake", Wake());
    cJSON_AddBoolToObject(v, "single", SingleTurn());
    cJSON_AddBoolToObject(v, "interrupt", MusicCommands());
    cJSON_AddNumberToObject(v, "confidence", Confidence());
    cJSON_AddStringToObject(v, "phrase", phrases[1]);
    cJSON_AddStringToObject(v, "last", phrases[last.load()]);
    const bool running = ready && Application::GetInstance().GetAudioService().IsWakeWordRunning();
    cJSON_AddStringToObject(v, "status", !ready ? "Model inactive" : running ? "Monitoring" : "Paused");
}
const char* Configure(const cJSON* request) {
    int value = defaults;
    if (!cJSON_IsTrue(cJSON_GetObjectItem(request, "defaults"))) {
        auto w = cJSON_GetObjectItem(request, "wake"), s = cJSON_GetObjectItem(request, "single");
        auto i = cJSON_GetObjectItem(request, "interrupt"), c = cJSON_GetObjectItem(request, "confidence");
        if (!cJSON_IsBool(w) || !cJSON_IsBool(s) || !cJSON_IsBool(i) || !cJSON_IsNumber(c) ||
            c->valuedouble != c->valueint || c->valueint < 40 || c->valueint > 95)
            return "Invalid voice settings";
        auto ack = cJSON_GetObjectItem(request, "ack"), window = cJSON_GetObjectItem(request, "window");
        if (!cJSON_IsBool(ack) || !cJSON_IsNumber(window) || window->valueint != window->valuedouble ||
            window->valueint < 1 || window->valueint > 12) return "Invalid acknowledgement or window";
        value = (window->valueint << 16) | (cJSON_IsTrue(ack) ? 8 : 0) | (c->valueint << 8) | (cJSON_IsTrue(w) ? 1 : 0) |
                (cJSON_IsTrue(s) ? 2 : 0) | (cJSON_IsTrue(i) ? 4 : 0);
    }
    static std::mutex save_mutex;
    std::lock_guard lock(save_mutex);
    nvs_handle_t h;
    if (nvs_open("aura_voice", NVS_READWRITE, &h) != ESP_OK) return "Cannot open voice settings";
    auto err = nvs_set_i32(h, "micro_v1", value);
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
