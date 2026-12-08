#pragma once

#include "timer_render.h"
#include <lvgl.h>

namespace aura::timer {
class TimerScreen {
public:
    bool Tick(Snapshot status, int64_t now, bool animate);
    void Close(lv_obj_t* fallback);
    void RefreshComplete(int64_t now);

private:
    lv_obj_t* screen_ = nullptr;
    lv_obj_t* image_ = nullptr;
    lv_image_dsc_t image_data_{};
    uint16_t* pixels_ = nullptr;
    int64_t due_ = 0, redraw_started_ = 0;
    int glow_ms_ = 200;
    Frame pose_{};
};
}  // namespace aura::timer
