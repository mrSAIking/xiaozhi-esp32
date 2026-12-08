#include "display_intent.h"
#include <cassert>

int main() {
    using voice::DisplayAction;
    for (auto phrase : {"Set a timer for 5 minutes.", "Set a timer for five minutes"}) {
        const auto intent = voice::MatchDisplayIntent(phrase);
        assert(intent.action == DisplayAction::Timer && intent.seconds == 300);
    }
    assert(voice::MatchDisplayIntent("Start a 10-minute timer.").seconds == 600);
    assert(voice::MatchDisplayIntent("Set a timer for 30 seconds.").seconds == 30);
    assert(voice::MatchDisplayIntent("Set a timer for one minute and 30 seconds").seconds == 90);
    assert(voice::MatchDisplayIntent("Please start a twenty-five second timer").seconds == 25);
    for (auto phrase : {"Show screen saver", "Switch to screen saver", "Open screensaver",
                        "Turn on screen saver", "Open the screen saver, please"})
        assert(voice::MatchDisplayIntent(phrase).action == DisplayAction::Saver);
    for (auto phrase : {"Could you suggest a 30-second timer?", "Do not start a timer for 3 minutes",
                        "Set a timer for 1.5 minutes", "Set a timer for 61 minutes", "Open screen saver settings",
                        "Set a timer for -5 seconds", "Set a timer for 0 seconds", "start a timer for 9 minutes and"})
        assert(voice::MatchDisplayIntent(phrase).action == DisplayAction::None);
}
