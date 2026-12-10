#include <sdkconfig.h>

#if CONFIG_AURA_HEY_AURA_WAKE_WORD
#include "micro_wake.h"
#include "aura_voice.h"
#include "micro_wake_score.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <frontend.h>
#include <frontend_util.h>
// Use the same TFLM header ABI as the component built with static tensor memory.
#ifndef TF_LITE_STATIC_MEMORY
#define TF_LITE_STATIC_MEMORY
#endif
#include <tensorflow/lite/micro/micro_interpreter.h>
#include <tensorflow/lite/micro/micro_mutable_op_resolver.h>
#include <tensorflow/lite/micro/micro_resource_variable.h>

extern const uint8_t model_start[] asm("_binary_hey_aura_tflite_start");
extern const uint8_t model_end[] asm("_binary_hey_aura_tflite_end");

namespace micro_wake {
namespace {
constexpr auto kTag = "AuraWake";
constexpr size_t kArenaBytes = 256 * 1024;
constexpr size_t kStackBytes = 8192;
constexpr size_t kBlockSamples = 512;
constexpr size_t kQueueDepth = 4;
constexpr unsigned kBins = 40, kStride = 3;
constexpr int64_t kCooldownUs = 1500000;
constexpr int64_t kReportPeriodUs = 10000000;
constexpr uint32_t kPsram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
constexpr uint32_t kInternal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

struct Block {
    uint32_t generation;
    uint16_t count;
    int16_t pcm[kBlockSamples];
};

enum class DetectorState { Idle, Starting, Ready, Unavailable };
std::atomic<DetectorState> state{DetectorState::Idle};
std::atomic<bool> resetting{false};
StreamGeneration stream;
QueueHandle_t blocks = nullptr;  // Published and read by the AFE fetch task.
std::atomic<unsigned> dropped{0};

// Only the inference worker touches the arena, frontend and streaming tensors.
tflite::MicroMutableOpResolver<13> resolver;
std::optional<tflite::MicroInterpreter> interpreter;
uint8_t* arena = nullptr;
FrontendState frontend{};
bool frontend_allocated = false;
ScoreWindow window;
unsigned frame = 0;
uint32_t frames = 0, inferences = 0;
unsigned peak = 0, last = 0, longest_us = 0;
int64_t next_report = 0, inhibit_until = 0;

bool RegisterOps() {
    return resolver.AddCallOnce() == kTfLiteOk && resolver.AddVarHandle() == kTfLiteOk &&
           resolver.AddReshape() == kTfLiteOk && resolver.AddReadVariable() == kTfLiteOk &&
           resolver.AddConcatenation() == kTfLiteOk && resolver.AddStridedSlice() == kTfLiteOk &&
           resolver.AddAssignVariable() == kTfLiteOk && resolver.AddConv2D() == kTfLiteOk &&
           resolver.AddDepthwiseConv2D() == kTfLiteOk && resolver.AddSplitV() == kTfLiteOk &&
           resolver.AddFullyConnected() == kTfLiteOk && resolver.AddLogistic() == kTfLiteOk &&
           resolver.AddQuantize() == kTfLiteOk;
}

bool OpenInterpreter() {
    // Reconstruct the interpreter inside the existing arena. This also reruns
    // CALL_ONCE and initializes the quantized resource state for the new stream.
    interpreter.reset();
    auto* allocator = tflite::MicroAllocator::Create(arena, kArenaBytes);
    if (!allocator) return false;
    auto* variables = tflite::MicroResourceVariables::Create(allocator, 6);
    if (!variables) return false;
    interpreter.emplace(tflite::GetModel(model_start), resolver, allocator, variables);
    if (interpreter->AllocateTensors() != kTfLiteOk) return false;
    const auto* in = interpreter->input(0);
    const auto* out = interpreter->output(0);
    return in && in->type == kTfLiteInt8 && in->bytes == kStride * kBins &&
           in->dims->size == 3 && in->dims->data[0] == 1 &&
           in->dims->data[1] == kStride && in->dims->data[2] == kBins &&
           std::abs(in->params.scale - 26.0f / 255) < 0.000001f && in->params.zero_point == -128 &&
           out && out->type == kTfLiteUInt8 && out->bytes == 1 && out->dims->size == 2 &&
           out->dims->data[0] == 1 && out->dims->data[1] == 1 &&
           out->params.scale == 1.0f / 256 && out->params.zero_point == 0;
}

bool Initialize() {
    if (model_end - model_start != 62688 || std::memcmp(model_start + 4, "TFL3", 4) != 0 ||
        tflite::GetModel(model_start)->version() != 3 || !RegisterOps()) return false;
    arena = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, kArenaBytes, kPsram));
    if (!arena || !OpenInterpreter()) return false;
    FrontendConfig config{};
    config.window.size_ms = 30;
    config.window.step_size_ms = 10;
    config.filterbank.num_channels = kBins;
    config.filterbank.lower_band_limit = 125;
    config.filterbank.upper_band_limit = 7500;
    config.noise_reduction.smoothing_bits = 10;
    config.noise_reduction.even_smoothing = 0.025f;
    config.noise_reduction.odd_smoothing = 0.06f;
    config.noise_reduction.min_signal_remaining = 0.05f;
    config.pcan_gain_control.enable_pcan = 1;
    config.pcan_gain_control.strength = 0.95f;
    config.pcan_gain_control.offset = 80;
    config.pcan_gain_control.gain_bits = 21;
    config.log_scale.enable_log = 1;
    config.log_scale.scale_shift = 6;
    frontend_allocated = true;  // Clean up a partially constructed frontend too.
    return FrontendPopulateState(&config, &frontend, 16000);
}

