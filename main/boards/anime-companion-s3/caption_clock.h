#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace aura {
// The network cursor advances only for accepted conversation audio. One is
// the first millisecond, zero denotes unrelated playback (prompts, music).
class CaptionClock {
public:
    std::atomic<uint32_t> incoming{1};

    void Publish(uint32_t position, int64_t start, unsigned duration) {
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock || !position || !duration) return;
        start = std::max(start, next_);
        frames_[write_++ % 8] = {start, position, duration};
        next_ = start + duration;
    }

    uint32_t Read(int64_t now) {
        std::lock_guard lock(mutex_);
        const Frame* last = nullptr;
        for (const auto& f : frames_)
            if (f.position && f.start <= now && (!last || f.start > last->start))
                last = &f;
        // Never cross into a new sentence on an underrun.
        return last ? last->position + std::min<int64_t>(now - last->start, last->length - 1) : 0;
    }
private:
    struct Frame { int64_t start; uint32_t position, length; };
    Frame frames_[8]{};
    unsigned write_ = 0;
    int64_t next_ = 0;
    std::mutex mutex_;
};
inline CaptionClock speech;
}
