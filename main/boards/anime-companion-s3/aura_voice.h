#pragma once
#include <cJSON.h>
#include <sdkconfig.h>
#include <cstddef>
#include <cstdint>

namespace voice {
inline constexpr const char* WakePhrase() {
#if CONFIG_AURA_HEY_AURA_WAKE_WORD
    return "Hey Aura";
#else
    return "Hey Kira";
#endif
}
bool Wake();
unsigned NativeThreshold();
bool Acknowledge();
bool SingleTurn();
bool MusicCommands();
void Snapshot(cJSON* state);
const char* Configure(const cJSON* request);
}
