#pragma once
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace aura::saver {
inline void LogRam(const char* stage, int64_t start) {
    constexpr auto ram = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    constexpr auto ps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    ESP_LOGI("AuraRGB", "%s %lld ms, internal free/largest %zu/%zu, PSRAM free/largest %zu/%zu, stack HWM %u",
             stage, (long long)((esp_timer_get_time()-start)/1000),
             heap_caps_get_free_size(ram), heap_caps_get_largest_free_block(ram),
             heap_caps_get_free_size(ps), heap_caps_get_largest_free_block(ps),
             unsigned(uxTaskGetStackHighWaterMark(nullptr)));
#if CONFIG_HEAP_POISONING_LIGHT || CONFIG_HEAP_POISONING_COMPREHENSIVE || CONFIG_COMPILER_OPTIMIZATION_DEBUG
    if (!heap_caps_check_integrity_all(true))
        ESP_LOGE("AuraRGB", "Heap integrity failed at %s", stage);
#endif
}
}  // namespace aura::saver
