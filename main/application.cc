#include "application.h"
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
#include "aura_boot_metrics.h"
#include "living_emotion.h"
#include "aura_music.h"
#include "aura_service.h"
#include "aura_voice.h"
#include "aura_timer.h"
#include "saver_settings.h"
#include "strip_probe.h"
#include "caption_clock.h"
#include "voice_policy.h"
#include "display_intent.h"
#endif
#include "assets.h"
#include "assets/lang_config.h"
#include "audio_codec.h"
#include "board.h"
#include "cjson_utils.h"
#include "display.h"
#include "mcp_server.h"
#include "mqtt_protocol.h"
#include "settings.h"
#include "system_info.h"
#include "text_glyph_payload.h"
#include "websocket_protocol.h"

#include <driver/gpio.h>
#include <esp_log.h>
#include <arpa/inet.h>
#include <cJSON.h>
#include <algorithm>
#include <cstring>
#include <limits>

#define TAG "Application"

Application::Application() : notify_player_(audio_service_) {
    event_group_ = xEventGroupCreate();

#if CONFIG_USE_DEVICE_AEC && CONFIG_USE_SERVER_AEC
#error "CONFIG_USE_DEVICE_AEC and CONFIG_USE_SERVER_AEC cannot be enabled at the same time"
#elif CONFIG_USE_DEVICE_AEC
    aec_mode_ = kAecOnDeviceSide;
#elif CONFIG_USE_SERVER_AEC
    aec_mode_ = kAecOnServerSide;
#else
    aec_mode_ = kAecOff;
#endif

    esp_timer_create_args_t clock_timer_args = {.callback =
                                                    [](void* arg) {
                                                        Application* app = (Application*)arg;
                                                        xEventGroupSetBits(app->event_group_,
                                                                           MAIN_EVENT_CLOCK_TICK);
                                                    },
                                                .arg = this,
                                                .dispatch_method = ESP_TIMER_TASK,
                                                .name = "clock_timer",
                                                .skip_unhandled_events = true};
    esp_timer_create(&clock_timer_args, &clock_timer_handle_);
}

Application::~Application() {
    notify_player_.Stop();
    if (clock_timer_handle_ != nullptr) {
        esp_timer_stop(clock_timer_handle_);
        esp_timer_delete(clock_timer_handle_);
    }
    if (startup_wake_word_hint_timer_ != nullptr) {
        esp_timer_stop(startup_wake_word_hint_timer_);
        esp_timer_delete(startup_wake_word_hint_timer_);
    }
    vEventGroupDelete(event_group_);
}

bool Application::SetDeviceState(DeviceState state) {
    if (!state_machine_.TransitionTo(state)) return false;
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    if (state != kDeviceStateSpeaking) living::Reset();
#endif
    return true;
}

void Application::Initialize() {
    ESP_LOGI(TAG, "Boot: initializing board");
    auto& board = Board::GetInstance();
    SetDeviceState(kDeviceStateStarting);

    // Setup the display
    auto display = board.GetDisplay();
    display->SetupUI();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    aura::boot::Metrics("display ready");
#endif
    // Print board name/version info
    display->SetChatMessage("system", SystemInfo::GetUserAgent().c_str());

    // Setup the audio service
    auto codec = board.GetAudioCodec();
    audio_service_.Initialize(codec);
    audio_service_.Start();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    aura::boot::Metrics("audio started");
#endif
    ESP_LOGI(TAG, "After board/audio init");
    SystemInfo::PrintHeapStats();

    AudioServiceCallbacks callbacks;
    callbacks.on_send_queue_available = [this]() {
        xEventGroupSetBits(event_group_, MAIN_EVENT_SEND_AUDIO);
    };
    callbacks.on_wake_word_detected = [this](const std::string& wake_word) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        aura::strip_probe::Cancel();  // Atomic only, never take the display lock here.
#endif
        xEventGroupSetBits(event_group_, MAIN_EVENT_WAKE_WORD_DETECTED);
    };
    callbacks.on_vad_change = [this](bool speaking) {
        xEventGroupSetBits(event_group_, MAIN_EVENT_VAD_CHANGE);
    };
    callbacks.on_playback_drained = [this]() {
        xEventGroupSetBits(event_group_, MAIN_EVENT_PLAYBACK_DRAINED);
    };
    callbacks.on_playback_progress = [this](uint32_t playback_id, uint32_t media_position_ms) {
        notify_player_.OnPlaybackProgress(playback_id, media_position_ms);
    };
    audio_service_.SetCallbacks(callbacks);

    // Load local fonts, images and speech models before starting the network. A pending
    // update must finish first: these resources can reference the partition being rewritten.
    {
        Settings settings("assets", false);
        if (settings.GetString("download_url").empty()) {
            ESP_LOGI(TAG, "Boot: checking local firmware assets");
            CheckAssetsVersion();
        } else {
            ESP_LOGI(TAG, "Boot: pending asset update will start after Wi-Fi connects");
        }
    }

    // Add state change listeners
    state_machine_.AddStateChangeListener([this](DeviceState old_state, DeviceState new_state) {
        xEventGroupSetBits(event_group_, MAIN_EVENT_STATE_CHANGED);
    });

    // Start the clock timer to update the status bar
    esp_timer_start_periodic(clock_timer_handle_, 1000000);

    // Add MCP common tools (only once during initialization)
    auto& mcp_server = McpServer::GetInstance();
    mcp_server.AddCommonTools();
    mcp_server.AddUserOnlyTools();
    // Registration is complete here, so this is the only place the whole inventory exists.
    // It is logged because a server that accepts a bounded number of tools drops the rest
    // quietly: the only sign on this device was an alert at boot and a sad face, which is
    // easy to see and hard to connect to a tool list.
    mcp_server.LogToolInventory();

    // Set network event callback for UI updates and network state handling
    board.SetNetworkEventCallback([this](NetworkEvent event, const std::string& data) {
        auto display = Board::GetInstance().GetDisplay();

        switch (event) {
            case NetworkEvent::Scanning:
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                Schedule([display] { display->ShowNotification(Lang::Strings::SCANNING_WIFI, 30000); });
#else
                display->ShowNotification(Lang::Strings::SCANNING_WIFI, 30000);
#endif
                xEventGroupSetBits(event_group_, MAIN_EVENT_NETWORK_DISCONNECTED);
                break;
            case NetworkEvent::Connecting: {
                if (data.empty()) {
                    // Cellular network - registering without carrier info yet
                    display->SetStatus(Lang::Strings::REGISTERING_NETWORK);
                } else {
                    // WiFi or cellular with carrier info
                    std::string msg = Lang::Strings::CONNECT_TO;
                    msg += data;
                    msg += "...";
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                    Schedule([display, msg = std::move(msg)] { display->ShowNotification(msg.c_str(), 30000); });
#else
                    display->ShowNotification(msg.c_str(), 30000);
#endif
                }
                break;
            }
            case NetworkEvent::Connected: {
                std::string msg = Lang::Strings::CONNECTED_TO;
                msg += data;
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                Schedule([display, msg = std::move(msg)] { display->ShowNotification(msg.c_str(), 30000); });
#else
                display->ShowNotification(msg.c_str(), 30000);
#endif
                xEventGroupSetBits(event_group_, MAIN_EVENT_NETWORK_CONNECTED);
                break;
            }
            case NetworkEvent::Disconnected:
                xEventGroupSetBits(event_group_, MAIN_EVENT_NETWORK_DISCONNECTED);
                break;
            case NetworkEvent::WifiConfigModeEnter:
                // WiFi config mode enter is handled by WifiBoard internally
                break;
            case NetworkEvent::WifiConfigModeExit:
                // WiFi config mode exit is handled by WifiBoard internally
                break;
            // Cellular modem specific events
            case NetworkEvent::ModemDetecting:
                display->SetStatus(Lang::Strings::DETECTING_MODULE);
                break;
            case NetworkEvent::ModemErrorNoSim:
                Alert(Lang::Strings::ERROR, Lang::Strings::PIN_ERROR, "warning",
                      Lang::Sounds::OGG_ERR_PIN);
                break;
            case NetworkEvent::ModemErrorRegDenied:
                Alert(Lang::Strings::ERROR, Lang::Strings::REG_ERROR, "warning",
                      Lang::Sounds::OGG_ERR_REG);
                break;
            case NetworkEvent::ModemErrorInitFailed:
                Alert(Lang::Strings::ERROR, Lang::Strings::MODEM_INIT_ERROR, "warning",
                      Lang::Sounds::OGG_EXCLAMATION);
                break;
            case NetworkEvent::ModemErrorTimeout:
                display->SetStatus(Lang::Strings::REGISTERING_NETWORK);
                break;
        }
    });

    // Start network asynchronously
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    aura::boot::Metrics("starting Wi-Fi");
#endif
    board.StartNetwork();
    ESP_LOGI(TAG, "Boot: network startup returned, entering application loop");

    // Update the status bar immediately to show the network state
    display->UpdateStatusBar(true);
}

