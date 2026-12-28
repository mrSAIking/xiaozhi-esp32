# Project Aura

Xiaozhi 2.6.0 for ESP32-S3 N16R8, 16 MiB flash and 8 MiB octal PSRAM. Build the `anime-companion-s3` variant with ESP-IDF release/v6.1. The dedicated Anime Companion S3 Actions workflow builds the merged image on pushes to `anime-companion`.

| Peripheral | Connections |
| --- | --- |
| ILI9488, 320 × 480 portrait | CS 10, RESET 8, DC 9, MOSI 11, SCK 12, permanently powered backlight |
| INMP441, left slot | SCK 5, WS 4, SD 6 |
| MAX98357A | BCLK 15, LRC 16, DIN 17 |
| WS2812 and BOOT | GPIO48 and GPIO0 |

The write-only display uses RGB666 on the wire. `CONFIG_ANIME_SPI_MHZ` defaults to 10. `CONFIG_ANIME_LED_BRIGHTNESS` defaults to 12 out of 255. The BOOT button uses the breadboard firmware's provisioning and chat behavior.

Xiaozhi owns networking, activation, speech processing and protocols. The setup screen and avatar share one LVGL flush path. Each mode starts with one 320 × 480 RGB565 presentation buffer in PSRAM. The 10,240-byte LVGL strip is also in PSRAM. One 15,360-byte internal DMA strip is reused after its SPI completion interrupt. The immutable bases and patches are linked into the OTA application so an update replaces code and matching art together.

Double-click BOOT to switch between full and half body offline. During startup, provisioning or activation, a double-click shows the selection for five seconds before returning to the setup screen. A single click still performs the usual Xiaozhi action. The `self.avatar.set_mode` MCP tool accepts `{"mode":"half_body"}` or `{"mode":"full_body"}`. Both controls save the mode in NVS, and the device restores it on the next boot. A fresh installation starts in full-body mode.

Breathing defaults to 3 pixels over 3600 ms with a 42% inhale. Left and right arm periods default to 4000 and 4500 ms. Set either mode's arm amplitude independently. The head stays still. Eye and mouth patches update immediately in their manifest rectangles. Body motion samples the selected immutable artwork in short strips with one timestamp per sweep. The scheduler reserves body work even while the mouth changes. The serial console reports completed body poses and total RGB666 payload including overlays.

The board advertises `Project-Aura-XXXX` and uses that name for station DHCP. The Wi-Fi component appends the last two station MAC bytes to the supplied prefix. The provisioning portal identifies Project Aura in its OTA settings. Backend identity and provisioning credentials use the existing Xiaozhi flow.

The green dot indicates listening with voice processing enabled and no pending playback drain. The optional 42-pixel charcoal subtitle strip follows the persisted text-mode setting. STT questions stay on screen until TTS playback starts. The subtitle strip displays one measured phrase at a time. Accepted TTS packets carry a media position into the speaker task. The display uses decoded PCM progress with DMA compensation and 120 ms text fades. Sentence events have no word timestamps, so timing within a sentence is proportional to words, estimated at 370 ms per word until the next boundary arrives. Pending input is bounded to 32 sentences and 8192 UTF-8 bytes.

The physical WS2812 uses self.light.set. Rainbow is the boot default. Brightness percentages scale the configured channel limit, with 0 acting as off. Settings are volatile. The completion chime synthesizes five seconds in 240-sample blocks at 24 kHz.

Use the 10 MHz artifact first. The 20, 27 and 40 MHz artifacts use the same GPIO and rendering configuration and request different SPI clocks. Actual bus frequency depends on the peripheral divider. Check colors, noise, reset stability, audio and frame timing on each physical panel. The desktop previews use the same C++ mesh and sampler. Compile `scripts/anime_preview.cc` with a desktop C++17 compiler and the board include directory, then run `python scripts/anime_preview.py <executable> <output-directory>`.

The audio meter timestamps windows of resampled mono PCM immediately before the I2S write and estimates the presentation delay from the codec's DMA configuration. At 24 kHz, five 240-frame descriptors represent 50 ms. The display checks the meter on the manifest's 50 ms cadence. Expired windows return silence. A decoder reset invalidates readings from older packets.

Both OTA slots are 4.5 MiB. The remaining 6.875 MiB stores the usual Xiaozhi assets. CI decodes the compiled partition table, verifies flashed binaries byte-for-byte against the merged image, and reports slot headroom and linker size information.

On the wired unit, check portrait orientation and RGB primary colors at 10 MHz, provisioning and activation, microphone left-channel capture, wake-word response, server audio, interrupted speech, repeated MCP switches and LED brightness. Measure mouth-to-speaker timing and available internal heap under simultaneous playback and animation before testing a faster SPI clock.

## Startup diagnostics

