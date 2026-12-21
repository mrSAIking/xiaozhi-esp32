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
unsigned writes = 0, interrupt_at = 0;
bool boot_scan = false;
size_t saved_payload = kFirmwareLimit + kSector;

bool Interrupted() { return ++writes == interrupt_at; }

void Boundary(const esp_partition_t* partition, size_t offset, size_t size) {
    assert(partition == &layout && offset >= kFirmwareLimit && offset <= kAssetSize);
    assert(!boot_scan && size <= kAssetSize-offset);
    const size_t end = offset < kLegacyOffset ? kLegacyOffset : kLegacyOffset + kImageSlot;
    assert(offset <= end && size <= end-offset);
}
}

const esp_partition_t* esp_partition_find_first(int, int, const char*) { return &layout; }
size_t esp_partition_get_main_flash_sector_size() { return kSector; }
int esp_partition_read(const esp_partition_t*, size_t offset, void* data, size_t len) {
    if (boot_scan) {
        assert(!StorageAvailable() && !Revision());
        assert(offset == 0 || offset == kFirmwareLimit || offset == kLegacyOffset ||
               (offset >= saved_payload && offset < saved_payload + kImageCapacity));
    }
    assert(offset <= flash.size() && len <= flash.size()-offset);
    std::memcpy(data,flash.data()+offset,len);
    return ESP_OK;
}
int esp_partition_write(const esp_partition_t* part, size_t offset, const void* data, size_t len) {
    Boundary(part,offset,len);
    const auto* src=static_cast<const uint8_t*>(data);
    const bool interrupted = Interrupted();
    const size_t programmed = interrupted ? len/2 : len;
    for (size_t i=0; i<programmed; ++i) {
        assert((flash[offset+i] & src[i]) == src[i]);
        flash[offset+i] &= src[i];
    }
    if (interrupted)
        return -1;
    return ESP_OK;
}
int esp_partition_erase_range(const esp_partition_t* part, size_t offset, size_t len) {
    Boundary(part,offset,len);
    assert(offset % kSector == 0 && len == kSector);
    const bool interrupted = Interrupted();
    std::fill_n(flash.begin()+offset, interrupted ? len/2 : len, 255);
    if (interrupted)
        return -1;
    return ESP_OK;
}

static int maps;
static bool fail_map;
int esp_partition_mmap(const esp_partition_t* p,size_t offset,size_t size,int,const void** data,
                       esp_partition_mmap_handle_t* handle) {
    Boundary(p,offset,size);
    if (fail_map) return -1;
    *data=flash.data()+offset;
    *handle=1;
    assert(++maps==1);
    return ESP_OK;
}
void esp_partition_munmap(esp_partition_mmap_handle_t h) { assert(h==1 && --maps==0); }

