#pragma once

#include <cstdint>

namespace aura::timer {

constexpr int64_t kSecond = 1000000;
constexpr int kMaxDuration = 3600;
constexpr int kDefaultAlarm = 10;
constexpr int kMaxAlarm = 30;
constexpr int64_t kChimeMicros = 230000;

enum class Phase { Inactive, Running, Completed, Cancelled };
enum class View { Ai, Calendar, Timer, ScreenSaver, Video, Image };
constexpr bool IsSaver(View mode) {
    return mode == View::Calendar || mode == View::ScreenSaver || mode == View::Video || mode == View::Image;
}
enum class Alarm { None, Chime, Stop };

struct Snapshot {
    Phase state = Phase::Inactive;
    View view = View::Ai;
    int original = 0;
    int remaining = 0;
    int64_t remaining_us = 0;
    int64_t completed_at = 0;
    uint32_t sequence = 0;
    bool between_turns = false, wake_from_preview = false;
};

class Controller {
public:
    bool Start(int seconds, int64_t now) {
        if (seconds < 1 || seconds > kMaxDuration)
            return false;
        if (view_ != View::Timer)
            previous_ = last_normal_;
        view_ = View::Timer;
        phase_ = Phase::Running;
        original_ = seconds;
        deadline_ = now + seconds * kSecond;
        alarm_end_ = next_chime_ = 0;
        pending_reply_ = true;
        between_turns_ = wake_from_preview_ = false;
        ++sequence_;
        return true;
    }

    Snapshot Read(int64_t now) {
        Advance(now);
        const auto us = phase_ == Phase::Running ? deadline_ - now : 0;
        return {phase_, view_, original_, int((us + kSecond - 1) / kSecond), us,
                phase_ == Phase::Completed ? deadline_ : 0, sequence_, between_turns_, wake_from_preview_};
    }

    bool SetView(View view, int64_t now) {
        Advance(now);
        if (view == View::Timer && phase_ != Phase::Running && phase_ != Phase::Completed)
            return false;
        if (view == View::Timer && view_ != View::Timer)
            previous_ = last_normal_;
        if (view != View::Timer)
            last_normal_ = view;
        view_ = view;
        between_turns_ = wake_from_preview_ = false;
        pending_reply_ = view != View::Ai;
        return true;
    }

    void Wake() {
        if (IsSaver(view_))
            view_ = View::Ai;
        pending_reply_ = between_turns_ = wake_from_preview_ = false;
    }

    void ReplyDrained() {
        between_turns_ = wake_from_preview_ = pending_reply_;
        pending_reply_ = false;
    }

    void VoiceActivity() { between_turns_ = false; }

    bool Cancel(int64_t now) {
        Advance(now);
        if (phase_ != Phase::Running && phase_ != Phase::Completed)
            return false;
        Finish(Phase::Cancelled);
        view_ = last_normal_ = View::Ai;
        return true;
    }

    bool Dismiss(int64_t now) {
        Advance(now);
        if (phase_ != Phase::Completed)
            return false;
        Finish(Phase::Inactive);
        return true;
    }

    Alarm TryAlarm(int64_t now, bool ready, int duration) {
        Advance(now);
        if (phase_ != Phase::Completed)
            return Alarm::None;
        if (alarm_end_ && now >= alarm_end_) {
            Finish(Phase::Inactive);
            return Alarm::Stop;
        }
        if (!ready || now < next_chime_ || (alarm_end_ && alarm_end_ - now < kChimeMicros))
            return Alarm::None;
        if (!alarm_end_)
            alarm_end_ = now + duration * kSecond;
        next_chime_ = now + kSecond;
        return Alarm::Chime;
    }

private:
    void Advance(int64_t now) {
        if (phase_ == Phase::Running && now >= deadline_)
            phase_ = Phase::Completed;
    }

    void Finish(Phase next) {
        if (view_ == View::Timer)
            view_ = last_normal_ = previous_;
        phase_ = next;
        original_ = 0;
        deadline_ = alarm_end_ = next_chime_ = 0;
        pending_reply_ = between_turns_ = wake_from_preview_ = false;
    }

    Phase phase_ = Phase::Inactive;
    View view_ = View::Ai, last_normal_ = View::Ai, previous_ = View::Ai;
    int original_ = 0;
    int64_t deadline_ = 0, alarm_end_ = 0, next_chime_ = 0;
    uint32_t sequence_ = 0;
    bool pending_reply_ = false, between_turns_ = false, wake_from_preview_ = false;
};

constexpr View Visible(Snapshot status, bool standby, bool quiet_listening, bool calendar_available) {
    if (standby && status.state == Phase::Completed)
        return View::Timer;
    if (!standby && !(quiet_listening && status.between_turns))
        return View::Ai;
    if (status.view == View::Timer)
        return status.state == Phase::Running ? View::Timer : View::Ai;
    if (IsSaver(status.view) && calendar_available)
        return status.view;
    return View::Ai;
}

}  // namespace aura::timer
