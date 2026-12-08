#pragma once
#include "saver_format.h"

namespace aura::saver {
struct Stored {
    Info info;
    uint32_t revision = 0;
};
void InitStorage();
bool StorageAvailable();
bool Has(Kind kind);
uint32_t Revision(Kind kind);
Stored StoredInfo(Kind kind);
const char* SaveMedia(Kind kind, const uint8_t* bytes, size_t size);
bool DeleteMedia(Kind kind);
bool ReadMedia(Kind kind, uint32_t revision, size_t offset, void* target, size_t bytes);
void ReportCorruption(Kind kind, uint32_t revision);
}  // namespace aura::saver
