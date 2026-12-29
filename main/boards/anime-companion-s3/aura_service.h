#pragma once
#include <cJSON.h>
#include <string>
#include "aura_calendar.h"
namespace aura {
void Init();
bool IsOnline();
void Network(bool connected);
void PollMusic();
void Online(bool connected);

cJSON* Snapshot(bool home);
cJSON* Clock();
bool ReadCalendarTime(calendar::DateTime& date);
cJSON* Weather();
const char* Command(const cJSON* request, bool home);
}  // namespace aura
