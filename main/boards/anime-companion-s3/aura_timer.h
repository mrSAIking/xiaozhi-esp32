#pragma once

#include "timer_model.h"

struct cJSON;

namespace aura::timer {
void Init();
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
bool Animate();
void AddStatus(cJSON* response);
const char* Command(const cJSON* input);
}  // namespace aura::timer
