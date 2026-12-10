# Project Aura Screen Saver

Open **Screen Saver** on Aura’s local dashboard to enable Calendar Showcase. **Open on Aura** saves the switch and shows the clock and monthly calendar. GPIO18 cycles between the selected character or Orb, Calendar Showcase, and Settings Mode. Turning off Screen Saver skips Calendar Showcase. Hey Buddy returns to the selected character and starts a conversation.

## Existing preferences and storage

The firmware reads the existing Screen Saver enable switch. Calendar Showcase is the effective mode for every previous selection. Startup leaves the saved preference record and the old media region untouched. Saving the switch updates its enabled bit and preserves the remaining stored bits for rollback.

The partition table and firmware asset cap stay in place. Flash starting at 0xF40000 remains reserved. To update an existing board, write xiaozhi.bin to the active OTA slot and the matching generated_assets.bin to 0x920000 with sector-only erase. This preserves NVS, OTA selection and the old media region. The running slot is printed at startup. [Flashing an already configured N16R8](voice-control.md#flashing-an-already-configured-n16r8)
