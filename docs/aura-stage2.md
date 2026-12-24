# AURA V3 Stage 2 | Diagnostics and read-only inspection

Firmware scope is startup logging only. No V3 data access, restoration, rendering, cleanup or task exists. The first boot on Stage 2 does not require an inspection. The power-bank test and the later PC backup are independent. Keep the physically tested 805cf7de build for rollback.

## Power-bank verification

1. Use the application binary only with the existing 805cf7de layout. Check the active OTA slot first. The original merged install normally starts on ota_0 (0x20000), while ota_1 starts at 0x4A0000. Leave erase-all off. Do not write the merged image, partition table, NVS or assets. If the slot is unknown, use a supported application OTA update or establish the active slot before serial writing.
2. With stable power, repeat five cold starts and three normal software reboots. Check the selected character, saved preferences, Wi-Fi connection, activation, standby dot, Hey Kira, BOOT and GPIO18. Try Calendar, a timer, music, volume and the automatic listening handoff. Record any reset and the last visible step.
3. If a stable UART capture is available, look for AuraBoot reset name and code, running partition, entry, NVS, display, audio, Wi-Fi, activation and wake status. Stage names mark return from existing calls or receipt of events. They do not attest to acoustic performance. Internal numbers cover byte-addressable internal heap. The minimum is the sum of region low watermarks, which may occur at different times. Main task stack headroom, existing activation worker and LVGL watermarks are in bytes. Logging adds bounded work, no wait or retry. Keep the matching ELF for any panic.

## Later PC backup

Use Windows PowerShell and Python 3.10+ in the directory containing aura_flash_audit.py. The tool looks for Arduino esptool v5 in LOCALAPPDATA. Close serial monitors, use stable power, hold BOOT, tap RESET, then release BOOT. The tool requests no reset before or after commands. It does not run on device startup. Use the same physical board throughout. The standard esptool helper executes from RAM. No flash programming commands are used.

~~~powershell
$py = "$HOME/AppData/Local/Programs/Python/Python310/python.exe"
& $py .\aura_flash_audit.py ports
& $py .\aura_flash_audit.py backup --out .\AURA-read-01
Get-FileHash .\AURA-read-01\reserved.bin, .\AURA-read-01\second-read.bin -Algorithm SHA256
$report = Get-Content .\AURA-read-01\verified.json -Raw | ConvertFrom-Json
& $py .\aura_flash_audit.py inspect .\AURA-read-01\reserved.bin --sha256 $report.sha256
~~~

If detection is ambiguous use the known board port, for example add --port COM8 to backup. The candidate list is based on USB vendor IDs, not proof of board identity. Use --esptool with the full executable path if necessary. Each attempt needs a new output directory. Manually reset after the session.

The script requires an ESP32-S3, detected 16 MB flash and the exact Stage 1 partition table digest (first 0xC00 bytes at 0x8000). It saves that sector and reads the entire reserved region twice. Both 786432-byte files must agree byte for byte and by SHA-256. Keep both copies, SHA256SUMS.txt and verified.json privately. Store a second copy off the PC. Share only the JSON report initially. Offline inspect without --sha256 computes a hash but cannot verify provenance.

Exit 0 means all FF for a dump, or successful port enumeration. Exit 1 indicates an error. Exit 2 means occupied sectors were found, even if backup verification succeeded. Stop and preserve all data on occupancy or errors. No automated erase, migration or retry. Signatures in unknown bytes are hints, not proof. ASC1 and ASC2 metadata checks validate the historical envelope, length and CRC. JPEG marker checks do not decode images. Legacy deletion markers, partial writes, non-FF padding, unknown records and legacy clips all remain protected.

## Provisional physical layout

All addresses below are inclusive. The existing assets partition covers 0x920000 through 0xFFFFFF. Firmware content is limited to 0x620000 bytes, ending before 0xF40000. This is an internal boundary within assets. It is not a new partition.

| Use | First | Last | 4096-byte sectors |
|---|---|---|---:|
| A metadata | 0xF40000 | 0xF40FFF | 1 |
| A raw payload | 0xF41000 | 0xF8BFFF | 75 |
| B metadata | 0xF8C000 | 0xF8CFFF | 1 |
| B raw payload | 0xF8D000 | 0xFD7FFF | 75 |
| Untouched spare | 0xFD8000 | 0xFFFFFF | 40 |

Each payload is 307200 bytes, row-major 320 by 480 from the top left, RGB565 little-endian (red 00 F8). Each slot consumes 0x4C000 bytes. Relative to assets, metadata offsets are 0x620000 and 0x66C000. Total spare capacity is 163840 bytes.

The historic 96 KiB JPEG reservations at 0xF40000 and 0xF58000 both intersect proposed A. The older clip area from 0xF58000 through flash end intersects A, B and spare. Keeping both JPEG reservations intact outside the two new slots needs another 32768 bytes. Nothing here establishes the device is empty. Stop for owner review on any legacy or unknown data, even beyond the proposed slots. No partition changes or migration are authorized.

