#pragma once
#include "saver_format.h"

namespace aura::saver {
struct Stored {
    uint32_t bytes = 0;
    uint32_t revision = 0;
};
void InitStorage();
bool StorageAvailable();
bool StoragePending();
uint32_t Revision();
Stored StoredInfo();
using Receiver = int (*)(void*, uint8_t*, size_t);
const char* StreamImage(size_t bytes, Receiver receive, void* context, uint32_t expected_crc);
using Decoder = bool (*)(const uint8_t*, size_t, uint16_t*);
bool DecodeStored(uint32_t revision, Decoder decode, uint16_t* output);
bool DeleteImage();
bool ReadImage(uint32_t revision, size_t offset, void* target, size_t bytes);
}  // namespace aura::saver
