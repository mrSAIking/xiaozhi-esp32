#pragma once

#include <cstddef>
#include <cstdint>

namespace micro_wake {
void Discontinue();
bool Failed();
const char* Status();
unsigned Feed(const int16_t* pcm, size_t samples);
}  // namespace micro_wake
