#pragma once

#include <lvgl.h>
#include "aura_calendar.h"

namespace aura::calendar {
class Petals;
class Screen {
public:
    bool Tick(int64_t ms);
    bool Night() const { return night_; }
    void Close(lv_obj_t* fallback);

private:
    lv_obj_t* screen_ = nullptr;
    lv_obj_t* image_ = nullptr;
    lv_image_dsc_t pixels_{};
    uint16_t* frame_ = nullptr;
    DateTime date_{};
    uint32_t settings_ = 0;
    int64_t check_at_ = 0;
    bool night_ = false;
    Petals* petals_ = nullptr;
    int64_t animate_at_ = 0;
    int interval_ms_ = 83;
    void Animate(int64_t ms);
};
}  // namespace aura::calendar
