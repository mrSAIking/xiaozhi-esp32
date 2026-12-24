#pragma once

#include "board.h"
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace aura::boot {
inline void Reset() {
    const auto reason = esp_reset_reason();
    ESP_LOGI("AuraBoot", "Project Aura startup, reset: %s (%d)", Board::ResetReasonName(reason),
             static_cast<int>(reason));
}

// Startup events only. The stack watermark belongs to the calling task.
inline void Metrics(const char* stage) {
    multi_heap_info_t internal{};
    heap_caps_get_info(&internal, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    ESP_LOGI("AuraBoot", "%s internal free=%zu largest=%zu min=%zu PSRAM free=%zu stack HWM=%u B",
             stage, internal.total_free_bytes, internal.largest_free_block,
             internal.minimum_free_bytes, heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             unsigned(uxTaskGetStackHighWaterMark(nullptr)));
}
}  // namespace aura::boot