void Application::Run() {
    // Set the priority of the main task to 10
    vTaskPrioritySet(nullptr, 10);

    const EventBits_t ALL_EVENTS =
        MAIN_EVENT_SCHEDULE | MAIN_EVENT_SEND_AUDIO | MAIN_EVENT_WAKE_WORD_DETECTED |
        MAIN_EVENT_VAD_CHANGE | MAIN_EVENT_CLOCK_TICK | MAIN_EVENT_ERROR |
        MAIN_EVENT_NETWORK_CONNECTED | MAIN_EVENT_NETWORK_DISCONNECTED | MAIN_EVENT_TOGGLE_CHAT |
        MAIN_EVENT_START_LISTENING | MAIN_EVENT_STOP_LISTENING | MAIN_EVENT_ACTIVATION_DONE |
        MAIN_EVENT_STATE_CHANGED | MAIN_EVENT_PLAYBACK_DRAINED | MAIN_EVENT_STARTUP_HINT_TIMEOUT |
        MAIN_EVENT_PROTOCOL_PENDING;

    while (true) {
        auto bits = xEventGroupWaitBits(event_group_, ALL_EVENTS, pdTRUE, pdFALSE, portMAX_DELAY);

        if (bits & MAIN_EVENT_ERROR) {
            if (GetDeviceState() == kDeviceStateNotifying) {
                StopNotification();
            }
            SetDeviceState(kDeviceStateIdle);
            Alert(Lang::Strings::ERROR, last_error_message_.c_str(), "cancel",
                  Lang::Sounds::OGG_EXCLAMATION);
        }

        if (bits & MAIN_EVENT_NETWORK_CONNECTED) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!startup_completed_) aura::boot::Metrics("Wi-Fi connected");
#endif
            HandleNetworkConnectedEvent();
        }

        if (bits & MAIN_EVENT_NETWORK_DISCONNECTED) {
            HandleNetworkDisconnectedEvent();
        }

        if (bits & MAIN_EVENT_ACTIVATION_DONE) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!startup_completed_) aura::boot::Metrics("activation done");
#endif
            HandleActivationDoneEvent();
        }

        if (bits & MAIN_EVENT_STATE_CHANGED) {
            HandleStateChangedEvent();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (pending_startup_wake_word_hint_ && GetDeviceState() == kDeviceStateIdle) {
                aura::boot::Metrics(audio_service_.IsWakeWordRunning()
                                        ? "first standby, wake active"
                                        : "first standby, wake inactive");
            }
#endif
        }

        if (bits & MAIN_EVENT_PLAYBACK_DRAINED) {
            if (audio_service_.IsPlaybackIdle()) {
                notify_player_.OnPlaybackDrained();
            }
            // Deferred listening start (auto mode): the playback queue has
            // drained, so it is now safe to enable voice processing.
            if (pending_listening_start_ && GetDeviceState() == kDeviceStateListening &&
                audio_service_.IsPlaybackIdle()) {
                pending_listening_start_ = false;
                StartListeningAudio();
            }
        }

        if (bits & MAIN_EVENT_TOGGLE_CHAT) {
            HandleToggleChatEvent();
        }

        if (bits & MAIN_EVENT_START_LISTENING) {
            HandleStartListeningEvent();
        }

        if (bits & MAIN_EVENT_STOP_LISTENING) {
            HandleStopListeningEvent();
        }

        if ((bits & MAIN_EVENT_PROTOCOL_PENDING) && protocol_) {
            protocol_->ProcessPending();
        }

        if (bits & MAIN_EVENT_SEND_AUDIO) {
            while (auto packet = audio_service_.PopPacketFromSendQueue()) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                if (local_ack_) continue;
#endif
                if (protocol_ && !protocol_->SendAudio(std::move(packet))) {
                    // Drop the remaining packets. Leaving them in the queue would
                    // stall the Opus codec task (it waits for queue space), which in
                    // turn deadlocks the whole audio input pipeline, as no new
                    // MAIN_EVENT_SEND_AUDIO event would ever be triggered again.
                    while (audio_service_.PopPacketFromSendQueue())
                        ;
                    break;
                }
            }
        }

        if (bits & MAIN_EVENT_WAKE_WORD_DETECTED) {
            HandleWakeWordDetectedEvent();
        }

        if (bits & MAIN_EVENT_VAD_CHANGE) {
            if (GetDeviceState() == kDeviceStateListening) {
                auto led = Board::GetInstance().GetLed();
                led->OnStateChanged();
            }
        }

        if (bits & MAIN_EVENT_SCHEDULE) {
            std::unique_lock<std::mutex> lock(mutex_);
            auto tasks = std::move(main_tasks_);
            lock.unlock();
            for (auto& task : tasks) {
                task();
            }
        }

        if (bits & MAIN_EVENT_CLOCK_TICK) {
            clock_ticks_++;
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            PollActivationRetry();
#endif
            auto display = Board::GetInstance().GetDisplay();
            display->UpdateStatusBar();

            // Print debug info every 10 seconds
            if (clock_ticks_ % 10 == 0) {
                SystemInfo::PrintHeapStats();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                if (GetDeviceState() == kDeviceStateIdle && voice::Wake() &&
                    (!music::active || voice::MusicCommands()) && !audio_service_.IsWakeWordRunning())
                    audio_service_.EnableWakeWordDetection(true);
                ESP_LOGI(TAG, "Local wake monitoring=%d", audio_service_.IsWakeWordRunning());
#endif
                // SystemInfo::PrintTaskList();
                // SystemInfo::PrintTaskCpuUsage(pdMS_TO_TICKS(1000));
            }
        }
        if (bits & MAIN_EVENT_STARTUP_HINT_TIMEOUT) {
            HideStartupWakeWordHint();
        }
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        PollAuraReply();
        if (bits & (MAIN_EVENT_CLOCK_TICK | MAIN_EVENT_STATE_CHANGED | MAIN_EVENT_PLAYBACK_DRAINED))
            aura::timer::PollAlarm(GetDeviceState() == kDeviceStateIdle &&
                                  !music::active && !music::speaker_claimed);
#endif
        ShowStartupWakeWordHint();
    }
}

void Application::HandleNetworkConnectedEvent() {
    ESP_LOGI(TAG, "Network connected");
    auto state = GetDeviceState();

    if (state == kDeviceStateStarting || state == kDeviceStateWifiConfiguring
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        || (state == kDeviceStateIdle && !protocol_)
        || (state == kDeviceStateActivating && activation_retry_tick_ != 0)
#endif
    ) {
        ESP_LOGI(TAG, "Wi-Fi ready; starting Xiaozhi activation");
        // Network is ready, start activation
        SetDeviceState(kDeviceStateActivating);
        if (activation_task_handle_ != nullptr) {
            ESP_LOGW(TAG, "Activation task already running");
            return;
        }

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        activation_retry_tick_ = 0;
#endif
        if (xTaskCreate(
            [](void* arg) {
                Application* app = static_cast<Application*>(arg);
                app->ActivationTask();
                vTaskDelete(NULL);
            },
            "activation", 4096 * 2, this, 2, &activation_task_handle_) != pdPASS) {
            ESP_LOGE(TAG, "Boot: could not allocate activation task");
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            activation_retry_tick_ = clock_ticks_ + 5;
#endif
        }
    }

    // Update the status bar immediately to show the network state
    auto display = Board::GetInstance().GetDisplay();
    display->UpdateStatusBar(true);
}

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
void Application::PollActivationRetry() {
    const auto state = GetDeviceState();
    // Disconnect and connect bits can be coalesced in one application-loop pass.
    // Consult the current station status rather than the last dispatched bit.
    if (activation_retry_tick_ != 0 && clock_ticks_ >= activation_retry_tick_ && aura::IsOnline() &&
        (state == kDeviceStateActivating || (state == kDeviceStateIdle && !protocol_)))
        HandleNetworkConnectedEvent();
}
#endif

void Application::HandleNetworkDisconnectedEvent() {
    Board::GetInstance().GetDisplay()->CancelConversationText();
    // Close current conversation when network disconnected
    auto state = GetDeviceState();
    if (state == kDeviceStateNotifying) {
        StopNotification();
    }
    if (state == kDeviceStateConnecting || state == kDeviceStateListening ||
        state == kDeviceStateSpeaking) {
        ESP_LOGI(TAG, "Closing audio channel due to network disconnection");
        if (protocol_) protocol_->CloseAudioChannel();
    }

    // Update the status bar immediately to show the network state
    auto display = Board::GetInstance().GetDisplay();
    display->UpdateStatusBar(true);
}

void Application::HandleActivationDoneEvent() {
    activation_task_handle_ = nullptr;  // The worker publishes completion after its last access to OTA state.
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    if (!ota_) {
        activation_retry_tick_ = clock_ticks_ + 30;
        auto display = Board::GetInstance().GetDisplay();
        display->SetStatus(Lang::Strings::ERROR);
        display->SetChatMessage("system", "Activation pending. Check Wi-Fi. Retrying when online.");
        return;
    }
#endif
    ESP_LOGI(TAG, "Activation done");

    SystemInfo::PrintHeapStats();
    SetDeviceState(kDeviceStateIdle);

    has_server_time_ = ota_->HasServerTime();

    // Protocol start may have already raised MAIN_EVENT_ERROR. Do not replace
    // that alert with the "ready" UI/sound — the main loop can process both
    // events back-to-back because the activation task is lower priority.
    const bool has_error = !last_error_message_.empty();
    if (!startup_completed_) {
        startup_completed_ = true;
        pending_startup_wake_word_hint_ = !has_error;
    }
    if (!has_error) {
        auto display = Board::GetInstance().GetDisplay();
        std::string message = std::string(Lang::Strings::VERSION) + ota_->GetCurrentVersion();
        display->ShowNotification(message.c_str());
        display->SetChatMessage("system", "");
    }

    // Release OTA object after activation is complete
    ota_.reset();
    auto& board = Board::GetInstance();
    board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);

    if (!has_error) {
        Schedule([this]() {
            // Play the success sound to indicate the device is ready
            audio_service_.PlaySound(Lang::Sounds::OGG_SUCCESS);
        });
    }
}

