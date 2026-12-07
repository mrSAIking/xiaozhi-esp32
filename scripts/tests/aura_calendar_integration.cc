#include "calendar_mocks.h"
#include "calendar_screen.h"
#include "calendar_settings.h"

using namespace aura::calendar;

int main() {
    Restore();
    assert(Available() && !Selected() && Current().sync && !Current().h24);
    Select();
    assert(Selected());
    Leave();
    assert(!Selected());

    const cJSON on{true}, off{false}, custom{false, &off, &off, &on, &on};
    fail_commit = true;
    Select();
    assert(Configure(&custom) && Selected() && !writes);
    fail_commit = false;
    assert(!Configure(&custom) && !Available() && !Selected() && writes == 1);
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
    for (int i = 0; i < 4; ++i) {
        Select();
        clock_value = {};
        assert(calendar.Tick(4) && displayed == &screen);
        const int load_count = copies;
        clock_value = {2026, 8, 31, 1, 17, 58};
        invalidated = 0;
        busy_clock = true;
        assert(calendar.Tick(1004) && invalidated == 0);
        busy_clock = false;
        assert(calendar.Tick(1104) && invalidated == 2 && copies == load_count);
        clock_value.minute = 59;
        invalidated = 0;
        assert(calendar.Tick(2104) && invalidated == 1 && updated.x1 == 217 && updated.x2 == 256 && updated.y1 == 74 && updated.y2 == 128);
        clock_value.hour = 18;
        clock_value.minute = 0;
        assert(calendar.Tick(3104) && invalidated == -1 && copies == load_count + 1);
        Leave();
        calendar.Close(&fallback);
        assert(!allocated && displayed == &fallback && !Selected());
    }
    Failed();
    Select();
    assert(!Available() && !Selected());
}
