#pragma once
#include <cJSON.h>
#include <cstddef>
#include <cstdint>

namespace voice {
bool Wake();
unsigned NativeThreshold();
bool Acknowledge();
bool SingleTurn();
bool MusicCommands();
void Snapshot(cJSON* state);
const char* Configure(const cJSON* request);
}
