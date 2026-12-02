#include "micro_wake.h"
#include "aura_voice.h"
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <freertos/idf_additions.h>
#include <cstring>
#include <frontend.h>
#include <frontend_util.h>
// Match the TFLM component ABI for TfLiteTensor and MicroInterpreter.
#ifndef TF_LITE_STATIC_MEMORY
#define TF_LITE_STATIC_MEMORY
#endif
#include <tensorflow/lite/micro/micro_interpreter.h>
#include <tensorflow/lite/micro/micro_mutable_op_resolver.h>
#include <tensorflow/lite/micro/micro_resource_variable.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <new>

extern const uint8_t model_start[] asm("_binary_hey_aura_tflite_start");

namespace micro_wake {
namespace {
using Resolver = tflite::MicroMutableOpResolver<13>;
Resolver resolver;
std::unique_ptr<tflite::MicroInterpreter> interpreter;
uint8_t* arena = nullptr;
FrontendState frontend{};
bool restart = true;  // Owned by the inference task.
std::atomic<bool> initializing{false};
struct Block { uint32_t generation; uint16_t count; int16_t pcm[512]; };
QueueHandle_t blocks = nullptr;
std::atomic<uint32_t> generation{1}, detected_generation{0}, dropped{0};
std::atomic<unsigned> detected_percent{0};
std::atomic<unsigned> frames{}, inferences{}, probability{}, recent{}, latency{}, used{}, allocated{};
size_t frame = 0, cursor = 0, filled = 0;
std::array<unsigned, 12> history{};
int64_t retry_at = 0, inhibit_until = 0, peak_since = 0;
bool configured = false;

bool Register() {
    return resolver.AddCallOnce() == kTfLiteOk && resolver.AddVarHandle() == kTfLiteOk &&
           resolver.AddReshape() == kTfLiteOk && resolver.AddReadVariable() == kTfLiteOk &&
           resolver.AddConcatenation() == kTfLiteOk && resolver.AddStridedSlice() == kTfLiteOk &&
           resolver.AddAssignVariable() == kTfLiteOk && resolver.AddConv2D() == kTfLiteOk &&
           resolver.AddDepthwiseConv2D() == kTfLiteOk && resolver.AddSplitV() == kTfLiteOk &&
           resolver.AddFullyConnected() == kTfLiteOk && resolver.AddLogistic() == kTfLiteOk &&
           resolver.AddQuantize() == kTfLiteOk;
}

bool Open(size_t bytes) {
    arena = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!arena) return false;
    auto* allocator = tflite::MicroAllocator::Create(arena, bytes);
    if (!allocator) return false;
    auto* variables = tflite::MicroResourceVariables::Create(allocator, 6);
    if (!variables) return false;
    interpreter.reset(new(std::nothrow) tflite::MicroInterpreter(
        tflite::GetModel(model_start), resolver, allocator, variables));
    if (!interpreter || interpreter->AllocateTensors() != kTfLiteOk) return false;
    auto* in = interpreter->input(0);
    auto* out = interpreter->output(0);
    return in && out && in->type == kTfLiteInt8 && in->bytes == 120 &&
           out->type == kTfLiteUInt8 && out->bytes == 1;
}

void Close() {
    interpreter.reset();
    heap_caps_free(arena);
    arena = nullptr;
}

bool Initialize() {
    if (!configured) {
        if (!Register()) return false;
        configured = true;
    }
    Close();
    // Measure persistent allocations with the actual target kernels, then verify the smaller
    // allocation. Tensor planning can temporarily need more than the final arena_used_bytes().
    size_t capacity = allocated.load();
    if (!capacity) {
        constexpr size_t probe = 256 * 1024;
        if (!Open(probe)) return false;
        capacity = (interpreter->arena_used_bytes() + 15) & ~size_t(15);
        Close();
        while (capacity < probe && !Open(capacity)) {
            Close();
            capacity = std::min(probe, capacity + 4096);
        }
    }
    if (!interpreter && !Open(capacity)) return false;
    allocated = capacity;
    used = interpreter->arena_used_bytes();
    FrontendFreeStateContents(&frontend);
    frontend = {};
    FrontendConfig c{};
    c.window.size_ms = 30;
    c.window.step_size_ms = 10;
    c.filterbank.num_channels = 40;
    c.filterbank.lower_band_limit = 125;
    c.filterbank.upper_band_limit = 7500;
    c.noise_reduction.smoothing_bits = 10;
    c.noise_reduction.even_smoothing = 0.025f;
    c.noise_reduction.odd_smoothing = 0.06f;
    c.noise_reduction.min_signal_remaining = 0.05f;
    c.pcan_gain_control.enable_pcan = 1;
    c.pcan_gain_control.strength = 0.95f;
    c.pcan_gain_control.offset = 80;
    c.pcan_gain_control.gain_bits = 21;
    c.log_scale.enable_log = 1;
    c.log_scale.scale_shift = 6;
    frame = cursor = filled = 0;
    probability = recent = 0;
    return FrontendPopulateState(&c, &frontend, 16000);
}

void Failed() {
    Close();
    voice::Ready(false);
    retry_at = esp_timer_get_time() + 5000000;
    restart = true;
    ESP_LOGE("AuraWake", "Detector unavailable, retry in 5 s");
}
}

