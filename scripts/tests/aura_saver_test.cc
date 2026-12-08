#include "saver_format.h"
#include "saver_settings.h"
#include "saver_store.h"
#include "saver_screen.h"
#include <esp_heap_caps.h>
#include <esp_jpeg_dec.h>
#include <freertos/task.h>
#include <utility>
#include <esp_partition.h>
#include <algorithm>
#include <cstring>
#include "timer_model.h"
#include <cassert>
#include <vector>

using namespace aura::saver;

static void Put(std::vector<uint8_t>& data, unsigned offset, unsigned value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i)
        data[offset+i] = value >> (8*i);
}

static std::vector<uint8_t> Media(unsigned w, unsigned h, unsigned fps, unsigned ms, unsigned count) {
    const std::vector<uint8_t> frame{
        255,216,255,192,0,17,8,uint8_t(h>>8),uint8_t(h),uint8_t(w>>8),uint8_t(w),3,
        1,34,0,2,17,1,3,17,1,255,218,0,12,3,1,0,2,17,3,17,0,63,0,17,255,217
    };
    std::vector<uint8_t> data(kFileHeader+4*count);
    Put(data,0,kMediaMagic,4);
    Put(data,4,w,2);
    Put(data,6,h,2);
    Put(data,8,fps,2);
    Put(data,10,count,2);
    Put(data,12,ms,4);
    for (unsigned i = 0; i < count; ++i) {
        Put(data,kFileHeader+4*i,frame.size(),4);
        data.insert(data.end(),frame.begin(),frame.end());
    }
    return data;
}

namespace {
esp_partition_t layout{kAssetOffset, kAssetSize, false};
std::vector<uint8_t> flash(kAssetSize,255);
constexpr size_t kLegacyOffset = 0x638000;
unsigned writes = 0, legacy_erases = 0;
bool interrupt = false;
bool boot_scan = false;

void Boundary(const esp_partition_t* partition, size_t offset, size_t size) {
    assert(partition == &layout && offset >= kFirmwareLimit && offset <= kAssetSize);
    assert(size <= kAssetSize-offset);
}
}

const esp_partition_t* esp_partition_find_first(int, int, const char*) { return &layout; }
size_t esp_partition_get_main_flash_sector_size() { return kSector; }
int esp_partition_read(const esp_partition_t*, size_t offset, void* data, size_t len) {
    if (boot_scan) {
        if (offset < kLegacyOffset)
            assert(!StorageAvailable() && !Revision() && !StoredInfo().bytes);
        else
            assert(StorageAvailable() && Revision());
    }
    assert(offset <= flash.size() && len <= flash.size()-offset);
    std::memcpy(data,flash.data()+offset,len);
    return ESP_OK;
}
int esp_partition_write(const esp_partition_t* part, size_t offset, const void* data, size_t len) {
    Boundary(part,offset,len);
    assert(offset + len <= kLegacyOffset);
    ++writes;
    const auto* src=static_cast<const uint8_t*>(data);
    if (interrupt && offset % kSector == 0 && len == sizeof(Commit)) {
        flash[offset] &= src[0];
        return -1;
    }
    for (size_t i=0; i<len; ++i) {
        assert((flash[offset+i] & src[i]) == src[i]);
        flash[offset+i] &= src[i];
    }
    return ESP_OK;
}
int esp_partition_erase_range(const esp_partition_t* part, size_t offset, size_t len) {
    Boundary(part,offset,len);
    assert(offset % kSector == 0 && len % kSector == 0);
    if (offset == kLegacyOffset) {
        assert(len == kAssetSize-kLegacyOffset && StorageAvailable() && Revision());
        ++legacy_erases;
    } else {
        assert(offset == kFirmwareLimit && len <= kImageSlot);
    }
    ++writes;
    std::fill_n(flash.begin()+offset,len,255);
    return ESP_OK;
}

