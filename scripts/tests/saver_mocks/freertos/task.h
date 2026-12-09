#pragma once
constexpr int pdPASS = 1;
inline void (*saver_task)(void*) = nullptr;
inline void* saver_task_arg = nullptr;
inline int xTaskCreate(void (*entry)(void*), const char*, unsigned, void* arg, int, void*) {
    saver_task = entry;
    saver_task_arg = arg;
    return pdPASS;
}
inline void vTaskDelete(void*) {}
inline void vTaskDelay(unsigned) {}
inline unsigned uxTaskGetStackHighWaterMark(void*) { return 4096; }
