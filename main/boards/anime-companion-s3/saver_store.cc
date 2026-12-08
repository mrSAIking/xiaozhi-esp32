#include "saver_store.h"
#include <algorithm>
#include <atomic>
#include <esp_log.h>
#include <esp_partition.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mutex>

namespace aura::saver {
namespace {
struct Entry {
    Info info{};
    uint32_t revision = 1;
};
std::atomic<const esp_partition_t*> storage{nullptr};
std::mutex mutex;
Entry records[2];
std::atomic<unsigned> present{0};
std::atomic<uint32_t> revisions[2]{};
constexpr auto kTag = "AuraMedia";

unsigned Index(Kind kind) { return static_cast<unsigned>(kind); }
size_t DataStart(Kind kind) { return Offset(kind) + kSector; }
bool CheckCrc(const esp_partition_t* partition, Kind kind, Commit commit, bool background = false) {
    uint8_t buffer[768];
    uint32_t crc = ~0u;
    const size_t start = DataStart(kind);
    for (size_t offset = 0; offset < commit.bytes;) {
        const auto count = std::min(sizeof(buffer), size_t(commit.bytes) - offset);
        if (esp_partition_read(partition, start + offset, buffer, count) != ESP_OK)
            return false;
        crc = ExtendCrc(crc, buffer, count);
        offset += count;
        if (background && offset % (32 * sizeof(buffer)) == 0)
            vTaskDelay(1);
    }
    return ~crc == commit.crc;
}
void MarkMissing(Kind kind) {
    auto& record = records[Index(kind)];
    record.info = {};
    ++record.revision;
    present.fetch_and(~(1u<<Index(kind)));
}
void RestoreMedia(const esp_partition_t* partition, Kind kind) {
    Commit header{};
    uint8_t data[kFileHeader];
    if (esp_partition_read(partition, Offset(kind), &header, sizeof(header)) != ESP_OK ||
        !header.Valid(kind) ||
        esp_partition_read(partition, DataStart(kind), data, sizeof(data)) != ESP_OK)
        return;
    const auto info = ParseHeader(data, header.bytes, kind);
    if (!info.frames || !CheckCrc(partition, kind, header, true)) {
        ESP_LOGW(kTag, "Ignoring an incomplete or damaged media record");
        return;
    }
    auto& record = records[Index(kind)];
    record.info = info;
    revisions[Index(kind)] = record.revision;
    present.fetch_or(1u<<Index(kind));
}
}  // namespace

void InitStorage() {
    ESP_LOGI(kTag, "Checking saved media on local dashboard worker");
    storage = nullptr;
    present = 0;
    for (unsigned i = 0; i < 2; ++i) {
        records[i] = {};
        revisions[i] = 0;
    }
    const auto* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "assets");
    uint8_t assets[12];
    if (!p || p->address != kAssetOffset || p->size != kAssetSize || p->encrypted ||
        esp_partition_get_main_flash_sector_size() != kSector ||
        esp_partition_read(p, 0, assets, sizeof(assets)) != ESP_OK ||
        !U32(assets) || !U32(assets+8) || U32(assets+8) > kFirmwareLimit - sizeof(assets)) {
        ESP_LOGW(kTag, "User media unavailable on this flash layout or asset pack");
        return;
    }
    RestoreMedia(p, Kind::Image);
    RestoreMedia(p, Kind::Video);
    storage = p;  // Publish only after both metadata records are ready.
    ESP_LOGI(kTag, "Reserved user media region at 0x%lx, image %zu bytes, video %zu bytes",
             (unsigned long)(kAssetOffset + kFirmwareLimit), Capacity(Kind::Image), Capacity(Kind::Video));
}

bool StorageAvailable() { return storage.load() != nullptr; }
bool Has(Kind kind) { return StorageAvailable() && (present.load() & (1u<<Index(kind))); }
uint32_t Revision(Kind kind) { return StorageAvailable() ? revisions[Index(kind)].load() : 0; }

Stored StoredInfo(Kind kind) {
    if (!StorageAvailable())
        return {};
    std::lock_guard lock(mutex);
    const auto& record = records[Index(kind)];
    return {record.info, record.revision};
}

const char* SaveMedia(Kind kind, const uint8_t* bytes, size_t size) {
    const auto* partition = storage.load();
    if (!partition)
        return "Media storage is unavailable";
    const auto info = Validate(bytes, size, kind);
    if (!info.frames)
        return "Invalid media format, dimensions, frame length or duration";
    Commit header{kCommitMagic, uint32_t(size), Crc32(bytes, size), 0};
    header.check = ~(header.magic ^ header.bytes ^ header.crc);
    std::lock_guard lock(mutex);
    const size_t erased = kSector + (size + kSector - 1) / kSector * kSector;
    if (erased > Slot(kind))
        return "Upload exceeds the reserved media slot";
    // The whole HTTP body has already arrived and passed validation. Publish
    // only after erasing, writing and verifying the replacement in flash.
    MarkMissing(kind);
    if (esp_partition_erase_range(partition, Offset(kind), erased) != ESP_OK ||
        esp_partition_write(partition, DataStart(kind), bytes, size) != ESP_OK ||
        !CheckCrc(partition, kind, header) ||
        esp_partition_write(partition, Offset(kind), &header, sizeof(header)) != ESP_OK)
        return "Flash write or verification failed. Please retry the upload";
    auto& record = records[Index(kind)];
    record.info = info;
    revisions[Index(kind)] = record.revision;
    present.fetch_or(1u<<Index(kind));
    return nullptr;
}

bool DeleteMedia(Kind kind) {
    const auto* partition = storage.load();
    if (!partition)
        return false;
    std::lock_guard lock(mutex);
    if (!Has(kind))
        return true;
    if (esp_partition_erase_range(partition, Offset(kind), Slot(kind)) != ESP_OK)
        return false;
    MarkMissing(kind);
    return true;
}

bool ReadMedia(Kind kind, uint32_t revision, size_t offset, void* target, size_t bytes) {
    const auto* partition = storage.load();
    if (!partition)
        return false;
    std::lock_guard lock(mutex);
    const auto& entry = records[Index(kind)];
    return entry.info.bytes && entry.revision == revision &&
        offset <= entry.info.bytes && bytes <= entry.info.bytes - offset &&
        esp_partition_read(partition, DataStart(kind)+offset, target, bytes) == ESP_OK;
}

void ReportCorruption(Kind kind, uint32_t revision) {
    std::lock_guard lock(mutex);
    if (records[Index(kind)].revision == revision)
        MarkMissing(kind);
}
}  // namespace aura::saver
