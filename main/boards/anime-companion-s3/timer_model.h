#pragma once

#include <cstdint>

namespace aura::timer {

constexpr int64_t kSecond = 1000000;
constexpr int kMaxDuration = 3600;
constexpr int kDefaultAlarm = 2;
constexpr int kMaxAlarm = 30;

enum class Phase { Inactive, Running, Paused, Completed, Cancelled };
enum class View { Ai, Calendar, Timer };
enum class Alarm { None, Chime, Stop };

struct Snapshot {
    Phase state = Phase::Inactive;
    View view = View::Ai;
    int original = 0;
    int remaining = 0;
    int64_t remaining_us = 0;
    int64_t completed_at = 0;
    uint32_t sequence = 0;
};

class Controller {
public:
    bool Start(int seconds, int64_t now) {
        if (seconds < 60 || seconds > kMaxDuration || seconds % 60 != 0)
            return false;
        view_ = View::Timer;
        phase_ = Phase::Running;
        original_ = seconds;
        paused_us_ = 0;
        deadline_ = now + seconds * kSecond;
        alarm_token_ = 0;
        queue_failures_ = 0;
        ++sequence_;
        return true;
    }

    Snapshot Read(int64_t now) {
        Advance(now);
        const auto us = phase_ == Phase::Running ? deadline_ - now : paused_us_;
        return {phase_, view_, original_, int((us + kSecond - 1) / kSecond), us,
                phase_ == Phase::Completed ? deadline_ : 0, sequence_};
    }

    bool SetView(View view, int64_t now) {
        Advance(now);
        if (view == View::Timer && phase_ != Phase::Running && phase_ != Phase::Paused && phase_ != Phase::Completed)
            return false;
        view_ = view;
        return true;
    }

    void Wake() {
        // Wake takes precedence over a pending alarm. Paused timers remain resumable.
        if (phase_ == Phase::Running || phase_ == Phase::Completed)
            Finish(Phase::Cancelled);
        view_ = View::Ai;
    }

    bool Pause(int64_t now) {
        Advance(now);
        if (phase_ != Phase::Running) return false;
        paused_us_ = deadline_ - now;
        phase_ = Phase::Paused;
        return true;
    }

    bool Resume(int64_t now) {
        if (phase_ != Phase::Paused) return false;
        deadline_ = now + paused_us_;
        paused_us_ = 0;
        phase_ = Phase::Running;
        return true;
    }

    bool Cancel(int64_t now) {
        Advance(now);
        if (phase_ != Phase::Running && phase_ != Phase::Paused && phase_ != Phase::Completed)
            return false;
        Finish(Phase::Cancelled);
        return true;
    }

    bool Dismiss(int64_t now) {
        Advance(now);
        if (phase_ != Phase::Completed)
            return false;
        Finish(Phase::Inactive);
        return true;
    }

    // The caller holds the timer lock and checks both the playback queue and
    // speaker drain. A rejected submission can be retried, an accepted one cannot.
    template<class Queue>
    Alarm TryAlarm(int64_t now, bool drained, Queue queue) {
        Advance(now);
        if (phase_ != Phase::Completed || !drained || alarm_token_)
            return Alarm::None;
        alarm_token_ = queue();
        if (alarm_token_) return Alarm::Chime;
        // Retry transient queue rejection, but never strand a failed alarm at zero.
        if (++queue_failures_ < 3) return Alarm::None;
        Finish(Phase::Inactive);
        return Alarm::Stop;
    }

    uint32_t AlarmToken() const { return alarm_token_; }

    bool CompleteAlarm(uint32_t token) {
        if (!token || token != alarm_token_ || phase_ != Phase::Completed) return false;
        Finish(Phase::Inactive);
        return true;
    }

private:
    void Advance(int64_t now) {
        if (phase_ == Phase::Running && now >= deadline_)
            phase_ = Phase::Completed;
    }

    void Finish(Phase next) {
        view_ = View::Ai;
        phase_ = next;
        original_ = 0;
        paused_us_ = deadline_ = 0;
        alarm_token_ = 0;
        queue_failures_ = 0;
    }

    Phase phase_ = Phase::Inactive;
    View view_ = View::Ai;
    int original_ = 0;
    int64_t paused_us_ = 0, deadline_ = 0;
    uint32_t alarm_token_ = 0;
    unsigned queue_failures_ = 0;
    uint32_t sequence_ = 0;
};

constexpr View Visible(Snapshot status, bool standby, bool saver_enabled) {
    if (standby && status.state == Phase::Completed)
        return View::Timer;
    if (!standby)
        return View::Ai;
    if (status.view == View::Timer)
        return (status.state == Phase::Running || status.state == Phase::Paused) ? View::Timer : View::Ai;
    if (status.view == View::Calendar && saver_enabled)
        return status.view;
    return View::Ai;
}

}  // namespace aura::timer