struct Reader {
    const uint8_t* data;
    size_t left;
    static int Read(void* ctx,uint8_t* out,size_t count) {
        assert(count<=768);
        auto& r=*static_cast<Reader*>(ctx);
        count=std::min({count,r.left,size_t(113)});
        std::memcpy(out,r.data,count);
        r.data+=count;
        r.left-=count;
        return int(count);
    }
};
static const char* SaveImage(const uint8_t* data,size_t n) {
    Reader reader{data,n};
    return StreamImage(n,Reader::Read,&reader,Crc32(data,n));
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
    const auto stage_legacy = [](size_t slot, const auto& blob) {
        const uint32_t bytes = blob.size(), crc = Crc32(blob.data(),blob.size());
        const Commit header{kCommitMagic,bytes,crc,~(kCommitMagic^bytes^crc)};
        std::memcpy(flash.data()+slot,&header,sizeof(header));
        std::memcpy(flash.data()+slot+kSector,blob.data(),blob.size());
    };
    stage_legacy(kFirmwareLimit, image);
    stage_legacy(kLegacyOffset, legacy_clip);
    boot_scan = true;
    InitStorage();
    boot_scan = false;
    assert(!writes && Revision());  // No flash writes or legacy clip payload scan on restore.
    const auto image_rev = Revision();
    assert(SaveImage(broken.data(),broken.size()) && Revision() == image_rev);
    assert(SaveImage(legacy_clip.data(),legacy_clip.size()));
    const auto assert_stored = [](const auto& expected) {
        std::vector<uint8_t> actual(expected.size());
        assert(StoredInfo().bytes == expected.size());
        assert(ReadImage(Revision(),0,actual.data(),actual.size()) && actual == expected);
    };
    assert_stored(image);
    uint8_t ignored;
    assert(!ReadImage(0,0,&ignored,1));
    assert(!ReadImage(Revision(),image.size(),&ignored,1));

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
    assert(saver_allocated == framebuffer && saver_peak == framebuffer && !maps);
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
    for(int i=0;i<16;++i) {
        auto* spare=static_cast<uint16_t*>(heap_caps_aligned_alloc(64,framebuffer,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
        screen.OfferFrame(spare);
        assert(screen.Tick(Revision())==Presentation::Waiting);
        run_decode();
        assert(screen.Tick(Revision())==Presentation::Visible && saver_peak==framebuffer);
        screen.Close(&fallback);
        assert(!saver_allocated && !maps);
    }
    fail_alloc=true;
    assert(screen.Tick(Revision())==Presentation::Waiting && screen.Decoding());
    run_decode();
    assert(screen.Tick(Revision())==Presentation::Failed && !screen.Decoding() && !maps);
    screen.Close(&fallback);
    fail_alloc=false;
    fail_map=true;
    assert(screen.Tick(Revision())==Presentation::Waiting);
    run_decode();
    assert(screen.Tick(Revision())==Presentation::Failed && !saver_allocated);
    screen.Close(&fallback);
    fail_map=false;
    // A valid slot can be corrupted after startup. Never hand those bytes to JPEG.
    flash[kFirmwareLimit+kSector+image.size()-3]^=1;
    assert(screen.Tick(Revision())==Presentation::Waiting);
    run_decode();
    assert(screen.Tick(Revision())==Presentation::Failed && !saver_allocated && !maps);
    screen.Close(&fallback);
    flash[kFirmwareLimit+kSector+image.size()-3]^=1;
    saver_decode_failure = true;
    assert(screen.Tick(Revision()) == Presentation::Waiting);
    run_decode();
    assert(screen.Tick(Revision()) == Presentation::Failed && !saver_allocated);
    screen.Close(&fallback);

    auto replacement = image;
    replacement[replacement.size()-3] ^= 1;
    // Span multiple erase sectors and program chunks with a legal APP segment.
    constexpr unsigned extra = 4200;
    const size_t marker = kJpegOffset + 2;
    replacement.insert(replacement.begin()+marker, extra + 2, 0);
    replacement[marker] = 255;
    replacement[marker+1] = 224;
    replacement[marker+2] = extra >> 8;
    replacement[marker+3] = extra & 255;
    Put(replacement,16,replacement.size()-kJpegOffset,4);
    assert(ValidImage(replacement.data(), replacement.size()));

    Reader partial{replacement.data(),901};
    assert(StreamImage(kImageCapacity+1,Reader::Read,&partial,0) && partial.left==901);
    assert(StreamImage(replacement.size(),Reader::Read,&partial,0));
    InitStorage();
    assert_stored(image);
    Reader wrong_crc{replacement.data(),replacement.size()};
    assert(StreamImage(replacement.size(),Reader::Read,&wrong_crc,0));
    InitStorage();
    assert_stored(image);
    writes=0;
    const auto legacy_flash = flash;
    assert(!SaveImage(replacement.data(),replacement.size()));
    const auto operations = writes;
    assert(operations > 5);
    assert_stored(replacement);
    InitStorage();
    assert_stored(replacement);
    flash[kLegacyOffset+kSector+replacement.size()-3] ^= 1;
    InitStorage();
    assert_stored(image); // Corrupt newest payload falls back to the older valid image.

    for (unsigned operation = 1; operation <= operations; ++operation) {
        flash = legacy_flash;
        InitStorage();
        writes = 0;
        interrupt_at = operation;
        assert(SaveImage(replacement.data(),replacement.size()));
        assert_stored(image);
        InitStorage();
        assert_stored(image);
    }
    interrupt_at = 0;
    assert(!SaveImage(replacement.data(),replacement.size()));
    assert_stored(replacement);

    // Repeat both directions and retain the last committed image on each reboot.
    for (unsigned i = 0; i < 12; ++i) {
        const auto& next = i % 2 ? replacement : image;
        assert(!SaveImage(next.data(),next.size()));
        InitStorage();
        assert_stored(next);
        assert(!saver_allocated);
    }
    for (unsigned operation : {1u, 2u}) {
        interrupt_at = writes + operation;
        assert(!DeleteImage());
        InitStorage();
        assert_stored(replacement);
    }
    interrupt_at = 0;
    assert(DeleteImage());
    InitStorage();
    assert(!Revision() && !StoredInfo().bytes);
    assert(!SaveImage(image.data(),image.size()));
    InitStorage();
    assert_stored(image);
    assert(Crc32(flash.data(),kFirmwareLimit) == asset_crc);
    assert(std::all_of(flash.begin()+kLegacyOffset+kImageSlot, flash.end(),
                       [](uint8_t byte) { return byte == 255; }));
}
