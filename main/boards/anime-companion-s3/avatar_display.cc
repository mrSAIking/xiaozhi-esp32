#include "avatar_display.h"
#include "aura_music.h"
#include "music_disc.h"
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
#include "companion_index.h"
#include "lvgl_font.h"

extern "C" const uint8_t boot_pixels[] asm("_binary_aura_boot_rgb565_start");
extern "C" const uint16_t companion_pixels[] asm("_binary_companion_pixels_bin_start");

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
            const auto began=esp_timer_get_time();
            avatar->panel_driver_.Flush(*area, pixels, buffer->header.stride, buffer->data_size);
            if (avatar->purple_published_) {
                auto& perf=avatar->purple_perf_;
                perf.flushed+=lv_area_get_width(area)*lv_area_get_height(area);
                perf.flush+=esp_timer_get_time()-began;
                perf.spi+=avatar->panel_driver_.LastSpiUs();
                perf.convert+=avatar->panel_driver_.LastConvertUs();
            }
            avatar->transfer_bytes_ += 3u * lv_area_get_width(area) * lv_area_get_height(area);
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
    if (current_mode_ >= 2)
        return purple_pixels_ + (offset - avatar::modes[current_mode_].base) / 2;
    return companion_pixels + (offset + (white_ ? avatar::background_stride : 0)) / 2;
}

