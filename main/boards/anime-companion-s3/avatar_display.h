#pragma once

#include <atomic>
#include <mutex>
#include "aura_ui.h"
#include "music_disc.h"
#include "aura_orb.h"
#include "avatar_pose.h"
#include "purple_compositor.h"
#include "living_avatar.h"
#include "avatar_startup.h"
#include "calendar_screen.h"
#include "timer_screen.h"
#include "display/lcd_display.h"
#include "ili9488.h"
#include "media_stream.h"
#include <esp_partition.h>

class AvatarDisplay final : public LcdDisplay {
public:
    AvatarDisplay();
    void SetupUI() override;
    void OnAssetsChecked(bool ready) override {
        asset_state_.store(ready ? AssetState::Ready : AssetState::Unavailable);
    }
    void SetTheme(Theme* theme) override;
    void SetHalfBody(bool half) { requested_half_.store(half); }
    void SetCharacterAnimation(orb::Visual visual, const avatar::PurpleSettings& settings) {
        std::lock_guard lock(purple_motion_mutex_);
        const auto slot = orb::MotionIndex(visual);
        purple_settings_[slot] = settings;
        ++purple_version_[slot];
    }
    void SetVisual(orb::Visual value) { aura::strip_probe::Cancel(); visual_ = value; }
    void SetOrb(uint32_t word) { orb_word_ = word; }
    void SetWhite(bool value) { requested_white_.store(value); }
    void Volume(int percent);
    void SystemMessage(const char* title, const char* message);
    void SetChatMessage(const char* role, const char* content) override;
    void ShowNotification(const char* text, int duration_ms = 3000) override;
    void ShowNotification(const std::string& text, int duration_ms = 3000) override {
        ShowNotification(text.c_str(), duration_ms);
    }
    void SetTextMode(bool enabled);
    void SetTimedSentence(uint32_t position, const char* text) override;
    void SetConversationText(const char* role, const char* content) override;
    void FinishConversationText() override;
    void CancelConversationText() override;
    void SetConversationState(DeviceState state) override { conversation_ui_ = state; }
    // The custom screens render their own status and overlays.
    void UpdateStatusBar(bool = false) override {}
    void ConnectingWifi();
    void ShowProvisioning();
    void SetStatus(const char* status) override;
    void AfterRefresh(void (*callback)());
    void PreviewMode() { aura::strip_probe::Cancel(); preview_requested_.store(true); }
    bool CalendarBlocked() const { return calendar_blocked_.load(); }

private:
    // Some inherited stock UI methods assume that the recursive lock succeeds.
    bool Lock(int) override;
    void Tick();
    void ProbeTick();
    lv_obj_t* probe_screen_ = nullptr;
    aura::strip_probe::Cursor probe_;
    std::unique_ptr<aura::strip_flash::Playback> animation_;
    int64_t probe_start_ = 0;
    aura::strip_flash::Reader probe_reader_;
    const esp_partition_t* probe_partition_ = nullptr;
    aura::calendar::Screen calendar_;
    aura::timer::TimerScreen timer_screen_;
    uint32_t timer_display_failed_ = 0;
    bool CreateOverlays();
    void PlayerTick(int64_t ms);
    bool OrbTick(int64_t now, orb::Signals signals);
    void LeaveOrb();
    struct OrbSession {
        orb::Renderer renderer;
        uint16_t pixels[orb::Renderer::kWidth * orb::Renderer::kHeight];
    };
    OrbSession* orb_session_ = nullptr;
    bool orb_capture_ = false;
    int64_t orb_due_us_ = 0, orb_pending_us_ = 0, orb_stats_us_ = 0;
    unsigned orb_frames_ = 0;
    int orb_cpu_us_ = 0, orb_spi_us_ = 0;
    std::atomic<uint32_t> orb_word_{0};
    lv_obj_t *player_ = nullptr, *player_image_ = nullptr;
    music::ui::PlayerRenderer player_ui_;
    int64_t player_retry_ms_ = 0, player_next_ = 0, player_start_us_ = 0, player_stats_ms_ = 0;
    int player_cost_ = 0, player_cpu_us_ = 0;
    int player_spi_us_ = 0, player_convert_us_ = 0, player_refresh_ms_ = 0;
    int64_t player_last_us_ = 0;
    int player_interval_min_ = 0, player_interval_max_ = 0;
    unsigned player_frames_ = 0;
    bool player_disc_pending_ = false;
    void UpdateOverlays(int64_t ms, unsigned color, bool active);
    void Patch(const avatar::Rect& rect, int offset);
    avatar::CharacterRequest RequestedCharacter() const;
    bool EnsureFramebuffer();
    bool LoadMode(int selected, bool white, int64_t ms);
    void ReleaseCharacter();
    bool Invalidate(const avatar::Rect& rect);
    void RefreshComplete();
    void ReleasePurpleBody();
    living::Rig living_{};
    uint32_t living_runtime_=0;
    int64_t living_sample_us_=0;
    void LivingTick(int64_t us, bool busy, int mouth);
    void PurpleTick(int64_t now,bool audio_busy);
    uint8_t* purple_body_=nullptr;
    uint16_t* purple_back_=nullptr;
    bool purple_neutral_=true;
    avatar::PurpleDamage* purple_damage_=nullptr;
    uint64_t purple_version_[2]{}, rendered_version_=0;
    int purple_transfer_us_=0;
    struct PurplePerf {
        int64_t start=0, last=0, cpu=0, flush=0, spi=0, convert=0;
        int64_t face_last=0,face_us=0;
        unsigned face_samples=0;
        bool facial=false;
        unsigned poses=0, pixels=0, flushed=0, min_ms=0, max_ms=0;
    } purple_perf_;
    int64_t purple_published_=0;
    int purple_pose_pixels_=0;
    void (*after_refresh_)() = nullptr;  // Protected by the LVGL port lock.
    Ili9488 panel_driver_;
    lv_obj_t *boot_screen_ = nullptr, *boot_status_ = nullptr, *boot_fill_ = nullptr;
    DeviceState startup_state_ = kDeviceStateUnknown;
    std::atomic<DeviceState> conversation_ui_{kDeviceStateUnknown};
    int64_t startup_state_ms_ = 0;
    bool startup_wait_logged_ = false;
    bool recovery_ = false, activation_prompt_ = false;
    std::atomic<bool> calendar_blocked_{false};
    lv_image_dsc_t boot_image_{};
    lv_obj_t* setup_screen_ = nullptr;
    lv_obj_t* avatar_screen_ = nullptr;
    lv_obj_t* image_ = nullptr;
    lv_image_dsc_t descriptor_{};
    uint16_t* frame_ = nullptr;
    enum class AssetState { Pending, Ready, Unavailable };
    std::atomic<AssetState> asset_state_{AssetState::Pending};
    std::atomic<bool> requested_half_{false};
    std::atomic<bool> preview_requested_{false};
    int64_t preview_until_ = 0;
    std::atomic<bool> requested_white_{false};
    std::atomic<orb::Visual> visual_{orb::Visual::Aura};
    uint16_t* purple_pixels_ = nullptr;
    size_t purple_pixels_bytes_ = 0;
    int64_t retry_bank_ms_ = 0, retry_frame_ms_ = 0;
    int requested_bank_ = -1;
    bool requested_bank_white_ = false;
    bool white_ = false;
    const uint16_t* Pixels(int offset) const;
    lv_obj_t *system_title_ = nullptr, *system_message_ = nullptr;
    lv_obj_t *volume_box_ = nullptr, *volume_label_ = nullptr, *volume_bar_ = nullptr;
    lv_obj_t* notice_ = nullptr;
    int64_t volume_until_ = 0, notice_until_ = 0;
    int current_mode_ = -1;
    lv_obj_t *dot_ = nullptr, *caption_bar_ = nullptr, *caption_label_ = nullptr;
    std::shared_ptr<LvglFont> caption_font_;
    aura::Captions captions_;
    std::mutex captions_mutex_;
    unsigned caption_revision_ = 0;
    int opacity_ = -1, ink_opacity_ = -1, caption_x_ = 0;
    unsigned dot_color_ = 0;
    int region_ = 0;
    avatar::PurpleMotion purple_motion_;
    avatar::PurpleSettings purple_settings_[2]{avatar::PurpleSettings{}, avatar::kAuronMotion};
    std::mutex purple_motion_mutex_;
    avatar::Pose pose_{};
    int64_t due_ms_ = 0;
    int eye_ = 0, mouth_ = 0;
    int64_t blink_at_ = 0, mouth_at_ = 0;
};
