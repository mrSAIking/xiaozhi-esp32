#include "avatar_display.h"
#include "caption_clock.h"
#include "aura_music.h"
#include <src/misc/cache/instance/lv_image_cache.h>
#include "board.h"

#include <esp_heap_caps.h>
#include <esp_lvgl_port.h>
#include <esp_random.h>
#include <esp_system.h>
#include <cstring>
#include <cinttypes>
#include <new>

#include "application.h"
#include "assets.h"
#include "assets/lang_config.h"
#include "aura_service.h"
#include "calendar_settings.h"
#include "aura_timer.h"
#include "aura_voice.h"
#include "saver_settings.h"
#include "lvgl_font.h"

extern "C" const uint8_t player_pixels[] asm("_binary_player_bin_start");
extern "C" const uint8_t boot_pixels[] asm("_binary_aura_boot_rgb565_start");

namespace {
constexpr int kWidth = Ili9488::kWidth, kHeight = Ili9488::kHeight;
constexpr size_t kFrameBytes = kWidth * kHeight * sizeof(uint16_t);

constexpr int kPreviewMs = 5000;

int64_t NextBlink(int64_t ms, const avatar::Mode& mode) {
    return ms + mode.interval[0] + esp_random() % (mode.interval[1] - mode.interval[0] + 1);
}
}  // namespace

