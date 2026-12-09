#include "saver_screen.h"
#include "saver_diagnostics.h"
#include "saver_store.h"

#include <esp_heap_caps.h>
#include <esp_jpeg_dec.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <memory>
#include <utility>
#include <src/misc/cache/instance/lv_image_cache.h>

namespace aura::saver {
namespace {
constexpr size_t kFrame = kWidth * kHeight * sizeof(uint16_t);
template<class T>
auto Buffer(size_t bytes) {
    return std::unique_ptr<T, decltype(&heap_caps_free)>(
        static_cast<T*>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
        heap_caps_free);
}

bool DecodeJpeg(uint8_t* data, size_t bytes, uint16_t* output) {
    if (!ValidJpeg(data, bytes))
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
        header.width == kWidth && header.height == kHeight;
    if (ok) {
        io.outbuf = reinterpret_cast<uint8_t*>(output);
        ok = jpeg_dec_process(decoder, &io) == JPEG_ERR_OK;
    }
    jpeg_dec_close(decoder);
    return ok;
}
}  // namespace

void MediaScreen::Decode(uint32_t revision) {
    const auto stored = StoredInfo();
    if (!revision || stored.revision != revision || !ValidStorageLength(stored.bytes)) {
        failed_ = true;
        return;
    }
    const size_t bytes = stored.bytes - kJpegOffset;
    const auto started = esp_timer_get_time();
    auto output = Buffer<uint16_t>(kFrame);
    auto jpeg = Buffer<uint8_t>(bytes);
    if (!output || !jpeg || !ReadImage(revision, kJpegOffset, jpeg.get(), bytes)) {
        LogMediaStage("image allocation or read failed", started, kFrame + bytes);
        failed_ = true;
        return;
    }
    LogMediaStage("image buffers ready", started, kFrame + bytes);
    const auto decode_started = esp_timer_get_time();
    const bool decoded = DecodeJpeg(jpeg.get(), bytes, output.get());
    // Transfer ownership once. No second framebuffer or repeated refresh is needed.
    jpeg.reset();
    LogMediaStage(decoded ? "image decoded" : "image decode failed", decode_started, bytes);
    if (!decoded) {
        failed_ = true;
        return;
    }
    std::lock_guard lock(frame_mutex_);
    if (wanted_ == revision)
        ready_ = output.release();
}

Presentation MediaScreen::Tick(uint32_t revision) {
    if (wanted_ != revision) {
        if (running_)
            return Presentation::Waiting;
        wanted_ = revision;
        failed_ = false;
        running_ = true;
        if (xTaskCreate([](void* arg) {
                auto* display = static_cast<MediaScreen*>(arg);
                display->Decode(display->wanted_.load());
                display->running_ = false;
                vTaskDelete(nullptr);
            }, "aura-image", 4096, this, 1, nullptr) != pdPASS) {
            running_ = false;
            failed_ = true;
            LogMediaStage("image task allocation failed", esp_timer_get_time(), 0);
        }
    }
    if (failed_)
        return Presentation::Failed;
    if (screen_)
        return Presentation::Visible;
    {
        std::unique_lock lock(frame_mutex_, std::try_to_lock);
        if (!lock || !ready_)
            return Presentation::Waiting;
        front_ = std::exchange(ready_, nullptr);
    }
    screen_ = lv_obj_create(nullptr);
    auto* image = screen_ ? lv_image_create(screen_) : nullptr;
    if (!image)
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
    lv_image_set_src(image, &descriptor_);
    lv_obj_set_pos(image, 0, 0);
    refresh_started_ = esp_timer_get_time();
    lv_screen_load(screen_);
    return Presentation::Visible;
}

void MediaScreen::RefreshComplete() {
    if (refresh_started_ && screen_ && lv_screen_active() == screen_)
        LogMediaStage("first wallpaper refresh", std::exchange(refresh_started_, 0), 3 * kWidth * kHeight);
}

void MediaScreen::Close(lv_obj_t* fallback) {
    refresh_started_ = 0;
    if (wanted_.exchange(0)) {
        uint16_t* ready;
        {
            std::lock_guard lock(frame_mutex_);
            ready = std::exchange(ready_, nullptr);
        }
        if (ready)
            heap_caps_free(ready);
    }
    if (screen_) {
        if (lv_screen_active() == screen_)
            lv_screen_load(fallback);
        lv_obj_delete(screen_);
        if (descriptor_.data)
            lv_image_cache_drop(&descriptor_);
        screen_ = nullptr;
    }
    if (auto* front = std::exchange(front_, nullptr))
        heap_caps_free(front);
    descriptor_.data = nullptr;
}
}  // namespace aura::saver
