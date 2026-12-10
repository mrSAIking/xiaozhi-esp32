# Project AURA Hey Aura investigation

The original model is structurally valid and runs in software. Every tested threshold produced false activations on synthetic negatives, including ordinary commands. The reason the previous ESP32 failed to recognize the owner's voice remains unconfirmed. There is no captured device trace with that exact model's arena, PCM, inference and conversation-event counters.

## Earlier firmware

| Revision | Evidence |
| --- | --- |
| `4b4f4866`, `4ce2b661` | ESP-SR MultiNet6 English registered `HEY AURA` as an offline command. The supplied boot log reports the grammar, AFE, and microphone channel starting, then has no scored detection or conversation event. That engine never loaded the supplied TFLite model. |
| `95a9673d` | Embedded the original FlatBuffer, added a 13-operator TFLite Micro interpreter, and ran the frontend and detector on the AFE fetch path. Collected readiness, rolling confidence, and microphone stats in the diagnostic UI. |
| `e87198dc` | Moved inference into one PSRAM-backed worker. It consumed mono AFE output in blocks of up to 512 samples through a four-entry queue. Initialization dropped queued audio and generation changes prevented splicing after queue overflow. The worker reported counts, peaks, inference latency, and arena usage. A generation-matched detection called the existing wake-word callback and passed “Hey Aura” into the normal conversation event chain. GitHub Actions proved the exact model was embedded and the binary linked. The retained logs contain no in-device initialization, scores, or callback evidence for this build. |
| `584a78cb` | Returned to Hey Kira and fixed the INMP441 PCM conversion from a right shift of 12 with saturation to a right shift of 16. The old code added 24 dB of digital gain and could clip loud samples. This was a real input-path defect while the experimental model was present. Its effect on a particular utterance has no retained PCM trace. |
| `7f3650db` | Stable Hey Kira firmware used as the reference for the new diagnostics branch. |

The old TFLite path also recreated the interpreter on stream resets. Repeated queue overruns or long arena initialization could therefore have starved the model of continuous input. That is a testable risk, alongside wrong levels, runtime tensor allocation, kernel errors, and a missed application handoff. The old source alone cannot distinguish them. The cloud replay separately confirmed that replacing the hardware path alone would leave false activations on the test phrases.

## Original model

- The supplied file matches the historical firmware artifact byte for byte. It is 62,688 bytes with SHA-256 `0455a8fc00babe8555a7918b4052278d52fc9e0a87cddca7267f02262ab02b45`.
- Schema version 3. The main graph has 55 ops and 94 tensors. The 12-op initialization graph creates six persistent streaming resources used by the main graph. Model topology uses a strided convolution with streaming buffers, mixed depthwise convolutions, and a sigmoid output. The metadata describes a 1,800 ms training clip, 10,000 training steps, batch size 128, negative class weight 20, two pronunciations, and 20 configured voices. The files do not establish the effective training corpus or run quality.
- INT8 `[1, 3, 40]` input with scale `0.1019607857` and zero point `-128`. UINT8 `[1, 1]` output with scale `1/256` and zero point `0`. Probability is the output byte divided by 256.
- The reference frontend takes 16 kHz mono PCM16 and emits 40 bins every 10 ms from 30 ms overlapping windows. It uses the audio microfrontend filterbank, noise reduction, PCAN gain control, and log scaling. The host uses the same configuration with pymicro-features 2.0.2, restoring the fixed-point bins and applying the historical ESPHome quantizer. The supplied metadata does not identify the exact training dependency commits. Plan a bitwise PCM-to-feature comparison against the selected firmware component before committing an on-device port.
- One inference consumes three new feature slices every 30 ms. Streaming state must survive across consecutive samples and reset after a stream interruption. The notebook checks reset reproducibility and applies the historical three-inference score mean and 1.5-second cooldown.
- The required built-ins and versions are `CALL_ONCE 1`, `VAR_HANDLE 1`, `RESHAPE 1`, `READ_VARIABLE 1`, `CONCATENATION 2`, `STRIDED_SLICE 2`, `ASSIGN_VARIABLE 1`, `CONV_2D 3`, `DEPTHWISE_CONV_2D 3`, `SPLIT_V 2`, `FULLY_CONNECTED 4`, `LOGISTIC 2`, and `QUANTIZE 1`. CPU allocation and inference exercised the graph. The previous TFLM link verified compile-time availability of the resolver methods. Actual ESP32-S3 operator execution and arena usage still need target measurements. The old code started from a 256 KiB PSRAM probe, then tried smaller arena capacities. That figure is a probe cap and cannot be used as the model's arena requirement.

## Source review and compatibility