void Application::ActivationTask() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    ESP_LOGI(TAG, "Xiaozhi activation started");
#endif
    // Create OTA object for activation process
    ota_ = std::make_unique<Ota>();

    // Check for new assets version
    CheckAssetsVersion();

    // Check for new firmware version
    if (!CheckNewVersion()) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        ota_.reset();
        xEventGroupSetBits(event_group_, MAIN_EVENT_ACTIVATION_DONE);
        return;
#endif
    }

    // Initialize the protocol
    InitializeProtocol();

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    ESP_LOGI(TAG, "Activation task finished, stack HWM %u bytes",
             unsigned(uxTaskGetStackHighWaterMark(nullptr)));
#endif
    // Signal completion to main loop
    xEventGroupSetBits(event_group_, MAIN_EVENT_ACTIVATION_DONE);
}

void Application::CheckAssetsVersion() {
    // Only allow CheckAssetsVersion to be called once
    if (assets_version_checked_) {
        return;
    }
    assets_version_checked_ = true;

    auto& board = Board::GetInstance();
    auto display = board.GetDisplay();
    auto& assets = Assets::GetInstance();

    if (!assets.partition_valid()) {
        display->OnAssetsChecked(false);
        ESP_LOGW(TAG, "Assets partition is disabled or invalid for board %s", BOARD_NAME);
        return;
    }

    Settings settings("assets", true);
    // Check if there is a new assets need to be downloaded
    std::string download_url = settings.GetString("download_url");

    if (!download_url.empty()) {
        settings.EraseKey("download_url");

        char message[256];
        snprintf(message, sizeof(message), Lang::Strings::FOUND_NEW_ASSETS, download_url.c_str());
        Alert(Lang::Strings::LOADING_ASSETS, message, "cloud_download", Lang::Sounds::OGG_UPGRADE);

        // Wait for the audio service to be idle for 3 seconds
        vTaskDelay(pdMS_TO_TICKS(3000));
        SetDeviceState(kDeviceStateUpgrading);
        board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
        display->SetChatMessage("system", Lang::Strings::PLEASE_WAIT);

        bool success =
            assets.Download(download_url, [this, display](int progress, size_t speed) -> void {
                char buffer[32];
                snprintf(buffer, sizeof(buffer), "%d%% %uKB/s", progress, speed / 1024);
                Schedule([display, message = std::string(buffer)]() {
                    display->SetChatMessage("system", message.c_str());
                });
            });

        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
        vTaskDelay(pdMS_TO_TICKS(1000));

        if (!success) {
            display->OnAssetsChecked(false);
            Alert(Lang::Strings::ERROR, Lang::Strings::DOWNLOAD_ASSETS_FAILED, "cancel",
                  Lang::Sounds::OGG_EXCLAMATION);
            vTaskDelay(pdMS_TO_TICKS(2000));
            SetDeviceState(kDeviceStateActivating);
            return;
        }
    }

    // Apply assets
    const bool applied = assets.Apply();
    display->OnAssetsChecked(applied);
    ESP_LOGI(TAG, "Startup assets %s", applied ? "ready" : "could not be applied");
    display->SetChatMessage("system", "");
    // "robot_2" is declared only by a board shipping its own pack: esp-vocat maps it to
    // neutral.eaf, and the rgb-matrix display special-cases the string. None of the shared
    // esp_emote_assets packs (320_240, 360_360, 1024_600) declares it, so on every board that
    // uses one this call fails, logs two errors and leaves whatever face was already up.
    // Fall back to an emotion all three packs do declare.
    if (!display->SetEmotion("robot_2")) {
        display->SetEmotion("neutral");
    }
}

bool Application::CheckNewVersion() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    // Bound this worker even when the server keeps returning a fresh challenge.
    int attempts = 4;
#endif
    const int MAX_RETRY = 10;
    int retry_count = 0;
    int retry_delay = 10;  // Initial retry delay in seconds

    auto& board = Board::GetInstance();
    while (true) {
        auto display = board.GetDisplay();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        if (!aura::IsOnline() || attempts-- == 0) return false;
#endif
        display->SetStatus(Lang::Strings::CHECKING_NEW_VERSION);

        auto check = ota_->CheckVersion();
        if (!check) {
            retry_count++;
            if (retry_count >= MAX_RETRY) {
                ESP_LOGE(TAG, "Too many retries, exit version check");
                return false;
            }

            const auto& err = check.error();
            char error_message[160];
            int error_message_length =
                snprintf(error_message, sizeof(error_message), "%s", err.ToString().c_str());
            if (error_message_length < 0 ||
                error_message_length >= static_cast<int>(sizeof(error_message))) {
                snprintf(error_message, sizeof(error_message), "%s", err.Message());
            }

            char buffer[320];
            int alert_message_length =
                snprintf(buffer, sizeof(buffer), Lang::Strings::CHECK_NEW_VERSION_FAILED,
                         retry_delay, error_message);
            if (alert_message_length < 0 ||
                alert_message_length >= static_cast<int>(sizeof(buffer))) {
                snprintf(buffer, sizeof(buffer), "%s", err.Message());
            }
            Alert(Lang::Strings::ERROR, buffer, "cloud_off", Lang::Sounds::OGG_EXCLAMATION);

            ESP_LOGW(TAG, "Check new version failed, retry in %d seconds (%d/%d)", retry_delay,
                     retry_count, MAX_RETRY);
            for (int i = 0; i < retry_delay; i++) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                if (GetDeviceState() == kDeviceStateIdle) {
                    break;
                }
            }
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            retry_delay = std::min(retry_delay * 2, 30);
#else
            retry_delay *= 2;
#endif
            continue;
        }
        retry_count = 0;
        retry_delay = 10;  // Reset retry delay

        if (ota_->HasNewVersion()) {
            if (UpgradeFirmware(ota_->GetFirmwareUrl(), ota_->GetFirmwareVersion())) {
                return false;  // This line will never be reached after reboot
            }
            // If upgrade failed, continue to normal operation
        }

        // No new version, mark the current version as valid
        ota_->MarkCurrentVersionValid();
        if (!ota_->HasActivationCode() && !ota_->HasActivationChallenge()) {
            // Exit the loop if done checking new version
            break;
        }

        display->SetStatus(Lang::Strings::ACTIVATION);
        // Activation code is shown to the user and waiting for the user to input
        if (ota_->HasActivationCode()) {
            ShowActivationCode(ota_->GetActivationCode(), ota_->GetActivationMessage());
        }

        // This will block the loop until the activation is done or timeout
        for (int i = 0; i < 10; ++i) {
            ESP_LOGI(TAG, "Activating... %d/%d", i + 1, 10);
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!aura::IsOnline()) return false;
            if (!ota_->HasActivationChallenge()) {
                vTaskDelay(pdMS_TO_TICKS(3000));
                continue;
            }
#endif
            esp_err_t err = ota_->Activate();
            if (err == ESP_OK) {
                break;
            } else if (err == ESP_ERR_TIMEOUT) {
                vTaskDelay(pdMS_TO_TICKS(3000));
            } else {
                vTaskDelay(pdMS_TO_TICKS(10000));
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                break; // Refresh a rejected/expired challenge.
#endif
            }
            if (GetDeviceState() == kDeviceStateIdle) {
                break;
            }
        }
    }
    return true;
}

