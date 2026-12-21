# Project Aura Screen Saver

Calendar Showcase is the startup default. Select **Custom Image** in Screen Saver, choose a PNG, JPEG or WebP, adjust the crop and press **Upload to Aura**. The browser flattens transparency against the chosen background and sends 320 × 480 top-to-bottom RGB565, little-endian, with a CRC32. The local HTTP server receives at most 1,024 bytes per call directly into a single 307,200-byte PSRAM allocation. There is no wallpaper decoder or extra task.

The wallpaper remains available during character, timer and music use until reboot. Replacement reuses the same allocation and discards the earlier image. Invalid dimensions or a busy reader reject the request before changes. If the transfer breaks or the CRC fails, the incomplete frame is released and Calendar is the fallback. GPIO18 and the Screen Saver voice command use the session choice. Hey Kira and BOOT can interrupt it.

The LVGL task borrows the immutable pixels until it unloads the screen and drops its image cache entry. Only the HTTP writer can wait for detachment. An unchanged wallpaper stays on screen without a periodic redraw. The character renderer keeps its own working frame so returning to a conversation needs no wallpaper copies or ownership transfer.

Use the AuraRGB logs for receive and first refresh timings, stack high-water marks and largest available blocks. Physical boots, power and audio behavior still need board testing.

## Existing preferences and storage

The firmware reads the existing Screen Saver enable switch. Calendar Showcase is the effective mode for every previous selection. Startup leaves the saved preference record and the old media region untouched. Saving the switch updates its enabled bit and preserves the remaining stored bits for rollback.

The partition table and firmware asset cap stay in place. Flash starting at 0xF40000 remains reserved. To update an existing board, write xiaozhi.bin to the active OTA slot and the matching generated_assets.bin to 0x920000 with sector-only erase. This preserves NVS, OTA selection and the old media region. The running slot is printed at startup. [Flashing an already configured N16R8](voice-control.md#flashing-an-already-configured-n16r8)
