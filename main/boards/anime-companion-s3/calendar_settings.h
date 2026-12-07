#pragma once

#include "aura_calendar.h"

struct cJSON;

namespace aura::calendar {
void Restore();
Settings Current();
bool Available();
bool Selected();
void Select();
void Leave();
void Failed();
const char* Configure(const cJSON* input);
void Snapshot(cJSON* state);
}  // namespace aura::calendar
