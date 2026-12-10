#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace micro_wake {
inline constexpr unsigned kDefaultThreshold = 8500;
inline constexpr unsigned kWindowLength = 3;
inline constexpr unsigned kProbabilityScale = 256 * kWindowLength;
static_assert(kProbabilityScale < (1u << 10));

class ScoreWindow {
public:
    unsigned Push(uint8_t score) {
        total_ = total_ - history_[next_] + score;
        history_[next_] = score;
        next_ = (next_ + 1) % kWindowLength;
        if (count_ < kWindowLength) ++count_;
        return count_ == kWindowLength ? total_ : 0;
    }
    void Reset() { *this = {}; }

private:
    std::array<uint8_t, kWindowLength> history_{};
    unsigned count_ = 0, next_ = 0, total_ = 0;
};

constexpr bool MeetsThreshold(unsigned sum, unsigned cutoff) {
    return sum * 10000 >= cutoff * kProbabilityScale;
}

constexpr unsigned ConfidenceBasisPoints(unsigned sum) {
    return (sum * 10000 + kProbabilityScale / 2) / kProbabilityScale;
}

// One atomic carries the current audio generation and a single detection.
// Invalidating flushes the event without racing a worker finishing Invoke().
class StreamGeneration {
public:
    uint32_t Current() const { return state_.load() >> kScoreBits; }

    void Invalidate() {
        auto state = state_.load();
        while (!state_.compare_exchange_weak(state, (state & ~kScoreMask) + (1u << kScoreBits))) {}
    }

    bool Publish(uint32_t generation, unsigned sum) {
        uint32_t empty = generation << kScoreBits;
        return state_.compare_exchange_strong(empty, empty | sum);
    }

    unsigned Take(uint32_t generation) {
        auto state = state_.load();
        const unsigned sum = state & kScoreMask;
        if (!sum || (state >> kScoreBits) != generation ||
            !state_.compare_exchange_strong(state, state & ~kScoreMask)) return 0;
        return sum;
    }

private:
    static constexpr unsigned kScoreBits = 10;
    static constexpr uint32_t kScoreMask = (1u << kScoreBits) - 1;
    std::atomic<uint32_t> state_{0};
};
}  // namespace micro_wake
