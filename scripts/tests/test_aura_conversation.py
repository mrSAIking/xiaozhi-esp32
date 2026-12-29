"""Run the Aura conversation and display handoff with deterministic protocol and audio doubles."""
from pathlib import Path
import shutil
import unittest

from test_aura_transitions import build_and_run, method

SOURCE = "main/application.cc"


@unittest.skipUnless(shutil.which("c++") or shutil.which("cl"), "requires a host C++ compiler")
class AuraConversation(unittest.TestCase):
    def test_voice_and_boot_handoff_across_all_visuals(self):
        source = r"""
#include <atomic>
#include <cassert>
#include <functional>
#include <string>
#include "display_intent.h"
#include "timer_model.h"
#include "strip_probe.h"
#include "../../device_state.h"
#define CONFIG_BOARD_TYPE_ANIME_COMPANION_S3 1
#define ESP_LOGI(...)
#define ESP_LOGE(...)
#define ESP_LOGW(...)
constexpr int kAbortReasonNone=0;
int64_t now=1;
int64_t esp_timer_get_time(){return now;}
enum class PowerSaveLevel { PERFORMANCE };
enum ListeningMode { kListeningModeAutoStop,kListeningModeManualStop };
namespace voice { bool single=false,ack=true; bool Acknowledge(){return ack;}bool SingleTurn(){return single;} }
namespace Lang::Strings {const char* STANDBY="Standby";}
struct Board {
    int visual=0, statuses=0, finished=0;
    static Board& GetInstance(){static Board board;return board;}
    void ShowNotification(const char*,int){}
    Board* GetDisplay(){return this;}
    void SetPowerSaveLevel(PowerSaveLevel){}
    void SetConversationState(DeviceState){++statuses;}
    void FinishConversationText(){++finished;}
};
struct Protocol {
    bool open=false, can_open=true;
    int starts=0, stops=0, closes=0;
    bool IsAudioChannelOpened(){return open;}
    bool OpenAudioChannel(){return open=can_open;}
    void CloseAudioChannel(){open=false;++closes;}
    void SendStartListening(ListeningMode){++starts;}
    void SendStopListening(){++stops;}
};
struct Audio {
    bool processor=false,wake=false,drained=true,idle=true,available=true;
    void EnableVoiceProcessing(bool enable){processor=enable&&available;}
    void EnableWakeWordDetection(bool enable){wake=enable;}
    void EnableAudioTesting(bool){}
    bool IsWakeWordRunning()const{return wake;}
    bool IsAudioProcessorRunning()const{return processor;}
    bool IsPlaybackIdle()const{return idle;}
    bool SpeakerDrained()const{return drained;}
    void ResetDecoder(){}
    void PlaySound(int){}
};
namespace aura::timer {
    Controller timer;
    bool Start(int seconds){return timer.Start(seconds, now);}
    bool Select(View view){return timer.SetView(view,now);}
    bool Pause(){return timer.Pause(now);}
    bool Resume(){return timer.Resume(now);}
    bool Cancel(){return timer.Cancel(now);}
    void OnWake(){timer.Wake();}
}
namespace music { bool active=false; bool Stop(){return false;} }
namespace aura::timer {
    bool Dismiss(){return timer.Dismiss(now);}
    bool CancelRunning(){
        const auto phase=timer.Read(now).state;
        if (phase!=Phase::Running && phase!=Phase::Completed) return false;
        timer.Wake();
        return true;
    }
}
namespace aura::saver {
    bool queued=false;
    const char* Request(voice::DisplayAction,bool){queued=true;return nullptr;}
    void CancelPending(){queued=false;}
    void Finish(bool drained){if(queued&&drained)timer::Select(timer::View::Calendar);queued=false;}
}
struct Application {
    static inline Application* current=nullptr;
    static Application& GetInstance(){return *current;}
    int64_t music_silence_until_=0;
    bool IsVoiceDetected(){return false;}
    void ListenAfterMusic();
    void ToggleChatState(){HandleToggleChatEvent();}
    DeviceState state=kDeviceStateIdle;
    Audio audio_service_; Protocol link,*protocol_=&link;
    std::atomic<bool> local_ack_{false};
    bool finish_voice_turn_=false,pending_listening_start_=false,aborted_=false,play_popup_on_listening_=false;
    std::string last_error_message_;
    ListeningMode listening_mode_=kListeningModeAutoStop;
    voice::DisplayAction aura_display_action_{};
    int64_t aura_display_action_expires_=0;
    int playback_count=0;
    DeviceState GetDeviceState()const{return state;}
    void Idle();
    bool SetDeviceState(DeviceState value){
        const auto old=state;state=value;
        if(old==value)return true;
        if(value==kDeviceStateIdle)Idle();
        if(value==kDeviceStateSpeaking&&local_ack_)PlayAuraLocalReply();
        return true;
    }
    void SetListeningMode(ListeningMode mode){listening_mode_=mode;SetDeviceState(kDeviceStateListening);StartListeningAudio();}
    ListeningMode GetDefaultListeningMode()const{return kListeningModeAutoStop;}
    void ConfigureWakeWordForListening(){audio_service_.EnableWakeWordDetection(false);}
    void Schedule(std::function<void()> f){f();}
    void StopNotification(){SetDeviceState(kDeviceStateIdle);}
    void AbortSpeaking(int){aborted_=true;}
    void PlaySound(int){}
    void PlayAuraLocalReply(){
        ++playback_count;audio_service_.EnableVoiceProcessing(false);
        audio_service_.EnableWakeWordDetection(false);finish_voice_turn_=true;
        audio_service_.idle=audio_service_.drained=false;
    }
    void HandleToggleChatEvent();void ContinueOpenAudioChannel(ListeningMode);
    void BeginWakeWordInvoke(const std::string&);void ContinueWakeWordInvoke(const std::string&);
    void StartListeningAudio();void EndAuraConversation();
    void ResetAuraDisplayAction(); bool HandleAuraDisplayTranscript(std::string_view);
    bool AuraDisplayActionAcknowledged(voice::DisplayAction)const;
    void ConfirmAuraDisplayAction(voice::DisplayAction);void PollAuraReply();
};
namespace Lang::Sounds {const int OGG_POPUP=1;}
"""
        for signature in (
            "void Application::ListenAfterMusic()",
            "void Application::HandleToggleChatEvent()",
            "void Application::ContinueOpenAudioChannel(",
            "void Application::BeginWakeWordInvoke(",
            "void Application::ContinueWakeWordInvoke(",
            "void Application::StartListeningAudio()",
            "void Application::ResetAuraDisplayAction()",
            "bool Application::AuraDisplayActionAcknowledged(",
            "bool Application::HandleAuraDisplayTranscript(",
            "void Application::ConfirmAuraDisplayAction(",
            "void Application::PollAuraReply()",
            "void Application::EndAuraConversation()",
        ):
            source += method(SOURCE, signature) + "\n"
        changed = method(SOURCE, "void Application::HandleStateChangedEvent()")
        idle = changed.split("case kDeviceStateIdle:",1)[1].split("            break;",1)[0]
        source += "void Application::Idle(){auto display=Board::GetInstance().GetDisplay();" + idle + "}\n"
        board = Path("main/boards/anime-companion-s3/anime_companion.cc").read_text(encoding="utf-8")
        buttons = board[board.index("boot_.OnPressDown("):board.index("boot_.OnDoubleClick(")]
        source += r"""
struct TestBoard {
    std::atomic<bool> handled_press_{false};
    uint32_t handled_press_ms_=0;
    void EnterWifiConfigMode(){assert(false);}
    struct {
        std::function<void()> down,up,click;
        void OnPressUp(std::function<void()> f){up=f;}
        void OnPressDown(std::function<void()> f){down=f;}
        void OnClick(std::function<void()> f){click=f;}
    } boot_;
""" + method("main/boards/anime-companion-s3/anime_companion.cc", "    bool InterruptImage() {", "\n    }") + r"""
    TestBoard(){
""" + buttons + r"""
    }
};
int main(){
    using namespace aura::timer;
    for (int visual=0;visual<3;++visual){
        for (int rows : {5,480}) for (int boot : {0,1,2,3}) {
            timer={}; Application idle; Application::current=&idle; idle.Idle();
            Board::GetInstance().visual=visual;
            TestBoard buttons;
            namespace p = aura::strip_probe;
            assert(idle.audio_service_.wake && p::Start());
            p::owned=true; p::rows=rows;
            if (boot) {
                if (boot==1) buttons.boot_.down();
                if (boot==2) buttons.boot_.up(); // missed down
                if (boot==3) {
                    buttons.InterruptImage(); // debounced GPIO0 before library callback
                    buttons.boot_.down();
                }
                buttons.boot_.up();
                assert(idle.state==kDeviceStateListening);
                buttons.boot_.click();
            } else {
                idle.audio_service_.wake=false;
                idle.BeginWakeWordInvoke("Hey Kira");
                assert(!p::requested);
                idle.audio_service_.idle=idle.audio_service_.drained=true;
                idle.PollAuraReply();
            }
            assert(!p::requested && idle.audio_service_.processor);
            assert(idle.state==kDeviceStateListening && Board::GetInstance().visual==visual);
            assert(!p::Start());
            p::owned=false;
            idle.EndAuraConversation();
            assert(idle.state==kDeviceStateIdle && idle.audio_service_.wake && !p::requested);
        }
        timer={};Application app;app.Idle(); Board::GetInstance().visual=visual;
        assert(Visible(timer.Read(now),true,true)==View::Ai && app.audio_service_.wake);
        assert(Select(View::Calendar));
        app.BeginWakeWordInvoke("Hey Kira");
        assert(app.state==kDeviceStateSpeaking && !app.audio_service_.processor && timer.Read(now).view==View::Ai);
        app.audio_service_.idle=true;app.PollAuraReply();assert(app.state==kDeviceStateSpeaking);
        app.audio_service_.drained=true;app.PollAuraReply();
        assert(app.state==kDeviceStateListening && app.audio_service_.processor);
        assert(app.HandleAuraDisplayTranscript("Set a timer for 5 minutes."));
        assert(timer.Read(now).original==300 && app.playback_count==2);
        assert(app.AuraDisplayActionAcknowledged(voice::DisplayAction::Timer));
        assert(Visible(timer.Read(now),false,true)==View::Ai);
        app.audio_service_.idle=app.audio_service_.drained=true; app.PollAuraReply();
        assert(app.state==kDeviceStateIdle && !app.audio_service_.processor && app.audio_service_.wake);
        assert(Visible(timer.Read(now),true,true)==View::Timer);

        Application::current=&app;
        TestBoard board;
        board.boot_.down();
        assert(!aura::strip_probe::requested);
        assert(timer.Read(now).state==Phase::Cancelled && app.state==kDeviceStateListening);
        board.boot_.click(); // the release must not toggle the conversation back off
        assert(Board::GetInstance().visual==visual);
        assert(app.state==kDeviceStateListening && app.audio_service_.processor);
        assert(!app.AuraDisplayActionAcknowledged(voice::DisplayAction::Timer));
        assert(timer.Read(now).state==Phase::Cancelled && !timer.Read(now).remaining);
        assert(app.HandleAuraDisplayTranscript("Open screen saver"));
        assert(aura::saver::queued && timer.Read(now).view==View::Ai);
        app.audio_service_.idle=app.audio_service_.drained=true;app.PollAuraReply();
        assert(app.state==kDeviceStateIdle && app.audio_service_.wake);
        assert(Visible(timer.Read(now),true,true)==View::Calendar && timer.Read(now).original==0);
        app.HandleToggleChatEvent();
        assert(timer.Read(now).view==View::Ai && app.state==kDeviceStateListening);
        // A second BOOT press ends the conversation before manual saver selection.
        app.HandleToggleChatEvent();
        assert(app.state==kDeviceStateIdle && app.audio_service_.wake && !app.audio_service_.processor);
        assert(Select(View::Calendar));
        assert(Visible(timer.Read(now),true,true)==View::Calendar && app.state==kDeviceStateIdle);
        app.HandleToggleChatEvent();
        assert(app.HandleAuraDisplayTranscript("Set a timer for 1 minute"));
        now+=10000000;app.PollAuraReply();
        assert(app.state==kDeviceStateIdle && app.audio_service_.wake && timer.Read(now).remaining==50);
        auto drain=[&]{
            app.audio_service_.idle=app.audio_service_.drained=true;
            app.PollAuraReply();
        };
        app.HandleToggleChatEvent();
        assert(app.HandleAuraDisplayTranscript("Set a timer"));
        drain();
        assert(app.state==kDeviceStateListening);
        assert(app.HandleAuraDisplayTranscript("17 minutes"));
        drain();
        assert(timer.Read(now).original==1020 && app.audio_service_.wake);
        app.BeginWakeWordInvoke("Hey Kira");
        assert(timer.Read(now).state==Phase::Cancelled && timer.Read(now).view==View::Ai);
        drain();
        assert(app.state==kDeviceStateListening && app.audio_service_.processor);
        app.EndAuraConversation();
        now+=1021*kSecond;
        assert(app.audio_service_.wake && timer.TryAlarm(now,true,[]{return true;})==Alarm::None);
        for(auto cmd:{"Set a timer for 61 minutes","Show my timer","Cancel timer"}){
            app.HandleToggleChatEvent();
            assert(app.HandleAuraDisplayTranscript(cmd));
            drain();
            assert(app.state==kDeviceStateIdle && app.audio_service_.wake);
        }
        assert(timer.Read(now).state==Phase::Cancelled);
        app.audio_service_.idle=app.audio_service_.drained=true;
        for(bool boot : {true,false}){
            assert(timer.Start(60,now));
            now+=60*kSecond;
            assert(timer.TryAlarm(now,true,[]{return 42u;})==Alarm::Chime);
            if(boot){board.boot_.down();board.boot_.click();}
            else {app.BeginWakeWordInvoke("Hey Kira");drain();}
            assert(!timer.CompleteAlarm(42) && timer.Read(now).view==View::Ai);
            assert(app.state==kDeviceStateListening && Board::GetInstance().visual==visual);
            app.EndAuraConversation();
            assert(app.state==kDeviceStateIdle && app.audio_service_.wake);
        }
        app.audio_service_.idle=app.audio_service_.drained=true;
        int starts=app.link.starts;
        app.ListenAfterMusic();
        app.ListenAfterMusic();
        assert(app.state==kDeviceStateListening && app.audio_service_.processor);
        assert(app.link.starts==starts+1 && Board::GetInstance().visual==visual);
        now+=31000000;
        app.PollAuraReply();
        assert(app.state==kDeviceStateIdle && app.audio_service_.wake);
        app.audio_service_.available=false;app.HandleToggleChatEvent();
        assert(app.state==kDeviceStateIdle && app.audio_service_.wake);
        app.link.can_open=false;app.BeginWakeWordInvoke("Hey Kira");
        assert(app.state==kDeviceStateIdle && app.audio_service_.wake);
    }
}
"""
        build_and_run(source, standard="20")