`CONFIG_ANIME_PANEL_SELF_TEST` defaults to disabled. Enable it for the color test and silent provisioning comparison. In that diagnostic build, before LVGL, audio or Wi-Fi starts, the driver fills the entire panel red, green, blue, white and black, with a 700 ms hold on each color. The serial log records reset, panel configuration, each fill, the first LVGL flush and the start of Wi-Fi. A completed SPI transfer confirms the ESP32 sent the pixels. Check the panel itself for full-screen coverage and correct color order.

If the solid colors work but the UI fails, enable `CONFIG_ANIME_SETUP_UI_ONLY` in a diagnostic build. The original Xiaozhi setup UI still runs while the avatar framebuffer and timer are skipped. Capture the complete serial log for each pass. For a brownout at AP startup, measure the board supply at the ESP32-S3 during Wi-Fi transmission and check the backlight and speaker load. Brownout detection stays enabled.

Each firmware artifact includes `merged-binary.bin`, `xiaozhi.elf` and `xiaozhi.map`. Match the panic's ELF SHA-256 prefix against the ELF before using `xtensa-esp32s3-elf-addr2line -aipfC -e xiaozhi.elf` with the reported PCs.

For a provisioning audio comparison, boot into the setup AP with BOOT released and capture the log through prompt playback. On a second boot with the same image and power source, press and hold BOOT after the blue test screen appears. Release it when the serial console reports `Silent provisioning comparison selected`. Both boots render the same setup prompt. The comparison skips its Opus packets for that boot only. A crash before `Provisioning refresh complete` precedes submission of the prompt. If the assertion returns, capture the UART output through `ESP32 CORE DUMP END` and use the ELF packaged with that image.

## Local control

During provisioning, open http://192.168.4.1 on the temporary setup hotspot. GPIO18 opens Settings Mode. Only devices joined to the hotspot can access the dashboard. Exit Settings when done. Saved credentials and API keys are masked.

Enter an OpenWeather key, choose an optional country, and search for a city. Save offline if necessary. On a connected device, select a matching locality to resolve ambiguous names and store its coordinates internally. Home observations refresh after about 12 minutes. Current minimum and maximum temperatures refer to the observation. No daily forecast is requested.

Clock defaults are Asia/Kolkata, 12-hour display and automatic SNTP. Until SNTP confirms an update the control panel reports pending sync. Voice tools are `self.time.get_current` and `self.weather.get_current`.

The vendored 78/esp-wifi-connect 4.0.0 base is upstream revision 2b7f8926f3e357a5a52ad5cc95f39669710d63c7. Board-specific routes share the upstream provisioning server. There is no dashboard listener or mDNS registration in station mode. The original supplied Project Aura PNG was scaled proportionally and encoded for the embedded logo and 320 x 480 RGB565 boot screen.

For desktop visual verification, run `node scripts/preview_aura_portal.mjs` with the `BROWSER` environment variable pointing at Chromium or Edge. The preview server binds to loopback and uses fixture data. The Actions service tests exercise the production parser, cache and settings logic against simulated HTTPS, NVS and SNTP adapters.

## Appearance, volume and settings

Both portals offer **Appearance** and **Audio** settings. Select an original black or white character bank, body mode, subtitles and speaker volume. The device saves the selection. Both banks ship inside each OTA application and use one 307,200-byte active PSRAM framebuffer. Each bank contains 647,310 bytes including facial patches.

Connect one normally open switch between each input and GND. Confirm these pins are exposed and unused on your particular carrier. Internal pull-ups hold the inputs high. Firmware debounces both edges for 40 ms.

| Function | GPIO | Operation |
|---|---:|---|
| Volume up | 13 | +5 on press; hold 500 ms to repeat every 180 ms |
| Volume down | 14 | -5 on press; hold to repeat; release saves the level |
| Settings | 18 | Press once to enter the hotspot, press again to reconnect |
| BOOT | 0 | Existing single-click and double-click controls |

The settings screen displays the actual SSID and URL. Save a network before choosing **Save & Return to Aura**. If the connection times out, the device reopens the hotspot. The system-screen preview PNGs use example credentials and codes. Verify hotspot entry during speech, reconnection, retained mute, both backgrounds and animations on the panel.

## Live motion controls

Open **Animation** on the setup hotspot. Moving a slider previews the change on the device. **Save and Apply** stores the current settings in NVS. **Restore defaults** previews the factory settings and can be saved the same way. An unsaved preview lasts until reboot or another edit.

Breathing supports 2.0–8.0 seconds per cycle and defaults to 3.6 seconds. The hand control covers 2.0–10.0 seconds and shows the effective periods of both arms (4.0 and 4.5 seconds by default). Strength scales the board's safe displacement from zero to 100 percent. The renderer preserves phase on speed changes and eases disabled motion back to neutral.

