# Project Aura voice control

After Wi-Fi and activation, the existing AFE runs Espressif’s English WakeNet9 model locally in standby. The asset builder takes wn9_heykira_tts3 from the pinned ESP-SR component. The cloud build checks the model name, model count and all payload bytes against that component. Leave the optional WakeNet threshold blank to use the model default. Overrides call ESP-SR’s set_wakenet_threshold on the AFE fetch task; restoring defaults calls reset_wakenet_threshold. The Wi-Fi setup code applies only during temporary provisioning.

Say **Hey Kira** to start a conversation. By default Aura plays the local acknowledgement and waits for speaker drain before capturing the question. Subsequent turns reuse the session. An exact farewell or BOOT single-click ends it. Music uses the same wake detector with the existing software playback reference. BOOT also stops music directly.

## Board acceptance

1. Start with 10 MHz. Check UART for the WakeNet model and phrase, AFE initialization, local monitoring and microphone RMS/peak. Record internal free heap, largest internal block and free PSRAM after initialization. The left-aligned 32-bit I²S receive slot carries signed 24-bit microphone data. The board takes the high 16 bits; the former shift by 12 added approximately 24 dB before saturation.
2. Leave Aura in standby, verify the character animates and the green capture indicator stays off. Try Hey Kira ten times at normal speaking distance. Check one acknowledgement, lip-sync, a two-question conversation, then goodbye. Repeat with BOOT and after reconnecting Wi-Fi.
3. Try music interruption at 25%, 50% and 75% volume, including during buffering. Record misses and false wakes. BOOT is the physical stop. Test double-click mode switching separately.
4. Open the home website directly by IP and mDNS. Enter temporary Settings mode, use the displayed code on its open AP, exit and verify the AP shuts down and standby resumes.

## Flashing an already configured N16R8

For an existing board with the same partition table, note the running OTA slot in the boot log. In a serial flasher using ESP32-S3, write xiaozhi.bin to that slot (ota_0 at 0x20000 or ota_1 at 0x4A0000) and the matching generated_assets.bin to 0x920000 in one session. Use sector-only erase. Leave NVS at 0x9000 and otadata at 0xD000 intact. The merged image at 0x0 is for a fresh installation. App and assets must come from the same SPI variant archive.