AvatarDisplay::AvatarDisplay() : LcdDisplay(nullptr, nullptr, kWidth, kHeight) {
    ESP_LOGI("Avatar", "Previous reset: %s", Board::ResetReasonName(esp_reset_reason()));
#if CONFIG_ANIME_PANEL_SELF_TEST
    panel_driver_.RunColorTest();
#endif
    const lv_area_t entire{0, 0, kWidth - 1, kHeight - 1};
    panel_driver_.Flush(entire, boot_pixels, kWidth * 2, kFrameBytes);
    ESP_ERROR_CHECK(heap_caps_check_integrity_all(true) ? ESP_OK : ESP_FAIL);
    ESP_LOGI("Avatar", "Starting LVGL port");
    lvgl_port_cfg_t cfg = ESP_LVGL_PORT_INIT_CONFIG();
    cfg.task_priority = 1;
    cfg.task_affinity = 1;
    cfg.task_max_sleep_ms = 10;
    ESP_ERROR_CHECK(lvgl_port_init(&cfg));
    DisplayLockGuard guard(this);
    const size_t bytes =
        lv_draw_buf_width_to_stride(kWidth, LV_COLOR_FORMAT_RGB565) * Ili9488::kStripRows;
    auto* strip = heap_caps_aligned_alloc(64, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(strip ? ESP_OK : ESP_ERR_NO_MEM);
    display_ = lv_display_create(kWidth, kHeight);
    ESP_ERROR_CHECK(display_ ? ESP_OK : ESP_ERR_NO_MEM);
    // SetupUI publishes a complete stock screen before the first refresh.
    auto* refresh = lv_display_get_refr_timer(display_);
    lv_timer_pause(refresh);
    lv_display_set_color_format(display_, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display_, strip, nullptr, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_user_data(display_, this);
    lv_display_set_flush_cb(
        display_, [](lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
            auto* avatar = static_cast<AvatarDisplay*>(lv_display_get_user_data(display));
            const auto* buffer = lv_display_get_buf_active(display);
            ESP_ERROR_CHECK(buffer && buffer->data == pixels ? ESP_OK : ESP_ERR_INVALID_STATE);
            // Only the temporary screen uses direct GRAM transfers. Never
            // suppress a flush belonging to the character or another owner.
            if (avatar->probe_screen_ && lv_screen_active() == avatar->probe_screen_) {
                lv_display_flush_ready(display);
                return;
            }
            const auto began=esp_timer_get_time();
            avatar->panel_driver_.Flush(*area, pixels, buffer->header.stride, buffer->data_size,
                                        avatar->living_.active && avatar->purple_published_);
            if (avatar->player_disc_pending_) {
                avatar->player_spi_us_ += avatar->panel_driver_.LastSpiUs();
                avatar->player_convert_us_ += avatar->panel_driver_.LastConvertUs();
            }
            if (avatar->purple_published_) {
                auto& perf=avatar->purple_perf_;
                perf.flushed+=lv_area_get_width(area)*lv_area_get_height(area);
                perf.flush+=esp_timer_get_time()-began;
                perf.spi+=avatar->panel_driver_.LastSpiUs();
                perf.convert+=avatar->panel_driver_.LastConvertUs();
            }
            lv_display_flush_ready(display);
        });
    lv_display_add_event_cb(
        display_,
        [](lv_event_t* event) {
            auto* avatar = static_cast<AvatarDisplay*>(lv_event_get_user_data(event));
            avatar->RefreshComplete();
            if (auto callback = avatar->after_refresh_) {
                avatar->after_refresh_ = nullptr;
                Application::GetInstance().Schedule(callback);
            }
        },
        LV_EVENT_REFR_READY, this);
    lv_timer_set_period(refresh, 10);
    ESP_LOGI("Avatar", "LVGL display registered, PSRAM strip=%zu bytes, refresh paused", bytes);
}

const uint16_t* AvatarDisplay::Pixels(int offset) const {
    return purple_pixels_ + (offset - avatar::modes[current_mode_].base) / 2;
}

void AvatarDisplay::SystemMessage(const char* title, const char* message) {
    DisplayLockGuard guard(this);
    if (!system_title_)
        return;
    if (std::strcmp(lv_label_get_text(system_title_), title) != 0)
        lv_label_set_text(system_title_, title);
    if (std::strcmp(lv_label_get_text(system_message_), message) != 0)
        lv_label_set_text(system_message_, message);
    if (lv_screen_active() != setup_screen_)
        lv_screen_load(setup_screen_);
}

void AvatarDisplay::SetChatMessage(const char* role, const char* content) {
    DisplayLockGuard guard(this);
    if (system_message_ && (activation_prompt_ || recovery_))
        lv_label_set_text(system_message_, content ? content : "");
    LcdDisplay::SetChatMessage(role, content);
}

void AvatarDisplay::ShowNotification(const char* text, int duration_ms) {
    DisplayLockGuard guard(this);
    if (!notice_) {
        LcdDisplay::ShowNotification(text, duration_ms);
        return;
    }
    lv_label_set_text(notice_, text);
    lv_obj_remove_flag(notice_, LV_OBJ_FLAG_HIDDEN);
    notice_until_ = esp_timer_get_time() / 1000 + duration_ms;
}

void AvatarDisplay::Volume(int percent) {
    DisplayLockGuard guard(this);
    if (!volume_box_)
        return;
    lv_label_set_text_fmt(volume_label_, LV_SYMBOL_VOLUME_MAX "   %d%%", percent);
    lv_bar_set_value(volume_bar_, percent, LV_ANIM_OFF);
    lv_obj_remove_flag(volume_box_, LV_OBJ_FLAG_HIDDEN);
    volume_until_ = esp_timer_get_time() / 1000 + 1500;
}

void AvatarDisplay::SetTheme(Theme* theme) {
    DisplayLockGuard guard(this);
    LcdDisplay::SetTheme(theme);
    // SetTextFont retains the old owner only through this virtual call.
    // Rebind custom LVGL styles before that owner can be released.
    if (theme && system_message_) {
        auto font = theme->GetTextFont();
        lv_obj_set_style_text_font(system_message_, font ? font->font() : LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_font(notice_, font ? font->font() : LV_FONT_DEFAULT, 0);
    }
}

void AvatarDisplay::SetStatus(const char* status) {
    DisplayLockGuard lock(this);
    if ((recovery_ || activation_prompt_) && status && std::strcmp(status, Lang::Strings::CHECKING_NEW_VERSION) == 0)
        return;  // Keep the previous server error visible while the retry is in progress.
    recovery_ = status && std::strcmp(status, Lang::Strings::ERROR) == 0;
    activation_prompt_ = status && std::strcmp(status, Lang::Strings::ACTIVATION) == 0;
    calendar_blocked_.store(recovery_ || activation_prompt_);
    if (system_title_ && (activation_prompt_ || recovery_))
        lv_label_set_text(system_title_, activation_prompt_ ? "Activation" : "Recovery");
    LcdDisplay::SetStatus(status);
}
void AvatarDisplay::ShowProvisioning() {
    DisplayLockGuard lock(this);
    if (setup_screen_ && lv_screen_active() != setup_screen_)
        lv_screen_load(setup_screen_);
}
void AvatarDisplay::ConnectingWifi() {
    DisplayLockGuard guard(this);
    if (boot_status_)
        lv_label_set_text(boot_status_, "Connecting to Wi-Fi");
}
void AvatarDisplay::AfterRefresh(void (*callback)()) {
    DisplayLockGuard guard(this);
    after_refresh_ = callback;
    auto* timer = lv_display_get_refr_timer(display_);
    lv_timer_resume(timer);
    lv_timer_ready(timer);
}

bool AvatarDisplay::Lock(int) { return lvgl_port_lock(0); }

void AvatarDisplay::SetupUI() {
    DisplayLockGuard guard(this);
    if (IsSetupUICalled())
        return;
    ESP_LOGI("Avatar", "Creating Aura system screens");
    LcdDisplay::SetupUI();
    lv_timer_resume(lv_display_get_refr_timer(display_));
    descriptor_.header.magic = LV_IMAGE_HEADER_MAGIC;
    descriptor_.header.cf = LV_COLOR_FORMAT_RGB565;
    descriptor_.header.w = kWidth;
    descriptor_.header.h = kHeight;
    descriptor_.header.stride = kWidth * 2;
    descriptor_.data_size = kFrameBytes;
    boot_screen_ = lv_obj_create(nullptr);
    lv_obj_remove_style_all(boot_screen_);
    boot_image_ = descriptor_;
    boot_image_.data = boot_pixels;
    auto* logo = lv_image_create(boot_screen_);
    lv_image_set_src(logo, &boot_image_);
    auto* cover = lv_obj_create(boot_screen_);
    lv_obj_remove_style_all(cover);
    lv_obj_set_pos(cover, 0, 302);
    lv_obj_set_size(cover, 320, 66);
    lv_obj_set_style_bg_color(cover, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(cover, 255, 0);
    boot_status_ = lv_label_create(cover);
    lv_label_set_text(boot_status_, "Initializing");
    lv_obj_set_style_text_color(boot_status_, lv_color_hex(0xd8d4df), 0);
    lv_obj_align(boot_status_, LV_ALIGN_TOP_MID, 0, 8);
    boot_fill_ = lv_obj_create(cover);
    lv_obj_remove_style_all(boot_fill_);
    lv_obj_set_size(boot_fill_, 24, 3);
    lv_obj_set_style_bg_color(boot_fill_, lv_color_hex(0x9333ea), 0);
    lv_obj_set_style_bg_opa(boot_fill_, 255, 0);
    setup_screen_ = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(setup_screen_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(setup_screen_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(setup_screen_, LV_OBJ_FLAG_SCROLLABLE);
    // Crop the centered logo from the existing boot art without a second asset.
    auto* crop = lv_obj_create(setup_screen_);
    lv_obj_remove_style_all(crop);
    lv_obj_remove_flag(crop, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(crop, 320, 150);
    auto* mark = lv_image_create(crop);
    lv_image_set_src(mark, &boot_image_);
    lv_obj_set_y(mark, -142);
    auto label = [](lv_obj_t* parent, int y, uint32_t color) {
        auto* obj = lv_label_create(parent);
        lv_obj_set_width(obj, 284);
        lv_obj_align(obj, LV_ALIGN_TOP_MID, 0, y);
        lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
        lv_label_set_text(obj, "");
        return obj;
    };
    system_title_ = label(setup_screen_, 172, 0xda91ff);
    system_message_ = label(setup_screen_, 225, 0xffffff);
    if (auto font = GetTheme() ? GetTheme()->GetTextFont() : nullptr)
        lv_obj_set_style_text_font(system_message_, font->font(), 0);
    volume_box_ = lv_obj_create(lv_layer_top());
    lv_obj_set_size(volume_box_, 136, 57);
    lv_obj_align(volume_box_, LV_ALIGN_TOP_LEFT, 8, 8);
    lv_obj_set_style_pad_all(volume_box_, 7, 0);
    lv_obj_set_style_bg_color(volume_box_, lv_color_hex(0x17131c), 0);
    lv_obj_set_style_bg_opa(volume_box_, LV_OPA_90, 0);
    lv_obj_remove_flag(volume_box_, LV_OBJ_FLAG_SCROLLABLE);
    volume_label_ = lv_label_create(volume_box_);
    lv_obj_set_style_text_color(volume_label_, lv_color_white(), 0);
    volume_bar_ = lv_bar_create(volume_box_);
    lv_obj_set_size(volume_bar_, 112, 5);
    lv_obj_align(volume_bar_, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_obj_set_style_bg_color(volume_bar_, lv_color_hex(0x9333ea), LV_PART_INDICATOR);
    lv_obj_add_flag(volume_box_, LV_OBJ_FLAG_HIDDEN);
    notice_ = label(lv_layer_top(), 76, 0xffffff);
    lv_obj_set_style_bg_color(notice_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(notice_, LV_OPA_80, 0);
    lv_obj_add_flag(notice_, LV_OBJ_FLAG_HIDDEN);
    const auto request = RequestedCharacter();
    ESP_LOGI("Avatar", "Startup selection: %s, %s body, %s background, mode=%d",
             orb::VisualName(request.visual), request.half ? "half" : "full",
             request.white ? "white" : "black", avatar::ResolveCharacterMode(request));
    lv_screen_load(boot_screen_);
    auto* timer = lv_timer_create(
        [](lv_timer_t* timer) {
            static_cast<AvatarDisplay*>(lv_timer_get_user_data(timer))->Tick();
        },
        10, this);
    ESP_ERROR_CHECK(timer ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_LOGI("Avatar", "System UI ready; character loading deferred");
}

bool AvatarDisplay::Invalidate(const avatar::Rect& rect) {
    lv_area_t image;
    lv_obj_get_coords(image_, &image);
    const int x = image.x1 + rect.x, y = image.y1 + rect.y;
    const lv_area_t area{x, y, x + rect.w - 1, y + rect.h - 1};
    return lv_obj_invalidate_area(image_, &area) == LV_RESULT_OK;
}

void AvatarDisplay::Patch(const avatar::Rect& rect, int offset) {
    avatar::Composite(frame_, rect, Pixels(offset));
    Invalidate(rect);
}

void AvatarDisplay::ReleasePurpleBody() {
    if (purple_body_) heap_caps_free(purple_body_);
    if (purple_back_) heap_caps_free(purple_back_);
    if (purple_damage_) heap_caps_free(purple_damage_);
    purple_damage_=nullptr;
    purple_body_=nullptr;
    purple_back_=nullptr;
    purple_published_=0;
    purple_perf_={};
    region_=0;
}

avatar::CharacterRequest AvatarDisplay::RequestedCharacter() const {
    return {visual_.load(), requested_half_.load(), requested_white_.load()};
}

bool AvatarDisplay::EnsureFramebuffer() {
#if CONFIG_ANIME_SETUP_UI_ONLY
    return false;
#else
    if (frame_)
        return true;
    frame_ = static_cast<uint16_t*>(
        heap_caps_aligned_alloc(64, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!frame_) {
        ESP_LOGE("Avatar", "Framebuffer allocation failed (%s, %zu bytes, largest PSRAM block %zu)",
                 esp_err_to_name(ESP_ERR_NO_MEM), kFrameBytes,
                 heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        return false;
    }
    std::memset(frame_, 0, kFrameBytes);
    avatar_screen_ = lv_obj_create(nullptr);
    image_ = avatar_screen_ ? lv_image_create(avatar_screen_) : nullptr;
    if (!image_ || !CreateOverlays()) {
        if (avatar_screen_)
            lv_obj_delete(avatar_screen_);
        avatar_screen_ = image_ = dot_ = caption_bar_ = caption_label_ = nullptr;
        heap_caps_free(frame_);
        frame_ = nullptr;
        ESP_LOGE("Avatar", "Character UI allocation failed (%s)", esp_err_to_name(ESP_ERR_NO_MEM));
        return false;
    }
    lv_obj_remove_style_all(avatar_screen_);
    lv_obj_remove_flag(avatar_screen_, LV_OBJ_FLAG_SCROLLABLE);
    descriptor_.data = reinterpret_cast<const uint8_t*>(frame_);
    lv_image_set_src(image_, &descriptor_);
    lv_obj_set_pos(image_, 0, 0);
    ESP_LOGI("Avatar", "Framebuffer allocated: %zu bytes PSRAM", kFrameBytes);
    return true;
#endif
}

void AvatarDisplay::ReleaseCharacter() {
    ReleasePurpleBody();
    heap_caps_free(purple_pixels_);
    purple_pixels_ = nullptr;
    purple_pixels_bytes_ = 0;
    current_mode_ = avatar::kNoCharacter;
}

bool AvatarDisplay::LoadMode(int selected, bool white, int64_t ms) {
    const auto slice = avatar::CharacterPixels(selected, white);
    if (!slice.bank || !frame_ || asset_state_.load() != AssetState::Ready)
        return false;

    const auto& bank = *slice.bank;
    const int first = selected & ~1;
    ESP_LOGI("Avatar", "Loading character mode=%d, bank=%s, background=%s",
             selected, bank.pixels, white ? "white" : "black");
    if (selected != current_mode_)
        ReleaseCharacter();
    if (purple_pixels_bytes_ != slice.bytes) {
        purple_pixels_ = static_cast<uint16_t*>(
            heap_caps_malloc(slice.bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        purple_pixels_bytes_ = purple_pixels_ ? slice.bytes : 0;
    }

    auto& assets = Assets::GetInstance();
    esp_err_t err = ESP_OK;
    if (!purple_pixels_)
        err = ESP_ERR_NO_MEM;
    else if (!assets.CopyAssetRange(bank.pixels, 2 * size_t(bank.stride),
                                    slice.offset, purple_pixels_, slice.bytes))
        err = ESP_ERR_INVALID_SIZE;

    const auto body_bytes = avatar::PurpleSourceBytes(selected);
    const auto back_bytes = 2 * avatar::PurpleBackPixels(selected);
    if (err == ESP_OK && !purple_body_) {
        const auto full_bytes = avatar::PurpleSourceBytes(first);
        const auto half_bytes = avatar::PurpleSourceBytes(first + 1);
        purple_body_ = static_cast<uint8_t*>(heap_caps_malloc(body_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        purple_back_ = static_cast<uint16_t*>(heap_caps_malloc(back_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        auto* damage = heap_caps_malloc(sizeof(avatar::PurpleDamage), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (damage)
            purple_damage_ = new (damage) avatar::PurpleDamage;
        if (!purple_body_ || !purple_back_ || !purple_damage_)
            err = ESP_ERR_NO_MEM;
        else if (!assets.CopyAssetRange(bank.body, full_bytes + half_bytes,
                                        selected == first ? 0 : full_bytes, purple_body_, body_bytes))
            err = ESP_ERR_INVALID_SIZE;
    }
    if (err != ESP_OK) {
        ESP_LOGW("Avatar", "Character mode %d could not load: %s", selected, esp_err_to_name(err));
        ReleaseCharacter();
        return false;
    }
    white_ = white;
    current_mode_ = selected;
    const auto& mode = avatar::modes[selected];
    std::memcpy(frame_, Pixels(mode.base), kFrameBytes);
    ESP_LOGI("Avatar", "Character mode %d ready: PSRAM frame/patches/foreground/scratch %zu/%zu/%zu/%zu bytes; "
             "PSRAM free/largest %zu/%zu, internal free/largest %zu/%zu, DMA free %zu, LVGL stack HWM %u",
             selected, kFrameBytes, slice.bytes, body_bytes, back_bytes + sizeof(avatar::PurpleDamage),
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM), heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
             unsigned(uxTaskGetStackHighWaterMark(nullptr)));
    purple_neutral_ = true;
    eye_ = mouth_ = 0;
    blink_at_ = NextBlink(ms, mode);
    mouth_at_ = due_ms_ = ms;
    region_ = 0;
    purple_published_ = 0;
    purple_perf_ = {};
    living_ = {};
    living_sample_us_=0;
    purple_transfer_us_ = 0;
    pose_ = {};
    return true;
}

void AvatarDisplay::RefreshComplete() {
    const auto now = esp_timer_get_time();
    if (purple_published_) {
        const auto now=esp_timer_get_time();
        const int cost=now-purple_published_;
        purple_transfer_us_=purple_transfer_us_ ? (3*purple_transfer_us_+cost)/4 : cost;
        purple_published_=0;
        auto& stats=purple_perf_;
        if (living_.active && stats.facial) {
            if (stats.face_last && now-stats.face_last<200000) {
                stats.face_us+=now-stats.face_last;
                ++stats.face_samples;
            }
            stats.face_last=now;
        } else {
            stats.face_last=0;
        }
        ++stats.poses;
        stats.pixels+=purple_pose_pixels_;
        if (stats.last) {
            const unsigned interval=(now-stats.last)/1000;
            stats.min_ms=stats.min_ms ? std::min(stats.min_ms,interval) : interval;
            stats.max_ms=std::max(stats.max_ms,interval);
        }
        stats.last=now;
        if (now-stats.start>=5000000) {
            const auto n=stats.poses;
            ESP_LOGI("Avatar","Character body %.2f fps, interval %u..%u ms, CPU %" PRId64
                     " us, changed %u px, sent %u px / %u RGB666 bytes, flush %" PRId64
                     " us (convert %" PRId64 ", SPI %" PRId64 "), heap %u, PSRAM %u free",
                     n*1e6/(now-stats.start),stats.min_ms,stats.max_ms,stats.cpu/n,
                     stats.pixels/n,stats.flushed/n,3*stats.flushed/n,stats.flush/n,
                     stats.convert/n,stats.spi/n,
                     unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                     unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
            if (living_.active) {
#if CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER
                TaskStatus_t task{};
                vTaskGetInfo(nullptr,&task,pdFALSE,eRunning);
                const uint32_t runtime=task.ulRunTimeCounter;
                if (living_sample_us_)
                    ESP_LOGI("Living","LVGL task CPU %.1f%% of one core",
                             (runtime-living_runtime_)*100.0/(now-living_sample_us_));
                living_runtime_=runtime;
                living_sample_us_=now;
#endif
                ESP_LOGI("Living","face burst %.1f fps (%u intervals), prep duty %.1f%%, largest internal %u, wake %d, stack HWM %u",
                         stats.face_us ? stats.face_samples*1e6/stats.face_us : 0.,stats.face_samples,
                         stats.cpu*100.0/(now-stats.start),
                         unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                         int(Application::GetInstance().GetAudioService().IsWakeWordRunning()),
                         unsigned(uxTaskGetStackHighWaterMark(nullptr)));
            }
            stats={};
            stats.start=stats.last=now;
        }
    }
    if(player_start_us_){
        // A full player open and small text changes are not disc benchmarks.
        if (player_disc_pending_) {
            player_refresh_ms_ = int((now - player_start_us_) / 1000);
            player_cost_ = music::ui::PlayerRenderer::FilterCost(player_cost_, player_refresh_ms_);
            player_next_ = std::max<int64_t>(now / 1000 + 10, player_start_us_ / 1000 +
                music::ui::PlayerRenderer::Interval(player_cost_));
            if (player_last_us_) {
                const int gap = int((now - player_last_us_) / 1000);
                if (!player_interval_min_ || gap < player_interval_min_) player_interval_min_ = gap;
                player_interval_max_ = std::max(player_interval_max_, gap);
            }
            player_last_us_ = now;
            ++player_frames_;
            player_disc_pending_ = false;
            if (player_refresh_ms_ >= 550) {
                player_retry_ms_ = now / 1000 + 1000;
                ESP_LOGW("AuraPlayer", "Disc refresh %d ms, backing off 1 s", player_refresh_ms_);
            }
        }
        player_start_us_=0;
    }
    if (orb_pending_us_) {
        const auto now = esp_timer_get_time();
        orb_spi_us_ = now - orb_pending_us_;
        orb_pending_us_ = 0;
        ++orb_frames_;
        if (now-orb_stats_us_ >= 5000000) {
            ESP_LOGI("AuraOrb", "%.1f frames/s, render %d us, refresh %d us, PSRAM %zu bytes",
                     orb_frames_*1e6/(now-orb_stats_us_), orb_cpu_us_,orb_spi_us_,sizeof(OrbSession));
            orb_stats_us_ = now;
            orb_frames_ = 0;
        }
    }

}

void AvatarDisplay::SetTextMode(bool enabled) {
    std::lock_guard lock(captions_mutex_);
    captions_.Enable(enabled);
}

void AvatarDisplay::SetConversationText(const char* role, const char* content) {
#if CONFIG_ANIME_SETUP_UI_ONLY
    LcdDisplay::SetChatMessage(role, content);
    return;
#endif
    const bool answer = std::strcmp(role, "assistant") == 0;
    if (answer && Application::GetInstance().IsSpeechAborted())
        return;
    std::lock_guard lock(captions_mutex_);
    captions_.Submit(answer, content, esp_timer_get_time() / 1000);
}
void AvatarDisplay::SetTimedSentence(uint32_t position, const char* text) {
    if (text && Application::GetInstance().IsSpeechAborted()) return;
    std::lock_guard lock(captions_mutex_);
    if (text) captions_.Sentence(position, text);
    else captions_.Seal(position);
}

void AvatarDisplay::FinishConversationText() {
    std::lock_guard lock(captions_mutex_);
    captions_.Finish();
}
void AvatarDisplay::CancelConversationText() {
    std::lock_guard lock(captions_mutex_);
    captions_.Clear();
}

bool AvatarDisplay::CreateOverlays() {
    dot_ = lv_obj_create(avatar_screen_);
    if (!dot_)
        return false;
    lv_obj_remove_style_all(dot_);
    lv_obj_set_size(dot_, 7, 7);
    lv_obj_align(dot_, LV_ALIGN_TOP_RIGHT, -10, 10);
    lv_obj_set_style_radius(dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot_, lv_color_hex(0x22ff66), 0);
    lv_obj_set_style_bg_opa(dot_, LV_OPA_COVER, 0);
    dot_color_ = 0;
    lv_obj_add_flag(dot_, LV_OBJ_FLAG_HIDDEN);

    caption_bar_ = lv_obj_create(avatar_screen_);
    if (!caption_bar_)
        return false;
    lv_obj_remove_style_all(caption_bar_);
    lv_obj_remove_flag(caption_bar_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(caption_bar_, 320, 42);
    lv_obj_align(caption_bar_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(caption_bar_, lv_color_hex(0x101012), 0);
    lv_obj_set_style_bg_opa(caption_bar_, 250, 0);
    lv_obj_add_flag(caption_bar_, LV_OBJ_FLAG_HIDDEN);
    auto* viewport = lv_obj_create(caption_bar_);
    if (!viewport)
        return false;
    lv_obj_remove_style_all(viewport);
    lv_obj_remove_flag(viewport, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(viewport, 300, 42);
    lv_obj_center(viewport);
    caption_label_ = lv_label_create(viewport);
    if (!caption_label_)
        return false;
    lv_label_set_text(caption_label_, "");
    lv_obj_set_width(caption_label_, LV_SIZE_CONTENT);
    lv_obj_set_style_text_align(caption_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(caption_label_, 0, 0);
    lv_obj_align(caption_label_, LV_ALIGN_LEFT_MID, 0, 0);
    return true;
}

void AvatarDisplay::UpdateOverlays(int64_t ms, unsigned color, bool active) {
    if (dot_color_ != color) {
        dot_color_ = color;
        if (color) {
            lv_obj_set_style_bg_color(dot_, lv_color_hex(color), 0);
            lv_obj_remove_flag(dot_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(dot_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    int alpha, ink;
    int x;
    bool visible, font_changed = false;
    auto font = GetTheme() ? GetTheme()->GetTextFont() : nullptr;
    if (font && font != caption_font_) {
        lv_obj_set_style_text_font(caption_label_, font->font(), 0);
        caption_font_ = font;
        font_changed = true;
    }
    {
        std::lock_guard lock(captions_mutex_);
        if (font_changed)
            captions_.FontChanged();
        captions_.Tick(ms, active, [&](const char* str, size_t bytes) {
            lv_point_t size{};
            std::string prefix;
            if (str[bytes]) {
                prefix.assign(str, bytes);
                str = prefix.c_str();
            }
            lv_text_get_size(&size, str, lv_obj_get_style_text_font(caption_label_, LV_PART_MAIN),
                             lv_obj_get_style_text_letter_space(caption_label_, LV_PART_MAIN), 0, LV_COORD_MAX,
                             LV_TEXT_FLAG_NONE);
            return size.x;
        }, aura::speech.Read(ms),
           lv_obj_get_style_text_font(caption_label_, LV_PART_MAIN)->line_height <= 21);
        visible = captions_.Visible();
        if (caption_revision_ != captions_.revision || font_changed) {
            caption_revision_ = captions_.revision;
            if (!visible) {
                lv_obj_add_flag(caption_bar_, LV_OBJ_FLAG_HIDDEN);
                return;
            }
            lv_obj_remove_flag(caption_bar_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(caption_label_, captions_.text.c_str());
            lv_obj_set_style_text_color(caption_label_,
                                        lv_color_hex(captions_.assistant ? 0xffffff : 0xa8c7fa), 0);
        }
        if (!visible)
            return;
        alpha = captions_.StripOpacity(ms);
        ink = captions_.Opacity(ms);
        x = captions_.X() - 10;
    }
    if (ink != ink_opacity_) {
        lv_obj_set_style_text_opa(caption_label_, ink, 0);
        ink_opacity_ = ink;
    }
    if (alpha != opacity_) {
        lv_obj_set_style_bg_opa(caption_bar_, alpha * 250 / 255, 0);
        opacity_ = alpha;
    }

    if (x != caption_x_) {
        lv_obj_set_x(caption_label_, x);
        caption_x_ = x;
    }
}

namespace {
void ProbeMemory(int index) {
    auto& sample = aura::strip_probe::samples[index];
    multi_heap_info_t info{};
    heap_caps_get_info(&info, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    sample.free = info.total_free_bytes;
    sample.largest = info.largest_free_block;
    sample.psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI("StripProbe", "sample %d internal=%d largest=%d PSRAM=%d", index,
             sample.free.load(), sample.largest.load(), sample.psram.load());
}
}  // namespace

void AvatarDisplay::ProbeTick() {
    namespace probe = aura::strip_probe;
    static_assert(probe::Width == kWidth && probe::Height == kHeight &&
                  probe::Rows <= Ili9488::kStripRows);
    if (probe_.y == kHeight) return; // GRAM holds the completed test.
    namespace flash = aura::strip_flash;
    auto fail = [](const char* message) {
        probe::issue = message;
        if (probe::stored) aura::saver::Availability("unknown");
        probe::Cancel();
        ESP_LOGW("StripProbe", "%s", message);
    };
    // One owner between LVGL refreshes. Each synchronous Flush joins DMA.
    auto* buf = lv_display_get_buf_active(display_);
    if (!buf || !buf->data || buf->data_size < probe::Bytes)
        return fail("Display buffer unavailable");
    if (!probe::owned) {
        probe::owned = true;
        if (!probe::requested) { probe::owned = false; return; }
        probe::rows = probe::elapsed = probe::spi = probe::prepare = 0;
        probe::read_us = probe::verify_us = 0;
        for (auto& s : probe::samples) s.free = s.largest = s.psram = 0;
        ProbeMemory(0);
        probe_start_ = esp_timer_get_time();
        if (probe::stored) {
            probe_partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                       ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "assets");
            if (!probe_partition_ || !flash::ValidLayout(probe_partition_->address,
                    probe_partition_->size, probe_partition_->encrypted))
                return fail("Unexpected assets partition layout");
        }
        probe_screen_ = lv_obj_create(nullptr);
        if (!probe_screen_) return fail("Test screen unavailable");
        lv_screen_load(probe_screen_);
    }

    // Reuse the idle internal conversion strip as flash scratch. In particular,
    // do not read into external RAM with the flash cache suspended.
    static_assert(flash::Sector <= probe::DmaBytes);
    auto* scratch = panel_driver_.IdleStrip();
    auto fetch = [&](uint32_t off, uint32_t len) {
        if (!probe_partition_ || !flash::Allowed(off,len) || len > probe::DmaBytes)
            return false;
        const auto start = esp_timer_get_time();
        const auto err = esp_partition_read(probe_partition_, off, scratch, len);
        probe::read_us += int(esp_timer_get_time()-start);
        return err == ESP_OK;
    };
    auto submit = [&](int y) {
        const lv_area_t area{0, y, kWidth-1, y+probe::Rows-1};
        panel_driver_.Flush(area, buf->data, kWidth*2, probe::Bytes);
    };
    // Bound each turn and check input between strips, including CRC preflight.
    const auto turn = esp_timer_get_time();
    int sent = 0;
    for (int step=0; step<12 && sent<(animation_ ? 4 : 3) && probe_.y<kHeight; ++step) {
        const auto begin = esp_timer_get_time();
        if (begin-turn>=12000 || !probe::requested || music::active ||
            Application::GetInstance().GetDeviceState()!=kDeviceStateIdle) break;
        const int read_before = probe::read_us;
        if (probe::stored && !probe_reader_.verified) {
            const auto result = probe_reader_.Verify(scratch,fetch);
            probe::verify_us += int(esp_timer_get_time()-begin)-(probe::read_us-read_before);
            if (result==flash::Result::Io) return fail("Flash read failed");
            if (result==flash::Result::Invalid) return fail("No valid stored image");
            continue;
        }
        if (probe::stored && probe_reader_.Size()!=flash::Payload) {
            // Never skip a dependent delta. A slow transfer stretches playback.
            if (animation_ && begin<animation_->due) return;
            auto& app=Application::GetInstance();
            if (app.IsListeningStartPending() || app.GetAudioService().IsAudioProcessorRunning() ||
                !app.GetAudioService().IsPlaybackIdle()) return;
            auto read=[&](uint32_t off,uint32_t n) {
                return off<probe_reader_.Size() && n<=probe_reader_.Size()-off &&
                       fetch(probe_reader_.base+flash::Sector+off,n);
            };
            if (!animation_) {
                if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)<8192)
                    return fail("Insufficient memory for animation");
                animation_.reset(new(std::nothrow) flash::Playback);
                if (!animation_ || !animation_->stream.Open(probe_reader_.Size(),scratch,read,
                                                           animation_->palette))
                    return fail("Animation unavailable");
            }
            auto& a=*animation_;
            auto& s=a.stream;
            if (!s.left) {
                a.started=begin;
                probe::read_us=probe::spi=probe::prepare=0;
            }
            const auto prior=probe::read_us.load();
            if (!s.Next(scratch,read,a.palette,reinterpret_cast<uint16_t*>(buf->data)))
                return fail("Invalid animation strip");
            if (!probe::requested || music::active || app.IsListeningStartPending()) {
                probe::Cancel();
                return;
            }
            panel_driver_.Flush({s.x,s.y,s.x+s.width-1,s.y+3},buf->data,s.width*2,probe::Bytes);
            ++sent;
            const auto now=esp_timer_get_time();
            probe::spi+=panel_driver_.LastSpiUs();
            probe::prepare+=int(now-begin)-panel_driver_.LastSpiUs()-(probe::read_us-prior);
            if (s.left) continue;
            probe::elapsed=int(now-a.started);
            if (probe::rows!=kHeight) {
                probe::rows=kHeight;
                ProbeMemory(1);
                aura::saver::SetActive("image");
                a.started=now; // initial keyframe is not part of the loop budget
            }
            a.due=a.started+s.delay*1000LL;
            return;
        }
        if (probe::stored) {
            if (!probe_reader_.Load(probe_.y,fetch)) return fail("Pixel read failed");
            std::memcpy(buf->data,scratch,probe::Bytes);
            if (!probe_.Send(submit)) break;
        } else if (!probe_.Step(reinterpret_cast<uint16_t*>(buf->data),submit)) break;
        ++sent;
        probe::spi += panel_driver_.LastSpiUs();
        probe::prepare += int(esp_timer_get_time()-begin) - panel_driver_.LastSpiUs()
                          - (probe::read_us-read_before);
        probe::rows = probe_.y;
    }
    probe::elapsed = int(esp_timer_get_time()-probe_start_);
    if (probe_.y == kHeight) {
        ProbeMemory(1);
        aura::saver::SetActive(probe::stored ? "image" : "test");
        ESP_LOGI("StripProbe", "480 rows wall=%d us prepare=%d us SPI incl DMA=%d us",
                 probe::elapsed.load(), probe::prepare.load(), probe::spi.load());
    }
}

void AvatarDisplay::Tick() {
    auto& app = Application::GetInstance();
    const auto state = app.GetDeviceState();
    // The application advances audio state without waiting for an SPI refresh.
    const auto ui = conversation_ui_.exchange(kDeviceStateUnknown);
    if (ui == state) {
        switch (ui) {
            case kDeviceStateIdle:
                SetStatus(Lang::Strings::STANDBY);
                ClearChatMessages();
                break;
            case kDeviceStateConnecting: SetStatus(Lang::Strings::CONNECTING); break;
            case kDeviceStateListening: SetStatus(Lang::Strings::LISTENING); break;
            case kDeviceStateSpeaking:
            case kDeviceStateNotifying: SetStatus(Lang::Strings::SPEAKING); break;
            default: break;
        }
    }
    const auto now_us = esp_timer_get_time();
    const int64_t ms = now_us / 1000;
    if (volume_until_ && ms >= volume_until_) {
        lv_obj_add_flag(volume_box_, LV_OBJ_FLAG_HIDDEN);
        volume_until_ = 0;
    }
    if (notice_until_ && ms >= notice_until_) {
        lv_obj_add_flag(notice_, LV_OBJ_FLAG_HIDDEN);
        notice_until_ = 0;
    }
    if (player_ && !music::active) {
        if(lv_screen_active()==player_)lv_screen_load(setup_screen_);
        lv_obj_delete(player_);
        player_ = player_image_ = nullptr;
        player_ui_.Reset();
        player_disc_pending_ = false;
        player_retry_ms_ = player_next_ = player_start_us_ = player_stats_ms_ = 0;
        player_cost_ = player_cpu_us_ = player_frames_ = 0;
        player_last_us_ = player_interval_min_ = player_interval_max_ = 0;
        player_spi_us_ = player_convert_us_ = player_refresh_ms_ = 0;
    }
    if (startup_state_ != state) {
        startup_state_ = state;
        startup_state_ms_ = ms;
        startup_wait_logged_ = false;
    }
    const auto request = RequestedCharacter();
    const bool can_preview = request.visual != orb::Visual::Orb && avatar::AllowsPreview(state);
    if (preview_requested_.exchange(false) && can_preview)
        preview_until_ = ms + kPreviewMs;
    if (!can_preview)
        preview_until_ = 0;
    const bool wait_expired = avatar::StartupWaitExpired(state, ms - startup_state_ms_);
    const auto screen = avatar::StartupScreen(state, can_preview && ms < preview_until_,
                                              recovery_, activation_prompt_, wait_expired);
    namespace probe = aura::strip_probe;
    if (probe::reserved)
        aura::saver::Pump(screen==avatar::Screen::Visual && !after_refresh_ && lv_screen_active()==avatar_screen_);
    if (probe::requested || probe::owned) {
        const auto status = aura::timer::Status();
        if (probe::requested && screen == avatar::Screen::Visual && state == kDeviceStateIdle &&
            !app.IsListeningStartPending() && !music::active && !after_refresh_ &&
            !recovery_ && !activation_prompt_ &&
            (!voice::Wake() || app.GetAudioService().IsWakeWordRunning()) &&
            lv_screen_active() == (probe_screen_ ? probe_screen_ : avatar_screen_) &&
            status.view == aura::timer::View::Ai && status.state != aura::timer::Phase::Completed) {
            ProbeTick();
            return;
        }
        if (probe::Cancel() && state == kDeviceStateIdle && voice::Wake() &&
            !app.GetAudioService().IsWakeWordRunning()) probe::issue = "Wake monitoring unavailable";
        if (probe::owned) {
            probe_.y = 0;
            if (probe_screen_) {
                if (lv_screen_active() == probe_screen_) lv_screen_load(avatar_screen_);
                lv_obj_delete(probe_screen_);
                probe_screen_ = nullptr;
            }
            animation_.reset();
            probe_reader_ = {};
            probe_partition_ = nullptr;
            if (probe::rows<kHeight) probe::elapsed = int(esp_timer_get_time()-probe_start_);
            ProbeMemory(2);
            probe::owned = false;
        }
    }
    if (screen != avatar::Screen::Visual && !music::active) {
        calendar_.Close(setup_screen_);
        timer_screen_.Close(setup_screen_);
        aura::saver::SetActive("ai");
        LeaveOrb();
        if (purple_pixels_) ReleaseCharacter();
        retry_bank_ms_ = 0;
        requested_bank_ = avatar::kNoCharacter;
        if (screen == avatar::Screen::Boot) {
            if (lv_screen_active() != boot_screen_)
                lv_screen_load(boot_screen_);
            if (aura::IsOnline() &&
                std::strcmp(lv_label_get_text(boot_status_), "Connecting to Xiaozhi") != 0)
                lv_label_set_text(boot_status_, "Connecting to Xiaozhi");
            const int phase = (ms / 12) % 144;
            lv_obj_set_pos(boot_fill_, 112 + (phase <= 72 ? phase : 144 - phase), 43);
        } else if (wait_expired && !activation_prompt_ && !recovery_) {
            if (!startup_wait_logged_) {
                startup_wait_logged_ = true;
                ESP_LOGW("Avatar", "Boot wait exceeded in state %d after %lld ms",
                         int(state), (long long)(ms - startup_state_ms_));
            }
            if (state == kDeviceStateStarting)
                SystemMessage("Wi-Fi still connecting", "Aura is retrying. Press BOOT to open Settings.");
            else
                SystemMessage("Xiaozhi still connecting", "Aura is retrying. Use GPIO18 for Settings.");
        } else if (lv_screen_active() != setup_screen_) {
            lv_screen_load(setup_screen_);
        }
        return;
    }

    using aura::timer::View;
    const bool available = !recovery_ && !activation_prompt_ && !music::active;
    const bool standby = available && state == kDeviceStateIdle && !app.IsListeningStartPending();
    const auto timer = aura::timer::Status();
    const auto view = aura::timer::Visible(timer, standby, aura::saver::Enabled());
    if (view != View::Calendar)
        calendar_.Close(setup_screen_);
    if (view != View::Timer)
        timer_screen_.Close(setup_screen_);
    if(music::active){
        aura::saver::SetActive("ai");
        LeaveOrb();
        if (purple_pixels_) ReleaseCharacter();
        PlayerTick(ms);
        return;
    }
    const auto assets = asset_state_.load();
    if (view == View::Timer && timer.sequence != timer_display_failed_) {
        LeaveOrb();
        if (purple_pixels_)
            ReleaseCharacter();
        if (timer_screen_.Tick(timer)) {
            aura::saver::SetActive("timer");
            return;
        }
        timer_display_failed_ = timer.sequence;
        timer_screen_.Close(setup_screen_);
        ESP_LOGW("AuraTimer", "Timer screen allocation failed");
        ShowNotification("Timer display unavailable", 3000);
    }
    if (view == View::Calendar) {
        if (assets == AssetState::Ready && aura::calendar::Available()) {
            LeaveOrb();
            if (purple_pixels_)
                ReleaseCharacter();
            if (calendar_.Tick(ms)) {
                aura::saver::SetActive("calendar");
                return;
            }
        }
        aura::calendar::Failed();
        aura::timer::Select(View::Ai);
        calendar_.Close(setup_screen_);
        probe::issue="Calendar unavailable";
        ShowNotification("Calendar unavailable", 3000);
    }
    aura::saver::SetActive("ai");
    if (request.visual != orb::Visual::Orb && assets != AssetState::Ready) {
        const bool pending = assets == AssetState::Pending;
        SystemMessage(pending ? "Character assets pending" : "Character assets unavailable",
                      pending ? "Connect to Wi-Fi to finish the asset update."
                              : "Flash the matching generated_assets.bin. Settings are accessible.");
        return;
    }
    if (!frame_ && ms >= retry_frame_ms_ && !EnsureFramebuffer()) {
        retry_frame_ms_ = ms + 30000;
    }
    if (!frame_) {
        SystemMessage("Display memory unavailable",
                      "Character display could not start. Settings are accessible.");
        return;
    }

    auto& audio = app.GetAudioService();
    const bool listening = aura::Listening(state == kDeviceStateListening,
        state == kDeviceStateListening && audio.IsAudioProcessorRunning(),app.IsListeningStartPending());
    const unsigned home_dot = aura::HomeDot(listening, standby && voice::Wake() && audio.IsWakeWordRunning());
    const bool speaking =
        (state == kDeviceStateSpeaking && !app.IsSpeechAborted()) || state == kDeviceStateNotifying;
    auto character = request;
    if (request.visual == orb::Visual::Orb) {
        const uint32_t wake = app.OrbWakeTime();
        const uint32_t transcript = app.OrbTranscriptTime();
        const uint32_t age = uint32_t(ms)-wake;
        const float playback = speaking ? audio.GetPlaybackRms(now_us) : 0.f;
        orb::Signals signals{
            listening, listening && transcript && uint32_t(ms)-transcript < 16000,
            speaking && (playback>0 || !audio.IsPlaybackIdle()),
            listening ? audio.GetOrbInputRms(ms) : 0.f, playback,
            wake && age<1300 ? age*.001f : -1.f
        };
        if (OrbTick(now_us,signals)) {
            UpdateOverlays(ms,home_dot,!audio.IsPlaybackIdle() || !audio.SpeakerDrained());
            return;
        }
        if (assets != AssetState::Ready) {
            SystemMessage("Orb display unavailable", "Settings are accessible.");
            return;
        }
        character.visual = orb::Visual::Aura;
    } else {
        LeaveOrb();
        orb_due_us_ = 0;
    }
    const int selected = avatar::ResolveCharacterMode(character);
    if (selected != requested_bank_ || character.white != requested_bank_white_) {
        requested_bank_ = selected;
        requested_bank_white_ = character.white;
        retry_bank_ms_ = 0;
    }
    if ((current_mode_ != selected || white_ != character.white) && ms >= retry_bank_ms_) {
        const bool loaded = avatar::TryCharacter(character, [&](int mode, bool white) {
            return (current_mode_ == mode && white_ == white) || LoadMode(mode, white, ms);
        });
        retry_bank_ms_ = current_mode_ == selected ? 0 : ms + 30000;
        if (loaded) {
            if (current_mode_ != selected)
                ESP_LOGW("Avatar", "Using Aura mode %d as fallback", current_mode_);
            lv_obj_invalidate(image_);
        }
    }
    if (current_mode_ == avatar::kNoCharacter) {
        SystemMessage("Character display unavailable",
                      "Check UART for details. Flash the matching assets if needed. Settings are accessible.");
        return;
    }

    const auto& mode = avatar::modes[current_mode_];
    if (lv_screen_active() != avatar_screen_) {
        lv_screen_load(avatar_screen_);
        ESP_LOGI("Avatar", "Character screen active: mode %d", current_mode_);
    }
    const bool experiment = current_mode_ >= avatar::kAuraFull && current_mode_ <= avatar::kAuronFull + 1 &&
                            purple_back_ && living::enabled.load();
    if (experiment != living_.active && !purple_published_) {
        // Single reset on a manual renderer change. Neither engine inherits the
        // other one's partially prepared pixels or animation deadlines.
        if (living_.active || !purple_neutral_ || region_ || eye_ || mouth_) {
            std::memcpy(frame_, Pixels(mode.base), kFrameBytes);
            lv_obj_invalidate(image_);
        }
        region_=eye_=mouth_=0;
        purple_neutral_=true;
        purple_perf_={};
        due_ms_=ms;
        living_={};
        living_.active=experiment;
        living_sample_us_=0;
    }
    if (living_.active) {
        UpdateOverlays(ms, home_dot, !audio.IsPlaybackIdle() || !audio.SpeakerDrained());
        LivingTick(now_us, speaking || listening,
                   speaking ? avatar::MouthFrame(audio.GetPlaybackRms(now_us), mode.thresholds) : 0);
        return;
    }
    int eye = 0;
    if (ms >= blink_at_) {
        const int64_t elapsed = ms - blink_at_;
        eye = avatar::EyeFrame(static_cast<int>(std::min<int64_t>(elapsed, 1000)), mode.holds);
        if (eye == 0)
            blink_at_ = NextBlink(ms, mode);
    }
    const bool eye_changed = eye != eye_;

    if (eye_changed) {
        Patch(mode.eyes, mode.eye_offsets[eye]);
        eye_ = eye;
    }
    if (ms >= mouth_at_ || (!speaking && mouth_)) {
        const int mouth =
            speaking
                ? avatar::MouthFrame(app.GetAudioService().GetPlaybackRms(now_us), mode.thresholds)
                : 0;
        if (mouth != mouth_) {
            Patch(mode.mouth, mode.mouth_offsets[mouth]);
            mouth_ = mouth;
        }
        mouth_at_ = ms + mode.speech_ms;
    }
    UpdateOverlays(ms, home_dot, !audio.IsPlaybackIdle() || !audio.SpeakerDrained());
    PurpleTick(now_us, speaking || listening);
}

void AvatarDisplay::LivingTick(int64_t us, bool busy, int mouth) {
    const int64_t ms=us/1000;
    if (purple_published_ || ms<living_.next) return;
    const auto& mode=avatar::modes[current_mode_];
    const int64_t started=esp_timer_get_time();
    if (ms>=blink_at_+190) blink_at_=NextBlink(ms,mode);
    int blink=ms<blink_at_ ? 0 : int(64*living::Blink(int(ms-blink_at_))+.5f);
    avatar::PurpleSettings settings;
    {
        std::lock_guard lock(purple_motion_mutex_);
        settings=purple_settings_[(current_mode_-avatar::kAuraFull)/2];
    }
    living_.pose.mode=current_mode_;
    const auto& layout=living_.pose.Geometry();
    const auto box=living_.Advance(ms,blink,mouth,busy,settings,living::Current());
    // 25 Hz deadlines for the face. Skip missed slots instead of replaying a backlog.
    const int period=(box.y==layout.face.y || busy) ? 40 : 60;
    living_.next=std::max(ms+10,living_.next+period);
    if (!box.w) return;
    static_assert(avatar::PurpleBackPixels(3)>=192*160);
    const living::Layers layers{Pixels(mode.base),mode};
    living::Draw(layers,living_.pose,box,purple_back_);
    const int changed=living::Publish(box,purple_back_,frame_,
        [this](avatar::Rect rect){Invalidate(rect);});
    auto& perf=purple_perf_;
    if (!perf.start) perf.start=started;
    const auto done=esp_timer_get_time();
    perf.cpu+=done-started;
    if(changed) {
        perf.facial=box.y==layout.face.y;
        purple_pose_pixels_=changed;
        purple_published_=done;
    }
}

void AvatarDisplay::PurpleTick(int64_t now,bool audio_busy) {
    if (!purple_body_ || purple_published_ || now/1000<due_ms_)
        return;
    {
        std::lock_guard lock(purple_motion_mutex_);
        // A settings change discards the unpublished body and starts fresh.
        const auto slot = (current_mode_ - 2) / 2;
        if (region_ && rendered_version_ != purple_version_[slot]) region_ = 0;
        if (!region_) {
            rendered_version_ = purple_version_[slot];
            pose_.purple = purple_motion_.Step(now / 1000, purple_settings_[slot]);
            // Keep the strongest secondary motion for a panel with more bandwidth.
            const float gain=CONFIG_ANIME_SPI_MHZ<=10 ?
                std::clamp(.90f-purple_transfer_us_/600000.f,.56f,.80f) : 1.f;
            for (auto& hair:pose_.purple.hair) hair*=gain;
            for (auto& arm:pose_.purple.arms) arm*=gain;
            pose_.purple.dress*=gain;
            if (purple_neutral_ && pose_.purple.Neutral()) {
                due_ms_=now/1000+45;
                return;
            }
            if (!purple_perf_.start) purple_perf_.start=now;
        }
    }
    auto& perf=purple_perf_;
    const int mode=current_mode_;
    const auto* neutral=Pixels(avatar::modes[mode].base);
    const int64_t cutoff=now+(audio_busy ? 3500 : 6000);
    const auto total=(avatar::PurpleBottom(mode)-avatar::PurpleTop(mode))/8;
    do {
        // Fabric/skin mask boundaries are shared by both backgrounds.
        const int y=avatar::PurpleTop(mode)+region_*8;
        avatar::ComposePurpleBand(neutral,purple_body_,purple_back_,mode,
                                 pose_,{0,y,320,8},white_);
        ++region_;
    } while(region_<total && esp_timer_get_time()<cutoff);
    if(region_<total) {
        perf.cpu+=esp_timer_get_time()-now;
        return;
    }
    if (mode >= 4) {
        avatar::RetainFacePatch(purple_back_, frame_, mode, avatar::modes[mode].eyes);
        avatar::RetainFacePatch(purple_back_, frame_, mode, avatar::modes[mode].mouth);
    }
    purple_damage_->Build(purple_back_,frame_,mode);
    purple_neutral_=pose_.purple.Neutral();
    region_=0;
    // Never start another pose while this one is waiting for its refresh.
    const int pause=std::clamp(purple_transfer_us_/8000,10,35);
    due_ms_=now/1000+pause;
    if (purple_damage_->Count()) {
        purple_pose_pixels_=purple_damage_->Different();
        purple_published_=esp_timer_get_time();
        purple_damage_->Commit(purple_back_,frame_,[this](avatar::Rect r){Invalidate(r);});
        perf.cpu+=esp_timer_get_time()-now;
    } else if (!perf.poses) {
        perf.start=now;
        perf.cpu=0;
    }
}

void AvatarDisplay::LeaveOrb() {
    if (!orb_session_)
        return;
    auto& audio = Application::GetInstance().GetAudioService();
    audio.EnableOrbInputMeter(false);
    orb_capture_ = false;
    heap_caps_free(orb_session_);
    orb_session_ = nullptr;
    orb_pending_us_ = orb_due_us_ = 0;
    current_mode_ = -1;
}

bool AvatarDisplay::OrbTick(int64_t now, orb::Signals signals) {
    if (!orb_session_) {
        if (now < orb_due_us_)
            return false;
        ReleaseCharacter();
        auto* storage = heap_caps_malloc(sizeof(OrbSession),MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!storage) {
            current_mode_ = -1;
            orb_due_us_ = now + 10000000;
            ESP_LOGW("AuraOrb","PSRAM allocation failed; using character display until retry");
            return false;
        }
        orb_session_ = new (storage) OrbSession;
        std::memset(frame_,0,kFrameBytes);
        current_mode_ = -1;
        orb_stats_us_ = now;
        orb_frames_ = 0;
        orb_spi_us_ = 0;
        lv_obj_invalidate(image_);
    }
    if (lv_screen_active()!=avatar_screen_) {
        lv_screen_load(avatar_screen_);
        ESP_LOGI("Avatar", "Orb screen active");
    }
    const bool capture=signals.capture && !signals.awaiting_reply && !signals.output;
    if (orb_capture_!=capture) {
        Application::GetInstance().GetAudioService().EnableOrbInputMeter(capture);
        orb_capture_=capture;
    }
    if (orb_pending_us_ || now<orb_due_us_)
        return true;

    const auto config=orb::Settings::Decode(orb_word_);
    orb_session_->renderer.Render(orb_session_->pixels,now,config,signals);
    bool dirty=false;
    orb::Renderer::Publish(orb_session_->pixels,frame_,[&](int x,int y,int w,int h) {
        dirty |= Invalidate({x,y,w,h});
    });
    const auto done=esp_timer_get_time();
    orb_cpu_us_=done-now;
    if (dirty)
        orb_pending_us_=done;
    const int min_interval=CONFIG_ANIME_SPI_MHZ==10 ? 67000 : 45000;
    const int headroom=signals.capture || signals.output ? 14000 : 8000;
    orb_due_us_=now+std::max(min_interval,orb_cpu_us_+orb_spi_us_+headroom);
    return true;
}

void AvatarDisplay::PlayerTick(int64_t ms) {
    if (player_start_us_) return;
    const auto volume = Board::GetInstance().GetAudioCodec()->output_volume();
    auto invalidate = [&](int x, int y, int w, int h) {
        const lv_area_t area{x, y, x + w - 1, y + h - 1};
        lv_obj_invalidate_area(player_image_, &area);
    };
    if (ms < player_next_) {
        if (player_) {
            player_ui_.UpdateVolume(frame_, player_pixels, volume, [&](int x, int y, int w, int h) {
                player_start_us_ = esp_timer_get_time();
                invalidate(x, y, w, h);
            });
        }
        return;
    }
    // Characters and Orb have released their working sets. Reuse the screen
    // surface and descriptor, with no allocation of a second disc or frame.
    if (!player_) {
        if (!EnsureFramebuffer()) {
            player_next_ = ms + 3000;
            return;
        }
        player_ = lv_obj_create(nullptr);
        player_image_ = player_ ? lv_image_create(player_) : nullptr;
        if (!player_image_) {
            if (player_) lv_obj_delete(player_);
            player_ = nullptr;
            player_next_ = ms + 3000;
            return;
        }
        lv_obj_remove_style_all(player_);
        lv_obj_remove_flag(player_, LV_OBJ_FLAG_SCROLLABLE);
        lv_image_set_src(player_image_, &descriptor_);
        lv_obj_set_pos(player_image_, 0, 0);
        player_stats_ms_ = ms;
    }
    auto song = music::Player();
    if (!music::active) return;
    auto internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    auto psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const auto start = esp_timer_get_time();
    bool changed = false;
    const char* fallback = internal < 16384 ? "internal heap" : psram < 65536 ? "PSRAM" :
                           ms < player_retry_ms_ ? "slow refresh" : nullptr;
    player_ui_.Draw(frame_, player_pixels, song, volume, ms, !fallback,
        [&](int x, int y, int w, int h) {
            if (y >= music::ui::Top && y + h <= music::ui::Top + music::ui::Disc)
                player_disc_pending_ = true;
            invalidate(x, y, w, h);
            changed = true;
        });
    if (lv_screen_active() != player_) lv_screen_load(player_);
    if (player_disc_pending_) {
        player_cpu_us_ = int(esp_timer_get_time() - start);
    } else if (player_ui_.Frozen()) {
        player_last_us_ = 0;
    }
    if (changed) player_start_us_ = start;
    player_next_ = ms + music::ui::PlayerRenderer::Interval(player_cost_);
    if (ms - player_stats_ms_ >= 5000) {
        ESP_LOGI("AuraPlayer", "Disc %.1f fps, interval %d..%d ms, prep %d us, convert %d us, SPI %d us, "
                 "refresh %d ms, internal %u, PSRAM %u, %s %u ms, hold=%s",
                 player_frames_*1000.0/(ms-player_stats_ms_), player_interval_min_, player_interval_max_,
                 player_cpu_us_, player_convert_us_, player_spi_us_, player_refresh_ms_,
                 unsigned(internal), unsigned(psram), song.state.c_str(), unsigned(song.ms),
                 fallback ? fallback : player_ui_.Frozen() ? "playback" : "none");
        player_frames_ = 0;
        player_interval_min_ = player_interval_max_ = 0;
        player_stats_ms_ = ms;
    }
    if (player_disc_pending_) player_spi_us_ = player_convert_us_ = 0;
}
