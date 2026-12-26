#pragma once

#include <atomic>
#include <cstdint>

namespace aura::strip_probe {
constexpr int Width = 320, Height = 480, Rows = 5;
constexpr int Bytes = Width * Rows * 2, DmaBytes = Width * Rows * 3;
static_assert(Height % Rows == 0 && Bytes + DmaBytes == 8000);

// Only the LVGL task owns the cursor and touches panel memory.
inline std::atomic<bool> requested{false}, owned{false};
inline std::atomic<bool> stored{false};
inline std::atomic<bool> reserved{false}, storage_busy{false};
inline std::atomic<int> read_us{0}, verify_us{0};
inline std::atomic<const char*> issue{nullptr};
// Exclude both portal servers and the LVGL reader without waiting on either task.
inline std::atomic_flag gate = ATOMIC_FLAG_INIT;
struct StorageLease {
    bool acquired = false;
    StorageLease() {
        if (gate.test_and_set()) return;
        if (requested || owned || reserved) gate.clear();
        else acquired = true;
    }
    StorageLease(const StorageLease&) = delete;
    StorageLease& operator=(const StorageLease&) = delete;
    ~StorageLease() { if (acquired) gate.clear(); }
};
inline bool Start(bool flash=false) {
    StorageLease lease;
    if (!lease.acquired) return false;
    stored = flash;
    issue = nullptr;
    requested = true;
    return true;
}
inline bool Cancel() { reserved=false; return requested.exchange(false); }

inline uint16_t Pixel(int x, int y) {
    if (x == 0 || x == Width-1 || y == 0 || y == Height-1) return 0xffff;
    if (y < 32 || y >= Height-32) {
        if (x < 32) return y < 32 ? 0xf800 : 0x001f;
        if (x >= Width-32) return y < 32 ? 0x07e0 : 0xffe0;
        // Up arrow at the top, horizontal line pairs at the bottom.
        if (y < 32) return (y < 17 ? x >= 160-y && x <= 160+y : x >= 157 && x <= 163) ? 0xffff : 0;
        return y & 1 ? 0xffff : 0;
    }
    if (y < 128) {
        constexpr uint16_t bars[] = {0xffff,0xffe0,0x07ff,0x07e0,0xf81f,0xf800,0x001f,0};
        return bars[x / 40];
    }
    const int r = x * 31 / 319, g = x * 63 / 319;
    if (y < 192) return r << 11;
    if (y < 256) return g << 5;
    if (y < 320) return r;
    if (y < 384) return (r << 11) | (g << 5) | r;
    return x & 1 ? 0xffff : 0;
}

struct Cursor {
    int y = 0;
    template<class Submit>
    bool Step(uint16_t* pixels, Submit submit) {
        if (!requested.load() || y >= Height) return false;
        for (int row = 0; row < Rows; ++row)
            for (int x = 0; x < Width; ++x)
                pixels[row * Width + x] = Pixel(x, y + row);
        return Send(submit);
    }
    template<class Submit>
    bool Send(Submit submit) {
        if (!requested.load() || y >= Height) return false;
        submit(y); // synchronous, including DMA completion
        y += Rows;
        return true;
    }
};

// Three small samples published to the dashboard for battery-powered tests.
struct Sample {
    std::atomic<int> free{0}, largest{0}, psram{0};
};
inline Sample samples[3];
inline std::atomic<int> rows{0}, elapsed{0}, spi{0}, prepare{0};
}  // namespace aura::strip_probe
