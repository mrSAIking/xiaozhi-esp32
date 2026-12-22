#include "timer_screen.h"
#include "timer_render.h"
#include <esp_heap_caps.h>
#include <src/misc/cache/instance/lv_image_cache.h>

namespace aura::timer {
namespace {
void Attach(lv_obj_t* image, lv_image_dsc_t& d, const uint16_t* pixels, int y, int height, int x = 0, int width = kWidth) {
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.cf = LV_COLOR_FORMAT_RGB565;
    d.header.w = width;
    d.header.h = height;
    d.header.stride = width * 2;
    d.data_size = width * height * 2;
    d.data = reinterpret_cast<const uint8_t*>(pixels);
    lv_image_set_src(image, &d);
    lv_obj_set_pos(image, x, y);
}
}

bool TimerScreen::Tick(Snapshot status, bool wake_ready) {
    if (previous_ == status.remaining && ready_ == wake_ready) return true;
    if (!pixels_) {
        pixels_ = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(64, kBandBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!pixels_) return false;
        screen_ = lv_obj_create(nullptr);
        auto* art_image = screen_ ? lv_image_create(screen_) : nullptr;
        digits_ = art_image ? lv_image_create(screen_) : nullptr;
        if (!digits_) return false;
        lv_obj_remove_style_all(screen_);
        lv_obj_remove_flag(screen_, LV_OBJ_FLAG_SCROLLABLE);
        DrawBand(pixels_, -1, status.remaining, [](int, int){});
        Attach(art_image, background_, art::background, 0, 480);
        Attach(digits_, band_, pixels_, kBandY, kBandHeight);
        dot_ = lv_image_create(screen_);
        if (dot_) {
            Attach(dot_, indicator_, kDot.data(), kDotY, kDotSize, kDotX, kDotSize);
            if (!wake_ready) lv_obj_add_flag(dot_, LV_OBJ_FLAG_HIDDEN);
        }
        lv_screen_load(screen_);
    } else {
        if (dot_ && ready_ != wake_ready) {
            if (wake_ready) lv_obj_remove_flag(dot_, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(dot_, LV_OBJ_FLAG_HIDDEN);
        }
        DrawBand(pixels_, previous_, status.remaining, [&](int x, int width) {
            const lv_area_t area{x,kBandY,x+width-1,kBandY+kBandHeight-1};
            lv_obj_invalidate_area(digits_, &area);
        });
    }
    ready_ = wake_ready;
    previous_ = status.remaining;
    return true;
}

void TimerScreen::Close(lv_obj_t* fallback) {
    if (!pixels_) return;
    if (screen_) {
        if (lv_screen_active() == screen_) lv_screen_load(fallback);
        lv_obj_delete(screen_);
        if (background_.data) lv_image_cache_drop(&background_);
        if (band_.data) lv_image_cache_drop(&band_);
        if (indicator_.data) lv_image_cache_drop(&indicator_);
        screen_ = digits_ = dot_ = nullptr;
    }
    heap_caps_free(pixels_);
    pixels_ = nullptr;
    background_.data = band_.data = indicator_.data = nullptr;
    previous_ = -1;
}
}  // namespace aura::timer