| Project | Use |
| --- | --- |
| temm1e-labs/xiaozhi-tflite, Apache-2.0 | Useful frontend and resource-variable reference. It documents a legacy XiaoZhi `WakeWord` interface and a v5.3 Docker build. The README marks the on-device path as awaiting verification. Project AURA already has a newer single-owner AudioEngine. Reuse concepts with targeted tests. [Implementation and status](https://github.com/temm1e-labs/xiaozhi-tflite#status) |
| microWakeWord, Apache-2.0 | Defines the training pipeline, MixedNet, overlapping feature extractor, and streaming quantization. The optional notebook pins the upstream trainer. [Training and detection protocol](https://github.com/kahrendt/microWakeWord) |
| ESPHome model bank, Apache-2.0 | Compatibility reference for model manifests, feature stride, smoothing, and per-model tensor arena size. Its trained keywords and thresholds cannot configure this model. [Example v2 manifest](https://github.com/esphome/micro-wake-word-models/blob/main/models/v2/okay_nabu.json) |
| pafernanr/custom-microwakeword-training-colab | Explains the earlier Colab data and training structure and stride troubleshooting. No top-level license file was found. The new notebook calls the licensed upstream trainer and uses its own dataset preparation. [Repository](https://github.com/pafernanr/custom-microwakeword-training-colab) |
| Espressif esp-tflite-micro, Apache-2.0 | Appropriate device runtime. The earlier Aura workflow compiled component 1.4.1 with ESP-NN 1.5.0 under ESP-IDF 6.1. The current component manifest declares IDF 5.1 or newer. An eventual port should pin a verified pair. [Component](https://github.com/espressif/esp-tflite-micro) |
| 78/xiaozhi-esp32, MIT | Upstream ESP-SR and conversation lifecycle reference. Aura's current AFE task owns capture and dispatches scored wake events through AudioService into Application. [Upstream repository](https://github.com/78/xiaozhi-esp32) |

## CPU replay results

The hosted run tested 84 synthetic positive recordings and 59 negatives totaling 266.72 seconds. This included both phrases, multiple synthetic voices and rates, quiet and noisy positives, near phrases, ordinary conversation, instrumental music, background noise, and silence. The SLT voice saying “Play the song” reached a three-window mean of 0.958 and crossed 0.85 at 2.42 seconds. The metrics count detected events after cooldown. Synthetic speakers and limited negative duration prevent drawing conclusions about room accuracy or real hourly rates. Real Indian English and physical microphone recordings were unavailable. The notebook supports both through a labeled upload.

| Cutoff | Detected of 84 | Missed | False activations on negatives |
| ---: | ---: | ---: | ---: |
| 0.50 | 84 | 0 | 40 |
| 0.60 | 84 | 0 | 34 |
| 0.70 | 84 | 0 | 32 |
| 0.75 | 84 | 0 | 31 |
| 0.80 | 84 | 0 | 29 |
| 0.85 | 84 | 0 | 27 |
| 0.90 | 82 | 2 | 24 |

No cutoff qualifies for deployment from this replay. Use real tuning and holdout audio to compare the original and any retrained candidate. The diagnostic notebook reports positive misses, false events, timestamps, score strips, model metadata and cutoff comparisons. It checks that tuning and holdout do not share speaker IDs. The GPU notebook's fit and export require a free Colab runtime and labeled data. No model was retrained during this investigation. [CPU report and plots](https://github.com/mrSAIking/xiaozhi-esp32/actions/runs/48471080356/artifacts/16364859703)

## Flash and memory

| Build | 10 MHz app | Free per OTA slot | Packed assets | Static DIRAM |
| --- | ---: | ---: | ---: | ---: |
| Historical experimental TFLite `e87198dc` | 4,574,480 B | 144,112 B | 923,405 B | 145,599 B |
| Current stable WakeNet9 `7f3650db` | 3,211,424 B | 1,507,168 B | 6,384,745 B | 151,551 B |

These builds used different project features and SDK revisions. Their size difference cannot isolate the inference engine's cost. The experimental model was linked into the app. The current packed asset budget is `0x620000` bytes and leaves 37,783 bytes before saved wallpaper storage, so a 62,688-byte model cannot simply be appended to the current assets. Measure post-activation internal heap, largest block, PSRAM arena and stack, DMA headroom, and inference latency against an identically built Hey Kira reference.

## Firmware and hardware gate

Keep the current firmware if you are using the device now. The experimental branch contains notebook and CPU diagnostic changes. It has no experimental firmware to flash. After real recordings show an acceptable precision and recall tradeoff, a device build can use the existing 16 kHz AFE fetch path, one detector at a time, a bounded continuous stream, and the same conversation callback as Hey Kira. Validate tensor details at boot and keep BOOT conversation activation available on failure. Preserve the corrected I²S gain, playback reference, brownout detector, watchdog, and safe wallpaper storage.

1. Build 10 MHz first on the experimental branch in GitHub Actions. Compare the actual ELF, map, asset bounds, and application headroom. With the active OTA slot confirmed, use the matching separate app and asset files for a user-data-preserving update. [Flashing workflow](../../main/boards/anime-companion-s3/voice-control.md)
2. Capture UART after successful activation and decoder initialization. Check usable 16 kHz mono input amplitude and clipping, about 100 feature frames per second once warmed, approximately 33 inferences per second, queue drops, and actual tensor arena capacity. Match numerical scores for a captured known PCM clip and trace callback through listening.
3. Repeat on stable power in Aura, Auron, Orb, Timer, and Screen Saver. Test misses and false activations for multiple voices speaking both phrases. Vary speed, distance, environmental noise, and speaker volume. Check boot, BOOT conversation, post-playback wake standby, and cold boot repeatability while monitoring memory.
4. Build other SPI speeds and consider integration only after the 10 MHz board passes. Actual CPU workload, runtime RAM/PSRAM, false-alarm rate in the room, and power consumption are unmeasured.

Skills applied include ESP32 firmware engineering and its dependency and memory references, systematic debugging, brainstorming, writing plans, test-driven development, executing plans, and verification before completion. GitHub Actions logs were inspected using the GitHub connector. Browser execution of Colab was unavailable in this environment.
