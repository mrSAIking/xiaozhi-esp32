#include "timer_screen.h"
#include "timer_render.h"
#include <esp_heap_caps.h>
#include <src/misc/cache/instance/lv_image_cache.h>

namespace aura::timer {
namespace {
void Attach(lv_obj_t* image, lv_image_dsc_t& d, const uint16_t* pixels, int y, int height) {
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.cf = LV_COLOR_FORMAT_RGB565;
    d.header.w = kWidth;
    d.header.h = height;
    d.header.stride = kWidth * 2;
    d.data_size = kWidth * height * 2;
    d.data = reinterpret_cast<const uint8_t*>(pixels);
    lv_image_set_src(image, &d);
    lv_obj_set_pos(image, 0, y);
}
}

bool TimerScreen::Tick(Snapshot status) {
    if (previous_ == status.remaining) return true;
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
        lv_screen_load(screen_);
    } else {
        DrawBand(pixels_, previous_, status.remaining, [&](int x, int width) {
            const lv_area_t area{x,kBandY,x+width-1,kBandY+kBandHeight-1};
            lv_obj_invalidate_area(digits_, &area);
        });
    }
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
        screen_ = digits_ = nullptr;
    }
    heap_caps_free(pixels_);
    pixels_ = nullptr;
    background_.data = band_.data = nullptr;
    previous_ = -1;
}
}  // namespace aura::timer
