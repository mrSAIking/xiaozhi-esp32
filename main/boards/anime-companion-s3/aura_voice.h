#pragma once
#include <cJSON.h>
#include <cstddef>
#include <cstdint>

namespace voice {
bool Wake();
bool Acknowledge();
unsigned Window();
bool SingleTurn();
bool MusicCommands();
int Confidence();
void Detected(int id, float confidence);
void Ready(bool ready);
void Measure(const int16_t* data, size_t count, bool detector);
void Timeout();
void Rejected();
void Report(bool monitoring);
void Snapshot(cJSON* state);
const char* Configure(const cJSON* request);
}
