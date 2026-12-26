#pragma once

#include <cstdint>

struct cJSON;
namespace voice { enum class DisplayAction : uint8_t; }

namespace aura::saver {
// Only the enable bit is used. Keep the other saved bits for rollback.
constexpr uint32_t RestorePreference(uint32_t value, bool legacy_calendar) {
    constexpr uint32_t kCalendarPreference = 0xa600c000u;
    if ((value & 0xfffe0000u) == 0xa5000000u || (value & 0xfffe03f2u) == 0xa6000000u)
        return value;
    return kCalendarPreference | unsigned(legacy_calendar);
}

void InitSettings(bool legacy_calendar);
bool Enabled();
bool Custom();
const char* Request(voice::DisplayAction action, bool confirm=false);
void Finish(bool drained);
void CancelPending();
void Availability(const char* state);
void Pump(bool character_active);
const char* Configure(const cJSON* json);
void SetActive(const char* active);
void Snapshot(cJSON* result);
}  // namespace aura::saver
