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
constexpr auto kTag = "AuraMedia";
constexpr size_t kImageData = kFirmwareLimit + kSector;
constexpr size_t kLegacyClipOffset = 0x638000;
constexpr size_t kLegacyClipSlot = kAssetSize - kLegacyClipOffset;
static_assert(kFirmwareLimit + kImageSlot <= kLegacyClipOffset && kLegacyClipSlot % kSector == 0);
static_assert(sizeof(Commit) == 16);

std::atomic<const esp_partition_t*> storage{nullptr};
std::atomic<bool> storage_checked{false};
std::mutex mutex;
Stored image{0, 1};
std::atomic<uint32_t> revision{0};

bool CheckCrc(const esp_partition_t* partition, size_t start, Commit commit, bool background = false) {
    uint8_t buffer[768];
    uint32_t crc = ~0u;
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

void MarkMissing() {
    image.bytes = 0;
    ++image.revision;
    if (image.revision == 0)
        ++image.revision;
    revision = 0;
}

void RestoreImage(const esp_partition_t* partition) {
    Commit header{};
    uint8_t data[kJpegOffset];
    if (esp_partition_read(partition, kFirmwareLimit, &header, sizeof(header)) != ESP_OK ||
        !header.Valid(kImageCapacity) ||
        esp_partition_read(partition, kImageData, data, sizeof(data)) != ESP_OK)
        return;
    if (!ValidImageHeader(data, header.bytes) || !CheckCrc(partition, kImageData, header, true)) {
        ESP_LOGW(kTag, "Ignoring an incomplete or damaged image");
        return;
    }
    image.bytes = header.bytes;
    revision = image.revision;
}

}  // namespace

// This is the former dedicated clip slot. The asset and image boundaries are
// checked before entering here. Require a committed, intact legacy clip before
// erasing; leave blank, damaged and unfamiliar flash contents alone.
void RetireLegacyClip() {
    const auto* partition = storage.load();
    if (!partition)
        return;
    constexpr auto data_start = kLegacyClipOffset + kSector;
    Commit header{};
    uint8_t data[kFileHeader];
    if (esp_partition_read(partition, kLegacyClipOffset, &header, sizeof(header)) != ESP_OK ||
        !header.Valid(kLegacyClipSlot - kSector) ||
        esp_partition_read(partition, data_start, data, sizeof(data)) != ESP_OK ||
        U32(data) != kMediaMagic)
        return;
    const auto w = U16(data+4), h = U16(data+6), fps = U16(data+8), count = U16(data+10);
    const auto duration = U32(data+12);
    const bool dimensions = (w == 160 && h == 240) || (w == 240 && h == 360) ||
                            (w == kWidth && h == kHeight);
    size_t end = kFileHeader + 4 * count;
    if (!dimensions || !fps || fps > 10 || !duration || duration > 60000 ||
        count != (duration * fps + 999) / 1000 || end >= header.bytes)
        return;
    for (unsigned i = 0; i < count; ++i) {
        uint8_t size[4];
        if (esp_partition_read(partition, data_start + kFileHeader + 4*i, size, sizeof(size)) != ESP_OK)
            return;
        const auto bytes = U32(size);
        if (bytes < 16 || bytes > kImageCapacity || bytes > header.bytes - end)
            return;
        end += bytes;
    }
    if (end != header.bytes || !CheckCrc(partition, data_start, header, true))
        return;
    if (esp_partition_erase_range(partition, kLegacyClipOffset, kLegacyClipSlot) != ESP_OK)
        ESP_LOGW(kTag, "Could not erase the verified legacy clip");
    else
        ESP_LOGI(kTag, "Removed the verified legacy clip");
}

void InitStorage() {
    ESP_LOGI(kTag, "Checking saved image on local dashboard worker");
    storage = nullptr;
    image = {0, 1};
    revision = 0;
    const auto* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "assets");
    uint8_t assets[12];
    if (!p || p->address != kAssetOffset || p->size != kAssetSize || p->encrypted ||
        esp_partition_get_main_flash_sector_size() != kSector ||
        esp_partition_read(p, 0, assets, sizeof(assets)) != ESP_OK ||
        !U32(assets) || !U32(assets+8) || U32(assets+8) > kFirmwareLimit - sizeof(assets)) {
        ESP_LOGW(kTag, "User image unavailable on this flash layout or asset pack");
        storage_checked = true;
        return;
    }
    RestoreImage(p);
    storage = p;
    storage_checked = true;
    ESP_LOGI(kTag, "Image slot at 0x%lx, capacity %zu bytes",
             (unsigned long)(kAssetOffset + kFirmwareLimit), kImageCapacity);
}

bool StorageAvailable() { return storage.load() != nullptr; }
bool StoragePending() { return !storage_checked.load(); }
uint32_t Revision() { return StorageAvailable() ? revision.load() : 0; }

Stored StoredInfo() {
    if (!StorageAvailable())
        return {};
    std::lock_guard lock(mutex);
    return image;
}

const char* SaveImage(const uint8_t* bytes, size_t size) {
    const auto* partition = storage.load();
    if (!partition)
        return "Image storage is unavailable";
    if (!ValidImage(bytes, size))
        return "Invalid Screen Saver image format, size or dimensions";
    Commit header{kCommitMagic, uint32_t(size), Crc32(bytes, size), 0};
    header.check = ~(header.magic ^ header.bytes ^ header.crc);
    std::lock_guard lock(mutex);
    const size_t erased = kSector + (size + kSector - 1) / kSector * kSector;
    MarkMissing();
    if (esp_partition_erase_range(partition, kFirmwareLimit, erased) != ESP_OK ||
        esp_partition_write(partition, kImageData, bytes, size) != ESP_OK ||
        !CheckCrc(partition, kImageData, header) ||
        esp_partition_write(partition, kFirmwareLimit, &header, sizeof(header)) != ESP_OK)
        return "Flash write or verification failed. Please retry the upload";
    image.bytes = uint32_t(size);
    revision = image.revision;
    return nullptr;
}

bool DeleteImage() {
    const auto* partition = storage.load();
    if (!partition)
        return false;
    std::lock_guard lock(mutex);
    if (!image.bytes)
        return true;
    if (esp_partition_erase_range(partition, kFirmwareLimit, kImageSlot) != ESP_OK)
        return false;
    MarkMissing();
    return true;
}

bool ReadImage(uint32_t expected_revision, size_t offset, void* target, size_t bytes) {
    const auto* partition = storage.load();
    if (!partition)
        return false;
    std::lock_guard lock(mutex);
    return image.bytes && expected_revision == image.revision &&
        offset <= image.bytes && bytes <= image.bytes - offset &&
        esp_partition_read(partition, kImageData + offset, target, bytes) == ESP_OK;
}
}  // namespace aura::saver
