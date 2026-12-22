#include "calendar_screen.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <src/misc/cache/instance/lv_image_cache.h>
#include "assets.h"
#include "aura_service.h"
#include "calendar_render.h"
#include "calendar_petals.h"
#include <new>
#include <esp_timer.h>
#include "calendar_settings.h"

namespace aura::calendar {
namespace {
constexpr char kTag[] = "AuraCalendar";
constexpr const char* kBackgrounds[] = {
#include "calendar_assets.inc"
};
}  // namespace

void Screen::Animate(int64_t ms) {
    if (!petals_ || ms < animate_at_) return;
    const auto start=esp_timer_get_time();
    const auto dirty=[this](Rect r){
        const lv_area_t area{r.x,r.y,r.x+r.w-1,r.y+r.h-1};
        lv_obj_invalidate_area(image_,&area);
    };
    petals_->Step(frame_,ms,dirty);
    const auto elapsed=esp_timer_get_time()-start;
    if (elapsed>4000 || (animate_at_ && ms>animate_at_+200)) interval_ms_=125;
    if (elapsed>12000 || heap_caps_get_free_size(MALLOC_CAP_INTERNAL)<8192) {
        petals_->Restore(frame_,dirty);
        petals_=nullptr;
        ESP_LOGW(kTag,"Petals stopped to protect audio headroom");
    } else if (interval_ms_==83 && animate_at_==0) {
        ESP_LOGI(kTag,"First petal frame %lld us",static_cast<long long>(elapsed));
    }
    animate_at_=ms+interval_ms_;
}

bool Screen::Tick(int64_t ms) {
    const auto options = Current();
    const auto encoded = options.Encode();
    if (frame_ && ms < check_at_ && settings_ == encoded) {
        Animate(ms);
        return true;
    }

    auto next = date_;
    check_at_ = ms + (aura::ReadCalendarTime(next) ? 1000 : 100);
    const bool night = IsNight(options, next);
    const bool entering = !frame_;
    if (entering) {
        frame_ = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(64, kFrameBytes+sizeof(Petals), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (frame_) {
            petals_=new(frame_+kWidth*kHeight) Petals{};
        } else {
            frame_=static_cast<uint16_t*>(heap_caps_aligned_alloc(
                64,kFrameBytes,MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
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
        if (petals_) petals_->Reset();
        DrawClock(frame_, next, options, night);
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
            ESP_LOGI(kTag, "Calendar active, internal=%zu largest=%zu PSRAM=%zu petals=%zu",
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM),petals_ ? sizeof(Petals) : 0);
        } else {
            lv_obj_invalidate(image_);
        }
    } else if (DateChanged(date_, next) || ClockChanged(date_, next) || settings_ != encoded) {
        const auto invalidate = [this](Rect rect) {
            const lv_area_t region{rect.x, rect.y, rect.x + rect.w - 1, rect.y + rect.h - 1};
            lv_obj_invalidate_area(image_, &region);
        };
        UpdateClock(frame_, date_, next, Settings::Decode(settings_), options, night, invalidate);
        UpdateMonth(frame_, date_, next, night, invalidate);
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
    petals_ = nullptr;
    animate_at_ = 0;
    interval_ms_ = 83;
    date_ = {};
    settings_ = 0;
    check_at_ = 0;
}
}  // namespace aura::calendar
