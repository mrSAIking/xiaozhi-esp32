#include <esp_log.h>
#include <esp_err.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <driver/gpio.h>
#include <esp_event.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "application.h"
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
#include "wireless.h"
#include "board.h"
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#endif

#define TAG "main"

extern "C" void app_main(void)
{
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    ESP_LOGI(TAG, "Project Aura startup, reset: %s", Board::ResetReasonName(esp_reset_reason()));
    if (const auto* running = esp_ota_get_running_partition())
        ESP_LOGI(TAG, "Boot: running %s at 0x%lx", running->label, (unsigned long)running->address);
    ESP_LOGI(TAG, "PSRAM total/free/largest %zu/%zu/%zu bytes; main stack HWM %u bytes",
             heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             unsigned(uxTaskGetStackHighWaterMark(nullptr)));
#endif
    // Initialize NVS flash for WiFi configuration
    esp_err_t ret = nvs_flash_init();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Boot: NVS initialization failed (%s); existing NVS retained", esp_err_to_name(ret));
        return;
    }
#else
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS flash to fix corruption");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
#endif

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    ESP_LOGI(TAG, "NVS initialized");
    wireless::RemoveObsoleteSettings();
#endif
    // Initialize and run the application
    auto& app = Application::GetInstance();
    app.Initialize();
    app.Run();  // This function runs the main event loop and never returns
}
