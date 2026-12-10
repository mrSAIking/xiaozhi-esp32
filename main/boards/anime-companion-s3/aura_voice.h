#pragma once
#include <cJSON.h>
#include <cstddef>
#include <cstdint>

namespace voice {
inline constexpr char kWakeModel[] = "wn10_en_heybuddy";
inline constexpr const char* WakePhrase() { return "Hey Buddy"; }
bool Wake();
unsigned NativeThreshold();
bool Acknowledge();
bool SingleTurn();
bool MusicCommands();
void Snapshot(cJSON* state);
const char* Configure(const cJSON* request);
}