void Application::InitializeProtocol() {
    auto& board = Board::GetInstance();
    auto display = board.GetDisplay();
    auto codec = board.GetAudioCodec();

    display->SetStatus(Lang::Strings::LOADING_PROTOCOL);

    if (ota_->HasMqttConfig()) {
        protocol_ = std::make_unique<MqttProtocol>();
    } else if (ota_->HasWebsocketConfig()) {
        protocol_ = std::make_unique<WebsocketProtocol>();
    } else {
        ESP_LOGW(TAG, "No protocol specified in the OTA config, using MQTT");
        protocol_ = std::make_unique<MqttProtocol>();
    }

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    cloud_link_ = !ota_->HasMqttConfig() && ota_->HasWebsocketConfig()
                      ? CloudLink::OnDemand : CloudLink::Disconnected;
    protocol_->OnDisconnected([this]() { cloud_link_ = CloudLink::Disconnected; });
#endif
    protocol_->OnConnected([this]() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        cloud_link_ = CloudLink::Connected;
#endif
        DismissAlert();
    });

    protocol_->OnNetworkError([this](const std::string& message) {
        last_error_message_ = message;
        xEventGroupSetBits(event_group_, MAIN_EVENT_ERROR);
    });

    protocol_->OnIncomingAudio([this](std::unique_ptr<AudioStreamPacket> packet) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        if (local_ack_) return;
#endif
        if (GetDeviceState() == kDeviceStateSpeaking) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            packet->caption_ms = aura::speech.incoming.load();
            const int duration = packet->frame_duration;
            if (audio_service_.PushPacketToDecodeQueue(std::move(packet)) && duration > 0)
                aura::speech.incoming.fetch_add(duration);
#else
            audio_service_.PushPacketToDecodeQueue(std::move(packet));
#endif
        }
    });

    protocol_->OnAudioChannelOpened([this, codec, &board]() {
        board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
        if (protocol_->server_sample_rate() != codec->output_sample_rate()) {
            ESP_LOGW(TAG,
                     "Server sample rate %d does not match device output sample rate %d, "
                     "resampling may cause distortion",
                     protocol_->server_sample_rate(), codec->output_sample_rate());
        }
    });

    protocol_->OnAudioChannelClosed([this, &board]() {
        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
        Schedule([this]() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (!protocol_ || GetDeviceState() == kDeviceStateWifiConfiguring ||
                protocol_->IsAudioChannelOpened() ||
                (local_ack_ && aura_display_action_ != voice::DisplayAction::None)) return;
#else
            Board::GetInstance().GetDisplay()->SetChatMessage("system", "");
#endif
            SetDeviceState(kDeviceStateIdle);
        });
    });

    protocol_->OnIncomingJson([this, display](const cJSON* root) {
        // Parse JSON data
        auto type = cJSON_GetObjectItem(root, "type");
        if (!cJSON_IsString(type)) {
            ESP_LOGW(TAG, "Incoming JSON message has no type");
            return;
        }
        if (strcmp(type->valuestring, "notify") == 0) {
            auto audio_url = cJSON_GetObjectItem(root, "audio_url");
            if (!cJSON_IsString(audio_url) || audio_url->valuestring[0] == '\0') {
                ESP_LOGW(TAG, "Notify message requires audio_url");
                return;
            }

            std::vector<NotifySubtitle> subtitles;
            auto subtitles_json = cJSON_GetObjectItem(root, "subtitles");
            if (subtitles_json != nullptr && !cJSON_IsArray(subtitles_json)) {
                ESP_LOGW(TAG, "Notify subtitles must be an array");
                return;
            }
            if (cJSON_IsArray(subtitles_json)) {
                cJSON* item = nullptr;
                cJSON_ArrayForEach (item, subtitles_json) {
                    auto start_ms = cJSON_GetObjectItem(item, "start_ms");
                    auto text = cJSON_GetObjectItem(item, "text");
                    if (!cJSON_IsNumber(start_ms) || start_ms->valuedouble < 0 ||
                        start_ms->valuedouble > std::numeric_limits<uint32_t>::max() ||
                        !cJSON_IsString(text)) {
                        ESP_LOGW(TAG, "Ignoring invalid notify subtitle");
                        continue;
                    }
                    subtitles.push_back({.start_ms = static_cast<uint32_t>(start_ms->valuedouble),
                                         .text = text->valuestring});
                }
            }

            Schedule([this, url = std::string(audio_url->valuestring),
                      subtitles = std::move(subtitles)]() mutable {
                StartNotification(std::move(url), std::move(subtitles));
            });
        } else if (strcmp(type->valuestring, "tts") == 0) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (music::speaker_claimed || local_ack_) return;
#endif
            auto state = cJSON_GetObjectItem(root, "state");
            if (!cJSON_IsString(state)) {
                return;
            }
            if (strcmp(state->valuestring, "start") == 0) {
                Schedule([this]() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                    if (music::speaker_claimed || local_ack_ ||
                        (GetDeviceState() != kDeviceStateListening && GetDeviceState() != kDeviceStateSpeaking)) return;
#endif
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                    finish_voice_turn_ = false;
#endif
                    aborted_ = false;
                    SetDeviceState(kDeviceStateSpeaking);
                });
            } else if (strcmp(state->valuestring, "stop") == 0) {
                Schedule([this, display
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                          , end = aura::speech.incoming.load()
#endif
                ]() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                    if (local_ack_) return;
                    display->SetTimedSentence(end, nullptr);
#endif
                    display->FinishConversationText();
                    if (GetDeviceState() == kDeviceStateSpeaking) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                        finish_voice_turn_ = true;
#else
                        if (listening_mode_ == kListeningModeManualStop) {
                            SetDeviceState(kDeviceStateIdle);
                        } else {
                            SetDeviceState(kDeviceStateListening);
                        }
#endif
                    }
                });
            } else if (strcmp(state->valuestring, "sentence_start") == 0) {
                auto text = cJSON_GetObjectItem(root, "text");
                if (cJSON_IsString(text)) {
                    std::vector<TextGlyph> glyphs;
                    uint8_t bpp = 0;
                    if (!TextGlyphPayload::Parse(root, glyphs, bpp)) {
                        glyphs.clear();
                    }
                    ESP_LOGI(TAG, "<< %s", text->valuestring);
                    Schedule([display, message = std::string(text->valuestring),
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                              start = aura::speech.incoming.load(),
#endif
                              glyphs = std::move(glyphs), bpp]() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                        if (Application::GetInstance().local_ack_) return;
#endif
                        display->AddTextGlyphs(glyphs, bpp);
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                        display->SetTimedSentence(start, message.c_str());
#else
                        display->SetConversationText("assistant", message.c_str());
#endif
                    });
                }
            }
        } else if (strcmp(type->valuestring, "stt") == 0) {
            auto text = cJSON_GetObjectItem(root, "text");
            if (cJSON_IsString(text)) {
                std::vector<TextGlyph> glyphs;
                uint8_t bpp = 0;
                if (!TextGlyphPayload::Parse(root, glyphs, bpp)) {
                    glyphs.clear();
                }
                ESP_LOGI(TAG, ">> %s", text->valuestring);
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                if (voice::EndsConversation(text->valuestring)) {
                    Schedule([this] {
                        if (GetDeviceState() == kDeviceStateListening || GetDeviceState() == kDeviceStateSpeaking)
                            EndAuraConversation();
                    });
                    return;
                }
#endif
                Schedule([this, display, message = std::string(text->valuestring),
                          glyphs = std::move(glyphs), bpp]() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
                    if (local_ack_ || GetDeviceState() == kDeviceStateIdle) return;
                    if (HandleAuraDisplayTranscript(message)) return;
                    if (GetDeviceState() == kDeviceStateListening && !IsListeningStartPending())
                        orb_transcript_ms_ = esp_timer_get_time() / 1000;
#endif
                    display->AddTextGlyphs(glyphs, bpp);
                    display->SetConversationText("user", message.c_str());
                });
            }
        } else if (strcmp(type->valuestring, "llm") == 0) {
            auto emotion = cJSON_GetObjectItem(root, "emotion");
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            const auto ticket = living::expression.load();
            const auto state = GetDeviceState();
            const auto session = cJSON_GetObjectItem(root, "session_id");
            if (!cJSON_IsString(emotion) || !emotion->valuestring || !protocol_ ||
                local_ack_ || music::speaker_claimed ||
                (state != kDeviceStateListening && state != kDeviceStateSpeaking) ||
                (session && (!cJSON_IsString(session) || !session->valuestring ||
                             !*session->valuestring || protocol_->session_id() != session->valuestring)))
                return;
            living::Apply(ticket, living::Lookup(emotion->valuestring));
#else
            if (cJSON_IsString(emotion)) {
                Schedule([display, emotion_str = std::string(emotion->valuestring)]() {
                    display->SetEmotion(emotion_str.c_str());
                });
            }
#endif
        } else if (strcmp(type->valuestring, "mcp") == 0) {
            auto payload = cJSON_GetObjectItem(root, "payload");
            if (cJSON_IsObject(payload)) {
                McpServer::GetInstance().ParseMessage(payload);
            }
        } else if (strcmp(type->valuestring, "system") == 0) {
            auto command = cJSON_GetObjectItem(root, "command");
            if (cJSON_IsString(command)) {
                ESP_LOGI(TAG, "System command: %s", command->valuestring);
                if (strcmp(command->valuestring, "reboot") == 0) {
                    // Do a reboot if user requests a OTA update
                    Schedule([this]() { Reboot(); });
                } else {
                    ESP_LOGW(TAG, "Unknown system command: %s", command->valuestring);
                }
            }
        } else if (strcmp(type->valuestring, "alert") == 0) {
            auto status = cJSON_GetObjectItem(root, "status");
            auto message = cJSON_GetObjectItem(root, "message");
            auto emotion = cJSON_GetObjectItem(root, "emotion");
            if (cJSON_IsString(status) && cJSON_IsString(message) && cJSON_IsString(emotion)) {
                Alert(status->valuestring, message->valuestring, emotion->valuestring,
                      Lang::Sounds::OGG_VIBRATION);
            } else {
                ESP_LOGW(TAG, "Alert command requires status, message and emotion");
            }
#if CONFIG_RECEIVE_CUSTOM_MESSAGE
        } else if (strcmp(type->valuestring, "custom") == 0) {
            auto payload = cJSON_GetObjectItem(root, "payload");
            CJsonStringUniquePtr root_json(cJSON_PrintUnformatted(root));
            ESP_LOGI(TAG, "Received custom message: %s", root_json ? root_json.get() : "");
            if (cJSON_IsObject(payload)) {
                CJsonStringUniquePtr payload_json(cJSON_PrintUnformatted(payload));
                if (payload_json) {
                    Schedule([this, display, payload_str = std::string(payload_json.get())]() {
                        display->SetChatMessage("system", payload_str.c_str());
                    });
                }
            } else {
                ESP_LOGW(TAG, "Invalid custom message format: missing payload");
            }
#endif
        } else {
            ESP_LOGW(TAG, "Unknown message type: %s", type->valuestring);
        }
    });

    protocol_->Start();
}

void Application::ShowActivationCode(const std::string& code, const std::string& message) {
    struct digit_sound {
        char digit;
        const std::string_view& sound;
    };
    static const std::array<digit_sound, 10> digit_sounds{
        {digit_sound{'0', Lang::Sounds::OGG_0}, digit_sound{'1', Lang::Sounds::OGG_1},
         digit_sound{'2', Lang::Sounds::OGG_2}, digit_sound{'3', Lang::Sounds::OGG_3},
         digit_sound{'4', Lang::Sounds::OGG_4}, digit_sound{'5', Lang::Sounds::OGG_5},
         digit_sound{'6', Lang::Sounds::OGG_6}, digit_sound{'7', Lang::Sounds::OGG_7},
         digit_sound{'8', Lang::Sounds::OGG_8}, digit_sound{'9', Lang::Sounds::OGG_9}}};

    // This sentence uses 9KB of SRAM, so we need to wait for it to finish
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    const auto instructions = code + "\n\nOpen the Xiaozhi console.\nAdd a device and enter this code.";
    Alert(Lang::Strings::ACTIVATION, instructions.c_str(), "link", Lang::Sounds::OGG_ACTIVATION);
#else
    Alert(Lang::Strings::ACTIVATION, message.c_str(), "link", Lang::Sounds::OGG_ACTIVATION);

#endif
    for (const auto& digit : code) {
        auto it = std::find_if(digit_sounds.begin(), digit_sounds.end(),
                               [digit](const digit_sound& ds) { return ds.digit == digit; });
        if (it != digit_sounds.end()) {
            audio_service_.PlaySound(it->sound);
        }
    }
}

