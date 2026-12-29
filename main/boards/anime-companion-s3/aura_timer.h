#pragma once

#include "timer_model.h"

namespace aura::timer {
bool Start(int duration);
bool Pause();
bool Resume();
bool Cancel();
void RegisterTools();
Snapshot Status();
bool Select(View view);
void OnWake();
bool CancelRunning();
bool Dismiss();
void PollAlarm(bool standby);
}  // namespace aura::timer
