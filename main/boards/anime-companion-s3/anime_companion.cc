#include "appearance.h"
#include "aura_music.h"
#include "application.h"
#include "assets/lang_config.h"
#include "aura_service.h"
#include "calendar_settings.h"
#include "saver_settings.h"
#include "aura_timer.h"
#include "strip_probe.h"
#include "display_intent.h"
#include "avatar_display.h"
#include <algorithm>
#include <iterator>
#include <string_view>
#include <ssid_manager.h>
#include "button.h"
#include "control_button.h"
#include "esp_app_desc.h"
#include "wifi_manager.h"

#include <cmath>
#include "codecs/no_audio_codec.h"
#include "config.h"
#include "mcp_server.h"
#include "settings.h"
#include "wifi_board.h"

#include <esp_heap_caps.h>
#include <led_strip.h>
#include "light_model.h"
#include <mutex>

namespace {
constexpr char kAvatarSettings[] = "anime_avatar";
constexpr char kHalfBodyKey[] = "half_body";

// Serialize only the single RMT pixel. No audio or display locks are involved.
std::mutex light_mutex;
aura::Light light;
TaskHandle_t light_task = nullptr;

bool WriteLight(led_strip_handle_t strip, const aura::Light& state) {
    unsigned c = state.Pixel(esp_timer_get_time() / 1000, CONFIG_ANIME_LED_BRIGHTNESS);
    return led_strip_set_pixel(strip, 0, c >> 16, (c >> 8) & 255, c & 255) == ESP_OK &&
           led_strip_refresh(strip) == ESP_OK;
}

void RainbowTask(void* arg) {
    auto strip = static_cast<led_strip_handle_t>(arg);
    while (true) {
        bool animate;
        {
            std::lock_guard lock(light_mutex);
            animate = light.enabled && light.rainbow;
            if (animate) WriteLight(strip, light);
        }
        ulTaskNotifyTake(pdTRUE, animate ? pdMS_TO_TICKS(30) : portMAX_DELAY);
    }
}
}  // namespace

