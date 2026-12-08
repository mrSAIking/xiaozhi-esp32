# Project Aura Screen Saver

Open **Screen Saver** on Aura’s local dashboard. Save Calendar Showcase or Custom Image as the default. **Open on Aura** saves the selection and opens it. GPIO18 cycles through the AI character, the selected Screen Saver and Settings Mode. Turning off Screen Saver skips that step. Hey Kira brings back the selected AI character and starts listening.

Use **Fit** for padding or **Fill** to crop the edges, then adjust position, zoom and rotation in the 2:3 preview. **Apply and Save** exports a 320 × 480 JPEG in your browser and uploads it to Aura. You can download the saved image backup and restore it later.

## Media and settings migration

The partition table retains both OTA slots. Firmware assets end before address 0xF40000. The image slot starts at 0xF40000 and supports up to 94,208 bytes. Existing wallpapers and image backups use the same format. The previous video preference opens Calendar Showcase. The master switch and JPEG quality carry over. The next preferences save writes the migrated format.

The existing dashboard worker checks the saved image after network startup. It publishes the valid image and waits for standby before inspecting the former video-only region at 0xF58000. It erases that region only when the old committed clip header, dimensions, timing fields and checksum confirm its contents. Unfamiliar or damaged records stay intact. The firmware asset limit stays at 0xF40000.

An interrupted upload before flash writing keeps the previous image. Power loss during replacement can invalidate the image slot. In that case, Aura shows Calendar Showcase and the dashboard can restore an image backup.

## Flashing

Write xiaozhi.bin to the active OTA slot and the matching generated_assets.bin to 0x920000 using sector-only erase. This preserves NVS, OTA selection and the wallpaper. The running slot is printed at startup. See [Flashing an already configured N16R8](voice-control.md#flashing-an-already-configured-n16r8).
