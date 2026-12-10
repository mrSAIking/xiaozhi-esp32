#pragma once

#include "calendar_render.h"
#include "timer_model.h"
#include <algorithm>
#include <array>
#include <cstdlib>

namespace aura::timer {
using calendar::Color;
using calendar::Fill;
using calendar::Rect;
using calendar::Text;
constexpr size_t kFrameBytes = calendar::kFrameBytes;
constexpr uint16_t kBackground = Color(0x08060e);
constexpr uint16_t kGlass = Color(0x100b19);
constexpr uint16_t kActive = Color(0xf5f2ff);
constexpr uint16_t kInactive = Color(0x281d37);
constexpr uint16_t kMuted = Color(0xb5a6c1);

struct DialPoint { int x, y, tx, ty; };
// Clockwise, beginning at twelve o'clock. Inner LEDs and outer ticks.
constexpr DialPoint kDial[] = {
    {160, 110, 160, 97},
    {174, 111, 175, 98},
    {187, 113, 190, 100},
    {201, 116, 205, 104},
    {214, 121, 219, 110},
    {226, 128, 232, 116},
    {238, 135, 245, 125},
    {248, 144, 257, 134},
    {258, 154, 268, 145},
    {267, 164, 277, 157},
    {274, 176, 286, 170},
    {281, 188, 292, 183},
    {286, 201, 298, 197},
    {289, 215, 302, 212},
    {291, 228, 304, 227},
    {292, 242, 305, 242},
    {291, 256, 304, 257},
    {289, 269, 302, 272},
    {286, 283, 298, 287},
    {281, 296, 292, 301},
    {274, 308, 286, 314},
    {267, 320, 277, 327},
    {258, 330, 268, 339},
    {248, 340, 257, 350},
    {238, 349, 245, 359},
    {226, 356, 232, 368},
    {214, 363, 219, 374},
    {201, 368, 205, 380},
    {187, 371, 190, 384},
    {174, 373, 175, 386},
    {160, 374, 160, 387},
    {146, 373, 145, 386},
    {133, 371, 130, 384},
    {119, 368, 115, 380},
    {106, 363, 101, 374},
    {94, 356, 88, 368},
    {82, 349, 75, 359},
    {72, 340, 63, 350},
    {62, 330, 52, 339},
    {53, 320, 43, 327},
    {46, 308, 34, 315},
    {39, 296, 28, 301},
    {34, 283, 22, 287},
    {31, 269, 18, 272},
    {29, 256, 16, 257},
    {28, 242, 15, 242},
    {29, 228, 16, 227},
    {31, 215, 18, 212},
    {34, 201, 22, 197},
    {39, 188, 28, 183},
    {46, 176, 34, 170},
    {53, 164, 43, 157},
    {62, 154, 52, 145},
    {72, 144, 63, 134},
    {82, 135, 75, 125},
    {94, 128, 88, 116},
    {106, 121, 101, 110},
    {119, 116, 115, 104},
    {133, 113, 130, 100},
    {146, 111, 145, 98}
};
constexpr int kSegments = int(sizeof(kDial) / sizeof(kDial[0]));
constexpr int kSteps = 4;
constexpr Rect kStatus{74, 307, 172, 30}, kHint{33, 426, 254, 39};
constexpr int kDigitX[] = {43, 77, 129, 163, 215, 249};
constexpr int kDigitY = 205;
constexpr unsigned kMasks[] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};

enum class Accent { Purple, Warning, Final, Complete };
struct Frame {
    std::array<int, 6> digits{};
    int units = 0, glow = 0;
    Accent accent = Accent::Purple;
};

constexpr uint16_t DialColor(Accent accent) {
    switch (accent) {
        case Accent::Complete: return Color(0x63e8b1);
        case Accent::Warning: return Color(0xffb650);
        case Accent::Final: return Color(0xff737d);
        default: return Color(0xb366ff);
    }
}

inline uint16_t Mix(uint16_t base, uint16_t light, int level) {
    const int back = 8 - level;
    const int r = ((base >> 11) * back + (light >> 11) * level) / 8;
    const int g = (((base >> 5) & 63) * back + ((light >> 5) & 63) * level) / 8;
    const int b = ((base & 31) * back + (light & 31) * level) / 8;
    return (r << 11) | (g << 5) | b;
}

