# Project AURA installation and release checks

This guide covers `anime-companion-s3` on `aura-living-avatar`. Keep the last working archive and its commit ID. Use a stable supply during programming and testing.

## Hardware

Use an ESP32-S3 N16R8 with 16 MiB flash, 8 MiB octal PSRAM and a 320 × 480 portrait ILI9488. Provide a common ground. Check module supply and logic ratings before connecting power.

| Device | GPIO |
| --- | --- |
| ILI9488 SPI at 10 MHz | CS 10, reset 8, DC 9, MOSI 11, SCK 12. Backlight permanently powered. No MISO or touch. |
| INMP441 left channel | SCK 5, WS 4, SD 6 |
| MAX98357A | BCLK 15, LRC 16, DIN 17 |
| WS2812 | 48 |
| BOOT, volume up, volume down, mode | 0, 13, 14, 18. Momentary switches to ground. |

## Build and flash

1. In GitHub Actions choose **Anime Companion S3** on `aura-living-avatar`. Leave higher SPI builds unchecked. The [workflow](../.github/workflows/anime-companion-build.yml) installs host checks, sources ESP-IDF release/v6.1, builds the board and verifies the merged image. Record the IDF revision from each log because the container tag can move. Keep ESP-SR 2.4.7 and the matching Hey Kira model. For a fork, run the workflow on the same named branch and allow checkout and artifact upload.
2. Download the 10 MHz ZIP for the intended commit. Extract it and check `sha256sum -c sha256sums.txt` or use PowerShell `Get-FileHash .\xiaozhi.bin -Algorithm SHA256` and compare each file you use. Retain the ELF and map for diagnostics.
3. In a Chromium browser open ESPConnect, close other serial tools, select the S3 port and enter download mode if necessary (hold BOOT, tap reset, release BOOT). Confirm the device and 16 MiB capacity. Disable full erase.
4. **Blank device only** — program the matching merged binary at 0x0. This can overwrite credentials and boot selection on an existing device.
5. **Upgrade** — confirm the running partition from the boot log or a read-only OTA inspection. Back up user data first. For this exact partition table, write `xiaozhi.bin` at 0x20000 for ota_0 or 0x4A0000 for ota_1. Each slot holds 0x480000 bytes. Stop if the active slot or layout is uncertain. If the installed packed assets match, leave them alone. If different, use the matching `generated_assets.bin` at 0x920000 only after verifying its sector-rounded size is at most 0x620000. Never pad the file to the partition size. Leave 0xF40000–0xFFFFFF, bootloader, partition table, NVS and OTA metadata untouched. A direct slot write bypasses OTA rollback protection.
6. Verify the write, disconnect, boot with BOOT released and check the startup log. To revert use the saved application and matching assets with the same checks.

## Setup and operation

Join the temporary SSID shown on the TFT. Stay connected even if the phone reports no internet. Open [the Settings hotspot](http://192.168.4.1/), save the home 2.4 GHz credentials and exit Settings. The hotspot intentionally goes away. Follow the device prompts to bind the unit using the Xiaozhi verification code when requested. Keep codes private. Use the supported Xiaozhi service or a compatible activation/OTA backend in Advanced settings. Use a trusted HTTPS endpoint and check its provisioning, MQTT/WebSocket and MCP compatibility before changing it.

Use GPIO18 to reach Settings again. The dashboard runs only on the temporary hotspot. The local network is open and uses HTTP. Anyone nearby who joins may change settings. Configure it privately, disconnect promptly and never forward its port. Treat NVS, serial logs, crash dumps and backups as sensitive. The application masks keys and does not prefill old values. Do not put keys in URLs or source files.

- **Appearance and animation** — choose Aura, Auron or Orb, body mode and subtitles. Save motion changes to persist them. BOOT double-click changes body mode. A single press or Hey Kira starts conversation in standby. Check the purple standby and green listening dots.
- **Services** — enter your own Tavily Search key and OpenWeather current-weather/geocoding key only for enabled services. Configure city, country and time zone. Validate after the station reconnects. Replace invalid credentials with keys for the selected provider. Missing credentials should leave only those services unavailable.
- **Music** — [configure a public GitHub repository](../main/boards/anime-companion-s3/examples/aura-music/README.md). No manifest, artist field or token is needed. Add your own licensed MP3 files and ask for a song by title. Streaming uses raw GitHub HTTPS while discovery uses the [Git Trees API](https://docs.github.com/en/rest/git/trees). Private repositories and redirects are unsupported. New installations have no personal library preset.
- **Screen Saver** — choose Calendar or use the [offline converter and format guide](aura-media.md). Load the HTML locally in Chrome, frame a still or trim a GIF and export a 320 × 480 BIN. Static RGB565 is 307,200 bytes. AUM1 animations must fit the same slot. Select the BIN in Custom Image, wait for automatic verification, then exit Settings. Keep originals. Deletion clears both slots. Normal startup does no wallpaper processing.
- **Timer and lighting** — request 1–60 whole minutes or ask to change the RGB light. A timer ends with a five-second local alarm and returns to the character. Timers and light changes are volatile.

## Troubleshooting and release gate

- **Offline in Settings** is expected. Exit, check station association, DNS, time sync and certificate trust before diagnosing TLS. Keep verification enabled. A renamed repository needs its canonical URL. A repository with no commits needs an initial commit. A complete listing with no MP3s is a valid empty catalog. Keep the entire tree below 64 KiB and the selection within 256 tracks. A large folder filter cannot shrink the API response. A failed refresh retains the current library in RAM. Rate limits defer refresh. Restarting needs a new listing.
- **Playback stops** — check that the file is a normal playable MP3 and not a Git LFS pointer. An interrupted stream needs a matching validator, length and byte range to resume safely. Otherwise ask again after connectivity returns. Variable-rate duration may be estimated until the stream finishes.
- **Boot failure** — record the reset reason, last startup stage, free and largest internal block, PSRAM and matching ELF hash. Distinguish brownout, watchdog and panic evidence. Never erase flash to diagnose a boot failure.
- **Before distribution** test both a blank spare board and an upgrade with saved settings. Repeat cold boots, activation, Wi-Fi loss, repository edits, interrupted playback and uploads. Exercise both controls, all characters, subtitles, alarm, calendar, GIF, static image and voice handoff. Compare heap minima and stack headroom across repeated cycles. Host adapters cannot certify microphone recognition, speaker quality, panel timing or electrical stability.
- **Rights and privacy** — keep the [upstream license](../LICENSE), component notices, [Inter font terms](../character/music/OFL.txt) and [Unicode notice](unicode-license.txt). The bundled example tone recordings are dedicated to CC0 as documented in the music guide. Inventory original artwork, logos, fonts, prompts, model and codec redistribution terms separately. Obtain permission for anything outside the applicable license. Review history, archives and logs for credentials and personal data before making a fork public. A code license alone does not grant rights to all media.
