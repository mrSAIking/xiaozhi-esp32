#pragma once

#include "timer_model.h"

struct cJSON;

namespace aura::timer {
void Init();
void RegisterTools();
Snapshot Status();
bool Select(View view);
void OnWake();
void OnReplyDrained();
void OnVoiceActivity();
bool Dismiss();
void PollAlarm(bool standby);
bool Animate();
void AddStatus(cJSON* response);
const char* Command(const cJSON* input);
}  // namespace aura::timer
