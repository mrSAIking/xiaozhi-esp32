#include "saver_store.h"
#include "saver_diagnostics.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <esp_partition.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mutex>

namespace aura::saver {
namespace {
constexpr size_t kSlots[]{kFirmwareLimit, 0x638000};
static_assert(kSlots[0] + kImageSlot == kSlots[1] && kSlots[1] + kImageSlot <= kAssetSize);
constexpr uint32_t kJournalMagic = 0x32435341;  // ASC2 in little endian.
struct Record {
    uint32_t magic = 0, bytes = 0, crc = 0, generation = 0, check = 0;

    uint32_t Check() const { return Crc32(this, offsetof(Record, check)); }
    bool Valid() const {
        return magic == kJournalMagic && generation && check == Check() &&
            (ValidStorageLength(bytes) || (!bytes && !crc));
    }
};
static_assert(sizeof(Record) == 20 && sizeof(Commit) == 16);

std::atomic<const esp_partition_t*> storage{nullptr};
std::atomic<bool> storage_checked{false};
std::mutex mutex;
Record current;
unsigned active_slot = 0;
std::atomic<uint32_t> revision{0};

bool CheckPayload(const esp_partition_t* partition, size_t start, const Record& record) {
    if (!record.bytes)
        return true;
    uint8_t buffer[768];
    uint32_t crc = ~0u;
    for (size_t offset = 0; offset < record.bytes;) {
        const auto count = std::min(sizeof(buffer), size_t(record.bytes) - offset);
        if (esp_partition_read(partition, start + offset, buffer, count) != ESP_OK ||
            (!offset && !ValidImageHeader(buffer, record.bytes)))
            return false;
        crc = ExtendCrc(crc, buffer, count);
        offset += count;
        if (offset % (16 * sizeof(buffer)) == 0)
            vTaskDelay(1);
    }
    return ~crc == record.crc;
}

Record ReadHeader(const esp_partition_t* partition, unsigned slot) {
    Record header;
    if (esp_partition_read(partition, kSlots[slot], &header, sizeof(header)) != ESP_OK)
        return {};
    if (header.Valid())
        return header;
    // ASC1 at the original image offset is the deployed single-slot format.
    if (slot == 0 && Commit{header.magic, header.bytes, header.crc, header.generation}.Valid(kImageCapacity))
        return {kCommitMagic, header.bytes, header.crc, 0, 0};
    return {};
}

void Publish(unsigned slot, Record record) {
    active_slot = slot;
    current = record;
    revision = record.bytes ? (record.generation ? record.generation : UINT32_MAX) : 0;
}

void RestoreImage(const esp_partition_t* partition) {
    const Record headers[]{ReadHeader(partition, 0), ReadHeader(partition, 1)};
    const auto a = headers[0].generation;
    const auto b = headers[1].generation;
    const unsigned newer = b && (!a || (b != a && uint32_t(b - a) < 0x80000000u)) ? 1 : 0;
    for (unsigned slot : {newer, 1u - newer}) {
        const auto& header = headers[slot];
        if (!header.magic)
            continue;
        if (CheckPayload(partition, kSlots[slot] + kSector, header)) {
            Publish(slot, header);
            return;
        }
        ESP_LOGW(kMediaTag, "Ignoring incomplete image in slot %u", slot);
    }
}

bool WritePayload(const esp_partition_t* partition, size_t start, const uint8_t* bytes, size_t size) {
    // Source is in PSRAM. Program flash with a bounded internal stack buffer.
    uint8_t chunk[768];
    for (size_t offset = 0; offset < size;) {
        const size_t count = std::min(sizeof(chunk), size - offset);
        std::memcpy(chunk, bytes + offset, count);
        if (esp_partition_write(partition, start + offset, chunk, count) != ESP_OK)
            return false;
        offset += count;
        if (offset % (8 * sizeof(chunk)) == 0)
            vTaskDelay(1);
    }
    return true;
}

// Called with the storage mutex. The old slot remains intact until a complete
// replacement or tombstone has been checked and committed to the other slot.
bool CommitImage(const esp_partition_t* partition, const uint8_t* bytes, size_t size, uint32_t crc) {
    const unsigned slot = current.magic ? 1u - active_slot : 0;
    const auto start = kSlots[slot];
    uint32_t generation = current.generation + 1;
    if (generation == UINT32_MAX)
        generation = 1;
    Record header{kJournalMagic, uint32_t(size), crc, generation};
    header.check = header.Check();
    const size_t end = kSector + (size + kSector - 1) / kSector * kSector;
    for (size_t offset = 0; offset < end; offset += kSector) {
        if (esp_partition_erase_range(partition, start + offset, kSector) != ESP_OK)
            return false;
        vTaskDelay(1);
    }
    if (!WritePayload(partition, start + kSector, bytes, size) ||
        !CheckPayload(partition, start + kSector, header))
        return false;
    const auto result = esp_partition_write(partition, start, &header, sizeof(header));
    auto written = ReadHeader(partition, slot);
    if (result != ESP_OK)
        ESP_LOGW(kMediaTag, "Image commit write returned %d", int(result));
    if (written.magic != kJournalMagic || written.generation != generation ||
        written.bytes != size || written.crc != crc)
        return false;
    Publish(slot, written);
    return true;
}

}  // namespace

void InitStorage() {
    const auto started = esp_timer_get_time();
    std::lock_guard lock(mutex);
    storage = nullptr;
    Publish(0, {});
    const auto* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "assets");
    uint8_t assets[12];
    if (!p || p->address != kAssetOffset || p->size != kAssetSize || p->encrypted ||
        esp_partition_get_main_flash_sector_size() != kSector ||
        esp_partition_read(p, 0, assets, sizeof(assets)) != ESP_OK ||
        !U32(assets) || !U32(assets+8) || U32(assets+8) > kFirmwareLimit - sizeof(assets)) {
        ESP_LOGW(kMediaTag, "User image unavailable on this flash layout or asset pack");
        storage_checked = true;
        return;
    }
    RestoreImage(p);
    storage = p;
    storage_checked = true;
    LogMediaStage("storage checked", started, current.bytes);
}

