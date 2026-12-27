#pragma once

#include <esp_lcd_panel_io.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <lvgl.h>
#include <cstddef>
#include "lcd_strips.h"

// Single owner after initialization: the LVGL display task.
class Ili9488 {
public:
    static constexpr int kWidth = avatar::kPanelWidth, kHeight = 480, kStripRows = avatar::kStripRows;
    Ili9488();
    void RunColorTest();
    // LVGL owner only, between synchronous Flush calls. No DMA can be pending.
    uint8_t* IdleStrip() { return dma_; }
    int LastConvertUs() const { return convert_us_; }
    int LastSpiUs() const { return spi_us_; }
    void Flush(const lv_area_t& area, const uint8_t* pixels, size_t stride, size_t capacity, bool pipeline=false);

private:
    static constexpr size_t kDmaBytes = kWidth * kStripRows * 3;
    void QueueStrip(int x,int y,int width,int rows,uint8_t* buffer);
    void JoinStrip();
    void WriteStrip(int x, int y, int width, int rows);
    esp_lcd_panel_io_handle_t io_ = nullptr;
    SemaphoreHandle_t complete_ = nullptr;
    uint8_t* dma_ = nullptr;
    int convert_us_=0,spi_us_=0;
    bool first_flush_ = true;
};
