#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace aura::saver {
enum class Result { Ok, Invalid, Busy, Memory, Interrupted, Checksum };

// Exactly one session image. LVGL holds the reader flag until it has detached
// the descriptor. Only the HTTP writer may wait, allocate or modify pixels.
class RgbWallpaper {
    std::atomic<bool> writing_{false}, reading_{false}, valid_{false};
    uint8_t* pixels_ = nullptr;
    struct Writer {
        std::atomic<bool>& flag;
        ~Writer() { flag = false; }
    };
public:
    static constexpr size_t bytes = 320u * 480u * 2u;
    bool Ready() const { return !writing_ && valid_; }
    const uint8_t* Acquire() {
        if (reading_.exchange(true)) return nullptr;
        if (Ready()) return pixels_;
        Release();
        return nullptr;
    }
    void Release() { reading_ = false; }

    static uint32_t Crc(const uint8_t* data, size_t size, uint32_t previous = 0) {
        uint32_t crc = ~previous;
        for (size_t i=0; i<size; ++i) {
            crc ^= data[i];
            for (int j=0; j<8; ++j)
                crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
        }
        return ~crc;
    }

    template<class Free>
    Result Clear(Free free_pixels) {
        if (writing_.exchange(true)) return Result::Busy;
        Writer guard{writing_};
        if (reading_) return Result::Busy;
        valid_ = false;
        if (pixels_) free_pixels(pixels_);
        pixels_ = nullptr;
        return Result::Ok;
    }

    template<class Receive, class Alloc, class Free>
    Result Upload(unsigned width, unsigned height, size_t length, uint32_t checksum,
                  Receive receive, Alloc allocate, Free free_pixels,
                  void (*wait_for_display)() = nullptr) {
        if (width != 320 || height != 480 || length != bytes) return Result::Invalid;
        if (writing_.exchange(true)) return Result::Busy;
        Writer guard{writing_};
        // Ready() is now false. A visible image will retire on the next UI tick.
        if (wait_for_display)
            for (int i=0; i<150 && reading_; ++i) wait_for_display();
        if (reading_) return Result::Busy;
        valid_ = false;
        if (!pixels_) pixels_ = allocate();
        if (!pixels_) return Result::Memory;
        Result error = Result::Interrupted;
        size_t offset = 0;
        uint32_t crc = 0;
        while (offset < bytes) {
            const auto requested = std::min<size_t>(1024, bytes-offset);
            const int got = receive(pixels_+offset, requested);
            if (got <= 0 || size_t(got) > requested) break;
            crc = Crc(pixels_ + offset, size_t(got), crc);
            offset += size_t(got);
        }
        if (offset == bytes) {
            if (crc == checksum) {
                valid_ = true;
                return Result::Ok;
            }
            error = Result::Checksum;
        }
        free_pixels(pixels_);
        pixels_ = nullptr;
        return error;
    }
};

inline RgbWallpaper wallpaper;
inline std::atomic<bool> use_image{false};
inline bool ImageSelected() { return use_image && wallpaper.Ready(); }
}  // namespace aura::saver