namespace {
bool Infer(const int16_t* pcm, size_t samples) {
    if (esp_timer_get_time() < retry_at) return false;
    if (restart) {
        initializing = true;
        restart = false;
        if (!Initialize()) Failed();
        else voice::Ready(true);
        // Start at a fresh audio boundary after measuring/allocating the model.
        xQueueReset(blocks);
        initializing = false;
        return false;
    }
    while (samples) {
        size_t consumed = 0;
        auto output = FrontendProcessSamples(&frontend, pcm, samples, &consumed);
        if (!consumed) break;
        pcm += consumed;
        samples -= consumed;
        if (!output.size) continue;
        if (output.size != 40) { Failed(); return false; }
        auto* tensor = interpreter->input(0)->data.int8 + frame * 40;
        for (size_t i = 0; i < 40; ++i)
            tensor[i] = std::clamp((output.values[i] * 256 + 333) / 666 - 128, -128, 127);
        ++frames;
        if (++frame != 3) continue;
        frame = 0;
        auto start = esp_timer_get_time();
        if (interpreter->Invoke() != kTfLiteOk) { Failed(); return false; }
        latency = esp_timer_get_time() - start;
        ++inferences;
        unsigned score = interpreter->output(0)->data.uint8[0];
        probability = score;
        if (start - peak_since > 5000000) { recent = 0; peak_since = start; }
        recent = std::max(recent.load(), score);
        history[cursor] = score;
        cursor = (cursor + 1) % history.size();
        filled = std::min(history.size(), filled + 1);
        const unsigned window = voice::Window();
        if (filled < window) continue;
        unsigned sum = 0;
        for (unsigned i = 1; i <= window; ++i)
            sum += history[(cursor + history.size() - i) % history.size()];
        if (sum * 100 < unsigned(voice::Confidence()) * 256 * window) {
            if (score * 100 >= unsigned(voice::Confidence()) * 256) voice::Rejected();
            continue;
        }
        if (start < inhibit_until) continue;
        inhibit_until = start + 1500000;
        detected_percent = (sum * 100 + 128 * window) / (256 * window);
        return true;
    }
    return false;
}

void Run(void*) {
    Block block{};
    uint32_t current = 0;
    for (;;) {
        if (xQueueReceive(blocks, &block, portMAX_DELAY) != pdTRUE) continue;
        if (block.generation != generation.load()) continue;
        if (current != block.generation) {
            current = block.generation;
            restart = true;
        }
        if (Infer(block.pcm, block.count) && generation.load() == current)
            detected_generation = current;
    }
}
bool StartWorker() {
    // Only the AFE fetch task submits blocks or starts the worker.
    static int64_t next_attempt = 0;
    if (blocks) return true;
    if (esp_timer_get_time() < next_attempt) return false;
    next_attempt = esp_timer_get_time() + 5000000;
    blocks = xQueueCreateWithCaps(4, sizeof(Block), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!blocks) return false;
    TaskHandle_t task = nullptr;
    if (xTaskCreateWithCaps(Run, "aura-wake", 8192, nullptr, 2, &task,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        vQueueDeleteWithCaps(blocks);
        blocks = nullptr;
        return false;
    }
    return true;
}
}
void Restart() {
    ++generation;
}

bool Feed(const int16_t* pcm, size_t samples) {
    if (!StartWorker() || initializing.load()) return false;
    Block block{};
    block.generation = generation.load();
    if (detected_generation.exchange(0) == block.generation) {
        voice::Detected(1, detected_percent.load() / 100.0f);
        Restart();
        return true;
    }
    while (samples) {
        block.count = std::min(samples, std::size(block.pcm));
        memcpy(block.pcm, pcm, block.count * sizeof(int16_t));
        if (xQueueSend(blocks, &block, 0) != pdPASS) {
            ++dropped;
            Restart(); // Never splice disjoint audio into one feature stream.
            return false;
        }
        pcm += block.count;
        samples -= block.count;
    }
    return false;
}

void Snapshot(cJSON* v) {
    cJSON_AddNumberToObject(v, "dropped_blocks", dropped.load());
    cJSON_AddNumberToObject(v, "feature_frames", frames.load());
    cJSON_AddNumberToObject(v, "inferences", inferences.load());
    cJSON_AddNumberToObject(v, "probability", probability.load() / 256.0);
    cJSON_AddNumberToObject(v, "recent_max", recent.load() / 256.0);
    cJSON_AddNumberToObject(v, "latency_us", latency.load());
    cJSON_AddNumberToObject(v, "arena_used", used.load());
    cJSON_AddNumberToObject(v, "arena_allocated", allocated.load());
}
}