void Application::Alert(const char* status, const char* message, const char* emotion,
                        const std::string_view& sound) {
    ESP_LOGW(TAG, "Alert [%s] %s", emotion, status);
    auto display = Board::GetInstance().GetDisplay();
    display->SetStatus(status);
    display->SetEmotion(emotion);
    display->SetChatMessage("system", message);
    if (!sound.empty()) {
        audio_service_.PlaySound(sound);
    }
}

void Application::DismissAlert() {
    last_error_message_.clear();
    if (GetDeviceState() == kDeviceStateIdle) {
        auto display = Board::GetInstance().GetDisplay();
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        display->SetConversationState(kDeviceStateIdle);
#else
        display->SetStatus(Lang::Strings::STANDBY);
        display->SetEmotion("neutral");
        display->SetChatMessage("system", "");
#endif
    }
}

void Application::ToggleChatState() { xEventGroupSetBits(event_group_, MAIN_EVENT_TOGGLE_CHAT); }

void Application::StartListening() { xEventGroupSetBits(event_group_, MAIN_EVENT_START_LISTENING); }

void Application::StopListening() { xEventGroupSetBits(event_group_, MAIN_EVENT_STOP_LISTENING); }

void Application::HandleToggleChatEvent() {
    auto state = GetDeviceState();

    if (state == kDeviceStateNotifying) {
        StopNotification();
        state = kDeviceStateIdle;
    }

    if (state == kDeviceStateActivating) {
#if !CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        SetDeviceState(kDeviceStateIdle);
#endif
        return;
    } else if (state == kDeviceStateWifiConfiguring) {
        audio_service_.EnableAudioTesting(true);
        SetDeviceState(kDeviceStateAudioTesting);
        return;
    } else if (state == kDeviceStateAudioTesting) {
        audio_service_.EnableAudioTesting(false);
        SetDeviceState(kDeviceStateWifiConfiguring);
        return;
    }

    if (!protocol_) {
        ESP_LOGE(TAG, "Protocol not initialized");
        return;
    }

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    if (state == kDeviceStateSpeaking || state == kDeviceStateListening) {
        EndAuraConversation();
        return;
    }
#endif
    if (state == kDeviceStateIdle) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        ResetAuraDisplayAction();
        aura::timer::OnWake();
#endif
        ListeningMode mode = GetDefaultListeningMode();
        if (!protocol_->IsAudioChannelOpened()) {
            SetDeviceState(kDeviceStateConnecting);
            // Schedule to let the state change be processed first (UI update)
            Schedule([this, mode]() { ContinueOpenAudioChannel(mode); });
            return;
        }
        SetListeningMode(mode);
    } else if (state == kDeviceStateSpeaking) {
        AbortSpeaking(kAbortReasonNone);
    } else if (state == kDeviceStateListening) {
        protocol_->CloseAudioChannel();
    }
}

void Application::ContinueOpenAudioChannel(ListeningMode mode) {
    // Check state again in case it was changed during scheduling
    if (GetDeviceState() != kDeviceStateConnecting) {
        return;
    }

    // Switch to performance mode before connecting to reduce latency
    auto& board = Board::GetInstance();
    board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);

    if (!protocol_->IsAudioChannelOpened()) {
        if (!protocol_->OpenAudioChannel()) {
            // Return to idle so the device is not stuck in the connecting
            // state (not every failure path reports a network error)
            SetDeviceState(kDeviceStateIdle);
            return;
        }
    }

    SetListeningMode(mode);
}

void Application::HandleStartListeningEvent() {
    auto state = GetDeviceState();

    if (state == kDeviceStateNotifying) {
        StopNotification();
        state = kDeviceStateIdle;
    }

    if (state == kDeviceStateActivating) {
#if !CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        SetDeviceState(kDeviceStateIdle);
#endif
        return;
    } else if (state == kDeviceStateWifiConfiguring) {
        audio_service_.EnableAudioTesting(true);
        SetDeviceState(kDeviceStateAudioTesting);
        return;
    }

    if (!protocol_) {
        ESP_LOGE(TAG, "Protocol not initialized");
        return;
    }

    if (state == kDeviceStateIdle) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        ResetAuraDisplayAction();
        aura::timer::OnWake();
#endif
        if (!protocol_->IsAudioChannelOpened()) {
            SetDeviceState(kDeviceStateConnecting);
            // Schedule to let the state change be processed first (UI update)
            Schedule([this]() { ContinueOpenAudioChannel(kListeningModeManualStop); });
            return;
        }
        SetListeningMode(kListeningModeManualStop);
    } else if (state == kDeviceStateSpeaking) {
        AbortSpeaking(kAbortReasonNone);
        SetListeningMode(kListeningModeManualStop);
    }
}

void Application::HandleStopListeningEvent() {
    auto state = GetDeviceState();

    if (state == kDeviceStateNotifying) {
        StopNotification();
    } else if (state == kDeviceStateAudioTesting) {
        audio_service_.EnableAudioTesting(false);
        SetDeviceState(kDeviceStateWifiConfiguring);
        return;
    } else if (state == kDeviceStateListening) {
        if (protocol_) {
            protocol_->SendStopListening();
        }
        SetDeviceState(kDeviceStateIdle);
    }
}

void Application::HandleWakeWordDetectedEvent() {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    music::Stop();
#endif
    if (!protocol_) {
        return;
    }

    auto state = GetDeviceState();
    auto wake_word = audio_service_.GetLastWakeWord();
    ESP_LOGI(TAG, "Wake word detected: %s (state: %d)", wake_word.c_str(), (int)state);
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    if (state == kDeviceStateIdle || state == kDeviceStateNotifying ||
        state == kDeviceStateListening || state == kDeviceStateSpeaking) {
        orb_wake_ms_ = esp_timer_get_time() / 1000;
        orb_transcript_ms_ = 0;
    }
#endif

    if (state == kDeviceStateIdle) {
        BeginWakeWordInvoke(wake_word);
    } else if (state == kDeviceStateNotifying) {
        StopNotification();
        BeginWakeWordInvoke(wake_word);
    } else if (state == kDeviceStateSpeaking || state == kDeviceStateListening) {
        AbortSpeaking(kAbortReasonWakeWordDetected);
        // Clear send queue to avoid sending residues to server
        while (audio_service_.PopPacketFromSendQueue())
            ;

        if (state == kDeviceStateListening) {
            protocol_->SendStartListening(GetDefaultListeningMode());
            audio_service_.ResetDecoder();
            audio_service_.PlaySound(Lang::Sounds::OGG_POPUP);
            // Re-enable wake word detection as it was stopped by the detection itself
            audio_service_.EnableWakeWordDetection(true);
        } else {
            // Play popup sound and start listening again
            play_popup_on_listening_ = true;
            SetListeningMode(GetDefaultListeningMode());
        }
    } else if (state == kDeviceStateActivating) {
#if !CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
        SetDeviceState(kDeviceStateIdle);
#endif
    }
}

void Application::BeginWakeWordInvoke(const std::string& wake_word) {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    aura::strip_probe::Cancel();
    ResetAuraDisplayAction();
    aura::timer::OnWake();
#endif
    // Must run in the main task with the device in idle state
#if CONFIG_SEND_WAKE_WORD_DATA
    audio_service_.EncodeWakeWord();
#endif

    // Always pass through the connecting state, even if the audio channel is
    // already opened. ContinueWakeWordInvoke() rejects any other state, so
    // skipping this transition would silently drop the wake word invocation.
    if (!SetDeviceState(kDeviceStateConnecting)) {
        // Wake word detection was stopped by the detection itself; restore it
        // so the device does not become unresponsive to wake words.
        audio_service_.EnableWakeWordDetection(true);
        return;
    }

    if (!protocol_->IsAudioChannelOpened()) {
        // Schedule to let the state change be processed first (UI update),
        // then continue with OpenAudioChannel which may block for ~1 second
        Schedule([this, wake_word]() { ContinueWakeWordInvoke(wake_word); });
        return;
    }
    // Channel already opened, continue directly
    ContinueWakeWordInvoke(wake_word);
}

void Application::ContinueWakeWordInvoke(const std::string& wake_word) {
    // Check state again in case it was changed during scheduling
    if (GetDeviceState() != kDeviceStateConnecting) {
        return;
    }

    // Switch to performance mode before connecting to reduce latency
    auto& board = Board::GetInstance();
    board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);

    if (!protocol_->IsAudioChannelOpened()) {
        if (!protocol_->OpenAudioChannel()) {
            // Return to idle so the device is not stuck in the connecting
            // state (not every failure path reports a network error), and
            // wake word detection is re-enabled by the idle state handler.
            SetDeviceState(kDeviceStateIdle);
            return;
        }
    }

    ESP_LOGI(TAG, "Wake conversation channel ready: %s", wake_word.c_str());
#if CONFIG_SEND_WAKE_WORD_DATA
    // Encode and send the wake word data to the server
    while (auto packet = audio_service_.PopWakeWordPacket()) {
        protocol_->SendAudio(std::move(packet));
    }
    // Set the chat state to wake word detected
    protocol_->SendWakeWordDetected(wake_word);
    SetListeningMode(GetDefaultListeningMode());
