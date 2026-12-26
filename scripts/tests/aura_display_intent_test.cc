#include "display_intent.h"
#include <cassert>
#include <string>
int main(){
    using namespace voice;
    for(int i=1;i<=60;++i){
        const auto r=MatchDisplayIntent("Set a timer for "+std::to_string(i)+" minutes.");
        assert(r.action==DisplayAction::Timer && r.seconds==60*i);
    }
    assert(MatchDisplayIntent("Start a 10-minute timer.").seconds==600);
    assert(MatchDisplayIntent("Set a timer for half an hour.").seconds==1800);
    assert(MatchDisplayIntent("Start a twenty-five minute timer").seconds==1500);
    assert(MatchDisplayIntent("Set a timer for one hour").seconds==3600);
    assert(MatchDisplayIntent("Set a timer").action==DisplayAction::Ask);
    assert(MatchDisplayIntent("17",true).seconds==1020);
    assert(MatchDisplayIntent("five minutes",true).seconds==300);
    for(auto text:{"Set a timer for 61 minutes","Start a 2-hour timer","Set a timer for 1.5 hours","Set a timer for an hour and a half","Set a timer for one hour and five minutes"})
        assert(MatchDisplayIntent(text).action==DisplayAction::Limit);
    for(auto text:{"Set a timer for 30 seconds","Set a timer for 0 minutes","Set a timer for 1.5 minutes","Start a -5 minute timer"})
        assert(MatchDisplayIntent(text).action==DisplayAction::Invalid);
    for(auto text:{"Show screen saver","Switch to screen saver","Open screensaver","Turn on screen saver","Open the screen saver, please"})
        assert(MatchDisplayIntent(text).action==DisplayAction::Saver);
    for(auto text:{"Open the custom image","Show my wallpaper","Hey Kira, open the custom image."})
        assert(MatchDisplayIntent(text).action==DisplayAction::Image);
    for(auto text:{"Open the calendar","Show the calendar"})
        assert(MatchDisplayIntent(text).action==DisplayAction::Calendar);
    for(auto text:{"Close the screen saver","Return to home"})
        assert(MatchDisplayIntent(text).action==DisplayAction::Home);
    assert(MatchDisplayIntent("show my timer").action==DisplayAction::Show);
    assert(MatchDisplayIntent("pause the timer").action==DisplayAction::Pause);
    assert(MatchDisplayIntent("resume timer").action==DisplayAction::Resume);
    assert(MatchDisplayIntent("cancel the timer").action==DisplayAction::Cancel);
    for(auto text:{"Could you suggest a 30-second timer?","Do not start a timer for 3 minutes","Open screen saver settings","17"})
        assert(MatchDisplayIntent(text).action==DisplayAction::None);
}