constexpr Frame Pose(Snapshot status, int64_t now, bool animate, int glow_interval_ms = 200) {
    const int time = status.remaining;
    Frame plot{};
    plot.digits = {time / 36000, time / 3600 % 10, time / 600 % 6, time / 60 % 10,
                   time / 10 % 6, time % 10};
    if (status.state == Phase::Completed) {
        plot.accent = Accent::Complete;
        const auto age = now - status.completed_at;
        plot.units = kSegments * kSteps;
        const int step = int(age / (glow_interval_ms * 1000));
        plot.glow = animate && age < 1600000 ? (step < 4 ? step : std::max(0, 7 - step)) : 0;
    } else if (status.original > 0) {
        const int64_t full = status.original * kSecond;
        plot.units = int((status.remaining_us * kSegments * kSteps + full - 1) / full);
        if (time <= 10)
            plot.accent = time <= 3 ? Accent::Final : Accent::Warning;
        const int step = int(now / (glow_interval_ms * 1000) % 8);
        plot.glow = animate ? (step <= 4 ? step : 8 - step) : 0;
    }
    return plot;
}

constexpr Rect DigitBounds(int i) { return {kDigitX[i], kDigitY, 29, 61}; }
constexpr Rect LedBounds(int i) { return {kDial[i].x - 4, kDial[i].y - 4, 9, 9}; }
constexpr Rect TickBounds(int i) { return {kDial[i].tx - 2, kDial[i].ty - 2, 5, 5}; }

inline void SegmentH(uint16_t* frame, int x, int y, uint16_t ink) {
    for (int row = 0; row < 7; ++row) {
        const int inset = std::abs(3 - row);
        Fill(frame, {x + inset, y + row, 23 - 2 * inset, 1}, ink);
    }
}

inline void SegmentV(uint16_t* frame, int x, int y, uint16_t ink) {
    for (int col = 0; col < 6; ++col) {
        const int inset = std::abs(2 - col);
        Fill(frame, {x + col, y + inset, 1, 24 - 2 * inset}, ink);
    }
}

inline void DrawDigit(uint16_t* frame, int i, int digit) {
    const auto bounds = DigitBounds(i);
    const auto mask = kMasks[digit];
    const auto ink = [mask](int bit) { return mask & (1u << bit) ? kActive : kInactive; };
    Fill(frame, bounds, kGlass);
    const int x = bounds.x, y = bounds.y;
    SegmentH(frame, x+3, y, ink(0));
    SegmentV(frame, x+23, y+6, ink(1));
    SegmentV(frame, x+23, y+31, ink(2));
    SegmentH(frame, x+3, y+53, ink(3));
    SegmentV(frame, x, y+31, ink(4));
    SegmentV(frame, x, y+6, ink(5));
    SegmentH(frame, x+3, y+26, ink(6));
}

constexpr int Level(Frame pose, int i) { return std::clamp(pose.units - i * kSteps, 0, kSteps); }

inline void DrawLed(uint16_t* frame, Frame pose, int i) {
    const auto rect = LedBounds(i);
    const int level = Level(pose, i);
    const auto track = Color(0x261638);
    const auto ink = Mix(track, DialColor(pose.accent), 2 * level);
    for (int row = 0; row < rect.h; ++row) {
        const int inset = row == 0 || row == 8 ? 3 : row == 1 || row == 7 ? 1 : 0;
        Fill(frame, {rect.x + inset, rect.y + row, rect.w - 2 * inset, 1}, ink);
    }
}

inline void DrawTick(uint16_t* frame, Frame pose, int i) {
    const auto rect = TickBounds(i);
    const auto tint = i % 5 == 0 ?
        Mix(Color(0x241832), DialColor(pose.accent), 1 + pose.glow) : Color(0x39264b);
    Fill(frame, {rect.x+2, rect.y, 1, rect.h}, tint);
    Fill(frame, {rect.x, rect.y+2, rect.w, 1}, tint);
}

inline void DrawStatus(uint16_t* frame, Frame pose) {
    Fill(frame, kStatus, kBackground);
    if (pose.accent == Accent::Complete) {
        const auto ink = DialColor(pose.accent);
        Text(frame, {73, 309, 169, 28}, "TIME'S UP", 3, 3, ink);
        Fill(frame, {153, 312, 4, 3}, ink);
        Fill(frame, {153, 315, 2, 2}, ink);
        Fill(frame, {242, 312, 3, 14}, ink);
        Fill(frame, {242, 330, 3, 3}, ink);
    } else {
        Text(frame, kStatus, pose.accent == Accent::Purple ? "TIMER RUNNING" : "FINAL SECONDS",
             2, 2, DialColor(pose.accent));
    }
    Fill(frame, kHint, kBackground);
    Text(frame, {40, 428, 240, 19}, pose.accent == Accent::Complete ? "PRESS BOOT" : "HEY BUDDY",
         2, 2, DialColor(pose.accent));
    Text(frame, {40, 449, 240, 19}, "SAY CANCEL TIMER", 2, 2, kMuted);
}