#else
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    if (voice::Acknowledge()) {
        aborted_ = false;
        local_ack_ = true;
        SetDeviceState(kDeviceStateSpeaking);
    } else {
        SetListeningMode(GetDefaultListeningMode());
    }
#else
    // Set flag to play popup sound after state changes to listening
    // (PlaySound here would be cleared by ResetDecoder in EnableVoiceProcessing)
    play_popup_on_listening_ = true;
    SetListeningMode(GetDefaultListeningMode());
#endif
#endif
}

void Application::HandleStateChangedEvent() {
    DeviceState new_state = state_machine_.GetState();
    clock_ticks_ = 0;
    // Any state change invalidates a pending deferred listening start;
    // the Listening case below re-arms it when needed.
    pending_listening_start_ = false;
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    orb_transcript_ms_ = 0;
#endif

    auto& board = Board::GetInstance();
    auto display = board.GetDisplay();
    auto led = board.GetLed();
    led->OnStateChanged();

    switch (new_state) {
        case kDeviceStateUnknown:
        case kDeviceStateIdle:
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            local_ack_ = false;
            finish_voice_turn_ = false;
            audio_service_.EnableVoiceProcessing(false);
            audio_service_.EnableWakeWordDetection(true);
            if (last_error_message_.empty())
                display->SetConversationState(kDeviceStateIdle);
#else
            // Keep a just-raised network error visible. SetDeviceState(idle)
            // queues STATE_CHANGED after Alert(), and the idle handler would
            // otherwise wipe the status, emotion, and chat message.
            if (last_error_message_.empty()) {
                display->SetStatus(Lang::Strings::STANDBY);
                display->ClearChatMessages();  // Clear messages first
                display->SetEmotion(
                    "neutral");  // Then set emotion (wechat mode checks child count)
            }
            audio_service_.EnableVoiceProcessing(false);
            audio_service_.EnableWakeWordDetection(true);
#endif
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            ESP_LOGI(TAG, "Standby entered; Hey Kira monitoring %s",
                     audio_service_.IsWakeWordRunning() ? "enabled" : "inactive");
#endif
            break;
        case kDeviceStateConnecting:
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            display->SetConversationState(kDeviceStateConnecting);
#else
            display->SetStatus(Lang::Strings::CONNECTING);
            display->SetEmotion("neutral");
            display->SetChatMessage("system", "");
#endif
            break;
        case kDeviceStateListening:
#if !CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            display->SetStatus(Lang::Strings::LISTENING);
            display->SetEmotion("neutral");
#endif

            // Make sure the audio processor is running
            if (play_popup_on_listening_ || !audio_service_.IsAudioProcessorRunning()) {
                // For auto mode, wait for the playback queue to drain before enabling
                // voice processing. This prevents audio truncation when STOP arrives
                // late due to network jitter. Instead of blocking the main loop here,
                // defer the start until MAIN_EVENT_PLAYBACK_DRAINED arrives.
                if (listening_mode_ == kListeningModeAutoStop && !audio_service_.IsPlaybackIdle()) {
                    pending_listening_start_ = true;
                } else {
                    StartListeningAudio();
                }
            } else {
                ConfigureWakeWordForListening();
            }
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            display->SetConversationState(kDeviceStateListening);
#endif
            break;
        case kDeviceStateSpeaking:
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
            if (local_ack_) {
                PlayAuraLocalReply();
                display->SetConversationState(kDeviceStateSpeaking);
                break;
            }
            display->SetConversationState(kDeviceStateSpeaking);
#else
            display->SetStatus(Lang::Strings::SPEAKING);
#endif

            if (listening_mode_ != kListeningModeRealtime) {
                audio_service_.EnableVoiceProcessing(false);
                // Only AFE wake word can be detected in speaking mode
                audio_service_.EnableWakeWordDetection(audio_service_.IsAfeWakeWord());
            }
            audio_service_.ResetDecoder();
            break;
        case kDeviceStateNotifying:
            display->SetStatus(Lang::Strings::SPEAKING);
            audio_service_.EnableVoiceProcessing(false);
            audio_service_.EnableWakeWordDetection(audio_service_.IsAfeWakeWord());
            break;
        case kDeviceStateWifiConfiguring:
            audio_service_.EnableVoiceProcessing(false);
            audio_service_.EnableWakeWordDetection(false);
            break;
        default:
            // Do nothing
            break;
    }
}

void Application::ShowStartupWakeWordHint() {
    // A coalesced activation/state event can queue another idle UI cleanup.
    // Wait for it before adding the hint, or ClearChatMessages() would erase it.
    if (!pending_startup_wake_word_hint_ ||
        (xEventGroupGetBits(event_group_) & MAIN_EVENT_STATE_CHANGED)) {
        return;
    }
    pending_startup_wake_word_hint_ = false;
    const auto state = GetDeviceState();
    const bool wake_word_running = audio_service_.IsWakeWordRunning();
    if (state != kDeviceStateIdle || !last_error_message_.empty() || !wake_word_running) {
        ESP_LOGI(TAG, "Startup wake word hint skipped (state=%d, wake word running=%d, error=%d)",
                 static_cast<int>(state), wake_word_running, !last_error_message_.empty());
        return;
    }

    const auto wake_words = audio_service_.GetWakeWords();
    std::string words;
    for (auto it = wake_words.begin(); it != wake_words.end(); ++it) {
        if (it->empty() || std::find(wake_words.begin(), it, *it) != it) {
            continue;
        }
        if (!words.empty()) {
            words += " / ";
        }
        words += *it;
    }
    if (words.empty()) {
        ESP_LOGW(TAG, "Startup wake word hint skipped: no available wake words");
        return;
    }
    std::string message = Lang::Strings::WAKE_WORD_HINT;
    const auto placeholder = message.find("%s");
    if (placeholder == std::string::npos) {
        ESP_LOGE(TAG, "Startup wake word hint skipped: invalid message template");
        return;
    }
    message.replace(placeholder, 2, words);
    if (startup_wake_word_hint_timer_ == nullptr) {
        esp_timer_create_args_t timer_args = {
            .callback =
                [](void* arg) {
                    auto app = static_cast<Application*>(arg);
                    xEventGroupSetBits(app->event_group_, MAIN_EVENT_STARTUP_HINT_TIMEOUT);
                },
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "startup_hint",
            .skip_unhandled_events = false,
        };
        ESP_ERROR_CHECK(esp_timer_create(&timer_args, &startup_wake_word_hint_timer_));
    }
    ESP_LOGI(TAG, "Startup wake word hint: %s", message.c_str());
    Board::GetInstance().GetDisplay()->SetChatMessage("assistant", message.c_str());
    startup_wake_word_hint_message_ = std::move(message);
    ESP_ERROR_CHECK(esp_timer_start_once(startup_wake_word_hint_timer_, 5000 * 1000));
}

void Application::HideStartupWakeWordHint() {
    if (startup_wake_word_hint_message_.empty()) {
        return;
    }
    // A conversation or alert may have replaced the hint while its timer was running.
    Board::GetInstance().GetDisplay()->RemoveChatMessage("assistant",
                                                         startup_wake_word_hint_message_.c_str());
    startup_wake_word_hint_message_.clear();
}

void Application::StartListeningAudio() {
    // Runs in the main loop, either directly from HandleStateChangedEvent or
    // deferred via MAIN_EVENT_PLAYBACK_DRAINED once the playback queue drains.
    if (GetDeviceState() != kDeviceStateListening) {
        return;
    }

    // Send the start listening command
    protocol_->SendStartListening(listening_mode_);
    audio_service_.EnableVoiceProcessing(true);
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    if (!audio_service_.IsAudioProcessorRunning()) {
        ESP_LOGE(TAG, "Conversation microphone could not start; returning to standby");
        EndAuraConversation();
        return;
    }
#endif

    ConfigureWakeWordForListening();

    // Play popup sound after ResetDecoder (in EnableVoiceProcessing) has been called
    if (play_popup_on_listening_) {
        play_popup_on_listening_ = false;
        audio_service_.PlaySound(Lang::Sounds::OGG_POPUP);
    }
}

void Application::ConfigureWakeWordForListening() {
#ifdef CONFIG_WAKE_WORD_DETECTION_IN_LISTENING
    // Enable wake word detection in listening mode (configured via Kconfig)
    audio_service_.EnableWakeWordDetection(audio_service_.IsAfeWakeWord());
#else
    // Disable wake word detection in listening mode
    audio_service_.EnableWakeWordDetection(false);
#endif
}

void Application::StartNotification(std::string audio_url, std::vector<NotifySubtitle> subtitles) {
    if (GetDeviceState() != kDeviceStateIdle || notify_player_.IsBusy()) {
        ESP_LOGW(TAG, "Ignoring notify message while device is busy");
        return;
    }

    auto& board = Board::GetInstance();
    board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
    audio_service_.EnableVoiceProcessing(false);
    audio_service_.EnableWakeWordDetection(audio_service_.IsAfeWakeWord());
    audio_service_.ReleaseWakeWordResources();
    while (audio_service_.PopPacketFromSendQueue()) {
        // Discard microphone audio left over from a previous conversation.
    }

    if (!SetDeviceState(kDeviceStateNotifying)) {
        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
        return;
    }

    audio_service_.ResetDecoder();
    uint32_t playback_id = ++notification_playback_id_;
    if (playback_id == 0) {
        playback_id = ++notification_playback_id_;
    }
    audio_service_.PlaySound(Lang::Sounds::OGG_POPUP);

    bool started = notify_player_.Start(
        std::move(audio_url), std::move(subtitles), playback_id,
        [this](uint32_t id, const std::string& text) {
            Schedule([this, id, text]() {
                if (GetDeviceState() == kDeviceStateNotifying && notification_playback_id_ == id) {
                    Board::GetInstance().GetDisplay()->SetChatMessage("assistant", text.c_str());
                }
            });
        },
        [this](uint32_t id, bool success) {
            Schedule([this, id, success]() { HandleNotificationFinished(id, success); });
        });

    if (!started) {
        ESP_LOGE(TAG, "Failed to start notification playback");
        StopNotification();
    }
}