Run `node scripts/preview_aura_portal.mjs` with Chromium or Edge to capture the dashboard at desktop and mobile sizes using mocked device responses. Set `BROWSER` to the browser executable if needed. The full-body and half-body GIFs show the default settings. Additional GIFs show each motion disabled, the two breathing speed extremes, and a speed change four seconds into playback.

## External service policy and verification

The setup hotspot stops the normal station before starting provisioning. Its network scan and credential checks do not provide a persistent internet route for applications. Save OpenWeather settings in the hotspot. City lookup and live weather use the device’s station connection, independently of the address you opened in the browser. A station connection establishes local reachability. Only a successful provider response verifies a provider credential.

| Device tool | Source and availability |
| --- | --- |
| `self.weather.get_current` | OpenWeather direct geocoding and current observations by coordinates. A city lookup can use a newly entered key before Save. The worker fetches on connection, keeps a validated observation for up to 12 minutes and retries failed refreshes after 90 seconds. Station loss or changed configuration invalidates the observation. |
| `self.tavily.web_search` | Tavily Search with the locally saved Bearer key. Aura validates saved credentials through Tavily’s Usage endpoint after Wi-Fi connects. Validation leaves search credits untouched. Disabling or clearing search removes the local tool and its request-time authorization. |
| `self.time.get_current` | The device clock reports its synchronization state. The clock uses IANA 2026c POSIX rules and explicit upcoming transitions for zones with irregular calendars. No wall-clock value is returned before an SNTP update. |
| Music | GitHub MP3 library, disabled by default. The four local music tools use MP3 filenames discovered from the configured public repository on main. Conversation and synthesized audio still use Xiaozhi. See the [library setup guide](examples/aura-music/README.md). |

Tavily and OpenWeather keep API keys in the existing NVS records. **Replace key** opens an empty editor. The eye button reveals only the current draft. **Clear key** asks for confirmation and removes the key when settings are saved. Advanced contains display preferences and, in Settings Mode, OTA and Sleep Mode.

The local dashboard reports its API connection separately from home Wi-Fi. The Music page saves a GitHub repository URL. Discovery runs automatically after returning to home Wi-Fi. Ask Aura to play music using voice. Save & Return saves pending Device Settings and Display Preferences before leaving Settings Mode.

### Xiaozhi cloud control

The device answers MCP discovery and tool calls. Its catalog describes device tools. Modern catalog replies advertise a private 60-second TTL. Configuration changes update the local catalog immediately and the request handler checks the current configuration even for an already discovered tool. Client refresh timing depends on the backend.

The published protocol documents no device field for a cloud tool allowlist, service priority or disabling independent server fallback. No verified xiaozhi.me console procedure for enforcing these per-device restrictions was found. Agent instructions alone cannot establish an execution policy. A deployment that requires an enforceable allowlist needs an operator-controlled backend or a hosted service that guarantees that policy. Restrict the server's tool dispatcher to the intended device tools and disable independent weather, search and music integrations there.

See the [official MCP protocol](https://github.com/78/xiaozhi-esp32/blob/main/docs/mcp-protocol.md), [Tavily Search](https://docs.tavily.com/documentation/api-reference/endpoint/search), [OpenWeather geocoding](https://openweathermap.org/api/geocoding-api) and [current weather API](https://openweathermap.org/current).


## Auron and saved character selection

The Appearance page offers Aura, Auron and Aura Orb. Aura is the default. Existing selections for Aura and Orb retain their NVS values. A saved selection for the retired character is shown as Aura. Auron uses a separate motion record, so live changes to his breathing, hair and arms leave Aura’s preferences intact.

Auron’s original artwork is stored in `character/auron/original.png`. The asset authoring script builds independent eye and mouth patches for both viewing sizes and both backgrounds. The renderer reuses the premultiplied foreground sampler and publishes the completed body pose with the current facial patches intact. GitHub Actions generates host animations driven by scripted RMS and verifies Auron’s banks inside `generated_assets.bin`.

Update `xiaozhi.bin` and the matching `generated_assets.bin` together. Use sector-only writes to the current OTA slot and the assets partition to preserve NVS.

### Voice timer and display tools

The existing Xiaozhi MCP `tools/list` exchange advertises the timer and display commands.
The server AI converts natural-language durations to whole seconds and calls the device tools
`self.timer.start`, `self.timer.cancel`, `self.timer.get_status` and `self.display.set_mode`.
The display tool accepts `ai`, `calendar` and `timer`. Timer Mode requires an active countdown
or an undismissed completion. Calendar must be enabled. Reconnect Xiaozhi after flashing so it
discovers the new tools. The device is the source of truth for time remaining.

The countdown uses the ESP32's monotonic clock and continues without Wi-Fi. The local chime
waits for standby and an idle speaker when music or conversation is active. BOOT dismisses
the completion alarm, as does Hey Kira. An active
countdown resets on reboot.