void Unavailable(const char* stage) {
    state = DetectorState::Unavailable;
    stream.Invalidate();
    ESP_LOGE(kTag, "%s failed; BOOT conversation available. Internal free/largest=%zu/%zu, PSRAM free/largest=%zu/%zu",
             stage, heap_caps_get_free_size(kInternal), heap_caps_get_largest_free_block(kInternal),
             heap_caps_get_free_size(kPsram), heap_caps_get_largest_free_block(kPsram));
}

[[noreturn]] void CloseWorker(const char* stage) {
    Unavailable(stage);
    interpreter.reset();
    heap_caps_free(arena);
    arena = nullptr;
    if (frontend_allocated) FrontendFreeStateContents(&frontend);
    // Park the failed worker until reboot. Its small PSRAM stack and queue
    // stay valid even if the producer is still returning from xQueueSend.
    for (;;) vTaskSuspend(nullptr);
}

void LogInference(int64_t now) {
    if (now < next_report) return;
    ESP_LOGI(kTag, "frames=%lu inferences=%lu last=%u peak=%u cutoff=%u (basis points) max_invoke=%u us drops=%u, internal free/largest=%zu/%zu, PSRAM free=%zu, stack HWM=%u",
             (unsigned long)frames, (unsigned long)inferences, last, peak, voice::NativeThreshold(),
             longest_us, dropped.load(), heap_caps_get_free_size(kInternal),
             heap_caps_get_largest_free_block(kInternal), heap_caps_get_free_size(kPsram),
             (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    peak = longest_us = 0;
    next_report = now + kReportPeriodUs;
}

bool Infer(const Block& block, bool& detected) {
    const int16_t* pcm = block.pcm;
    size_t samples = block.count;
    while (samples && block.generation == stream.Current()) {
        size_t consumed = 0;
        auto out = FrontendProcessSamples(&frontend, pcm, samples, &consumed);
        if (!consumed || consumed > samples) return false;
        pcm += consumed;
        samples -= consumed;
        if (!out.size) continue;
        if (out.size != kBins) return false;
        auto* tensor = interpreter->input(0)->data.int8 + frame * kBins;
        for (unsigned i = 0; i < kBins; ++i)
            tensor[i] = std::clamp((out.values[i] * 256 + 333) / 666 - 128, -128, 127);
        ++frames;
        if (++frame != kStride) continue;
        frame = 0;
        const auto before = esp_timer_get_time();
        if (interpreter->Invoke() != kTfLiteOk) return false;
        const auto now = esp_timer_get_time();
        longest_us = std::max(longest_us, unsigned(now - before));
        const auto sum = window.Push(interpreter->output(0)->data.uint8[0]);
        last = ConfidenceBasisPoints(sum);
        peak = std::max(peak, last);
        ++inferences;
        LogInference(now);
        if (now >= inhibit_until && MeetsThreshold(sum, voice::NativeThreshold()) &&
            stream.Publish(block.generation, sum)) {
            inhibit_until = now + kCooldownUs;
            detected = true;
            break;
        }
    }
    return true;
}

void Run(void*) {
    const auto start = esp_timer_get_time();
    if (!Initialize()) {
        CloseWorker("Model initialization");
    }
    uint32_t active = stream.Current();
    bool detected = false;
    ESP_LOGI(kTag, "Hey Aura ready, 16000 Hz mono, stride=3, cutoff=%u (basis points), arena used=%zu/%zu PSRAM bytes, init=%lld ms, internal free/largest=%zu/%zu PSRAM free=%zu",
             voice::NativeThreshold(), interpreter->arena_used_bytes(), kArenaBytes,
             (long long)((esp_timer_get_time() - start) / 1000), heap_caps_get_free_size(kInternal),
             heap_caps_get_largest_free_block(kInternal), heap_caps_get_free_size(kPsram));
    next_report = esp_timer_get_time() + kReportPeriodUs;
    state = DetectorState::Ready;
    Block block{};
    for (;;) {
        if (xQueueReceive(blocks, &block, portMAX_DELAY) != pdTRUE ||
            block.generation != stream.Current()) continue;
        if (block.generation != active) {
            resetting = true;
            if (!OpenInterpreter()) {
                CloseWorker("Streaming state reset");
            }
            FrontendReset(&frontend);
            window.Reset();
            frame = 0;
            detected = false;
            xQueueReset(blocks);
            active = stream.Current();
            resetting = false;
            // Start at a fresh block after the reset.
            continue;
        }
        if (!detected && !Infer(block, detected)) {
            CloseWorker("Streaming inference");
        }
    }
}

void Start() {
    state = DetectorState::Starting;
    blocks = xQueueCreateWithCaps(kQueueDepth, sizeof(Block), kPsram);
    if (!blocks) {
        Unavailable("Audio queue allocation");
        return;
    }
    if (xTaskCreateWithCaps(Run, "aura-wake", kStackBytes, nullptr, 2, nullptr, kPsram) != pdPASS) {
        vQueueDeleteWithCaps(blocks);
        blocks = nullptr;
        Unavailable("Inference worker creation");
    }
}
}  // namespace

void Discontinue() { stream.Invalidate(); }
bool Failed() { return state.load() == DetectorState::Unavailable; }

const char* Status() {
    switch (state.load()) {
        case DetectorState::Idle: return "idle";
        case DetectorState::Starting: return "initializing";
        case DetectorState::Ready: return "ready";
        case DetectorState::Unavailable: return "unavailable";
    }
    return "unavailable";
}

unsigned Feed(const int16_t* pcm, size_t samples) {
    if (state.load() == DetectorState::Idle) Start();
    if (state.load() != DetectorState::Ready || resetting.load()) return 0;
    const auto generation = stream.Current();
    if (const auto sum = stream.Take(generation)) return ConfidenceBasisPoints(sum);
    Block block{};
    block.generation = generation;
    while (samples && generation == stream.Current()) {
        block.count = std::min(samples, kBlockSamples);
        std::memcpy(block.pcm, pcm, block.count * sizeof(int16_t));
        if (xQueueSend(blocks, &block, 0) != pdPASS) {
            dropped.fetch_add(1);
            Discontinue();
            break;
        }
        pcm += block.count;
        samples -= block.count;
    }
    return 0;
}
}  // namespace micro_wake
#endif
