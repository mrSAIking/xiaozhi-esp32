#pragma once

#include "aura_calendar.h"
#include <algorithm>
#include <cstdio>
#include <string_view>

namespace aura::calendar {
constexpr int kWidth = 320, kHeight = 480;
constexpr size_t kFrameBytes = kWidth * kHeight * sizeof(uint16_t);
struct Rect { int x, y, w, h; };
constexpr Rect kClock{27, 42, 266, 104}, kMonth{27, 177, 266, 192};
constexpr Rect kDigits{27, 62, 266, 57};

constexpr uint16_t Color(uint32_t rgb) {
    return ((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 0x1f);
}

struct Ink {
    uint16_t panel, text, accent, quiet, today;
};
constexpr Ink Palette(bool night) {
    return night ? Ink{Color(0x211b3b), Color(0xeee8ff), Color(0xc4a9ff), Color(0xb1a6d2), Color(0x694ba8)}
                 : Ink{Color(0xf4f0ff), Color(0x252044), Color(0x673c96), Color(0x675280), Color(0xe9a0f5)};
}

inline void Fill(uint16_t* frame, Rect rect, uint16_t color) {
    for (int y = rect.y; y < rect.y + rect.h; ++y)
        std::fill_n(frame + y * kWidth + rect.x, rect.w, color);
}

// Five-column uppercase LCD characters. Each hexadecimal value encodes one row.
inline constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:-";
inline constexpr uint8_t kGlyphs[][7] = {
    {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
    {7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
    {14,27,27,27,27,27,14},{4,12,4,4,4,4,14},{30,3,3,14,24,24,31},
    {30,3,3,14,3,3,30},{19,19,19,31,3,3,3},{31,24,24,30,3,3,30},
    {14,24,24,30,27,27,14},{31,3,6,6,12,12,12},{14,27,27,14,27,27,14},
    {14,27,27,15,3,3,14},{0,4,4,0,4,4,0},{0,0,0,31,0,0,0},
};

inline void Text(uint16_t* frame, std::string_view text, int center, int y, int scale, uint16_t color) {
    int x = center - (int(text.size()) * 6 - 1) * scale / 2;
    for (char c : text) {
        const auto glyph = kAlphabet.find(c);
        if (glyph != std::string_view::npos) {
            for (int row = 0; row < 7; ++row) {
                for (int col = 0; col < 5; ++col) {
                    if (kGlyphs[glyph][row] & (16 >> col))
                        Fill(frame, {x + col * scale, y + row * scale, scale, scale}, color);
                }
            }
        }
        x += 6 * scale;
    }
}

inline constexpr const char* kWeekdays[] = {"SUNDAY","MONDAY","TUESDAY","WEDNESDAY","THURSDAY","FRIDAY","SATURDAY"};
inline constexpr const char* kMonths[] = {"JANUARY","FEBRUARY","MARCH","APRIL","MAY","JUNE","JULY","AUGUST","SEPTEMBER","OCTOBER","NOVEMBER","DECEMBER"};

inline void DrawClock(uint16_t* frame, DateTime date, Settings settings, bool night, bool redraw_date) {
    const auto ink = Palette(night);
    Fill(frame, redraw_date ? kClock : kDigits, ink.panel);
    if (!date.Valid()) {
        Text(frame, "SYNCING TIME", 160, 85, 3, ink.text);
        return;
    }
    char value[32];
    if (redraw_date) {
        Text(frame, kWeekdays[date.weekday], 160, 45, 2, ink.accent);
        std::snprintf(value, sizeof(value), "%02d %.3s %04d", date.day, kMonths[date.month - 1], date.year);
        Text(frame, value, 160, 126, 2, ink.quiet);
    }
    std::snprintf(value, sizeof(value), "%02d:%02d", DisplayHour(date.hour, settings.h24), date.minute);
    Text(frame, value, settings.h24 ? 160 : 144, 68, 7, ink.text);
    if (!settings.h24)
        Text(frame, date.hour < 12 ? "AM" : "PM", 268, 101, 2, ink.accent);
}

inline void DrawMonth(uint16_t* frame, DateTime date, bool night) {
    const auto ink = Palette(night);
    Fill(frame, kMonth, ink.panel);
    if (!date.Valid()) {
        Text(frame, "MONTHLY CALENDAR", 160, 187, 2, ink.accent);
        Text(frame, "AWAITING LOCAL TIME", 160, 251, 2, ink.quiet);
        return;
    }
    char value[32];
    std::snprintf(value, sizeof(value), "%s %d", kMonths[date.month - 1], date.year);
    Text(frame, value, 160, 184, 2, ink.accent);
    Fill(frame, {38, 206, 244, 1}, ink.quiet);
    for (int i = 0; i < 7; ++i)
        Text(frame, std::string_view("SMTWTFS" + i, 1), 46 + 38 * i, 213, 2, ink.quiet);
    for (int day = 1; day <= Days(date.year, date.month); ++day) {
        const int cell = CalendarCell(date.year, date.month, day);
        const int x = 46 + 38 * (cell % 7), y = 239 + 21 * (cell / 7);
        if (day == date.day) {
            Fill(frame, {x - 15, y + 1, 30, 12}, ink.today);
            Fill(frame, {x - 13, y - 1, 26, 16}, ink.today);
            Fill(frame, {x - 11, y - 2, 22, 18}, ink.today);
        }
        std::snprintf(value, sizeof(value), "%d", day);
        Text(frame, value, x, y, 2, ink.text);
    }
}
}  // namespace aura::calendar