inline void DrawFrame(uint16_t* frame, Frame pose) {
    Fill(frame, {0, 0, 320, 480}, kBackground);
    const auto trim = Color(0x231138), accent = Color(0x9358d8);
    for (int side : {9, 310}) {
        Fill(frame, {side, 14, 1, 451}, trim);
        Fill(frame, {side, 23, 1, 52}, accent);
        Fill(frame, {side, 405, 1, 52}, accent);
    }
    Fill(frame, {10, 14, 300, 1}, trim);
    Fill(frame, {10, 465, 300, 1}, trim);
    for (int x : {36, 243}) {
        Fill(frame, {x, 31, 40, 1}, trim);
        Fill(frame, {x+15, 30, 10, 3}, accent);
    }
    Text(frame, {80, 21, 160, 22}, "PROJECT AURA", 2, 2, kMuted);
    Text(frame, {70, 50, 180, 25}, "TIMER", 3, 3, kActive);
    Fill(frame, {130, 83, 60, 2}, accent);
    Fill(frame, {35, 195, 250, 85}, kGlass);
    Fill(frame, {35, 195, 250, 1}, trim);
    Fill(frame, {35, 279, 250, 1}, trim);
    for (int x : {116, 202}) {
        Fill(frame, {x, 220, 6, 6}, kActive);
        Fill(frame, {x, 242, 6, 6}, kActive);
    }
    Text(frame, {40, 278, 70, 20}, "HR", 2, 2, kMuted);
    Text(frame, {125, 278, 70, 20}, "MIN", 2, 2, kMuted);
    Text(frame, {211, 278, 70, 20}, "SEC", 2, 2, kMuted);
    Fill(frame, {110, 407, 100, 1}, trim);
    // Pixel microphone above the voice hint.
    Fill(frame, {157, 414, 6, 8}, accent);
    Fill(frame, {154, 420, 2, 4}, accent);
    Fill(frame, {164, 420, 2, 4}, accent);
    Fill(frame, {156, 424, 8, 1}, accent);
    for (int i = 0; i < kSegments; ++i) {
        DrawLed(frame, pose, i);
        DrawTick(frame, pose, i);
    }
    for (int i = 0; i < 6; ++i)
        DrawDigit(frame, i, pose.digits[i]);
    DrawStatus(frame, pose);
}

template<class Invalidate>
void DrawChanges(uint16_t* frame, Frame previous, Frame next, Invalidate invalidate) {
    for (int i = 0; i < 6; ++i) {
        if (previous.digits[i] != next.digits[i]) {
            DrawDigit(frame, i, next.digits[i]);
            invalidate(DigitBounds(i));
        }
    }
    const bool accent_changed = previous.accent != next.accent;
    Rect sector{};
    const auto mark_ring = [&](Rect rect) {
        if (!accent_changed) {
            invalidate(rect);
            return;
        }
        if (!sector.w) {
            sector = rect;
            return;
        }
        const int left = std::min(sector.x, rect.x), top = std::min(sector.y, rect.y);
        sector = {left, top, std::max(sector.x + sector.w, rect.x + rect.w) - left,
                  std::max(sector.y + sector.h, rect.y + rect.h) - top};
    };
    for (int i = 0; i < kSegments; ++i) {
        const int level = Level(next, i), old_level = Level(previous, i);
        if (old_level != level || (accent_changed && level != 0)) {
            DrawLed(frame, next, i);
            mark_ring(LedBounds(i));
        }
        if (i % 5 == 0 && (accent_changed || previous.glow != next.glow)) {
            DrawTick(frame, next, i);
            mark_ring(TickBounds(i));
        }
        if (accent_changed && i % 8 == 7 && sector.w) {
            invalidate(sector);
            sector = {};
        }
    }
    if (sector.w)
        invalidate(sector);
    if (accent_changed) {
        DrawStatus(frame, next);
        invalidate(kStatus);
        invalidate(kHint);
    }
}

}  // namespace aura::timer
