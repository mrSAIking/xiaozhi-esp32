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
// Writers serialize separately. Never hold the reader lock during socket I/O.
std::mutex writer, mutex;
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

// The mapped input is read-only and valid only during the callback.
bool WithImage(const esp_partition_t* p, unsigned slot, const Record& record,
               Decoder decode = nullptr, uint16_t* output = nullptr) {
    const void* address = nullptr;
    esp_partition_mmap_handle_t handle{};
    if (esp_partition_mmap(p, kSlots[slot] + kSector, record.bytes,
                           ESP_PARTITION_MMAP_DATA, &address, &handle) != ESP_OK)
        return false;
    const auto* data = static_cast<const uint8_t*>(address);
    const bool valid = ValidImage(data, record.bytes) && Crc32(data, record.bytes) == record.crc;
    const bool ok = valid && (!decode || decode(data + kJpegOffset, record.bytes - kJpegOffset, output));
    esp_partition_munmap(handle);
    return ok;
}

// Writer owns the inactive slot. Receive at most one small internal buffer at a
// time, and publish only after checking the actual flash bytes against the sender.
bool CommitImage(const esp_partition_t* partition, size_t size, Receiver receive,
                 void* context, uint32_t crc) {
    uint8_t chunk[768];
    auto fill = [&](size_t n) {
        for (size_t done = 0; done < n;) {
            const int got = receive(context, chunk + done, n - done);
            if (got <= 0 || size_t(got) > n - done) return false;
            done += size_t(got);
        }
        return true;
    };
    size_t count = std::min(size, sizeof(chunk));
    if (size && (!fill(count) || !ValidImageHeader(chunk, size) ||
                 chunk[kJpegOffset] != 0xff || chunk[kJpegOffset+1] != 0xd8))
        return false;
    const unsigned slot = current.magic ? 1u - active_slot : 0;
    const auto start = kSlots[slot];
    uint32_t generation = current.generation + 1;
    if (generation == UINT32_MAX)
        generation = 1;
    Record header{kJournalMagic, uint32_t(size), crc, generation};
    header.check = header.Check();
    const auto started = esp_timer_get_time();
    const size_t end = kSector + (size + kSector - 1) / kSector * kSector;
    for (size_t offset = 0; offset < end; offset += kSector) {
        if (esp_partition_erase_range(partition, start + offset, kSector) != ESP_OK)
            return false;
        vTaskDelay(1);
    }
    LogMediaStage("inactive slot erased", started, end);
    for (size_t done = 0; done < size; done += count) {
        count = std::min(sizeof(chunk), size - done);
        if ((done && !fill(count)) ||
            esp_partition_write(partition, start + kSector + done, chunk, count) != ESP_OK)
            return false;
        if ((done + count) % (8 * sizeof(chunk)) == 0) vTaskDelay(1);
    }
    if (size && !WithImage(partition, slot, header)) return false;
    LogMediaStage("flash verified", started, size);
    std::lock_guard lock(mutex);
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
    std::lock_guard write(writer);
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

const char* StreamImage(size_t size, Receiver receive, void* context, uint32_t expected_crc) {
    std::unique_lock write(writer, std::try_to_lock);
    if (!write) return "Image storage busy";
    const auto* partition = storage.load();
    if (!partition || !receive || size < kJpegOffset + 16 || !ValidStorageLength(size))
        return "Invalid image size or storage unavailable";
    if (!CommitImage(partition, size, receive, context, expected_crc))
        return "Image transfer or verification failed. Retry the upload";
    return nullptr;
}

bool DeleteImage() {
    std::unique_lock write(writer, std::try_to_lock);
    if (!write) return false;
    const auto* partition = storage.load();
    return partition && (!current.bytes || CommitImage(partition, 0, nullptr, nullptr, 0));
}

bool DecodeStored(uint32_t expected, Decoder decode, uint16_t* output) {
    std::lock_guard lock(mutex);
    const auto* p = storage.load();
    return p && current.bytes && expected == revision.load() &&
           WithImage(p, active_slot, current, decode, output);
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
