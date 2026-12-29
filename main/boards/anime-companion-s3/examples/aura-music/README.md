# GitHub music library

Upload authorized MP3s to a public repository. Enable music in the Settings hotspot, save `https://github.com/OWNER/REPO` and leave Settings to reconnect. AURA follows the default branch. To select a branch and optional folder use `https://github.com/OWNER/REPO/tree/release/My%20Music`. Encode slashes inside branch names as `%2F`. The folder filters the listing after the full recursive tree is fetched. Ask for the filename without its extension. Distinct filenames simplify voice selection. The MCP tools also accept a song ID.

The device checks the Git tree after connection and every 15 minutes when idle. Connection changes and failures are throttled. An incomplete tree, more than 256 MP3s, a response larger than 64 KiB or an oversized path leaves the previous RAM catalog intact. A restart requires a new listing. Only settings are persisted. The player reads duration from streaming frames and may refine estimates as playback proceeds.

The two included test recordings are original generated sine tones dedicated to the public domain under CC0. Studio tone is a 4-second 44.1 kHz CBR recording, and Evening test is an 8-second 48 kHz stereo VBR recording. They are repository examples and are excluded from the firmware image.

During music, press BOOT to stop, or use the wake word to interrupt and speak. The physical Settings button stops playback before switching networks. A wake word audible over the speaker depends on volume, room acoustics and microphone placement. Device music tools only access this configured library. Independent cloud-side services follow the backend policy.

The local portal uses visually masked text fields for replacement API keys. Previously stored keys are never filled back in. Browser extensions and password managers can override autofill hints.

### Playback resources

The compressed ring and decoder input share a single 130 KiB PSRAM allocation (128 KiB ring and 2 KiB scratch) and the player disc uses 86,528 bytes in PSRAM. Both are released when leaving playback. The decoder worker stack is 24 KiB on demand and the HTTPS producer uses 8 KiB. PCM is downmixed before private rate conversion and queued on the existing 24 kHz speaker task. The serial log reports the observed free-heap delta across MP3 decoder open. Espressif lists 28 KB of decoder heap for a 44.1 kHz stereo MP3 in its [2.5.0 benchmark](https://components.espressif.com/components/espressif/esp_audio_codec/versions/2.5.0/readme). Peak device usage also includes TLS, resampling, queue buffers and LVGL.

Network cancellation is cooperative with a four-second stream I/O timeout and a six-second catalog I/O timeout. A transient stream failure allows up to two retries. After bytes have been queued the server must return the exact remaining range with an unchanged strong ETag. BOOT releases speaker ownership immediately and queued PCM is discarded. An in-flight I2S write and DMA tail may still be audible briefly. A confirmed wake-word detection interrupts playback before normal voice handling resumes.