void Application::StopNotification() {
    notify_player_.Stop();
    audio_service_.ResetDecoder();
    auto& board = Board::GetInstance();
    board.GetDisplay()->SetChatMessage("assistant", "");
    board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
    if (GetDeviceState() == kDeviceStateNotifying) {
        SetDeviceState(kDeviceStateIdle);
    }
}

void Application::HandleNotificationFinished(uint32_t playback_id, bool success) {
    if (GetDeviceState() != kDeviceStateNotifying || notification_playback_id_ != playback_id) {
        return;
    }
    ESP_LOGI(TAG, "Notification playback %lu %s", static_cast<unsigned long>(playback_id),
             success ? "completed" : "failed");
    StopNotification();
}

void Application::Schedule(std::function<void()>&& callback) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        main_tasks_.push_back(std::move(callback));
    }
    xEventGroupSetBits(event_group_, MAIN_EVENT_SCHEDULE);
}

void Application::AbortSpeaking(AbortReason reason) {
    ESP_LOGI(TAG, "Abort speaking");
    Board::GetInstance().GetDisplay()->CancelConversationText();
    aborted_ = true;
    if (protocol_) {
        protocol_->SendAbortSpeaking(reason);
    }
}

void Application::SetListeningMode(ListeningMode mode) {
    listening_mode_ = mode;
    SetDeviceState(kDeviceStateListening);
}

ListeningMode Application::GetDefaultListeningMode() const {
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    return kListeningModeAutoStop;
#endif
    return aec_mode_ == kAecOff ? kListeningModeAutoStop : kListeningModeRealtime;
}

void Application::Reboot() {
    ESP_LOGI(TAG, "Rebooting...");
    if (GetDeviceState() == kDeviceStateNotifying) {
        StopNotification();
    }
    // Disconnect the audio channel
    if (protocol_ && protocol_->IsAudioChannelOpened()) {
        protocol_->CloseAudioChannel();
    }
    protocol_.reset();
    audio_service_.Stop();

    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
}

bool Application::UpgradeFirmware(const std::string& url, const std::string& version) {
    auto& board = Board::GetInstance();
    auto display = board.GetDisplay();

    std::string upgrade_url = url;
    std::string version_info = version.empty() ? "(Manual upgrade)" : version;

    if (GetDeviceState() == kDeviceStateNotifying) {
        StopNotification();
    }

    // Close audio channel if it's open
    if (protocol_ && protocol_->IsAudioChannelOpened()) {
        ESP_LOGI(TAG, "Closing audio channel before firmware upgrade");
        protocol_->CloseAudioChannel();
    }
    ESP_LOGI(TAG, "Starting firmware upgrade");

    Alert(Lang::Strings::OTA_UPGRADE, Lang::Strings::UPGRADING, "download",
          Lang::Sounds::OGG_UPGRADE);
    vTaskDelay(pdMS_TO_TICKS(3000));

    SetDeviceState(kDeviceStateUpgrading);

    std::string message = std::string(Lang::Strings::NEW_VERSION) + version_info;
    display->SetChatMessage("system", message.c_str());

    board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
    audio_service_.Stop();
    vTaskDelay(pdMS_TO_TICKS(1000));

    bool upgrade_success = Ota::Upgrade(upgrade_url, [this, display](int progress, size_t speed) {
        char buffer[32];
        snprintf(buffer, sizeof(buffer), "%d%% %uKB/s", progress, speed / 1024);
        Schedule([display, message = std::string(buffer)]() {
            display->SetChatMessage("system", message.c_str());
        });
    });

    if (!upgrade_success) {
        // Upgrade failed, restart audio service and continue running
        ESP_LOGE(TAG,
                 "Firmware upgrade failed, restarting audio service and continuing operation...");
        audio_service_.Start();                              // Restart audio service
        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);  // Restore power save level
        Alert(Lang::Strings::ERROR, Lang::Strings::UPGRADE_FAILED, "cancel",
              Lang::Sounds::OGG_EXCLAMATION);
        vTaskDelay(pdMS_TO_TICKS(3000));
        return false;
    } else {
        // Upgrade success, reboot immediately
        ESP_LOGI(TAG, "Firmware upgrade successful, rebooting...");
        display->SetChatMessage("system", "Upgrade successful, rebooting...");
        vTaskDelay(pdMS_TO_TICKS(1000));  // Brief pause to show message
        Reboot();
        return true;
    }
}

void Application::WakeWordInvoke(const std::string& wake_word) {
    if (!protocol_) {
        return;
    }

    auto state = GetDeviceState();

    if (state == kDeviceStateIdle) {
        // May be called from outside the main task (e.g. board button
        // callbacks), so schedule the invocation instead of running it here
        Schedule([this, wake_word]() {
            if (GetDeviceState() == kDeviceStateIdle) {
                BeginWakeWordInvoke(wake_word);
            }
        });
    } else if (state == kDeviceStateNotifying) {
        Schedule([this, wake_word]() {
            if (GetDeviceState() == kDeviceStateNotifying) {
                StopNotification();
                BeginWakeWordInvoke(wake_word);
            }
        });
    } else if (state == kDeviceStateSpeaking) {
        Schedule([this]() { AbortSpeaking(kAbortReasonNone); });
    } else if (state == kDeviceStateListening) {
        Schedule([this]() {
            if (protocol_) {
                protocol_->CloseAudioChannel();
            }
        });
    }
}

bool Application::CanEnterSleepMode() {
    if (GetDeviceState() != kDeviceStateIdle) {
        return false;
    }

    if (protocol_ && protocol_->IsAudioChannelOpened()) {
        return false;
    }

    if (!audio_service_.IsIdle()) {
        return false;
    }

    // Now it is safe to enter sleep mode
    return true;
}

void Application::RegisterMcpBroadcastCallback(std::function<void(const std::string&)> callback) {
    mcp_broadcast_callback_ = std::move(callback);
}

void Application::SendMcpMessage(const std::string& payload) {
    // Always schedule to run in main task for thread safety
    Schedule([this, payload]() {
        if (protocol_) {
            protocol_->SendMcpMessage(payload);
        }
        if (mcp_broadcast_callback_) {
            mcp_broadcast_callback_(payload);
        }
    });
}

void Application::SetAecMode(AecMode mode) {
    aec_mode_ = mode;
    Schedule([this]() {
        auto& board = Board::GetInstance();
        auto display = board.GetDisplay();
        switch (aec_mode_) {
            case kAecOff:
                audio_service_.EnableDeviceAec(false);
                display->ShowNotification(Lang::Strings::RTC_MODE_OFF);
                break;
            case kAecOnServerSide:
                audio_service_.EnableDeviceAec(false);
                display->ShowNotification(Lang::Strings::RTC_MODE_ON);
                break;
            case kAecOnDeviceSide:
                audio_service_.EnableDeviceAec(true);
                display->ShowNotification(Lang::Strings::RTC_MODE_ON);
                break;
        }

        // If the AEC mode is changed, close the audio channel
        if (protocol_ && protocol_->IsAudioChannelOpened()) {
            protocol_->CloseAudioChannel();
        }
    });
}

void Application::PlaySound(const std::string_view& sound) { audio_service_.PlaySound(sound); }

#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
void Application::ResetAuraDisplayAction() {
    aura::saver::CancelPending();
    aura_display_action_ = voice::DisplayAction::None;
    aura_display_action_expires_ = 0;
}

bool Application::AuraDisplayActionAcknowledged(voice::DisplayAction action) const {
    return aura_display_action_ == action && esp_timer_get_time() < aura_display_action_expires_;
}

bool Application::HandleAuraDisplayTranscript(std::string_view text) {
    if (GetDeviceState() != kDeviceStateListening) return false;
    using Action = voice::DisplayAction;
    const auto intent = voice::MatchDisplayIntent(text, AuraDisplayActionAcknowledged(Action::Ask));
    bool applied = true;
    switch (intent.action) {
        case Action::None: return false;
        case Action::Saver:
        case Action::Calendar:
        case Action::Image:
        case Action::Home:
            if (auto error=aura::saver::Request(intent.action,true)) {
                Board::GetInstance().GetDisplay()->ShowNotification(error,3000);
                return false; // allow the server to request the precise MCP error
            }
            break;
        case Action::Timer: applied = aura::timer::Start(intent.seconds); break;
        case Action::Show: applied = aura::timer::Select(aura::timer::View::Timer); break;
        case Action::Pause: applied = aura::timer::Pause(); break;
        case Action::Resume: applied = aura::timer::Resume(); break;
        case Action::Cancel: applied = aura::timer::Cancel(); break;
        default: break;  // Local clarification or duration error.
    }
    ConfirmAuraDisplayAction(applied ? intent.action : Action::Unavailable);
    return true;
}

void Application::ShowAuraDisplayFromDashboard() {
    Schedule([this] {
        const auto state = GetDeviceState();
        if ((state == kDeviceStateListening || state == kDeviceStateSpeaking) && !local_ack_)
            EndAuraConversation();
    });
}

