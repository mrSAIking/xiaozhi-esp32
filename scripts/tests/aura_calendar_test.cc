#include "calendar_render.h"
#include <cassert>
#include <vector>

using namespace aura::calendar;
int main() {
    static_assert(NextPress(true, false, false, true) == Press::ShowCalendar);
    static_assert(NextPress(true, true, false, true) == Press::OpenSettings);
    static_assert(NextPress(true, false, true, false) == Press::CloseSettings);
    static_assert(NextPress(false, false, false, true) == Press::OpenSettings);
    static_assert(NextPress(true, false, false, false) == Press::Ignore);
    static_assert(!KeepCalendar(false, true));
    static_assert(!KeepCalendar(true, false));
    static_assert(KeepCalendar(true, true));
    static_assert(Settings::Decode(0).Encode() == Settings{}.Encode());
    constexpr Settings custom{false, false, true, true};
    static_assert(Settings::Decode(custom.Encode()).night);
    static_assert(Settings::Decode(custom.Encode()).h24);
    static_assert(!Settings::Decode(custom.Encode()).enabled);
    static_assert(!Settings::Decode(custom.Encode()).sync);
    static_assert(Days(2023, 2) == 28 && Days(2024, 2) == 29);
    static_assert(Days(1900, 2) == 28 && Days(2000, 2) == 29);
    static_assert(Days(2026, 4) == 30 && Days(2026, 12) == 31);
    static_assert(SundayIndex(2026, 8) == 6 && CalendarCell(2026, 8, 31) == 36);
    static_assert(SundayIndex(2026, 12) == 2 && SundayIndex(2027, 1) == 5);
    constexpr DateTime early{2026, 12, 7, 1, 5, 59};
    constexpr DateTime morning{2026, 12, 7, 1, 6, 0};
    constexpr DateTime afternoon{2026, 12, 7, 1, 17, 59};
    constexpr DateTime evening{2026, 12, 7, 1, 18, 0};
    static_assert(IsNight(Settings{}, early) && !IsNight(Settings{}, morning));
    static_assert(!IsNight(Settings{}, afternoon) && IsNight(Settings{}, evening));
    static_assert(IsNight(custom, morning) && !IsNight({true, false, false, false}, evening));
    static_assert(!IsNight(Settings{}, {}) && IsNight(custom, {}));
    static_assert(DisplayHour(0, false) == 12 && DisplayHour(0, true) == 0);
    static_assert(DisplayHour(12, false) == 12 && DisplayHour(23, false) == 11);
    static_assert(ClockChanged(early, morning) && !DateChanged(early, morning));
    static_assert(DateChanged(afternoon, {2026, 12, 8, 2, 0, 0}));
    static_assert(DateChanged(evening, {2027, 1, 1, 5, 0, 0}));
    static_assert(DateChanged({}, evening) && ClockChanged({}, evening));
    static_assert(!DateChanged(morning, morning) && !ClockChanged(morning, morning));

    for (bool night : {false, true}) {
        std::vector<uint16_t> frame(kWidth * kHeight, 0x1234);
        DrawClock(frame.data(), morning, {}, night, true);
        DrawMonth(frame.data(), morning, night);
        const auto before = frame;
        DrawClock(frame.data(), {2026, 12, 7, 1, 6, 1}, {}, night, false);
        assert(frame != before);
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                if (x < kDigits.x || x >= kDigits.x + kDigits.w ||
                    y < kDigits.y || y >= kDigits.y + kDigits.h)
                    assert(frame[y * kWidth + x] == before[y * kWidth + x]);
            }
        }
        DrawMonth(frame.data(), {2026, 8, 31, 1, 18, 0}, night);
        const int last_row_y = 239 + 21 * 5, monday_x = 84;
        assert(frame[(last_row_y + 1) * kWidth + monday_x - 14] == Palette(night).today);
        DrawClock(frame.data(), {}, {}, night, true);
        DrawMonth(frame.data(), {}, night);
        assert(frame.front() == 0x1234 && frame.back() == 0x1234);
    }
}
