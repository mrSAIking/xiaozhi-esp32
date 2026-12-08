#pragma once

#include "aura_calendar.h"

struct cJSON;

namespace aura::calendar {
void Restore();
Settings Current();
bool Available();
void Failed();
const char* Configure(const cJSON* input);
void Snapshot(cJSON* state, bool selected);
}  // namespace aura::calendar