void AvatarDisplay::SystemMessage(const char* title, const char* message) {
    DisplayLockGuard guard(this);
    if (!system_title_)
        return;
    lv_label_set_text(system_title_, title);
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
    recovery_ = status && std::strcmp(status, Lang::Strings::ERROR) == 0;
    activation_prompt_ = status && std::strcmp(status, Lang::Strings::ACTIVATION) == 0;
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
#if !CONFIG_ANIME_SETUP_UI_ONLY
    frame_ = static_cast<uint16_t*>(
        heap_caps_aligned_alloc(64, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (frame_) {
        avatar_screen_ = lv_obj_create(nullptr);
        lv_obj_remove_style_all(avatar_screen_);
        lv_obj_remove_flag(avatar_screen_, LV_OBJ_FLAG_SCROLLABLE);
        image_ = lv_image_create(avatar_screen_);
        descriptor_.data = reinterpret_cast<const uint8_t*>(frame_);
        LoadMode(requested_mode_.load(), esp_timer_get_time() / 1000);
        lv_image_set_src(image_, &descriptor_);
        lv_obj_set_pos(image_, 0, 0);
        CreateOverlays();
    } else {
        ESP_LOGE("Avatar", "Framebuffer allocation failed; keeping system UI available");
    }
#endif
    lv_screen_load(boot_screen_);
    lv_timer_create(
        [](lv_timer_t* timer) {
            static_cast<AvatarDisplay*>(lv_timer_get_user_data(timer))->Tick();
        },
        10, this);
    ESP_LOGI("Avatar", "UI and avatar ready, animations held until the avatar screen is active");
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

void AvatarDisplay::LoadMode(int selected, int64_t ms) {
    const bool body_changed=selected!=current_mode_ || !purple_body_;
    if(body_changed) ReleasePurpleBody();
    white_ = requested_white_.load();
    if (selected >= 2) {
        const int start = avatar::modes[selected].base;
        const int end = selected == 2 ? avatar::modes[3].base : avatar::purple_stride;
        const size_t capacity = std::max(avatar::modes[3].base,
                                         avatar::purple_stride - avatar::modes[3].base);
        if (!purple_pixels_)
            purple_pixels_ = static_cast<uint16_t*>(heap_caps_malloc(capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!purple_pixels_ || !Assets::GetInstance().CopyAssetRange(
                avatar::purple_file, 2 * avatar::purple_stride,
                start + (white_ ? avatar::purple_stride : 0), purple_pixels_, end - start)) {
            ESP_LOGW("Avatar", "Purple view unavailable; displaying Classic");
            selected -= 2;
            retry_bank_ms_ = ms + 30000;
        }
    }
    if (selected >= 2 && body_changed) {
        const auto bytes=avatar::PurpleSourceBytes(selected);
        purple_body_=static_cast<uint8_t*>(heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        purple_back_=static_cast<uint16_t*>(heap_caps_malloc(2*avatar::PurpleBackPixels(selected),
                                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        auto* damage=heap_caps_malloc(sizeof(avatar::PurpleDamage),MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if(damage) purple_damage_=new (damage) avatar::PurpleDamage;
        if (!purple_body_ || !purple_back_ || !purple_damage_ || !Assets::GetInstance().CopyAssetRange(
            avatar::purple_body_file,avatar::PurpleSourceBytes(2)+avatar::PurpleSourceBytes(3),
            selected==3 ? avatar::PurpleSourceBytes(2) : 0,purple_body_,bytes)) {
            ReleasePurpleBody();
            ESP_LOGW("Avatar","Purple foreground unavailable; showing stable body and active facial animation");
        }
    }
    if (selected < 2) ReleasePurpleBody();
    else if (body_changed && purple_body_)
        ESP_LOGI("Avatar","Purple buffers %zu bytes PSRAM (foreground, private pose and dirty planner)",
                 avatar::PurpleSourceBytes(selected)+2*avatar::PurpleBackPixels(selected)+sizeof(avatar::PurpleDamage));
    if (selected < 2 && purple_pixels_) {
        heap_caps_free(purple_pixels_);
        purple_pixels_ = nullptr;
    }
    current_mode_ = selected;
    const auto& mode = avatar::modes[selected];
    std::memcpy(frame_, Pixels(mode.base), kFrameBytes);
    purple_neutral_=true;
    eye_ = mouth_ = 0;
    blink_at_ = NextBlink(ms, mode);
    mouth_at_ = due_ms_ = ms;
    region_ = 0;
    purple_published_=0;
    purple_perf_={};
    purple_transfer_us_=0;
    pose_start_us_ = stats_start_us_ = 0;
    pose_ = {};
    completed_ = transfer_bytes_ = frame_cost_ms_ = 0;
}

int AvatarDisplay::Render(avatar::Rect area) {
    auto dirty = avatar::RenderRegion(Pixels(avatar::modes[current_mode_].base), frame_,
                                      current_mode_, pose_, area);
    return dirty.w > 0 && dirty.h > 0 && Invalidate(dirty) ? dirty.w * dirty.h : 0;
}

void AvatarDisplay::RefreshComplete() {
    if (purple_published_) {
        const auto now=esp_timer_get_time();
        const int cost=now-purple_published_;
        purple_transfer_us_=purple_transfer_us_ ? (3*purple_transfer_us_+cost)/4 : cost;
        purple_published_=0;
        auto& stats=purple_perf_;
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
            ESP_LOGI("Avatar","Purple body %.2f fps, interval %u..%u ms, CPU %" PRId64
                     " us, changed %u px, sent %u px / %u RGB666 bytes, flush %" PRId64
                     " us (convert %" PRId64 ", SPI %" PRId64 "), heap %u, PSRAM %u free",
                     n*1e6/(now-stats.start),stats.min_ms,stats.max_ms,stats.cpu/n,
                     stats.pixels/n,stats.flushed/n,3*stats.flushed/n,stats.flush/n,
                     stats.convert/n,stats.spi/n,
                     unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                     unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
            stats={};
            stats.start=stats.last=now;
        }
    }
    if(player_start_us_){
        player_cost_=int((esp_timer_get_time()-player_start_us_)/1000);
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
    if (!pose_start_us_)
        return;
    const auto now = esp_timer_get_time();
    const int cost = (now - pose_start_us_ + 999) / 1000;
    frame_cost_ms_ = std::max(cost, (frame_cost_ms_ * 7 + cost) / 8);
    pose_start_us_ = 0;
    ++completed_;
    const auto window = now - stats_start_us_;
    if (window >= 5000000) {
        ESP_LOGI("Avatar", "%s: %.1f completed poses/s, %.0f RGB666 bytes/s, recent frame %d ms",
                 (current_mode_ & 1) ? "half" : "full", completed_ * 1e6 / window,
                 transfer_bytes_ * 1e6 / window, frame_cost_ms_);
        stats_start_us_ = now;
        completed_ = transfer_bytes_ = 0;
        }
}

void AvatarDisplay::SetTextMode(bool enabled) {
    std::lock_guard lock(captions_mutex_);
    captions_.Enable(enabled);
}

void AvatarDisplay::SetConversationText(const char* role, const char* content) {
    if (!frame_) {
        LcdDisplay::SetChatMessage(role, content);
        return;
    }
    const bool answer = std::strcmp(role, "assistant") == 0;
    if (answer && Application::GetInstance().IsSpeechAborted())
        return;
    std::lock_guard lock(captions_mutex_);
    captions_.Submit(answer, content, esp_timer_get_time() / 1000);
}
void AvatarDisplay::FinishConversationText() {
    std::lock_guard lock(captions_mutex_);
    captions_.Finish();
}
void AvatarDisplay::CancelConversationText() {
    std::lock_guard lock(captions_mutex_);
    captions_.Clear();
}

void AvatarDisplay::CreateOverlays() {
    dot_ = lv_obj_create(avatar_screen_);
    lv_obj_remove_style_all(dot_);
    lv_obj_set_size(dot_, 7, 7);
    lv_obj_align(dot_, LV_ALIGN_TOP_RIGHT, -10, 10);
    lv_obj_set_style_radius(dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot_, lv_color_hex(0x22ff66), 0);
    lv_obj_set_style_bg_opa(dot_, LV_OPA_COVER, 0);
    lv_obj_add_flag(dot_, LV_OBJ_FLAG_HIDDEN);

    caption_bar_ = lv_obj_create(avatar_screen_);
    lv_obj_remove_style_all(caption_bar_);
    lv_obj_remove_flag(caption_bar_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(caption_bar_, 320, 42);
    lv_obj_align(caption_bar_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(caption_bar_, lv_color_hex(0x101012), 0);
    lv_obj_set_style_bg_opa(caption_bar_, 250, 0);
    lv_obj_add_flag(caption_bar_, LV_OBJ_FLAG_HIDDEN);
    auto* viewport = lv_obj_create(caption_bar_);
    lv_obj_remove_style_all(viewport);
    lv_obj_remove_flag(viewport, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(viewport, 300, 42);
    lv_obj_center(viewport);
    caption_label_ = lv_label_create(viewport);
    lv_label_set_text(caption_label_, "");
    lv_obj_set_width(caption_label_, LV_SIZE_CONTENT);
    lv_obj_align(caption_label_, LV_ALIGN_LEFT_MID, 0, 0);
}

void AvatarDisplay::UpdateOverlays(int64_t ms, bool listening, bool active) {
    if (listening_ != listening) {
        listening_ = listening;
        if (listening)
            lv_obj_remove_flag(dot_, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(dot_, LV_OBJ_FLAG_HIDDEN);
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
        });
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
        ink = captions_.QuestionLeaving() && alpha ? 255 * captions_.Opacity(ms) / alpha : 255;
        x = captions_.X() - 10;
    }
    if (ink != ink_opacity_) {
        lv_obj_set_style_text_opa(caption_label_, ink, 0);
        ink_opacity_ = ink;
    }
    if (alpha != opacity_) {
        lv_obj_set_style_opa(caption_bar_, alpha, 0);
        opacity_ = alpha;
    }

    if (x != caption_x_) {
        lv_obj_set_x(caption_label_, x);
        caption_x_ = x;
    }
}

void AvatarDisplay::Tick() {
    auto& app = Application::GetInstance();
    const auto state = app.GetDeviceState();
    const bool show = state == kDeviceStateIdle || state == kDeviceStateConnecting ||
                      state == kDeviceStateListening || state == kDeviceStateSpeaking ||
                      state == kDeviceStateNotifying;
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
    if(music::active){
        LeaveOrb();
        if (purple_body_) {ReleasePurpleBody();current_mode_=-1;}
        PlayerTick(ms);
        return;
    }
    if(player_){
        if(lv_screen_active()==player_)lv_screen_load(avatar_screen_?avatar_screen_:setup_screen_);
        lv_obj_delete(player_);player_=nullptr;player_next_=player_start_us_=0;
        if(disc_.data){lv_image_cache_drop(&disc_);heap_caps_free(const_cast<uint8_t*>(disc_.data));disc_.data=nullptr;}
    }
    const auto visual = visual_.load();
    const bool can_preview = visual != orb::Visual::Orb &&
        (state == kDeviceStateStarting || state == kDeviceStateWifiConfiguring ||
         state == kDeviceStateActivating);
    if (preview_requested_.exchange(false) && can_preview)
        preview_until_ = ms + kPreviewMs;
    if (!can_preview)
        preview_until_ = 0;
    if ((!show || recovery_) && ms >= preview_until_) {
        LeaveOrb();
        if (purple_body_) {ReleasePurpleBody();current_mode_=-1;}
        if ((state == kDeviceStateStarting || state == kDeviceStateActivating) && !recovery_ &&
            !activation_prompt_ && boot_screen_) {
            if (lv_screen_active() != boot_screen_)
                lv_screen_load(boot_screen_);
            if (aura::IsOnline() &&
                std::strcmp(lv_label_get_text(boot_status_), "Connecting to AI") != 0)
                lv_label_set_text(boot_status_, "Connecting to AI");
            int phase = (ms / 12) % 144;
            lv_obj_set_pos(boot_fill_, 112 + (phase <= 72 ? phase : 144 - phase), 43);
            return;
        }
        if (lv_screen_active() != setup_screen_) {
            stats_start_us_ = pose_start_us_ = 0;
            lv_screen_load(setup_screen_);
        }
        return;
    }
    if (!frame_) {
        if (lv_screen_active() != setup_screen_)
            SystemMessage("System status",
                          "Character display unavailable. Settings are accessible.");
        return;
    }
    if (lv_screen_active() == boot_screen_)
        ShowNotification("Ready", 750);
    auto& audio = app.GetAudioService();
    const bool listening = aura::Listening(state == kDeviceStateListening,
        state == kDeviceStateListening && audio.IsAudioProcessorRunning(),app.IsListeningStartPending());
    const bool speaking =
        (state == kDeviceStateSpeaking && !app.IsSpeechAborted()) || state == kDeviceStateNotifying;
    if (visual == orb::Visual::Orb) {
        if (purple_body_) {ReleasePurpleBody();current_mode_=-1;}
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
            UpdateOverlays(ms,listening,!audio.IsPlaybackIdle());
            return;
        }
    } else {
        LeaveOrb();
    }
    const int selected = requested_mode_.load() +
        (visual != orb::Visual::Classic && ms >= retry_bank_ms_ ? 2 : 0);
    if (current_mode_ != selected || white_ != requested_white_.load()) {
        LoadMode(selected, ms);
        lv_obj_invalidate(image_);
    }
    const auto& mode = avatar::modes[current_mode_];
    if (lv_screen_active() != avatar_screen_)
        lv_screen_load(avatar_screen_);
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
    if (!stats_start_us_) {
        stats_start_us_ = now_us;
        completed_ = transfer_bytes_ = 0;
    }
    UpdateOverlays(ms, listening, !audio.IsPlaybackIdle());
    if (current_mode_>=2) {
        PurpleTick(now_us,speaking || listening);
        return;
    }
    if (ms < due_ms_ || pose_start_us_)
        return;
    if (!region_) {
        pose_ = motion_.Step(ms, avatar::AnimationSettings::Decode(motion_word_.load()),
                             CONFIG_ANIME_BREATH_AMPLITUDE_PX,
                             (current_mode_ & 1) ? CONFIG_ANIME_ARM_HALF_PX : CONFIG_ANIME_ARM_FULL_PX);
        sweep_start_us_ = now_us;
    }
    aura::BodyBudget budget(CONFIG_ANIME_SPI_MHZ, speaking);
    int changed = 0;
    while (budget.Available() && changed < 8) {
        const auto band = avatar::BodyRegion(current_mode_, region_);
        if (!band.h) {
            region_ = 0;
            due_ms_ = sweep_start_us_ / 1000 + 1000 / CONFIG_ANIME_TARGET_FPS;
            if (changed)
                pose_start_us_ = sweep_start_us_;
            else {
                pose_start_us_ = sweep_start_us_;
                RefreshComplete();
            }
            break;
        }
        const auto before = esp_timer_get_time();
        const int pixels = Render(band);
        changed += pixels != 0;
        const auto cost=esp_timer_get_time()-before;
        budget.Charge(pixels,cost);
        ++region_;
    }
}

void AvatarDisplay::PurpleTick(int64_t now,bool audio_busy) {
    if (!purple_body_ || purple_published_ || now/1000<due_ms_)
        return;
    {
        std::lock_guard lock(purple_motion_mutex_);
        // A settings change discards the unpublished body and starts fresh.
        if (region_ && rendered_version_!=purple_version_) region_=0;
        if (!region_) {
            rendered_version_=purple_version_;
            pose_.purple=purple_motion_.Step(now/1000,purple_settings_);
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
        if (purple_pixels_) {
            heap_caps_free(purple_pixels_);
            purple_pixels_ = nullptr;
        }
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
        pose_start_us_ = stats_start_us_ = 0;
        orb_stats_us_ = now;
        orb_frames_ = 0;
        orb_spi_us_ = 0;
        lv_obj_invalidate(image_);
    }
    if (lv_screen_active()!=avatar_screen_)
        lv_screen_load(avatar_screen_);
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

void AvatarDisplay::PlayerTick(int64_t ms){
    if(!player_){
        player_=lv_obj_create(nullptr);
        lv_obj_set_style_bg_color(player_,lv_color_hex(0x09090e),0);
        lv_obj_remove_flag(player_,LV_OBJ_FLAG_SCROLLABLE);
        auto* crop=lv_obj_create(player_);lv_obj_remove_style_all(crop);
        lv_obj_set_size(crop,120,42);lv_obj_set_pos(crop,12,10);
        lv_obj_remove_flag(crop,LV_OBJ_FLAG_SCROLLABLE);
        auto* logo=lv_image_create(crop);lv_image_set_src(logo,&boot_image_);
        lv_image_set_pivot(logo,0,0);lv_image_set_scale(logo,96);lv_obj_set_pos(logo,0,-68);
        auto label=[&](int x,int y,int width,uint32_t color){
            auto* l=lv_label_create(player_);lv_obj_set_width(l,width);lv_obj_set_pos(l,x,y);
            lv_obj_set_style_text_color(l,lv_color_hex(color),0);lv_label_set_text(l,"");return l;};
        lv_label_set_text(label(185,26,127,0xbb92fb),"NOW PLAYING");
        auto* pixels=(uint16_t*)heap_caps_aligned_alloc(64,208*208*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(pixels){
            for(int y=0;y<208;y++)for(int x=0;x<208;x++)pixels[y*208+x]=music::DiscPixel(x,y);
            disc_.header.magic=LV_IMAGE_HEADER_MAGIC;disc_.header.cf=LV_COLOR_FORMAT_RGB565;
            disc_.header.w=disc_.header.h=208;disc_.header.stride=416;disc_.data_size=208*416;disc_.data=(uint8_t*)pixels;
            auto* cd=lv_image_create(player_);lv_image_set_src(cd,&disc_);lv_obj_set_pos(cd,56,64);
        }
        for(int i=0;i<2;i++){
            flare_[i]=lv_obj_create(player_);lv_obj_remove_style_all(flare_[i]);
            lv_obj_set_size(flare_[i],i?6:13,i?6:13);lv_obj_set_style_radius(flare_[i],LV_RADIUS_CIRCLE,0);
            lv_obj_set_style_bg_color(flare_[i],lv_color_hex(i?0xdebaff:0xffffff),0);lv_obj_set_style_bg_opa(flare_[i],LV_OPA_COVER,0);
        }
        title_=label(20,292,280,0xf4f2fc);lv_label_set_long_mode(title_,LV_LABEL_LONG_SCROLL_CIRCULAR);
        artist_=label(20,322,280,0xb4acbf);progress_=lv_bar_create(player_);
        lv_obj_set_pos(progress_,20,366);lv_obj_set_size(progress_,280,5);
        lv_obj_set_style_bg_color(progress_,lv_color_hex(0xa855f7),LV_PART_INDICATOR);
        times_=label(20,378,280,0xd0cbd8);player_state_=label(20,411,280,0xc084fc);
        lv_label_set_text(label(20,452,280,0xaba5b7),"Press BOOT to stop");
    }
    if(lv_screen_active()!=player_){lv_screen_load(player_);player_next_=0;}
    if(ms<player_next_)return;
    auto v=music::Player();int interval=std::clamp(player_cost_*3,100,400);
    player_next_=ms+interval;player_start_us_=esp_timer_get_time();
    auto set=[](lv_obj_t* l,const char* s){if(strcmp(lv_label_get_text(l),s))lv_label_set_text(l,s);};
    set(title_,v.title.c_str());set(artist_,v.artist.c_str());
    if(v.state=="Playing")disc_angle_=std::fmod(disc_angle_+interval*.0012f,6.2831853f);
    for(int i=0;i<2;i++){
        float phase=disc_angle_+i*2.45f;int r=i?48:78;
        lv_obj_set_pos(flare_[i],160+int(std::cos(phase)*r)-(i?3:6),168+int(std::sin(phase)*r)-(i?3:6));
    }
    int seconds=v.ms/1000;char total[20]="--:--",buf[80];
    if(v.duration)snprintf(total,sizeof(total),"%02d:%02d",v.duration/60,v.duration%60);
    snprintf(buf,sizeof(buf),"%02d:%02d  /  %s",seconds/60,seconds%60,total);set(times_,buf);
    lv_bar_set_value(progress_,v.duration?std::min(100,int(100LL*seconds/v.duration)):0,LV_ANIM_OFF);
    snprintf(buf,sizeof(buf),"%s    |    VOL %d%%",v.state.c_str(),Board::GetInstance().GetAudioCodec()->output_volume());set(player_state_,buf);
}
