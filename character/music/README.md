# AURA player assets

The build embeds player.bin in read-only application flash. It contains one 210-pixel disc, the original wordmark, small accent tiles and Inter glyph metrics with 4-bit coverage. No example metadata or preview frames are linked.

The optional offline packer takes three inputs in order. The source hashes are SHA-256.

- Project AURA Evening Player.png — 4a8de7b14d0ad080a59b72a85643bf42d153f2b72f6af15362c5fe6587780db7
- Purple Aura Futuristic Logo.png — 32e14f0bb93a064a0f25fb9b08860817e3643d671149c5667a0b62b7f2c26a53
- [Inter variable](https://github.com/google/fonts/tree/main/ofl/inter) — 29160a80ff49ddcab2c97711247e08b1fab27a484a329ce8b813d820dc559031

Run scripts/pack_music.py with these paths to regenerate the pack. Inter is distributed under the SIL Open Font License in OFL.txt. The title and artist support printable ASCII and Latin-1, with typographic punctuation mapped to equivalents and other unsupported characters represented by a question mark. Missing duration displays as two pairs of dashes. The host preview simulates paused playback without adding new playback commands.
