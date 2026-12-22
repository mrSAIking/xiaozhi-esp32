#include "saver_settings.h"
#include "calendar_settings.h"
#include "timer_model.h"
#include "aura_calendar.h"

#include <cassert>

int main() {
    using aura::saver::RestorePreference;
    constexpr uint32_t image_v6 = 0xa6000000u | (2u << 2) | (62u << 10) | 1u;
    constexpr uint32_t video_v5 = 0xa5000000u | (1u << 2) | (62u << 10);
    constexpr uint32_t image_v5 = (video_v5 & ~(3u << 2)) | (2u << 2) | 1u;
    // Preserve earlier configuration data while restoring only the switch.
    static_assert(RestorePreference(image_v6, false) == image_v6);
    static_assert(RestorePreference(video_v5, true) == video_v5);
    static_assert(RestorePreference(image_v5, false) == image_v5);
    static_assert((RestorePreference(0, false) & 1u) == 0);
    static_assert((RestorePreference(0xffffffff, true) & 1u) != 0);

    using aura::calendar::NextPress;
    using aura::calendar::Press;
    static_assert(NextPress(true, false, false, true) == Press::ShowCalendar);
    static_assert(NextPress(true, true, false, true) == Press::OpenSettings);
    static_assert(NextPress(false, false, false, true) == Press::OpenSettings);
    static_assert(NextPress(true, false, true, false) == Press::CloseSettings);

    using namespace aura::timer;
    Controller controller;
    assert(controller.Start(60, 0));
    assert(controller.SetView(View::Calendar, kSecond));
    assert(Visible(controller.Read(kSecond), true, true) == View::Calendar);
    assert(Visible(controller.Read(kSecond), true, false) == View::Ai);
    assert(Visible(controller.Read(kSecond), false, true) == View::Ai);
    controller.Wake();
    assert(controller.Read(2 * kSecond).view == View::Ai);
    assert(controller.Read(2 * kSecond).remaining == 0);
    assert(controller.TryAlarm(60 * kSecond, true,[]{return true;}) == Alarm::None);
}
