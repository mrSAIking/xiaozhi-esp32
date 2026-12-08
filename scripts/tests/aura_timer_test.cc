#include "timer_render.h"
#include <vector>
#include <cassert>
using namespace aura::timer;
int main() {
    Controller t;
    assert(t.Read(0).state == Phase::Inactive);
    for (int s : {1, 30, 60, 90, 360, 540, 3600}) {
        assert(t.Start(s, 15));
        auto status = t.Read(16);
        assert(status.original == s && status.remaining == s && status.view == View::Timer);
        assert(t.Read(15 + s * kSecond - 1).remaining == 1);
        assert(t.Read(15 + s * kSecond).state == Phase::Completed);
    }
    assert(t.Start(540, 0));
    for (int s : {0, -1, 3601}) {
        assert(!t.Start(s, kSecond));
        assert(t.Read(kSecond).remaining == 539);
    }
    t.Wake();
    assert(t.Read(15*kSecond).view == View::Timer);
    assert(!t.Read(15*kSecond).between_turns);
    t.SetView(View::Calendar, 20*kSecond);
    t.ReplyDrained();
    assert(t.Read(20*kSecond).between_turns);
    assert(t.Read(20*kSecond).remaining == 520);
    assert(t.TryAlarm(540*kSecond, false, 10) == Alarm::None);
    assert(t.TryAlarm(550*kSecond, true, 10) == Alarm::Chime);
    assert(t.TryAlarm(550*kSecond + 1, true, 10) == Alarm::None);
    assert(t.TryAlarm(560*kSecond, true, 10) == Alarm::Stop);
    assert(t.Read(560*kSecond).view == View::Calendar);
    assert(t.Read(560*kSecond).state == Phase::Inactive);
    assert(t.Start(1, 561*kSecond));
    assert(t.Cancel(561*kSecond) && t.Read(562*kSecond).state == Phase::Cancelled);
    assert(t.TryAlarm(1000*kSecond, true, 10) == Alarm::None);

    assert(!t.SetView(View::Timer, 1));
    assert(t.SetView(View::Calendar, 1));
    assert(Visible(t.Read(1), true, false, false) == View::Ai);
    t.Wake();
    assert(t.Read(1).view == View::Ai);
    assert(t.Start(60, 20));
    assert(Visible(t.Read(20), false, true, true) == View::Ai);
    t.ReplyDrained();
    assert(Visible(t.Read(20), false, true, true) == View::Timer);
    t.VoiceActivity();
    assert(Visible(t.Read(20), false, true, true) == View::Ai);
    assert(t.Read(20).wake_from_preview);
    t.Wake();
    assert(Visible(t.Read(20), true, false, true) == View::Timer);
    assert(t.Dismiss(60*kSecond+20));
    assert(Visible(t.Read(60*kSecond+20), true, false, true) == View::Calendar);
    assert(!t.Dismiss(60*kSecond+20));

    Controller demo;
    std::vector<uint16_t> live(kFrameBytes / 2), full(kFrameBytes / 2);
    assert(demo.Start(12, 0));
    auto previous = Pose(demo.Read(0), 0, true);
    DrawFrame(live.data(), previous);
    for (int64_t now = 50000; now <= 14 * kSecond; now += 50000) {
        const auto next = Pose(demo.Read(now), now, true);
        int dirty = 0;
        DrawChanges(live.data(), previous, next, [&](Rect rect) {
            assert(rect.x >= 0 && rect.y >= 0 && rect.x + rect.w <= 320 && rect.y + rect.h <= 480);
            ++dirty;
        });
        assert(dirty < 32);
        DrawFrame(full.data(), next);
        if (live != full) {
            const auto i = std::mismatch(live.begin(), live.end(), full.begin()).first - live.begin();
            std::fprintf(stderr, "Redraw mismatch at %lld us, (%d,%d), old/new level %d/%d, glow %d/%d\n",
                         static_cast<long long>(now), int(i % 320), int(i / 320), previous.units,
                         next.units, previous.glow, next.glow);
            return 1;
        }
        previous = next;
    }
    const auto hour = Pose({Phase::Running, View::Timer, 3600, 3600, 3600*kSecond}, 0, false);
    assert(hour.digits[0] == 0 && hour.digits[1] == 1 && hour.units == kSegments*kSteps);
}