## Future commit protocol (design only)

- Use 4096-byte sectors on a verified unencrypted layout only. After startup and explicit user action, check storage identity, backup and occupancy. Before a replacement, validate both metadata sectors and both referenced payloads. Fail closed on I/O errors or ambiguous ownership. Lock out competing writers and pin readers until their transfers finish.
- Little-endian header at metadata offset 0. Bytes 0–3 are ASCII ARV3, 4–5 version 1, 6–7 header length 32, 8–9 width 320, 10–11 height 480, 12–15 payload size 307200, 16–23 nonzero unsigned generation, 24–27 payload CRC32, 28–31 header CRC32 over bytes 0–27. CRC32 is IEEE reflected 0xEDB88320, initial and final XOR 0xFFFFFFFF. At offset 32 write a separate 16-byte commit record last, consisting of ASCII DONE, the header CRC32 and the generation. Unused bytes remain FF.
- Never erase the highest valid generation. Start at generation 1 in a verified empty slot. Otherwise use the inactive slot with generation one greater than the highest valid generation. Refuse ties and counter exhaustion. Erase inactive metadata first, verify blank, then erase its payload sectors only. Check length and client checksum, stream bounded chunks, read back the whole payload and verify CRC. Write and reread the header. Program the commit record separately, then reread and validate the complete slot before acknowledging.
- Atomicity comes from validation and ordering, not an assumption that a 16-byte write is atomic. A torn marker, invalid header, CRC mismatch or absent payload cannot supersede the previous valid slot. After a reset, select the highest fully valid generation only upon explicit request. If neither is valid, show Calendar. Do not reclaim partially written or unidentified data automatically. No boot scan, pointer update in NVS or boot cleanup.

## Historical measurements

The archived 10 MHz builds for 2bc68b45 and 53b14987 each had 6384745 bytes of packed assets. Both merged images ended at exclusive address 15953001, below 0xF40000. The respective linked DIRAM totals were 151567 and 145011 bytes. These differences do not isolate image code or measure runtime fragmentation. The historical cold-start cause remains undetermined without matching crash evidence.

## Cold-start evidence

- [8981e05b](https://github.com/mrSAIking/xiaozhi-esp32/tree/8981e05b/main/boards/anime-companion-s3) queued storage restoration after network start in anime_companion.cc. The dashboard worker in aura_http.cc could run InitStorage during network activity. At idle it could also retire a verified legacy clip by erasing the 672 KiB tail beginning at 0xF58000. The code checked the legacy record before erase. There is no evidence that this device actually took that branch.
- [7f3650db](https://github.com/mrSAIking/xiaozhi-esp32/tree/7f3650db/main/boards/anime-companion-s3) gated restore on configuration mode or idle after standby. saver_store.cc could read headers and CRC-check valid records automatically, using a 768-byte stack chunk. Two 96 KiB slots protected replacement. saver_screen.cc allocated a 307,200-byte PSRAM output plus compressed image storage on demand, checked failures and used a 4 KiB decoder task. Decode was separate from startup validation.
- [2bc68b45](https://github.com/mrSAIking/xiaozhi-esp32/tree/2bc68b45/main/boards/anime-companion-s3) retained automatic deferred checks. It reused a display surface when offered, checked the largest block before fallback allocation, and mapped the JPEG for decoding. Sector-by-sector erases and bounded writes were upload operations. The 4 KiB decoder task and mapped input still needed resource headroom.
- [53b14987](https://github.com/mrSAIking/xiaozhi-esp32/tree/53b14987/main/boards/anime-companion-s3) instead accepted session-only raw pixels into a single 300 KiB PSRAM allocation on upload. Reader and writer flags guarded its lifetime. The pixels did not survive reset. A boot fault across all four versions cannot be attributed solely to restoring a saved JPEG.

The old persistent preference and boot storage paths need separate consideration. A saved style alone does not prove that an image was decoded during boot. Display transfers used completion waits, including a 500 ms bound. No matching cold-boot UART trace, core dump, stack watermarks, heap trace, watchdog report or supply measurement was available. Neither a timeout nor a bad DMA lifetime, cache fault, allocation failure, stack overflow or power dip is proven. Earlier [startup recovery](https://github.com/mrSAIking/xiaozhi-esp32/commit/70d418ce) covered independent activation and Wi-Fi failure paths.

## Espressif guidance used

[Reset and fatal errors](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/fatal-errors.html) covers cache-disabled intervals, watchdogs, brownouts and panic evidence. [Partition API](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/storage/partition.html) specifies partition-relative offsets, erase alignment and mapping behavior. [LCD API](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/lcd/index.html) requires retaining transfer buffers through completion. [Memory allocation](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/mem_alloc.html) explains DMA-capable allocations and largest contiguous blocks. An ordinary task using PSRAM outside flash operations does not alone demonstrate a cache violation.
