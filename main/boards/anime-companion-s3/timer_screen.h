#pragma once
#include "timer_model.h"
#include <lvgl.h>

namespace aura::timer {
class TimerScreen {
public:
    bool Tick(Snapshot status, bool wake_ready);
    void Close(lv_obj_t* fallback);
private:
    lv_obj_t* screen_ = nullptr;
    lv_obj_t* digits_ = nullptr;
    lv_obj_t* dot_ = nullptr;
    bool ready_ = false;
    lv_image_dsc_t background_{}, band_{}, indicator_{};
    uint16_t* pixels_ = nullptr;
    int previous_ = -1;
};
}
