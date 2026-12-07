#include "calendar_screen.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <src/misc/cache/instance/lv_image_cache.h>
#include "assets.h"
#include "aura_service.h"
#include "calendar_render.h"
#include "calendar_settings.h"

namespace aura::calendar {
namespace {
constexpr char kTag[] = "AuraCalendar";
constexpr const char* kBackgrounds[] = {
#include "calendar_assets.inc"
};
}  // namespace

bool Screen::Tick(int64_t ms) {
    const auto options = Current();
    const auto encoded = options.Encode();
    if (frame_ && ms < check_at_ && settings_ == encoded)
        return true;

    auto next = date_;
    check_at_ = ms + (aura::ReadCalendarTime(next) ? 1000 : 100);
    const bool night = IsNight(options, next);
    const bool entering = !frame_;
    if (entering) {
        frame_ = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(64, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!frame_) {
            ESP_LOGW(kTag, "Calendar framebuffer allocation failed");
            return false;
        }
    }
    if (entering || night != night_) {
        if (!Assets::GetInstance().CopyAssetRange(kBackgrounds[night], kFrameBytes, 0,
                                                   frame_, kFrameBytes)) {
            ESP_LOGW(kTag, "Calendar artwork unavailable for %s theme", night ? "night" : "day");
            return false;
        }
        DrawClock(frame_, next, options, night, true);
        DrawMonth(frame_, next, night);
        if (entering) {
            screen_ = lv_obj_create(nullptr);
            image_ = screen_ ? lv_image_create(screen_) : nullptr;
            if (!image_) {
                ESP_LOGW(kTag, "Calendar UI allocation failed");
                return false;
            }
            lv_obj_remove_style_all(screen_);
            lv_obj_remove_flag(screen_, LV_OBJ_FLAG_SCROLLABLE);
            pixels_.header.magic = LV_IMAGE_HEADER_MAGIC;
            pixels_.header.cf = LV_COLOR_FORMAT_RGB565;
            pixels_.header.w = kWidth;
            pixels_.header.h = kHeight;
            pixels_.header.stride = kWidth * 2;
            pixels_.data_size = kFrameBytes;
            pixels_.data = reinterpret_cast<const uint8_t*>(frame_);
            lv_image_set_src(image_, &pixels_);
            lv_obj_set_pos(image_, 0, 0);
            lv_screen_load(screen_);
            ESP_LOGI(kTag, "Calendar active, framebuffer %zu bytes in PSRAM", kFrameBytes);
        } else {
            lv_obj_invalidate(image_);
        }
    } else {
        const auto invalidate = [this](Rect rect) {
            const lv_area_t region{rect.x, rect.y, rect.x + rect.w - 1, rect.y + rect.h - 1};
            lv_obj_invalidate_area(image_, &region);
        };
        const bool redraw_date = DateChanged(date_, next);
        if (redraw_date || ClockChanged(date_, next) || options.h24 != Settings::Decode(settings_).h24) {
            DrawClock(frame_, next, options, night, redraw_date);
            invalidate(redraw_date ? kClock : kDigits);
        }
        if (redraw_date) {
            DrawMonth(frame_, next, night);
            invalidate(kMonth);
        }
    }
    date_ = next;
    night_ = night;
    settings_ = encoded;
    return true;
}

void Screen::Close(lv_obj_t* fallback) {
    if (!frame_)
        return;
    if (screen_) {
        if (lv_screen_active() == screen_)
            lv_screen_load(fallback);
        lv_obj_delete(screen_);
        lv_image_cache_drop(&pixels_);
        screen_ = image_ = nullptr;
    }
    heap_caps_free(frame_);
    frame_ = nullptr;
    date_ = {};
    settings_ = 0;
    check_at_ = 0;
}
}  // namespace aura::calendar
