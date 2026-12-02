#pragma once
#include <cstddef>
#include <cstdint>
#include <cJSON.h>

// One AFE consumer owns the frontend and interpreter. Other tasks only request reset or read counters.
namespace micro_wake {
void Restart();
bool Feed(const int16_t* pcm, size_t samples);
void Snapshot(cJSON* voice);
}
