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

inline void Mask(uint16_t* frame, const uint8_t* bits, int x, int y, int w, int h,
                 int stride, uint16_t color) {
    for (int row=0; row<h; ++row) {
        for (int col=0; col<w; ++col) {
            const int i=row*stride + col*stride/w;
            const int a=(bits[i/4] >> (2*(i%4))) & 3;
            if (!a) continue;
            auto& pixel=frame[(y+row)*kWidth+x+col];
            const auto mix=[&](int shift,int mask) {
                return ((((pixel>>shift)&mask)*(3-a)+((color>>shift)&mask)*a+1)/3)<<shift;
            };
            pixel=mix(11,31)|mix(5,63)|mix(0,31);
        }
    }
}

inline void Text(uint16_t* frame, Rect rect, std::string_view text, uint16_t color) {
    const bool large=rect.h>=17;
    const int width=large?12:8, height=large?15:10;
    const int step=std::min(width+1,rect.w/int(text.size()));
    int x=rect.x+(rect.w-step*int(text.size())+1)/2;
    for(char c:text) {
        const auto index=std::string_view(kAlphabet).find(c);
        if(index!=std::string_view::npos)
            Mask(frame,large?kLargeMask[index]:kSmallMask[index],x+(c=='I'?step/4:0),rect.y+(rect.h-height)/2,
                 c=='I' ? (step-1)/2 : step-1,height,width,color);
        x+=step;
    }
}

constexpr Rect DigitRect(size_t column) {
    return {kDigitX[column], kDigits.y, column==2 ? 14 : 36, kDigits.h};
}

constexpr std::array<int, 5> ClockDigits(DateTime date, Settings options) {
    const auto hour = DisplayHour(date.hour, options.h24);
    return {hour / 10, hour % 10, 10, date.minute / 10, date.minute % 10};
}

inline void DrawDigit(uint16_t* frame, size_t column, int glyph, const Theme& theme) {
    const auto rect = DigitRect(column);
    Fill(frame, rect, Color(theme.Clock));
    Mask(frame,kDigitsMask[glyph],rect.x,rect.y,rect.w,rect.h,rect.w,Color(theme.Text));
}

inline void DrawMeridiem(uint16_t* frame, DateTime date, Settings options, const Theme& theme) {
    Fill(frame, kMeridiem, Color(theme.Clock));
    if (!options.h24)
        Text(frame, kMeridiem, date.hour < 12 ? "AM" : "PM", Color(theme.Muted));
}

inline void DrawDate(uint16_t* frame, DateTime date, const Theme& theme) {
    Fill(frame, kWeekdayInk, Color(theme.Clock));
    Fill(frame, kDateInk, Color(theme.Date));
    if (!date.Valid())
        return;
    char value[32];
    Text(frame, kWeekdayInk, kWeekdays[date.weekday], Color(theme.Text));
    std::snprintf(value, sizeof(value), "%02d %.3s %04d", date.day, kMonths[date.month - 1], date.year);
    Text(frame, kDateInk, value, Color(theme.Text));
}

inline void DrawClock(uint16_t* frame, DateTime date, Settings options, bool night) {
    const auto& theme = kThemes[night];
    DrawDate(frame, date, theme);
    Fill(frame, kDigits, Color(theme.Clock));
    Fill(frame, kMeridiem, Color(theme.Clock));
    if (!date.Valid()) {
        Text(frame, kSyncInk, "SYNCING TIME", Color(theme.Text));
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

constexpr uint32_t ColumnInk(int, const Theme& theme) {
    return theme.Text;
}

inline void DrawDay(uint16_t* frame, DateTime date, int day, const Theme& theme) {
    const int cell = CalendarCell(date.year, date.month, day);
    const auto rect = DayRect(cell);
    Fill(frame, rect, Color(theme.Month));
    auto ink = ColumnInk(cell % kColumns, theme);
    if (day == date.day) {
        RoundFill(frame, {rect.x+2, rect.y, rect.w-4, rect.h}, Color(theme.Today));
        ink = theme.TodayText;
    }
    char value[12];
    std::snprintf(value, sizeof(value), "%d", day);
    Text(frame, rect, value, Color(ink));
}

inline void DrawMonth(uint16_t* frame, DateTime date, bool night) {
    const auto& theme = kThemes[night];
    Fill(frame, kMonthHeading, Color(theme.Header));
    Fill(frame, kWeekStrip, Color(theme.Week));
    Fill(frame, kGrid, Color(theme.Month));
    if (!date.Valid()) {
        Text(frame, kMonthHeading, "MONTHLY CALENDAR", Color(theme.Text));
        Text(frame, kGrid, "WAITING FOR TIME", Color(theme.Muted));
        return;
    }
    char value[32];
    std::snprintf(value, sizeof(value), "%s %d", kMonths[date.month - 1], date.year);
    Text(frame, kMonthHeading, value, Color(theme.Text));
    for (int i = 0; i < kColumns; ++i) {
        Text(frame, {DayRect(i).x, kWeekStrip.y, kCellWidth, kWeekStrip.h},
             std::string_view("MTWTFSS" + i, 1), Color(ColumnInk(i, theme)));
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
