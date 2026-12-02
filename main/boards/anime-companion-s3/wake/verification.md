# Hey Aura host verification

The supplied FlatBuffer is 62,688 bytes with two subgraphs and thirteen built-in operators. Its input is INT8 [1,3,40], scale 26/255 and zero point −128. Its output is UINT8 [1,1], scale 1/256 and zero point 0. Resource variables, CALL_ONCE and the initialization subgraph implement streaming state. The training files specify 10,000 optimizer steps, 1,800 ms clips, 10 ms steps, two phrase variants, 20 voices and 250 clips per combination. This specifies a 10,000-clip generation target. The files do not contain a training log or sample inventory.

Run scripts/verify_aura_wake.py with the model path, NumPy, ai-edge-litert 2.4.1, pymicro-features 2.0.2 and FFmpeg with libflite. Each clip starts with a fresh frontend and interpreter. Replaying the SLT positive after reset produced identical scores. The fixed-point conversion mirrors ESPHome; the table contains maximum three-inference means.

| CMU voice | Hey Aura | Hey Ora | What time is it | Play the song |
|---|---:|---:|---:|---:|
| SLT | .9961 | .9961 | .3229 | **.9453** |
| RMS | .9961 | .9961 | .8151 | .1615 |
| AWB | .9961 | .9961 | .7917 | .2839 |
| KAL | .8516 | .8516 | .5495 | .6328 |

Five seconds of digital silence peaked at .0560 and seeded white noise at .0534. These are short synthetic clips. Speaker leakage, long noise recordings, human voices, board latency and memory high-water marks require device tests.

ack.ogg contains the phrase “Yes, I'm here.” synthesized offline with FFmpeg’s CMU US SLT Flite voice and encoded as mono 16 kHz Opus in 60 ms packets. The firmware plays it through the normal PCM speaker and lip-sync path.

References: [microWakeWord](https://github.com/kahrendt/microWakeWord), [ESPHome streaming frontend and detector](https://github.com/esphome/esphome/tree/dev/esphome/components/micro_wake_word), [Espressif TFLite Micro](https://github.com/espressif/esp-tflite-micro), [host feature frontend](https://github.com/rhasspy/pymicro-features).
