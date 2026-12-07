#pragma once

#include <cstdint>

namespace aura::calendar {

struct Settings {
    bool enabled = true;
    bool sync = true;
    bool night = false;
    bool h24 = false;

    constexpr uint32_t Encode() const {
        return 0x10u | unsigned(enabled) | (unsigned(sync) << 1) |
               (unsigned(night) << 2) | (unsigned(h24) << 3);
    }
    static constexpr Settings Decode(uint32_t value) {
        if ((value & ~0xfu) != 0x10u)
            return {};
        return {bool(value & 1), bool(value & 2), bool(value & 4), bool(value & 8)};
    }
};

enum class Press { Ignore, ShowCalendar, OpenSettings, CloseSettings };

constexpr Press NextPress(bool enabled, bool shown, bool settings, bool standby) {
    if (settings)
        return Press::CloseSettings;
    if (shown || !enabled)
        return Press::OpenSettings;
    return standby ? Press::ShowCalendar : Press::Ignore;
}

constexpr bool KeepCalendar(bool selected, bool standby) {
    return selected && standby;
}

struct DateTime {
    int year = 0, month = 0, day = 0, weekday = 0, hour = 0, minute = 0;
    constexpr bool Valid() const {
        return year >= 2000 && year <= 9999 && month >= 1 && month <= 12 && day >= 1 &&
               day <= 31 && weekday >= 0 && weekday < 7 && hour >= 0 && hour < 24 &&
               minute >= 0 && minute < 60;
    }
};

constexpr bool IsNight(Settings settings, DateTime local) {
    return settings.sync && local.Valid() ? (local.hour < 6 || local.hour >= 18) : settings.night;
}

constexpr int DisplayHour(int hour, bool h24) { return h24 ? hour : (hour + 11) % 12 + 1; }

constexpr int Days(int year, int month) {
    constexpr int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return days[month - 1] + (leap && month == 2);
}

constexpr int SundayIndex(int year, int month) {
    constexpr int offsets[] = {0,3,2,5,0,3,5,1,4,6,2,4};
    year -= month < 3;
    return (year + year / 4 - year / 100 + year / 400 + offsets[month - 1] + 1) % 7;
}

constexpr int CalendarCell(int year, int month, int day) {
    return (SundayIndex(year, month) + 6) % 7 + day - 1;
}

constexpr bool DateChanged(DateTime a, DateTime b) {
    return a.year != b.year || a.month != b.month || a.day != b.day || a.weekday != b.weekday;
}
constexpr bool ClockChanged(DateTime a, DateTime b) {
    return a.Valid() != b.Valid() || a.hour != b.hour || a.minute != b.minute;
}

}  // namespace aura::calendar
