# Project Aura Screen Saver

Open **Screen Saver** on Aura’s local dashboard. Save Calendar Showcase or Custom Image as the default. **Open on Aura** saves the selection and opens it. GPIO18 cycles through the AI character, the selected Screen Saver and Settings Mode. Turning off Screen Saver skips that step. Hey Kira brings back the selected AI character and starts listening.

Use **Fit** for padding or **Fill** to crop the edges, then adjust position, zoom and rotation in the 2:3 preview. **Apply and Save** exports a 320 × 480 JPEG in your browser and uploads it to Aura. You can download the saved image backup and restore it later.

## Media and settings migration

The partition table retains both OTA slots. Firmware assets end before address 0xF40000. Saved image backups retain their existing format and 94,208-byte size limit. The previous video preference opens Calendar Showcase. The master switch and JPEG quality carry over. The next preferences save writes the migrated format.

The dashboard worker verifies the wallpaper after provisioning becomes available or AI activation and standby wake-word setup finish. This check only reads flash. The JPEG is decoded on demand when the wallpaper is opened. Aura falls back to Calendar Showcase if it cannot allocate or decode the wallpaper.

The original slot starts at 0xF40000 and remains readable. A second slot starts at 0xF58000, in space previously reserved for video. An explicit upload or deletion may reuse this space, with one sector erased at a time. Aura verifies the new payload and writes the commit record last. A missing or damaged commit leaves the preceding image available after reboot. Deletion commits an empty record so the previous image does not reappear after reboot. The dashboard reads and verifies backup images before sending them. Use the backup download before rolling back to firmware that predates the two-slot journal.

UART messages tagged AuraMedia report upload, verification, decode and initial screen refresh times. They include heap headroom and task stack high-water marks. The first refresh measurement includes queueing and transfer time.

## Memory and recovery

The browser crops and compresses to 320 � 480 and sends a CRC32. Uploads use a 768-byte internal stack buffer, a 20-second receive deadline and a single writer. The commit follows readback validation of the inactive slot. A failed or interrupted upload leaves the selected slot unchanged. After updating firmware, reload the dashboard before uploading.

Only explicit image entry schedules decoding. A temporary read-only flash mapping supplies the compressed JPEG. The reader lock protects its lifetime and is never held during HTTP receives. After detaching the character screen and dropping its LVGL cache entry, the display hands its aligned 307,200-byte RGB565 frame to the one-shot decode worker. When no frame is available the worker checks contiguous PSRAM and attempts one allocation. It releases the mapping after verification and decode. On cancellation the character renderer defers allocation until the worker exits. The worker never calls LVGL.

Block output alone cannot supply later LVGL redraws. Keeping the existing frame permits partial redraws and avoids a second panel owner. An unchanged image causes no periodic decoding or invalidation. Hardware measurements are still required for JPEG workspace, allocator overhead, stack margin, concurrent Wi-Fi and audio load, and wake latency.

## Flashing

Write xiaozhi.bin to the active OTA slot and the matching generated_assets.bin to 0x920000 using sector-only erase. This preserves NVS, OTA selection and the wallpaper. The running slot is printed at startup. See [Flashing an already configured N16R8](voice-control.md#flashing-an-already-configured-n16r8).
