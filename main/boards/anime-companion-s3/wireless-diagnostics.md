# Wireless diagnostics and temporary setup

During normal operation, join Aura’s home network and open http://project-aura.local or the station IP. Press Settings for temporary provisioning at http://192.168.4.1. The setup AP is open. Unlock the site with the saved website access code or the temporary code shown on the device. Save & Return stops the AP and reconnects the station. First setup and failed station recovery also open provisioning.

Diagnostics exports sanitized events and numeric audio levels. The model is hey_aura.tflite, SHA-256 starting 0455a8fc. Watch microphone blocks, feature frames, inferences, averaged-window detections, instantaneous score, recent peak, inference latency and tensor arena usage. One inference consumes three 40-bin feature frames (30 ms). The default threshold is 85% over three inferences. A rejected event counts an instantaneous score above threshold whose window average remains below it.

## Physical acceptance

1. Check station-only startup, AP absence after connection and authentication on both interfaces. Enter and exit setup with Settings, then exercise recovery with the home router disconnected.
2. In standby, record heap, largest internal block, free PSRAM, arena used and allocated, and latency. Check that dropped input blocks stay at zero and inference advances at about 33/s and that the green conversation indicator stays off. A persistent latency above 30 ms warrants investigation.
3. Say Hey Aura ten times from different distances. Check one acknowledgement per wake, visible lip-sync, then capture. Ask two related questions and verify each reply drains before capture resumes. Try a full farewell and a question containing the same word. Exercise BOOT during both capture and playback.
4. Stream music and alternate silent observation and deliberate wakes at 25%, 50% and 75% speaker volume. Record misses, unsolicited wakes, audio gaps and latency. Check both voice interruption and physical stop. Only Hey Aura is trained.
5. Soak with unrelated conversation and background media. Download the diagnostic TXT and record the observed false activations per hour. The training run disabled long dinner-party evaluation.
