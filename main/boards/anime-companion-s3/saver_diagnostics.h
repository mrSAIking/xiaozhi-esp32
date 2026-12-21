#pragma once

#include <cstddef>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace aura::saver {
inline constexpr auto kMediaTag = "AuraMedia";

inline void LogMediaStage(const char* stage, int64_t started, size_t bytes) {
    constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    constexpr auto psram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    ESP_LOGI(kMediaTag,
             "%s: %zu bytes, %lld ms; internal free/min/largest=%zu/%zu/%zu, PSRAM free/largest=%zu/%zu, stack HWM=%u",
             stage, bytes, (long long)((esp_timer_get_time() - started) / 1000),
             heap_caps_get_free_size(internal), heap_caps_get_minimum_free_size(internal),
             heap_caps_get_largest_free_block(internal), heap_caps_get_free_size(psram),
             heap_caps_get_largest_free_block(psram), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
}
}  // namespace aura::saver
