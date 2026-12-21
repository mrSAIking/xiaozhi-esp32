#pragma once

#include <atomic>
#include <cstdint>
#include <lvgl.h>
#include <mutex>

namespace aura::saver {
enum class Presentation { Waiting, Visible, Failed };
class MediaScreen {
public:
    // Consume a detached RGB565 frame. No LVGL object may reference it.
    void OfferFrame(uint16_t* frame);
    Presentation Tick(uint32_t revision);
    void Close(lv_obj_t* fallback);
    void RefreshComplete();
    bool Decoding() const { return running_.load(); }

private:
    void Decode(uint32_t revision);
    std::atomic<uint32_t> wanted_{0};
    std::atomic<bool> running_{false}, failed_{false};
    std::mutex frame_mutex_;
    std::atomic<uint16_t*> spare_{nullptr};
    uint16_t* ready_ = nullptr;  // Owned by the mailbox until the LVGL task takes it.
    uint16_t* front_ = nullptr;
    lv_obj_t* screen_ = nullptr;
    lv_image_dsc_t descriptor_{};
    int64_t refresh_started_ = 0;
};
}  // namespace aura::saver
