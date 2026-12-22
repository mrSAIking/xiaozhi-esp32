#include "calendar_mocks.h"
#include "calendar_screen.h"
#include "calendar_settings.h"
#include "timer_screen.h"

using namespace aura::calendar;

int main() {
    Restore();
    assert(Available() && Current().sync && !Current().h24);

    const cJSON on{true}, off{false}, custom{false, &off, &off, &on, &on};
    fail_commit = true;
    assert(Configure(&custom) && Available() && !writes);
    fail_commit = false;
    assert(!Configure(&custom) && !Current().enabled && writes == 1);
    Restore();
    assert(!Current().enabled && !Current().sync && Current().night && Current().h24);
    assert(!Configure(&custom) && writes == 1);
    const cJSON defaults{false, &on, &on, &off, &off};
    assert(!Configure(&defaults) && Available() && writes == 2);

    Screen calendar;
    fail_alloc = true;
    assert(!calendar.Tick(1) && !allocated && !copies);
    fail_alloc = false;
    fail_art = true;
    assert(!calendar.Tick(2) && allocated == 1 && displayed == &fallback);
    calendar.Close(&fallback);
    assert(!allocated);
    fail_art = false;
    fail_object = true;
    assert(!calendar.Tick(3) && displayed == &fallback);
    calendar.Close(&fallback);
    assert(!allocated);
    fail_object = false;
    fail_petals = true;
    invalidated = 0;
    assert(calendar.Tick(4) && calendar.Tick(104) && !invalidated && allocated==1);
    calendar.Close(&fallback);
    assert(!allocated);
    fail_petals = false;
    for (int i = 0; i < 4; ++i) {
        clock_value = {};
        assert(calendar.Tick(4) && displayed == &screen);
        const int load_count = copies;
        invalidated=0;
        assert(calendar.Tick(104) && invalidated>0 && allocated==1);
        invalidated=0;
        assert(calendar.Tick(105) && !invalidated);
        clock_value = {2026, 8, 31, 1, 17, 58};
        invalidated = 0;
        busy_clock = true;
        assert(calendar.Tick(1004) && invalidated == 0);
        busy_clock = false;
        assert(calendar.Tick(1104) && invalidated == 2 && copies == load_count);
        clock_value.minute = 59;
        invalidated = 0;
        assert(calendar.Tick(2104) && invalidated == 1 && updated.x1 == 207 && updated.x2 == 242 && updated.y1 == 52 && updated.y2 == 97);
        clock_value.hour = 18;
        clock_value.minute = 0;
        assert(calendar.Tick(3104) && invalidated == -1 && copies == load_count + 1);
        calendar.Close(&fallback);
        assert(!allocated && displayed == &fallback);
    }
    Failed();
    assert(!Available());

    aura::timer::Controller countdown;
    aura::timer::TimerScreen timer_screen;
    assert(countdown.Start(60, 0));
    fail_alloc = true;
    assert(!timer_screen.Tick(countdown.Read(100)));
    timer_screen.Close(&fallback);
    assert(allocated == 0);
    fail_alloc = false;
    fail_object = true;
    assert(!timer_screen.Tick(countdown.Read(100)));
    timer_screen.Close(&fallback);
    assert(allocated == 0 && displayed == &fallback);
    fail_object = false;
    fail_petals = true;
    invalidated = 0;
    assert(calendar.Tick(4) && calendar.Tick(104) && !invalidated && allocated==1);
    calendar.Close(&fallback);
    assert(!allocated);
    fail_petals = false;
    for (int i = 0; i < 4; ++i) {
        const int64_t now = i * aura::timer::kSecond;
        assert(timer_screen.Tick(countdown.Read(now + 1)));
        assert(allocated == 1 && displayed == &screen);
        assert(timer_screen.Tick(countdown.Read(now + 2)));
        timer_screen.Close(&fallback);
        assert(allocated == 0 && displayed == &fallback);
    }
}
