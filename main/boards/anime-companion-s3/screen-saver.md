# Project Aura Screen Saver

Open **Screen Saver** on Aura’s local dashboard. Pick Calendar Showcase, Upload Video, or Image Saver and save it as the default. **Open on Aura** saves the selection and shows it. GPIO18 cycles from the AI character to the chosen Screen Saver to Settings Mode. Turning off Screen Saver skips that step. Hey Kira brings back the selected AI character and starts listening.

Use **Fit** for padding or **Fill** to crop the edges, then adjust position, zoom, and rotation in the 2:3 preview. Video editing also lets you set the start and end times. Select up to 60 seconds and check the estimated size. **Apply and Save** uploads the browser-processed result. Video plays silently. The dashboard offers separate backups for the saved image and video.

## Media storage

The current partition table retains both OTA application slots. Firmware assets can occupy the first 6,422,528 bytes of the assets partition, up to but excluding address `0xF40000`. The last 786,432 bytes are reserved for user media.

| Content | Flash start | Payload limit |
| --- | --- | ---: |
| 320 × 480 image | `0xF40000` | 94,208 bytes |
| Silent JPEG frame sequence | `0xF58000` | 684,032 bytes |

Each slot commits a versioned header after validating the upload and reading the payload back for CRC verification. A network interruption before the flash write keeps the previous media. A power loss during flash replacement may invalidate that slot. In that case, Aura uses Calendar Showcase and the backup can be restored from the dashboard. Media size and dimensions are stored with the committed file. Screen Saver preferences remain in NVS.

On boot, the local dashboard worker checks saved media after the network startup call returns. Image and video become available once their checks complete. Aura can start Wi-Fi, activation and the character while those reads are in progress.

Screen Saver builds and in-device asset updates enforce the reserved boundary. A separate `generated_assets.bin` from this workflow, written at `0x920000` without erasing the chip, preserves media. Back up uploaded media before full-chip erases, repartitioning, or installing a firmware or asset image that predates this boundary. Flashing a merged image at `0x0` can replace OTA selection data. To preserve the current slot, flash `xiaozhi.bin` to the running OTA offset and `generated_assets.bin` to `0x920000`. The running slot is printed at startup.

## Video capacity and timing

Actual clip length depends on the JPEG frames produced by the browser. For a 60-second clip to fit, the average frame size needs to be approximately 3.7 KiB at 160 × 240 and 3 fps, 2.2 KiB at 240 × 360 and 5 fps, or 1.4 KiB at 320 × 480 and 8 fps. The editor stops encoding if the chosen settings exceed capacity. Reduce JPEG quality or frame rate, or shorten the selected clip.

The 10 MHz display link needs at least 369 ms to transmit one 320 × 480 RGB666 frame. Video displays the current frame as bandwidth permits. `AuraMedia` UART messages report completed display frames per second, last transfer time, and remaining heap at screen entry. Browser and host-rendered previews exercise the encoding and 320 × 480 RGB565 scaler. Use the physical board for display timing, free PSRAM, wake-word latency, and timer and music handoff checks.
