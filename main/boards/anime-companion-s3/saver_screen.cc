#include "saver_screen.h"
#include "saver_settings.h"
#include "saver_store.h"

#include <algorithm>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_jpeg_dec.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <memory>
#include <src/misc/cache/instance/lv_image_cache.h>

namespace aura::saver {
namespace {
constexpr auto kTag = "AuraMedia";
constexpr int kWidth = 320, kHeight = 480;
constexpr size_t kFrame = kWidth * kHeight * sizeof(uint16_t);
template<class T>
auto Buffer(size_t bytes) {
    return std::unique_ptr<T, decltype(&heap_caps_free)>(
        bytes ? static_cast<T*>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) : nullptr,
        heap_caps_free);
}

bool DecodeJpeg(uint8_t* data, uint32_t bytes, Info info, uint16_t* output) {
    if (!ValidJpeg(data, bytes, info))
        return false;
    jpeg_dec_handle_t decoder = nullptr;
    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    config.rotate = JPEG_ROTATE_0D;
    if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK)
        return false;
    jpeg_dec_io_t io{};
    io.inbuf = data;
    io.inbuf_len = static_cast<int>(bytes);
    jpeg_dec_header_info_t header{};
    bool ok = jpeg_dec_parse_header(decoder, &io, &header) == JPEG_ERR_OK &&
        header.width == info.w && header.height == info.h;
    if (ok) {
        io.outbuf = reinterpret_cast<uint8_t*>(output);
        ok = jpeg_dec_process(decoder, &io) == JPEG_ERR_OK;
    }
    jpeg_dec_close(decoder);
    return ok;
}
}  // namespace