class AnimeCompanion final : public WifiBoard {
public:
    AnimeCompanion() {
#if CONFIG_ANIME_PANEL_SELF_TEST
        // Sample once after the color test, before installing click handlers.
        // A long hold after reset selects a one-boot silent provisioning comparison.
        skip_provisioning_audio_ = gpio_get_level(pins::boot) == 0;
        if (skip_provisioning_audio_)
            ESP_LOGI("AnimeBoard", "Silent provisioning comparison selected; release BOOT");
#endif
        aura::calendar::Restore();
        aura::saver::InitSettings(aura::calendar::Current().enabled);
        aura::timer::Init();
        aura::timer::RegisterTools();
        Settings preferences(kAvatarSettings);
        visual_ = orb::RestoreVisual(preferences.GetInt("visual_v1", -1));
        orb_settings_ = orb::Settings::Decode(preferences.GetInt("orb_v1",0));
        display_.SetVisual(visual_);
        display_.SetOrb(orb_settings_.Encode());
        half_body_ = Settings(kAvatarSettings).GetBool(kHalfBodyKey);
        white_ = Settings(kAvatarSettings).GetBool("white");
        subtitles_ = Settings(kAvatarSettings).GetBool("subtitles");
        const auto aura_defaults = avatar::MigratePurpleSettings(preferences.GetInt("motion_v1", 0));
        for (auto visual : {orb::Visual::Aura, orb::Visual::Auron}) {
            const auto slot = orb::MotionIndex(visual);
            motion_[slot] = saved_motion_[slot] = LoadMotion(
                MotionKey(visual), visual == orb::Visual::Auron ? avatar::kAuronMotion : aura_defaults);
            display_.SetCharacterAnimation(visual, motion_[slot]);
        }
        display_.SetWhite(white_);
        display_.SetTextMode(subtitles_);
        display_.SetHalfBody(half_body_);
        ESP_LOGI("AnimeBoard", "Restored visual %s, mode %s, %s background", orb::VisualName(visual_),
                 half_body_ ? "half_body" : "full_body", white_ ? "white" : "black");
        boot_.OnPressDown([this]{
            if (InterruptImage()) return;
            const uint32_t now=esp_timer_get_time()/1000;
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateIdle && aura::timer::CancelRunning()) {
                handled_press_ = true;
                handled_press_ms_ = now;
                music::Stop();
                app.ToggleChatState();
            } else if(aura::timer::Dismiss() || music::Stop()){handled_press_=true;handled_press_ms_=now;}
            else if(now-handled_press_ms_>750) handled_press_=false;
        });
        boot_.OnPressUp([this]() { InterruptImage(); });
        boot_.OnClick([this]() {
            InterruptImage();
            if(handled_press_.exchange(false)||aura::timer::Dismiss()||music::Stop())return;
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                app.Schedule([this] { EnterWifiConfigMode(); });
            } else {
                app.ToggleChatState();
            }
        });
        boot_.OnDoubleClick([this]() {
            if(handled_press_.exchange(false)||aura::timer::Dismiss()||music::Stop())return;
            Application::GetInstance().Schedule([this]() {
                std::lock_guard lock(controls_);
                if (visual_ == orb::Visual::Orb) {
                    auto next = orb_settings_;
                    next.size = next.size >= 6 ? 0 : 10;
                    if (SaveOrb(next) != ESP_OK)
                        display_.ShowNotification("Could not save orb size");
                } else if (SetAvatarMode(!half_body_) == ESP_OK) {
                    display_.PreviewMode();
                }
            });
        });
        led_strip_config_t led{};
        led.strip_gpio_num = pins::rgb;
        led.max_leds = 1;
        led.led_model = LED_MODEL_WS2812;
        led.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
        led_strip_rmt_config_t rmt{};
        rmt.resolution_hz = 10000000;
        led_strip_handle_t strip = nullptr;
        ESP_ERROR_CHECK(led_strip_new_rmt_device(&led, &rmt, &strip));
        ESP_ERROR_CHECK(xTaskCreate(RainbowTask, "rainbow", 3072, strip, 1, &light_task) == pdPASS
                            ? ESP_OK
                            : ESP_ERR_NO_MEM);

        McpServer::GetInstance().AddTool(
            "self.light.set",
            "Physical RGB light only, separate from screen indicators. action: on, off, red, "
            "green, blue, yellow, white, purple, pink, orange, rainbow (RGB mode), brighter, "
            "dimmer or brightness (requires percent 0-100). Confirm briefly only on success.",
            PropertyList({Property("action", kPropertyTypeString).SetMaxLength(12),
                          Property("percent", kPropertyTypeInteger, -1, -1, 100)}),
            [strip](const PropertyList& props) -> ToolResult {
                std::lock_guard lock(light_mutex);
                auto next = light;
                if (!next.Apply(props["action"].value<std::string>(), props["percent"].value<int>()))
                    return std::unexpected("Invalid light action or missing brightness percent");
                if (!WriteLight(strip, next)) return std::unexpected("RGB light write failed");
                light = next;
                xTaskNotifyGive(light_task);
                return true;
            });
        McpServer::GetInstance().AddTool(
            "self.avatar.set_background", "Select the black or white character background.",
            PropertyList({Property("color", kPropertyTypeString).SetMaxLength(5)}),
            [this](const PropertyList& props) -> ToolResult {
                const auto color = props["color"].value<std::string>();
                if (color != "black" && color != "white")
                    return std::unexpected("Use black or white");
                SetBackground(color == "white");
                return true;
            });
        aura::Init();
        music::Init();
        aura::StartControl();
        McpServer::GetInstance().AddTool(
            "self.time.get_current", "Read synchronized local date, weekday, time and zone.",
            PropertyList(), [](const PropertyList&) -> ToolResult { return aura::Clock(); });
        McpServer::GetInstance().AddTool(
            "self.weather.get_current",
            "Current weather observation for the configured home city. Report unavailable status "
            "when there is no observation.",
            PropertyList(), [](const PropertyList&) -> ToolResult { return aura::Weather(); });
        McpServer::GetInstance().AddTool(
            "self.avatar.set_text_mode",
            "Enable for Show me text mode, Enable text mode or Show subtitles. Disable for Turn "
            "off text mode, Disable text mode or Hide subtitles.",
            PropertyList({Property("enabled", kPropertyTypeBoolean)}),
            [this](const PropertyList& props) -> ToolResult {
                SetSubtitles(props["enabled"].value<bool>());
                return true;
            });
        McpServer::GetInstance().AddTool(
            "self.avatar.set_mode", "Display the character in full_body or half_body mode.",
            PropertyList({Property("mode", kPropertyTypeString).SetMaxLength(16)}),
            [this](const PropertyList& props) -> ToolResult {
                const auto& mode = props["mode"].value<std::string>();
                if (mode != "full_body" && mode != "half_body")
                    return std::unexpected("Use full_body or half_body");
                if (SetAvatarMode(mode == "half_body") != ESP_OK)
                    return std::unexpected("Could not save avatar mode");
                return true;
            });
    }

    Display* GetDisplay() override { return &display_; }
    void StartNetwork() override {
        ESP_ERROR_CHECK(heap_caps_check_integrity_all(true) ? ESP_OK : ESP_FAIL);
        {
            DisplayLockGuard lock(&display_);
            ESP_ERROR_CHECK(lv_mem_test() == LV_RESULT_OK ? ESP_OK : ESP_FAIL);
        }
        ESP_LOGI("AnimeBoard", "ESP heap and LVGL allocator integrity checks passed");
        ESP_LOGI("AnimeBoard", "Starting Wi-Fi: internal free/largest %zu/%zu, PSRAM free/largest %zu/%zu, "
                 "DMA free %zu, main stack HWM %u bytes",
                 heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                 heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
                 unsigned(uxTaskGetStackHighWaterMark(nullptr)));
        display_.ConnectingWifi();
        WifiBoard::StartNetwork();
        gpio_config_t inputs{};
        inputs.pin_bit_mask =
            (1ULL << pins::volume_up) | (1ULL << pins::volume_down) | (1ULL << pins::settings);
        inputs.mode = GPIO_MODE_INPUT;
        inputs.pull_up_en = GPIO_PULLUP_ENABLE;
        ESP_ERROR_CHECK(gpio_config(&inputs));
        ESP_ERROR_CHECK(
            xTaskCreate([](void* arg) { static_cast<AnimeCompanion*>(arg)->PollButtons(); },
                        "aura-buttons", 4096, this, 1, nullptr) == pdPASS
                ? ESP_OK
                : ESP_ERR_NO_MEM);
    }
    AudioCodec* GetAudioCodec() override {
        static NoAudioCodecSimplex codec(16000, 24000, pins::speaker_bclk, pins::speaker_lrc,
                                         pins::speaker_din, I2S_STD_SLOT_LEFT, pins::mic_sck,
                                         pins::mic_ws, pins::mic_sd, I2S_STD_SLOT_LEFT);
        return &codec;
    }

    void SetSpeakerVolume(int volume) {
        std::lock_guard lock(controls_);
        if (GetAudioCodec()->output_volume() != volume) {
            GetAudioCodec()->SetOutputVolume(volume);
            display_.Volume(volume);
        }
    }
    const char* ApplyAnimation(const cJSON* j, bool save) {
        auto get = [j](const char* k) { return cJSON_GetObjectItemCaseSensitive(j, k); };
        auto number = [&](const char* k) {
            auto v = get(k);
            return cJSON_IsNumber(v) && v->valuedouble == v->valueint ? v->valueint : -1;
        };
        auto breath = get("breath_on"), hand = get("hand_on");
        if (!cJSON_IsBool(breath) || !cJSON_IsBool(hand))
            return "Invalid animation switches";
        avatar::AnimationSettings value{bool(cJSON_IsTrue(breath)), bool(cJSON_IsTrue(hand)),
                                        number("breath_ds"),        number("hand_ds"),
                                        number("breath_pct"),       number("hand_pct")};
        if (!value.Valid())
            return "Animation values outside supported range";
        std::lock_guard lock(controls_);
        auto visual = visual_;
        if (const auto* target = get("animation_view")) {
            if (!cJSON_IsString(target))
                return "Invalid animation target";
            const std::string_view name(target->valuestring);
            if (name == "aura" || name == "purple")
                visual = orb::Visual::Aura;
            else if (name == "auron")
                visual = orb::Visual::Auron;
            else
                return "Invalid animation target";
        }
        if (visual == orb::Visual::Orb)
            return "Select a character for these controls";
        const auto slot = orb::MotionIndex(visual);
        auto next = motion_[slot];
        next.breath = {value.breath_on, value.breath_ds, value.breath_pct};
        next.hands = {value.hand_on, value.hand_ds, value.hand_pct};
        const auto read_track = [&](const char* on, const char* ds, const char* pct,
                                    avatar::MotionControl& track) {
            if (!get(on) && !get(ds) && !get(pct))
                return true;
            if (!cJSON_IsBool(get(on)))
                return false;
            track = {cJSON_IsTrue(get(on)) != 0, number(ds), number(pct)};
            return true;
        };
        if (!read_track("hair_on", "hair_ds", "hair_pct", next.hair) ||
            (visual == orb::Visual::Aura && !read_track("dress_on", "dress_ds", "dress_pct", next.dress)) ||
            !next.Valid())
            return "Animation values outside supported range";
        if (visual == orb::Visual::Auron)
            next.dress = avatar::kAuronMotion.dress;
        if (save && !(next == saved_motion_[slot])) {
            const auto data = next.Encode();
            nvs_handle_t handle;
            auto err = nvs_open(kAvatarSettings, NVS_READWRITE, &handle);
            if (err != ESP_OK)
                return "Cannot open character animation settings";
            err = nvs_set_blob(handle, MotionKey(visual), data.data(), data.size());
            if (err == ESP_OK)
                err = nvs_commit(handle);
            nvs_close(handle);
            if (err != ESP_OK) {
                ESP_LOGW("AnimeBoard", "Saving character animation failed: %s", esp_err_to_name(err));
                return "Cannot save character animation settings";
            }
            saved_motion_[slot] = next;
        }
        motion_[slot] = next;
        display_.SetCharacterAnimation(visual, next);
        return nullptr;
    }
    void SnapshotAppearance(cJSON* s) {
        std::lock_guard lock(controls_);
        auto motion=cJSON_AddObjectToObject(s,"animation");
        const auto record=[motion](const char* on,const char* ds,const char* pct,
                                   avatar::MotionControl track) {
            cJSON_AddBoolToObject(motion,on,track.on);
            cJSON_AddNumberToObject(motion,ds,track.ds);
            cJSON_AddNumberToObject(motion,pct,track.intensity);
        };
        const auto slot = orb::MotionIndex(visual_);
        const auto& settings = motion_[slot];
        record("breath_on", "breath_ds", "breath_pct", settings.breath);
        record("hand_on", "hand_ds", "hand_pct", settings.hands);
        record("hair_on", "hair_ds", "hair_pct", settings.hair);
        if (visual_ == orb::Visual::Aura)
            record("dress_on", "dress_ds", "dress_pct", settings.dress);
        cJSON_AddBoolToObject(s, "animation_saved", settings == saved_motion_[slot]);
        const auto* desc = esp_app_get_description();
        char build[13];
        for (int i = 0; i < 6; ++i)
            snprintf(build + i * 2, 3, "%02x", desc->app_elf_sha256[i]);
        cJSON_AddStringToObject(s, "build", build);
        cJSON_AddNumberToObject(s, "internal_free",
                                heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        cJSON_AddNumberToObject(s, "psram_free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        cJSON_AddStringToObject(s, "board", BOARD_NAME);
        cJSON_AddStringToObject(s, "character", orb::VisualName(visual_));
        auto orb = cJSON_AddObjectToObject(s,"orb");
        cJSON_AddNumberToObject(orb,"density",orb_settings_.density);
        cJSON_AddNumberToObject(orb,"rotation",orb_settings_.rotation);
        cJSON_AddNumberToObject(orb,"glow",orb_settings_.glow);
        cJSON_AddNumberToObject(orb,"breathing",orb_settings_.breathing);
        cJSON_AddNumberToObject(orb,"response",orb_settings_.response);
        cJSON_AddNumberToObject(orb,"size",orb_settings_.size);
        cJSON_AddNumberToObject(orb,"quality",orb_settings_.quality);
        cJSON_AddBoolToObject(orb,"pulse",orb_settings_.pulse);
        cJSON_AddBoolToObject(orb,"rings",orb_settings_.rings);
        cJSON_AddBoolToObject(s, "white", white_);
        cJSON_AddBoolToObject(s, "half", half_body_);
        cJSON_AddBoolToObject(s, "subtitles", subtitles_);
        cJSON_AddNumberToObject(s, "volume", GetAudioCodec()->output_volume());
    }
    const char* ApplyAppearance(const cJSON* j) {
        auto get = [j](const char* key) { return cJSON_GetObjectItemCaseSensitive(j, key); };
        if (auto character = get("character")) {
            if (!cJSON_IsString(character))
                return "Unknown visual mode";
            const std::string_view name(character->valuestring);
            auto value = orb::Visual::Aura;
            if (name == "auron")
                value = orb::Visual::Auron;
            else if (name == "orb")
                value = orb::Visual::Orb;
            else if (name != "aura" && name != "purple")
                return "Unknown visual mode";
            std::lock_guard lock(controls_);
            if (value != visual_) {
                if (SaveAvatarNumber("visual_v1",int(value)) != ESP_OK)
                    return "Could not save visual mode";
                visual_ = value;
                display_.SetVisual(value);
            }
            display_.PreviewMode();
            return nullptr;
        }
        auto white = get("white"), half = get("half"), text = get("subtitles"),
             volume = get("volume");
        if (!cJSON_IsBool(white) || (half && !cJSON_IsBool(half)) || !cJSON_IsBool(text) ||
            (volume && (!cJSON_IsNumber(volume) || volume->valuedouble != volume->valueint ||
                        volume->valueint < 0 || volume->valueint > 100)))
            return "Invalid appearance settings";
        std::lock_guard lock(controls_);
        if (half && SetAvatarMode(cJSON_IsTrue(half)) != ESP_OK)
            return "Could not save display mode";
        SetBackground(cJSON_IsTrue(white));
        SetSubtitles(cJSON_IsTrue(text));
        if (volume)
            SetSpeakerVolume(volume->valueint);
        return nullptr;
    }
    const char* ApplyOrb(const cJSON* j) {
        const auto get = [j](const char* key){ return cJSON_GetObjectItemCaseSensitive(j,key); };
        const auto number = [&](const char* key){
            const auto* item=get(key);
            return cJSON_IsNumber(item) && item->valuedouble==item->valueint ? item->valueint : -1;
        };
        const bool defaults=cJSON_IsTrue(get("defaults"));
        if (!defaults && (!cJSON_IsBool(get("pulse")) || !cJSON_IsBool(get("rings"))))
            return "Invalid orb switches";
        const auto value=defaults ? orb::Settings{} : orb::Settings{
            number("density"),number("rotation"),number("glow"),number("breathing"),
            number("response"),number("size"),number("quality"),
            bool(cJSON_IsTrue(get("pulse"))),bool(cJSON_IsTrue(get("rings")))
        };
        if (!value.Valid())
            return "Orb values outside supported range";
        std::lock_guard lock(controls_);
        return SaveOrb(value)==ESP_OK ? nullptr : "Could not save orb settings";
    }

    void ReturnToStation() {
        if (!IsInWifiConfigMode())
            return;
        if (SsidManager::GetInstance().GetSsidList().empty()) {
            display_.ShowNotification("Save a Wi-Fi network first", 3500);
            return;
        }
        display_.SystemMessage("Connecting to Wi-Fi", "Rejoining your saved network...");
        WifiManager::GetInstance().StopConfigAp();
    }

private:
    static const char* MotionKey(orb::Visual visual) {
        return visual == orb::Visual::Auron ? "auron_motion" : "motion_v2";
    }
    static avatar::PurpleSettings LoadMotion(const char* key, avatar::PurpleSettings fallback) {
        nvs_handle_t handle;
        if (nvs_open(kAvatarSettings,NVS_READONLY,&handle)!=ESP_OK)
            return fallback;
        avatar::PurpleSettings::Record data{};
        size_t size=data.size();
        const auto err=nvs_get_blob(handle,key,data.data(),&size);
        nvs_close(handle);
        return err==ESP_OK && size==data.size() ? avatar::PurpleSettings::Decode(data,fallback) : fallback;
    }
    static esp_err_t SaveAvatarNumber(const char* key,int32_t value) {
        nvs_handle_t handle;
        auto err=nvs_open(kAvatarSettings,NVS_READWRITE,&handle);
        if (err!=ESP_OK) return err;
        err=nvs_set_i32(handle,key,value);
        if (err==ESP_OK) err=nvs_commit(handle);
        nvs_close(handle);
        return err;
    }
    esp_err_t SaveOrb(orb::Settings next) {
        const auto word=next.Encode();
        if (word==orb_settings_.Encode()) return ESP_OK;
        auto err=SaveAvatarNumber("orb_v1",word);
        if (err==ESP_OK) {
            orb_settings_=next;
            display_.SetOrb(word);
        }
        return err;
    }
    void SetBackground(bool white) {
        std::lock_guard lock(controls_);
        if (white_ == white)
            return;
        Settings(kAvatarSettings, true).SetBool("white", white);
        white_ = white;
        display_.SetWhite(white);
    }
    void SetSubtitles(bool value) {
        std::lock_guard lock(controls_);
        if (subtitles_ == value)
            return;
        Settings(kAvatarSettings, true).SetBool("subtitles", value);
        subtitles_ = value;
        display_.SetTextMode(value);
    }
    std::atomic<bool> handled_press_{false};
    std::atomic<uint32_t> handled_press_ms_{0};
    // Exactly one input source claims a live image. Release/click may arrive
    // after LVGL has already returned to the character.
    bool InterruptImage() {
        if (!aura::strip_probe::requested && !aura::strip_probe::reserved) return false;
        if (!aura::strip_probe::Cancel()) return false;
        handled_press_ms_ = esp_timer_get_time()/1000;
        handled_press_ = true;
        auto& app = Application::GetInstance();
        if (app.GetDeviceState()==kDeviceStateIdle && !music::active)
            app.ToggleChatState();
        return true;
    }
    void PollButtons() {
        aura::ControlButton keys[3], boot_key;
        const gpio_num_t pins_used[] = {pins::volume_up, pins::volume_down, pins::settings};
        bool dirty = false;
        for (;;) {
            auto ms = esp_timer_get_time() / 1000;
            if (boot_key.Sample(!gpio_get_level(pins::boot), ms, false) == aura::Edge::Press)
                InterruptImage();
            for (int i = 0; i < 3; ++i) {
                auto edge = keys[i].Sample(!gpio_get_level(pins_used[i]), ms, i < 2);
                if (edge == aura::Edge::None)
                    continue;
                if (i == 2) {
                    if (edge == aura::Edge::Press && !settings_queued_.exchange(true)) {
                        Application::GetInstance().Schedule([this] {
                            const auto state = Application::GetInstance().GetDeviceState();
                            const bool standby = state == kDeviceStateIdle && !music::active;
                            const bool allow_calendar = aura::saver::Enabled() && (aura::saver::Custom() || aura::calendar::Available()) &&
                                state != kDeviceStateStarting && state != kDeviceStateActivating &&
                                !display_.CalendarBlocked();
                            using aura::calendar::Press;
                            using aura::timer::View;
                            const auto timer = aura::timer::Status();
                            const bool calendar_view = (timer.view == View::Calendar || aura::strip_probe::requested) &&
                                timer.state != aura::timer::Phase::Completed && allow_calendar;
                            switch (aura::calendar::NextPress(allow_calendar,
                                                              calendar_view, IsInWifiConfigMode(),
                                                              standby)) {
                                case Press::ShowCalendar:
                                    if (auto error=aura::saver::Request(voice::DisplayAction::Saver))
                                        display_.ShowNotification(error,3000);
                                    break;
                                case Press::OpenSettings:
                                    aura::strip_probe::Cancel();
                                    aura::timer::Select(View::Ai);
                                    music::Stop();
                                    EnterWifiConfigMode();
                                    break;
                                case Press::CloseSettings:
                                    aura::timer::Select(View::Ai);
                                    ReturnToStation();
                                    break;
                                case Press::Ignore:
                                    break;
                            }
                            settings_queued_ = false;
                        });
                    }
                    continue;
                }
                std::lock_guard lock(controls_);
                auto codec = GetAudioCodec();
                if (edge == aura::Edge::Release) {
                    if (dirty)
                        codec->SetOutputVolume(codec->output_volume());
                    dirty = false;
                } else {
                    auto level = aura::StepVolume(codec->output_volume(), i == 0 ? 1 : -1);
                    dirty |= level != codec->output_volume();
                    codec->PreviewOutputVolume(level);
                    display_.Volume(level);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    void ShowWifiConfigPrompt(const std::string& hint) override {
        // Publish all three UI changes in one refresh. The display task signals completion
        // after its synchronous SPI flushes. PlaySound can wait on the Opus queue, so it
        // must run on the application task after the display lock has been released.
        auto& app = Application::GetInstance();
        auto& wifi = WifiManager::GetInstance();
        auto instructions = std::string("Hotspot active") + "\n\n" + wifi.GetApSsid() +
                            "\n\nOpen in your browser\n" + wifi.GetApWebUrl();
        if (reconnect_failed_.exchange(false))
            instructions += "\n\nConnection failed. Check the saved network.";
        DisplayLockGuard guard(&display_);
        display_.SystemMessage(LV_SYMBOL_WIFI "   Settings Mode", instructions.c_str());
        display_.ShowProvisioning();
        app.Alert(Lang::Strings::WIFI_CONFIG_MODE, hint.c_str(), "gear");
        ESP_LOGI("AnimeBoard",
                 "Provisioning text queued; waiting for display refresh before audio");
        if (skip_provisioning_audio_) {
            display_.AfterRefresh([] {
                ESP_LOGI("AnimeBoard",
                         "Provisioning refresh complete; prompt audio skipped for comparison");
            });
            return;
        }
        display_.AfterRefresh([] {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() != kDeviceStateWifiConfiguring)
                return;
            ESP_LOGI("AnimeBoard",
                     "Provisioning refresh complete; starting prompt (wake=%d, voice=%d)",
                     app.GetAudioService().IsWakeWordRunning(),
                     app.GetAudioService().IsAudioProcessorRunning());
            app.PlaySound(Lang::Sounds::OGG_WIFICONFIG);
            ESP_LOGI("AnimeBoard", "Provisioning Opus packets submitted");
        });
    }

    // Both BOOT and MCP requests reach this method on the application task.
    esp_err_t SetAvatarMode(bool half_body) {
        std::lock_guard lock(controls_);
        if (half_body == half_body_)
            return ESP_OK;
        nvs_handle_t handle;
        esp_err_t err = nvs_open(kAvatarSettings, NVS_READWRITE, &handle);
        if (err == ESP_OK) {
            err = nvs_set_u8(handle, kHalfBodyKey, half_body);
            if (err == ESP_OK)
                err = nvs_commit(handle);
            nvs_close(handle);
        }
        if (err != ESP_OK) {
            ESP_LOGE("AnimeBoard", "Saving avatar mode failed: %s", esp_err_to_name(err));
            return err;
        }
        half_body_ = half_body;
        display_.SetHalfBody(half_body_);
        ESP_LOGI("AnimeBoard", "Saved avatar mode: %s", half_body_ ? "half_body" : "full_body");
        return ESP_OK;
    }

    Button boot_{pins::boot};
    AvatarDisplay display_;
    avatar::PurpleSettings motion_[2], saved_motion_[2];
    std::recursive_mutex controls_;
    std::atomic<bool> settings_queued_{false}, half_body_{false};
    orb::Visual visual_ = orb::Visual::Aura;
    orb::Settings orb_settings_{};
    bool white_ = false, subtitles_ = false;
    bool skip_provisioning_audio_ = false;
};

DECLARE_BOARD(AnimeCompanion);

namespace aura {
void SetSpeakerVolume(int volume) {
    static_cast<AnimeCompanion&>(Board::GetInstance()).SetSpeakerVolume(volume);
}
const char* ApplyAnimation(const cJSON* j, bool save) {
    return static_cast<AnimeCompanion&>(Board::GetInstance()).ApplyAnimation(j, save);
}
void AddAppearance(cJSON* s) {
    static_cast<AnimeCompanion&>(Board::GetInstance()).SnapshotAppearance(s);
}
const char* ApplyOrb(const cJSON* j) {
    return static_cast<AnimeCompanion&>(Board::GetInstance()).ApplyOrb(j);
}
const char* ApplyAppearance(const cJSON* j) {
    return static_cast<AnimeCompanion&>(Board::GetInstance()).ApplyAppearance(j);
}
void ReturnToStation() {
    Application::GetInstance().Schedule(
        [] { static_cast<AnimeCompanion&>(Board::GetInstance()).ReturnToStation(); });
}
}  // namespace aura

bool aura_return_to_station() {
    if (SsidManager::GetInstance().GetSsidList().empty())
        return false;
    aura::ReturnToStation();
    return true;
}

void aura_provisioning_stage(const char* title, const char* detail) {
    Application::GetInstance().Schedule([title, detail] {
        auto& board = static_cast<AnimeCompanion&>(Board::GetInstance());
        if (WifiManager::GetInstance().IsConfigMode())
            static_cast<AvatarDisplay*>(board.GetDisplay())->SystemMessage(title, detail);
    });
}
