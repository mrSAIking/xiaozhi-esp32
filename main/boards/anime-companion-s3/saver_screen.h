#pragma once
#include "saver_format.h"

#include <atomic>
#include <lvgl.h>
#include <mutex>

namespace aura::saver {
enum class Presentation { Waiting, Visible, Failed };
class MediaScreen {
public:
    Presentation Tick(Kind kind);
    void Close(lv_obj_t* fallback);
    void Refreshed(int64_t now);

private:
    void Decode();
    std::atomic<int> wanted_{-1};
    std::atomic<bool> running_{false}, failed_{false};
    std::atomic<int64_t> transfer_us_{0};
    std::mutex frame_mutex_;
    const uint16_t* ready_ = nullptr;
    uint16_t* front_ = nullptr;
    lv_obj_t *screen_ = nullptr, *image_ = nullptr;
    lv_image_dsc_t descriptor_{};
    int64_t publish_at_ = 0, stats_at_ = 0;
    unsigned frames_ = 0;
};
}  // namespace aura::saver
