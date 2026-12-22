#include "calendar_render.h"
#include "calendar_petals.h"
#include <cassert>
#include <vector>

using namespace aura::calendar;
int main() {
    static_assert(NextPress(true, false, false, true) == Press::ShowCalendar);
    static_assert(NextPress(true, true, false, true) == Press::OpenSettings);
    static_assert(NextPress(true, false, true, false) == Press::CloseSettings);
    static_assert(NextPress(false, false, false, true) == Press::OpenSettings);
    static_assert(NextPress(true, false, false, false) == Press::Ignore);
    static_assert(Settings::Decode(0).Encode() == Settings{}.Encode());
    constexpr Settings custom{false, false, true, true};
    static_assert(Settings::Decode(custom.Encode()).night);
    static_assert(Settings::Decode(custom.Encode()).h24);
    static_assert(!Settings::Decode(custom.Encode()).enabled);
    static_assert(!Settings::Decode(custom.Encode()).sync);
    static_assert(Days(2023, 2) == 28 && Days(2024, 2) == 29);
    static_assert(Days(1900, 2) == 28 && Days(2000, 2) == 29);
    static_assert(Days(2026, 4) == 30 && Days(2026, 12) == 31);
    static_assert(CalendarCell(2026, 11, 1) == 6 && CalendarCell(2026, 11, 30) == 35);
    static_assert(CalendarCell(2026, 10, 1) == 3 && CalendarCell(2026, 10, 21) == 23);
    static_assert(CalendarCell(2024, 2, 29) == 31);
    static_assert(SundayIndex(2026, 8) == 6 && CalendarCell(2026, 8, 31) == 35);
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

    static_assert(DayRect(41).y + DayRect(41).h <= kMonth.y + kMonth.h - 8);
    {
        std::vector<uint16_t> frame(kWidth*kHeight);
        for (int i=0;i<kWidth*kHeight;++i) frame[i]=uint16_t(i);
        const auto original=frame;
        Petals petals;
        for(int t=0;t<60000;t+=83){
            auto check=[](Rect r) {
                assert(r.w<=10 && r.h<=10 && r.y>=0 && r.x>=0 &&
                       r.x+r.w<=320 && r.y+r.h<=480);
                assert(r.x+r.w<=47 || r.x>=292);
            };
            petals.Step(frame.data(),t,check);
            assert(frame!=original);
            if(t%7==0) {
                petals.Restore(frame.data(),check);
                assert(frame==original);
            }
        }
        petals.Restore(frame.data(),[](Rect){});
        assert(frame==original);
    }
    for (bool night : {false, true}) {
        std::vector<uint16_t> frame(kWidth * kHeight, 0x1234);
        DrawClock(frame.data(), morning, {}, night);
        DrawMonth(frame.data(), morning, night);
        const auto before = frame;
        std::vector<Rect> dirty;
        const auto record = [&](Rect rect) { dirty.push_back(rect); };
        UpdateClock(frame.data(), morning, {2026, 12, 7, 1, 6, 1}, {}, {}, night, record);
        assert(frame != before && dirty.size() == 1);
        const auto changed = dirty.front();
        const auto last_digit = DigitRect(4);
        assert(changed.x == last_digit.x && changed.y == last_digit.y &&
               changed.w == last_digit.w && changed.h == last_digit.h);
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                if (x < changed.x || x >= changed.x + changed.w ||
                    y < changed.y || y >= changed.y + changed.h)
                    assert(frame[y * kWidth + x] == before[y * kWidth + x]);
            }
        }

        constexpr DateTime last{2026, 11, 30, 1, 23, 59};
        DrawMonth(frame.data(), last, night);
        const auto highlighted = DayRect(CalendarCell(2026, 11, 30));
        assert(frame[(highlighted.y + 3) * kWidth + highlighted.x + 16] == Color(kThemes[night].Today));
        dirty.clear();
        UpdateMonth(frame.data(), last, {2026, 12, 1, 2, 0, 0}, night, record);
        assert(dirty.size() == 1 && dirty.front().w == kMonth.w);
        dirty.clear();
        UpdateMonth(frame.data(), {2026, 12, 1, 2, 0, 0}, {2026, 12, 2, 3, 0, 0}, night, record);
        assert(dirty.size() == 2 && dirty.front().w == kCellWidth);
        std::fill(frame.begin(), frame.end(), 0x1234);
        DrawClock(frame.data(), {}, {}, night);
        DrawMonth(frame.data(), {}, night);
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const auto contains = [=](Rect r) {
                    return x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h;
                };
                if (!contains(kClock) && !contains(kMonth))
                    assert(frame[y * kWidth + x] == 0x1234);
            }
        }
    }
}