bool StorageAvailable() { return storage.load() != nullptr; }
bool StoragePending() { return !storage_checked.load(); }
uint32_t Revision() { return StorageAvailable() ? revision.load() : 0; }

Stored StoredInfo() {
    if (!StorageAvailable())
        return {};
    std::lock_guard lock(mutex);
    return {current.bytes, revision.load()};
}

const char* SaveImage(const uint8_t* bytes, size_t size) {
    const auto* partition = storage.load();
    if (!partition)
        return "Image storage is unavailable";
    if (!ValidImage(bytes, size))
        return "Invalid Screen Saver image format, size or dimensions";
    const auto started = esp_timer_get_time();
    const auto crc = Crc32(bytes, size);
    std::lock_guard lock(mutex);
    if (CommitImage(partition, bytes, size, crc)) {
        LogMediaStage("image committed", started, size);
        return nullptr;
    }
    LogMediaStage("image commit failed", started, size);
    return "Flash write or verification failed. Please retry the upload";
}

bool DeleteImage() {
    const auto* partition = storage.load();
    if (!partition)
        return false;
    std::lock_guard lock(mutex);
    return !current.bytes || CommitImage(partition, nullptr, 0, 0);
}

bool ReadImage(uint32_t expected_revision, size_t offset, void* target, size_t bytes) {
    const auto* partition = storage.load();
    if (!partition)
        return false;
    std::lock_guard lock(mutex);
    return current.bytes && expected_revision == revision.load() &&
        offset <= current.bytes && bytes <= current.bytes - offset &&
        esp_partition_read(partition, kSlots[active_slot] + kSector + offset, target, bytes) == ESP_OK;
}
}  // namespace aura::saver