void MediaScreen::Decode() {
    const int requested = wanted_.load();
    if (requested < 0)
        return;
    const auto kind = static_cast<Kind>(requested);
    const auto stored = StoredInfo(kind);
    const auto info = stored.info;
    if (!info.frames) {
        failed_ = true;
        return;
    }

    auto offsets = Buffer<uint32_t>((info.frames+1) * sizeof(uint32_t));
    auto image = Buffer<uint16_t>(kFrame);
    if (!offsets || !image) {
        failed_ = true;
        return;
    }
    auto* index = offsets.get();
    if (!ReadMedia(kind, stored.revision, kFileHeader, index+1, info.frames*sizeof(uint32_t))) {
        failed_ = true;
        return;
    }
    index[0] = kFileHeader + info.frames * 4;
    uint32_t largest = 0;
    for (unsigned i=0; i<info.frames; ++i) {
        const auto length = index[i+1];
        if (!length || length > kMaxJpeg || index[i] > info.bytes || length > info.bytes-index[i]) {
            failed_ = true;
            ReportCorruption(kind, stored.revision);
            return;
        }
        index[i+1] = index[i] + length;
        largest = std::max(largest, length);
    }
    if (index[info.frames] != info.bytes) {
        failed_ = true;
        ReportCorruption(kind, stored.revision);
        return;
    }

    auto compressed = Buffer<uint8_t>(largest);
    const bool scaled = info.w != kWidth;
    // Give the library extra alignment room for a padded final MCU.
    const size_t native_bytes = scaled ? ((info.w+15)&~15) * ((info.h+15)&~15) * 2 : 0;
    auto native = Buffer<uint16_t>(native_bytes);
    if (!compressed || (scaled && !native)) {
        failed_ = true;
        return;
    }
    auto* decoded = scaled ? native.get() : image.get();
    const auto start = esp_timer_get_time();
    unsigned last = info.frames;
    int64_t next_decode = start;
    while (wanted_ == requested) {
        const auto now = esp_timer_get_time();
        const auto frame = FrameAt(info, now-start, Current().loop);
        bool busy;
        {
            std::lock_guard lock(frame_mutex_);
            busy = ready_ != nullptr;
        }
        if (!busy && frame != last && now >= next_decode) {
            const auto bytes = index[frame+1] - index[frame];
            if (!ReadMedia(kind, stored.revision, index[frame], compressed.get(), bytes)) {
                failed_ = true;
                break;
            }
            if (!DecodeJpeg(compressed.get(), bytes, info, decoded)) {
                failed_ = true;
                // Decoder allocation failures are not a reason to erase media.
                ESP_LOGW(kTag, "Could not decode frame %u", frame);
                break;
            }
            if (scaled)
                Scale565(decoded, info, [&](unsigned x,unsigned y,uint16_t c) { image.get()[y*kWidth+x]=c; });
            std::lock_guard lock(frame_mutex_);
            if (wanted_ == requested)
                ready_ = image.get();
            last = frame;
            next_decode = now + transfer_us_.load();
        } else if (!busy && kind == Kind::Image && last == 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    {
        std::lock_guard lock(frame_mutex_);
        ready_ = nullptr;
    }
}

Presentation MediaScreen::Tick(Kind kind) {
    const int requested = static_cast<int>(kind);
    if (wanted_ != requested) {
        if (running_)
            return Presentation::Waiting;
        wanted_ = requested;
        failed_ = false;
        running_ = true;
        if (xTaskCreate([](void* arg) {
                auto* display = static_cast<MediaScreen*>(arg);
                display->Decode();
                display->running_ = false;
                vTaskDelete(nullptr);
            }, "aura-media", 4096, this, 1, nullptr) != pdPASS) {
            running_ = false;
            failed_ = true;
        }
    }

    if (failed_)
        return Presentation::Failed;
    {
        std::unique_lock lock(frame_mutex_, std::try_to_lock);
        if (!lock || !ready_)
            return screen_ ? Presentation::Visible : Presentation::Waiting;
        if (!front_)
            front_ = static_cast<uint16_t*>(heap_caps_aligned_alloc(64, kFrame, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!front_)
            return Presentation::Failed;
        std::memcpy(front_, ready_, kFrame);
        ready_ = nullptr;
    }
    publish_at_ = esp_timer_get_time();
    if (!screen_) {
        screen_ = lv_obj_create(nullptr);
        image_ = screen_ ? lv_image_create(screen_) : nullptr;
        if (!image_)
            return Presentation::Failed;
        lv_obj_remove_style_all(screen_);
        lv_obj_remove_flag(screen_, LV_OBJ_FLAG_SCROLLABLE);
        descriptor_.header.magic = LV_IMAGE_HEADER_MAGIC;
        descriptor_.header.cf = LV_COLOR_FORMAT_RGB565;
        descriptor_.header.w = kWidth;
        descriptor_.header.h = kHeight;
        descriptor_.header.stride = kWidth * sizeof(uint16_t);
        descriptor_.data_size = kFrame;
        descriptor_.data = reinterpret_cast<const uint8_t*>(front_);
        lv_image_set_src(image_, &descriptor_);
        lv_obj_set_pos(image_, 0, 0);
        lv_screen_load(screen_);
        ESP_LOGI(kTag, "Media active; free PSRAM %zu bytes, internal %zu bytes",
                 heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        stats_at_ = publish_at_;
    } else {
        lv_obj_invalidate(image_);
    }
    return Presentation::Visible;
}

void MediaScreen::Refreshed(int64_t now) {
    if (!publish_at_)
        return;
    const auto elapsed = now - publish_at_;
    transfer_us_ = elapsed;
    publish_at_ = 0;
    if (wanted_ != static_cast<int>(Kind::Video))
        return;
    ++frames_;
    if (now - stats_at_ >= 5000000) {
        ESP_LOGI(kTag, "Video %.2f displayed fps, last frame %lld ms",
                 frames_*1e6/(now-stats_at_), (long long)(elapsed/1000));
        frames_ = 0;
        stats_at_ = now;
    }
}

void MediaScreen::Close(lv_obj_t* fallback) {
    wanted_ = -1;
    if (screen_) {
        if (lv_screen_active() == screen_)
            lv_screen_load(fallback);
        lv_obj_delete(screen_);
        if (descriptor_.data)
            lv_image_cache_drop(&descriptor_);
        screen_ = image_ = nullptr;
    }
    if (front_) {
        heap_caps_free(front_);
        front_ = nullptr;
    }
    descriptor_.data = nullptr;
    publish_at_ = stats_at_ = 0;
    frames_ = 0;
    transfer_us_ = 0;
}
}  // namespace aura::saver