void Application::ConfirmAuraDisplayAction(voice::DisplayAction action) {
    const auto state = GetDeviceState();
    if (local_ack_ || (state != kDeviceStateListening && state != kDeviceStateSpeaking)) return;
    aura_display_action_ = action;
    aura_display_action_expires_ = esp_timer_get_time() + 10000000;
    local_ack_ = true;
    if (state == kDeviceStateSpeaking)
        AbortSpeaking(kAbortReasonNone);
    else if (protocol_)
        protocol_->SendStopListening();
    aborted_ = false;
    if (state == kDeviceStateSpeaking)
        PlayAuraLocalReply();
    else
        SetDeviceState(kDeviceStateSpeaking);
}

void Application::PlayAuraLocalReply() {
    extern const char wake[] asm("_binary_ack_ogg_start");
    extern const char wake_end[] asm("_binary_ack_ogg_end");
    extern const char timer[] asm("_binary_timer_started_ogg_start");
    extern const char timer_end[] asm("_binary_timer_started_ogg_end");
    extern const char saver[] asm("_binary_saver_open_ogg_start");
    extern const char saver_end[] asm("_binary_saver_open_ogg_end");
    const char *start = wake, *end = wake_end, *text = "Yes, I'm here.";
    if (aura_display_action_ == voice::DisplayAction::Timer) {
        start = timer; end = timer_end; text = "Timer started.";
    } else if (aura_display_action_ == voice::DisplayAction::Ask) {
        extern const char timer_ask[] asm("_binary_timer_ask_ogg_start");
        extern const char timer_ask_end[] asm("_binary_timer_ask_ogg_end");
        start = timer_ask; end = timer_ask_end; text = "How many minutes would you like?";
    } else if (aura_display_action_ == voice::DisplayAction::Invalid) {
        extern const char timer_invalid[] asm("_binary_timer_invalid_ogg_start");
        extern const char timer_invalid_end[] asm("_binary_timer_invalid_ogg_end");
        start = timer_invalid; end = timer_invalid_end; text = "Please choose a whole number of minutes, from one to sixty.";
    } else if (aura_display_action_ == voice::DisplayAction::Limit) {
        extern const char timer_limit[] asm("_binary_timer_limit_ogg_start");
        extern const char timer_limit_end[] asm("_binary_timer_limit_ogg_end");
        start = timer_limit; end = timer_limit_end; text = "Sorry, the maximum timer duration is one hour.";
    } else if (aura_display_action_ == voice::DisplayAction::Pause) {
        extern const char timer_pause[] asm("_binary_timer_pause_ogg_start");
        extern const char timer_pause_end[] asm("_binary_timer_pause_ogg_end");
        start = timer_pause; end = timer_pause_end; text = "Timer paused.";
    } else if (aura_display_action_ == voice::DisplayAction::Resume) {
        extern const char timer_resume[] asm("_binary_timer_resume_ogg_start");
        extern const char timer_resume_end[] asm("_binary_timer_resume_ogg_end");
        start = timer_resume; end = timer_resume_end; text = "Timer resumed.";
    } else if (aura_display_action_ == voice::DisplayAction::Cancel) {
        extern const char timer_cancel[] asm("_binary_timer_cancel_ogg_start");
        extern const char timer_cancel_end[] asm("_binary_timer_cancel_ogg_end");
        start = timer_cancel; end = timer_cancel_end; text = "Timer cancelled.";
    } else if (aura_display_action_ == voice::DisplayAction::Show) {
        extern const char timer_show[] asm("_binary_timer_show_ogg_start");
        extern const char timer_show_end[] asm("_binary_timer_show_ogg_end");
        start = timer_show; end = timer_show_end; text = "Here is your timer.";
    } else if (aura_display_action_ == voice::DisplayAction::Unavailable) {
        extern const char timer_none[] asm("_binary_timer_none_ogg_start");
        extern const char timer_none_end[] asm("_binary_timer_none_ogg_end");
        start = timer_none; end = timer_none_end; text = "There is no active timer.";
    } else if (voice::IsScreen(aura_display_action_) && aura_display_action_!=voice::DisplayAction::Home) {
        start = saver; end = saver_end; text = "Opening screen saver…";
    }
    audio_service_.EnableWakeWordDetection(false);
    audio_service_.EnableVoiceProcessing(false);
    audio_service_.ResetDecoder();
    Board::GetInstance().GetDisplay()->SetConversationText("assistant", text);
    PlaySound(std::string_view(start, end - start));
    finish_voice_turn_ = true;
}

void Application::ListenAfterMusic() {
    // Main loop only. Use the normal auto-stop session without a wake prompt
    // or the timer cancellation that accompanies a physical wake.
    if (music::active || GetDeviceState() != kDeviceStateIdle || !protocol_ ||
        !audio_service_.IsPlaybackIdle() || !audio_service_.SpeakerDrained()) return;
    ResetAuraDisplayAction();
    aura::timer::Select(aura::timer::View::Ai);
    play_popup_on_listening_ = false;
    if (!protocol_->IsAudioChannelOpened()) {
        if (!SetDeviceState(kDeviceStateConnecting)) return;
        ContinueOpenAudioChannel(GetDefaultListeningMode());
    } else {
        SetListeningMode(GetDefaultListeningMode());
    }
    // Same 30-second follow-up window as a request for missing timer details.
    if (GetDeviceState() == kDeviceStateListening)
        music_silence_until_ = esp_timer_get_time() + 30000000;
}

void Application::PollAuraReply() {
    if (music_silence_until_) {
        if (GetDeviceState() != kDeviceStateListening || IsVoiceDetected())
            music_silence_until_ = 0;
        else if (esp_timer_get_time() >= music_silence_until_) {
            music_silence_until_ = 0;
            EndAuraConversation();
            return;
        }
    }
    if (!finish_voice_turn_) return;
    if (GetDeviceState() != kDeviceStateSpeaking) {
        finish_voice_turn_ = false;
        return;
    }
    const bool action = local_ack_ && aura_display_action_ != voice::DisplayAction::None;
    const bool drained = audio_service_.IsPlaybackIdle() && audio_service_.SpeakerDrained();
    if (!drained) {
        if (!action || esp_timer_get_time() < aura_display_action_expires_) return;
        ESP_LOGW(TAG, "Display action confirmation did not drain; returning to standby");
    }
    finish_voice_turn_ = false;
    const bool local = local_ack_.exchange(false);
    if (action && aura_display_action_ == voice::DisplayAction::Ask) {
        aura_display_action_expires_ = esp_timer_get_time() + 30000000;
        SetListeningMode(GetDefaultListeningMode());
    } else if (action) {
        Board::GetInstance().GetDisplay()->FinishConversationText();
        if (voice::IsScreen(aura_display_action_)) aura::saver::Finish(drained);
        EndAuraConversation();
    } else if (local || !voice::SingleTurn()) {
        SetListeningMode(GetDefaultListeningMode());
    } else {
        EndAuraConversation();
    }
}

void Application::EndAuraConversation() {
    if (local_ack_) aura::saver::CancelPending();
    finish_voice_turn_ = false;
    local_ack_ = false;
    pending_listening_start_ = false;
    if (GetDeviceState() == kDeviceStateSpeaking && aura_display_action_ == voice::DisplayAction::None)
        AbortSpeaking(kAbortReasonNone);
    if (GetDeviceState() == kDeviceStateListening && protocol_) protocol_->SendStopListening();
    audio_service_.EnableVoiceProcessing(false);
    audio_service_.ResetDecoder();
    if (protocol_ && protocol_->IsAudioChannelOpened()) protocol_->CloseAudioChannel();
    SetDeviceState(kDeviceStateIdle);
}
void Application::PrepareMusic(bool interrupted){
    local_ack_ = false;
    finish_voice_turn_ = false;
    if(!interrupted && !music::active)return;
    auto s=GetDeviceState();
    if(s==kDeviceStateSpeaking)AbortSpeaking(kAbortReasonNone);
    if(s==kDeviceStateNotifying)StopNotification();
    if(s==kDeviceStateListening && protocol_)protocol_->SendStopListening();
    pending_listening_start_=false;
    Board::GetInstance().GetDisplay()->CancelConversationText();
    if(s!=kDeviceStateIdle)SetDeviceState(kDeviceStateIdle);
    else audio_service_.EnableWakeWordDetection(true);
}
bool Application::PrepareForWifiSettings() {
    const auto state = GetDeviceState();
    if (state == kDeviceStateStarting) return true;
    if (state == kDeviceStateActivating && !activation_task_handle_) {
        activation_retry_tick_ = 0;
        return true;
    }
    if (state != kDeviceStateIdle && state != kDeviceStateListening && state != kDeviceStateSpeaking &&
        state != kDeviceStateNotifying && state != kDeviceStateConnecting) return false;
    if (state == kDeviceStateNotifying) StopNotification();
    if (state == kDeviceStateSpeaking) AbortSpeaking(kAbortReasonNone);
    if (state == kDeviceStateListening && protocol_) protocol_->SendStopListening();
    pending_listening_start_ = false;
    Board::GetInstance().GetDisplay()->CancelConversationText();
    audio_service_.EnableVoiceProcessing(false);
    audio_service_.EnableWakeWordDetection(false);
    audio_service_.ResetDecoder();
    if (protocol_ && protocol_->IsAudioChannelOpened()) protocol_->CloseAudioChannel();
    protocol_.reset();
    if (GetDeviceState() != kDeviceStateIdle) SetDeviceState(kDeviceStateIdle);
    return true;
}
#endif

void Application::ResetProtocol() {
    Schedule([this]() {
        if (GetDeviceState() == kDeviceStateNotifying) {
            StopNotification();
        }
        // Close audio channel if opened
        if (protocol_ && protocol_->IsAudioChannelOpened()) {
            protocol_->CloseAudioChannel();
        }
        // Reset protocol
        protocol_.reset();
    });
}
