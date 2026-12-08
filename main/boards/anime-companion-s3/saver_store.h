#pragma once
#include "saver_format.h"

namespace aura::saver {
struct Stored {
    uint32_t bytes = 0;
    uint32_t revision = 0;
};
void InitStorage();
void RetireLegacyClip();
bool StorageAvailable();
bool StoragePending();
uint32_t Revision();
Stored StoredInfo();
const char* SaveImage(const uint8_t* bytes, size_t size);
bool DeleteImage();
bool ReadImage(uint32_t revision, size_t offset, void* target, size_t bytes);
}  // namespace aura::saver