int main() {
    constexpr uint32_t old = 0xa5000000u | 1 | 2 | (1u << 2) | (2u << 4) | (8u << 6) | (62u << 10);
    static_assert(Settings::Decode(old, false).style == Style::Calendar);
    static_assert(Settings::Decode(old, false).enabled && Settings::Decode(old, false).jpeg == 62);
    static_assert(Settings::Decode((old & ~13u) | 8u, true).style == Style::Image);
    static_assert(!Settings::Decode((old & ~13u) | 8u, true).enabled);
    static_assert(Settings::Decode((old & ~12u) | 12u, true).style == Style::Calendar);
    static_assert(!Settings::Decode(0, false).enabled && Settings::Decode(0, true).style == Style::Calendar);
    constexpr Settings saved{false, Style::Image, 62};
    static_assert(Settings::Decode(saved.Encode(), true).Encode() == saved.Encode());

    static_assert(kFirmwareLimit % 65536 == 0 && kFirmwareLimit + kImageSlot == kLegacyOffset);
    static_assert(kImageCapacity == 94208 && !ValidStorageLength(kImageCapacity + 1));
    assert(Crc32("123456789", 9) == 0xcbf43926u);
    const auto image = Media(320,480,0,0,1);
    assert(ValidImage(image.data(),image.size()));
    for (size_t n=0; n<image.size(); ++n)
        assert(!ValidImage(image.data(),n));
    auto broken = image;
    broken[4] ^= 1;
    assert(!ValidImage(broken.data(),broken.size()));
    broken = image;
    broken[16] ^= 1;
    assert(!ValidImage(broken.data(),broken.size()));
    broken = image;
    broken.back() = 0;
    assert(!ValidImage(broken.data(),broken.size()));
    const auto legacy_clip = Media(160,240,3,1000,3);
    assert(!ValidImage(legacy_clip.data(),legacy_clip.size()));

    using aura::timer::View;
    aura::timer::Controller controller;
    assert(controller.Start(20,0));
    for (auto screen : {View::Calendar,View::Image,View::ScreenSaver}) {
        assert(controller.SetView(screen,2));
        assert(controller.Read(2).view == screen);
        controller.Wake();
        assert(controller.Read(3).view == View::Ai && controller.Read(3).remaining == 20);
    }
    assert(controller.SetView(View::Image,10));
    assert(controller.TryAlarm(20*aura::timer::kSecond,true,5) == aura::timer::Alarm::Chime);

    assert(StoragePending());
    InitStorage();
    assert(!StoragePending() && !StorageAvailable());
    Put(flash,0,1,4);
    Put(flash,8,kFirmwareLimit,4);
    InitStorage();
    assert(!StorageAvailable());
    Put(flash,8,kFirmwareLimit-12,4);
    layout.encrypted = true;
    InitStorage();
    assert(!StorageAvailable());
    layout.encrypted = false;
    InitStorage();
    assert(StorageAvailable() && !Revision());
    const auto asset_crc = Crc32(flash.data(),kFirmwareLimit);
    assert(!SaveImage(image.data(),image.size()) && Revision());
    const auto image_rev = Revision();
    assert(SaveImage(broken.data(),broken.size()) && writes == 3 && Revision() == image_rev);
    assert(SaveImage(legacy_clip.data(),legacy_clip.size()) && writes == 3);

    const auto stage_legacy = [](const auto& blob) {
        const uint32_t bytes = blob.size(), crc = Crc32(blob.data(),blob.size());
        const Commit header{kCommitMagic,bytes,crc,~(kCommitMagic^bytes^crc)};
        std::memcpy(flash.data()+kLegacyOffset,&header,sizeof(header));
        std::memcpy(flash.data()+kLegacyOffset+kSector,blob.data(),blob.size());
    };
    stage_legacy(image);  // A committed still in the old slot is not a clip.
    InitStorage();
    RetireLegacyClip();
    assert(Revision() && legacy_erases == 0);
    auto malformed_clip = legacy_clip;
    Put(malformed_clip,kFileHeader,1,4);
    stage_legacy(malformed_clip);
    InitStorage();
    RetireLegacyClip();
    assert(Revision() && legacy_erases == 0);
    stage_legacy(legacy_clip);
    flash[kLegacyOffset+kSector+legacy_clip.size()-2] ^= 1;
    InitStorage();
    RetireLegacyClip();
    assert(Revision() && legacy_erases == 0);

    stage_legacy(legacy_clip);
    boot_scan = true;
    InitStorage();
    assert(Revision() && legacy_erases == 0);
    RetireLegacyClip();
    boot_scan = false;
    assert(Revision() && legacy_erases == 1);
    assert(std::all_of(flash.begin()+kLegacyOffset,flash.end(),[](uint8_t v) { return v == 255; }));
    InitStorage();
    RetireLegacyClip();
    assert(Revision() && legacy_erases == 1);  // A reboot does not erase a second time.
    std::vector<uint8_t> downloaded(image.size());
    assert(ReadImage(Revision(),0,downloaded.data(),downloaded.size()));
    assert(downloaded == image && !ReadImage(0,0,downloaded.data(),downloaded.size()));
    assert(!ReadImage(Revision(),image.size(),downloaded.data(),1));

    MediaScreen screen;
    lv_obj_t fallback;
    lv_screen_load(&fallback);
    const auto run_decode = [] {
        const auto task = std::exchange(saver_task, nullptr);
        assert(task);
        task(saver_task_arg);
    };
    const size_t framebuffer = kWidth * kHeight * sizeof(uint16_t);
    assert(screen.Tick(Revision()) == Presentation::Waiting && saver_allocated == 0);
    run_decode();
    assert(saver_allocated == framebuffer && saver_peak == framebuffer + image.size() - kJpegOffset);
    assert(screen.Tick(Revision()) == Presentation::Visible && lv_screen_active() != &fallback);
    assert(screen.Tick(Revision()) == Presentation::Visible && !saver_task && saver_allocated == framebuffer);
    screen.Close(&fallback);
    assert(!saver_allocated && lv_screen_active() == &fallback);
    assert(screen.Tick(Revision()) == Presentation::Waiting);
    run_decode();
    screen.Close(&fallback);  // Closed before LVGL consumes the decoded image.
    assert(!saver_allocated);
    assert(screen.Tick(Revision()) == Presentation::Waiting);
    screen.Close(&fallback);  // Closed before the worker even starts.
    run_decode();
    assert(!saver_allocated);
    saver_decode_failure = true;
    assert(screen.Tick(Revision()) == Presentation::Waiting);
    run_decode();
    assert(screen.Tick(Revision()) == Presentation::Failed && !saver_allocated);
    screen.Close(&fallback);

    interrupt = true;
    assert(SaveImage(image.data(),image.size()) && !Revision());
    InitStorage();
    assert(!Revision());
    interrupt = false;
    assert(!SaveImage(image.data(),image.size()) && DeleteImage());
    InitStorage();
    assert(!Revision() && Crc32(flash.data(),kFirmwareLimit) == asset_crc);
}
