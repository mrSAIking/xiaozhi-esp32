#include "saver_format.h"
#include "saver_settings.h"
#include "saver_store.h"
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
unsigned writes = 0;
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
        assert(!StorageAvailable() && !Has(Kind::Image) && !Has(Kind::Video));
        assert(StoredInfo(Kind::Image).info.bytes == 0);
    }
    assert(offset <= flash.size() && len <= flash.size()-offset);
    std::memcpy(data,flash.data()+offset,len);
    return ESP_OK;
}
int esp_partition_write(const esp_partition_t* part, size_t offset, const void* data, size_t len) {
    Boundary(part,offset,len);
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
    ++writes;
    std::fill_n(flash.begin()+offset,len,255);
    return ESP_OK;
}

int main() {
    static_assert(kFirmwareLimit % 65536 == 0);
    static_assert(kFirmwareLimit + kMediaBytes == kAssetSize);
    static_assert(Offset(Kind::Image)+Slot(Kind::Image) == Offset(Kind::Video));
    static_assert(Offset(Kind::Video)+Slot(Kind::Video) == kAssetSize);
    static_assert(Capacity(Kind::Image) == 94208 && Capacity(Kind::Video) == 684032);
    static_assert(!ValidStorageLength(Kind::Image, Capacity(Kind::Image)+1));
    assert(Crc32("123456789", 9) == 0xcbf43926u);

    const auto image = Media(320,480,0,0,1);
    auto info = Validate(image.data(),image.size(),Kind::Image);
    assert(info.w == 320 && info.h == 480 && info.frames == 1);
    assert(!Validate(image.data(),image.size(),Kind::Video).frames);
    for (size_t n = 0; n < image.size(); ++n)
        assert(!Validate(image.data(),n,Kind::Image).frames);
    auto broken = image;
    broken[4] ^= 1;
    assert(!Validate(broken.data(),broken.size(),Kind::Image).frames);
    broken = image;
    broken[16] ^= 1;
    assert(!Validate(broken.data(),broken.size(),Kind::Image).frames);
    broken = image;
    broken.back() = 0;
    assert(!Validate(broken.data(),broken.size(),Kind::Image).frames);
    const auto crc = Crc32(image.data(),image.size());
    assert(crc != Crc32(broken.data(),broken.size()));
    Commit commit{kCommitMagic,uint32_t(image.size()),crc,~(kCommitMagic^uint32_t(image.size())^crc)};
    assert(commit.Valid(Kind::Image));
    ++commit.bytes;
    assert(!commit.Valid(Kind::Image));

    const auto video = Media(160,240,3,60000,180);
    info = Validate(video.data(),video.size(),Kind::Video);
    assert(info.frames == 180);
    assert(FrameAt(info,59999999,true) == 179);
    assert(FrameAt(info,60000000,true) == 0 && FrameAt(info,60000000,false) == 179);
    assert(FrameAt(info,333999,true) == 0 && FrameAt(info,334000,true) == 1);
    auto too_long = Media(160,240,3,60001,181);
    assert(!Validate(too_long.data(),too_long.size(),Kind::Video).frames);
    std::vector<uint16_t> small(160*240);
    small[0] = 0x0330;
    small.back() = 0xc14c;
    Scale565(small.data(),info,[](unsigned x,unsigned y,uint16_t c) {
        assert(c == ((x < 2 && y < 2) ? 0x0330 : (x >= 318 && y >= 478) ? 0xc14c : 0));
    });

    static_assert(!Settings::Decode(0,false).enabled && Settings::Decode(0,true).style == Style::Calendar);
    constexpr Settings saved{false,false,Style::Video,2,8,62};
    constexpr auto rebooted = Settings::Decode(saved.Encode(),true);
    static_assert(rebooted.Encode() == saved.Encode());
    using aura::timer::View;
    aura::timer::Controller controller;
    assert(controller.Start(20,0));
    for (auto screen : {View::Calendar,View::Image,View::Video,View::ScreenSaver}) {
        assert(controller.SetView(screen,2));
        assert(controller.Read(2).view == screen);
        controller.Wake();
        assert(controller.Read(3).view == View::Ai && controller.Read(3).remaining == 20);
    }
    assert(controller.SetView(View::Video,10));
    assert(controller.TryAlarm(20*aura::timer::kSecond,true,5) == aura::timer::Alarm::Chime);

    InitStorage();
    assert(!StorageAvailable());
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
    assert(StorageAvailable() && !Has(Kind::Image) && !Has(Kind::Video));
    const auto asset_crc = Crc32(flash.data(),kFirmwareLimit);
    assert(!SaveMedia(Kind::Image,image.data(),image.size()));
    assert(Has(Kind::Image));
    const auto image_rev = StoredInfo(Kind::Image).revision;
    assert(SaveMedia(Kind::Image,broken.data(),broken.size()) && writes == 3 && Revision(Kind::Image)==image_rev);
    assert(!SaveMedia(Kind::Video,video.data(),video.size()) && Has(Kind::Video));
    boot_scan = true;
    InitStorage();
    boot_scan = false;
    assert(Has(Kind::Image) && Has(Kind::Video));
    std::vector<uint8_t> downloaded(image.size());
    assert(ReadMedia(Kind::Image,Revision(Kind::Image),0,downloaded.data(),downloaded.size()));
    assert(downloaded==image && !ReadMedia(Kind::Image,0,0,downloaded.data(),downloaded.size()));
    assert(!ReadMedia(Kind::Image,Revision(Kind::Image),image.size(),downloaded.data(),1));
    interrupt = true;
    assert(SaveMedia(Kind::Image,image.data(),image.size()) && !Has(Kind::Image));
    InitStorage();
    assert(!Has(Kind::Image) && Has(Kind::Video));
    flash[Offset(Kind::Video)+kSector+video.size()-2] ^= 1;
    InitStorage();
    assert(!Has(Kind::Video));
    interrupt=false;
    assert(!SaveMedia(Kind::Video,video.data(),video.size()));
    assert(DeleteMedia(Kind::Video));
    InitStorage();
    assert(!Has(Kind::Video) && Crc32(flash.data(),kFirmwareLimit) == asset_crc);
}
