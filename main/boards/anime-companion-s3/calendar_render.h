#pragma once

#include "aura_calendar.h"
#include "calendar_design.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>

namespace aura::calendar {
constexpr int kWidth = 320, kHeight = 480;
constexpr size_t kFrameBytes = kWidth * kHeight * sizeof(uint16_t);

constexpr uint16_t Color(uint32_t rgb) {
    return ((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 0x1f);
}

inline void Fill(uint16_t* frame, Rect rect, uint16_t color) {
    for (int y = rect.y; y < rect.y + rect.h; ++y)
        std::fill_n(frame + y * kWidth + rect.x, rect.w, color);
}

inline void RoundFill(uint16_t* frame, Rect rect, uint16_t color) {
    for (int row = 0; row < rect.h; ++row) {
        const int edge = std::min(row, rect.h - 1 - row);
        const int inset = edge == 0 ? 3 : edge == 1 ? 1 : 0;
        Fill(frame, {rect.x + inset, rect.y + row, rect.w - 2 * inset, 1}, color);
    }
}

template<size_t Height>
void Glyph(uint16_t* frame, const uint8_t (&rows)[Height], int x, int y,
           int width, int sx, int sy, uint16_t color) {
    for (size_t row = 0; row < Height; ++row) {
        for (int col = 0; col < width; ++col) {
            if (rows[row] & (1 << (width - 1 - col)))
                Fill(frame, {x + col * sx, y + int(row) * sy, sx, sy}, color);
        }
    }
}

inline void Text(uint16_t* frame, Rect rect, std::string_view text, int sx, int sy, uint16_t color) {
    int x = rect.x + (rect.w - (int(text.size()) * 6 - 1) * sx) / 2;
    const int y = rect.y + (rect.h - 7 * sy) / 2;
    for (char c : text) {
        const auto glyph = std::string_view(kAlphabet).find(c);
        if (glyph != std::string_view::npos)
            Glyph(frame, kGlyphs[glyph], x, y, 5, sx, sy, color);
        x += 6 * sx;
    }
}

constexpr Rect DigitRect(size_t column) {
    return {kDigitX[column], kDigits.y, (column == 2 ? 3 : 8) * kDigitScale, kDigits.h};
}

constexpr std::array<int, 5> ClockDigits(DateTime date, Settings options) {
    const auto hour = DisplayHour(date.hour, options.h24);
    return {hour / 10, hour % 10, 10, date.minute / 10, date.minute % 10};
}

inline void DrawDigit(uint16_t* frame, size_t column, int glyph, const Theme& theme) {
    const auto rect = DigitRect(column);
    Fill(frame, rect, Color(theme.Clock));
    Glyph(frame, kBigGlyphs[glyph], rect.x, rect.y, rect.w / kDigitScale,
          kDigitScale, kDigitScale, Color(theme.Text));
}

inline void DrawMeridiem(uint16_t* frame, DateTime date, Settings options, const Theme& theme) {
    Fill(frame, kMeridiem, Color(theme.Clock));
    if (!options.h24)
        Text(frame, kMeridiem, date.hour < 12 ? "AM" : "PM", 2, 2, Color(theme.Muted));
}

inline void DrawDate(uint16_t* frame, DateTime date, const Theme& theme) {
    Fill(frame, kWeekdayInk, Color(theme.Clock));
    Fill(frame, kDateInk, Color(theme.Date));
    if (!date.Valid())
        return;
    char value[32];
    Text(frame, kWeekdayInk, kWeekdays[date.weekday], 3, 3, Color(theme.Text));
    std::snprintf(value, sizeof(value), "%02d %.3s %04d", date.day, kMonths[date.month - 1], date.year);
    Text(frame, kDateInk, value, 2, 2, Color(theme.Text));
}

inline void DrawClock(uint16_t* frame, DateTime date, Settings options, bool night) {
    const auto& theme = kThemes[night];
    DrawDate(frame, date, theme);
    Fill(frame, kSyncInk, Color(theme.Clock));
    Fill(frame, kDigits, Color(theme.Clock));
    Fill(frame, kMeridiem, Color(theme.Clock));
    if (!date.Valid()) {
        Text(frame, kSyncInk, "SYNCING TIME", 3, 3, Color(theme.Text));
        return;
    }
    const auto digits = ClockDigits(date, options);
    for (size_t i = 0; i < digits.size(); ++i)
        DrawDigit(frame, i, digits[i], theme);
    DrawMeridiem(frame, date, options, theme);
}

template<class Invalidate>
void UpdateClock(uint16_t* frame, DateTime before, DateTime after, Settings old_settings,
                 Settings settings, bool night, Invalidate invalidate) {
    if (before.Valid() != after.Valid()) {
        DrawClock(frame, after, settings, night);
        invalidate(kClock);
        return;
    }
    if (!after.Valid())
        return;
    const auto& theme = kThemes[night];
    if (DateChanged(before, after)) {
        DrawDate(frame, after, theme);
        invalidate(kWeekdayInk);
        invalidate(kDateInk);
    }
    const auto previous = ClockDigits(before, old_settings);
    const auto next = ClockDigits(after, settings);
    for (size_t i = 0; i < next.size(); ++i) {
        if (previous[i] != next[i]) {
            DrawDigit(frame, i, next[i], theme);
            invalidate(DigitRect(i));
        }
    }
    if (old_settings.h24 != settings.h24 ||
        (!settings.h24 && (before.hour < 12) != (after.hour < 12))) {
        DrawMeridiem(frame, after, settings, theme);
        invalidate(kMeridiem);
    }
}

constexpr Rect DayRect(int cell) {
    return {kGrid.x + kCellWidth * (cell % kColumns), kGrid.y + kCellHeight * (cell / kColumns),
            kCellWidth, kCellHeight};
}

constexpr uint32_t ColumnInk(int column, const Theme& theme) {
    return column == 5 ? theme.Saturday : column == 6 ? theme.Sunday : theme.Text;
}

inline void DrawDay(uint16_t* frame, DateTime date, int day, const Theme& theme) {
    const int cell = CalendarCell(date.year, date.month, day);
    const auto rect = DayRect(cell);
    Fill(frame, rect, Color(theme.Month));
    auto ink = ColumnInk(cell % kColumns, theme);
    if (day == date.day) {
        RoundFill(frame, {rect.x+1, rect.y+1, rect.w-2, rect.h-2}, Color(theme.TodayEdge));
        RoundFill(frame, {rect.x+2, rect.y+2, rect.w-4, rect.h-4}, Color(theme.Today));
        ink = theme.TodayText;
    }
    char value[12];
    std::snprintf(value, sizeof(value), "%d", day);
    Text(frame, rect, value, 2, 2, Color(ink));
}

inline void DrawMonth(uint16_t* frame, DateTime date, bool night) {
    const auto& theme = kThemes[night];
    Fill(frame, kMonthHeading, Color(theme.Header));
    Fill(frame, kWeekStrip, Color(theme.Week));
    Fill(frame, kGrid, Color(theme.Month));
    if (!date.Valid()) {
        Text(frame, kMonthHeading, "MONTHLY CALENDAR", 2, 3, Color(theme.Text));
        Text(frame, kGrid, "WAITING FOR TIME", 2, 2, Color(theme.Muted));
        return;
    }
    char value[32];
    std::snprintf(value, sizeof(value), "%s %d", kMonths[date.month - 1], date.year);
    Text(frame, kMonthHeading, value, 2, 3, Color(theme.Text));
    for (int i = 0; i < kColumns; ++i) {
        Text(frame, {DayRect(i).x, kWeekStrip.y, kCellWidth, kWeekStrip.h},
             std::string_view("MTWTFSS" + i, 1), 2, 2, Color(ColumnInk(i, theme)));
    }
    for (int day = 1; day <= Days(date.year, date.month); ++day)
        DrawDay(frame, date, day, theme);
}

template<class Invalidate>
void UpdateMonth(uint16_t* frame, DateTime before, DateTime after, bool night, Invalidate invalidate) {
    if (before.Valid() != after.Valid() ||
        (after.Valid() && (before.year != after.year || before.month != after.month))) {
        DrawMonth(frame, after, night);
        invalidate(kMonth);
    } else if (after.Valid() && before.day != after.day) {
        for (const int day : {before.day, after.day}) {
            DrawDay(frame, after, day, kThemes[night]);
            invalidate(DayRect(CalendarCell(after.year, after.month, day)));
        }
    }
}
}  // namespace aura::calendar
