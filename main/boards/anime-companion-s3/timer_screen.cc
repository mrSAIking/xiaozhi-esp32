#include "timer_screen.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <src/misc/cache/instance/lv_image_cache.h>

namespace aura::timer {

bool TimerScreen::Tick(Snapshot status, int64_t now, bool animate) {
    if (pixels_ && now < due_)
        return true;
    due_ = now + 50000;
    const auto next = Pose(status, now, animate, glow_ms_);
    if (!pixels_) {
        pixels_ = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(64, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!pixels_)
            return false;
        screen_ = lv_obj_create(nullptr);
        image_ = screen_ ? lv_image_create(screen_) : nullptr;
        if (!image_)
            return false;
        lv_obj_remove_style_all(screen_);
        lv_obj_remove_flag(screen_, LV_OBJ_FLAG_SCROLLABLE);
        DrawFrame(pixels_, next);
        image_data_.header.magic = LV_IMAGE_HEADER_MAGIC;
        image_data_.header.cf = LV_COLOR_FORMAT_RGB565;
        image_data_.header.w = calendar::kWidth;
        image_data_.header.h = calendar::kHeight;
        image_data_.header.stride = calendar::kWidth * sizeof(uint16_t);
        image_data_.data_size = kFrameBytes;
        image_data_.data = reinterpret_cast<const uint8_t*>(pixels_);
        lv_image_set_src(image_, &image_data_);
        lv_obj_set_pos(image_, 0, 0);
        lv_screen_load(screen_);
        redraw_started_ = now;
        ESP_LOGI("AuraTimer", "Timer display active, frame=%zu bytes PSRAM", kFrameBytes);
    } else {
        bool redrawn = false;
        DrawChanges(pixels_, pose_, next, [&](Rect rect) {
            const lv_area_t region{rect.x, rect.y, rect.x + rect.w - 1, rect.y + rect.h - 1};
            lv_obj_invalidate_area(image_, &region);
            redrawn = true;
        });
        if (redrawn && !redraw_started_)
            redraw_started_ = now;
    }
    pose_ = next;
    return true;
}

void TimerScreen::RefreshComplete(int64_t now) {
    if (!redraw_started_)
        return;
    const auto cost = (now - redraw_started_) / 1000;
    glow_ms_ = int(std::clamp<int64_t>(std::max<int64_t>(200, 2 * cost), 200, 500));
    redraw_started_ = 0;
}

void TimerScreen::Close(lv_obj_t* fallback) {
    if (!pixels_)
        return;
    if (screen_) {
        if (lv_screen_active() == screen_)
            lv_screen_load(fallback);
        lv_obj_delete(screen_);
        if (image_data_.data)
            lv_image_cache_drop(&image_data_);
        screen_ = image_ = nullptr;
    }
    heap_caps_free(pixels_);
    pixels_ = nullptr;
    image_data_.data = nullptr;
    due_ = redraw_started_ = 0;
    glow_ms_ = 200;
}
}  // namespace aura::timer
