#pragma once

// Firmware assets must end below flash address 0xF40000. Leave the
// previously used media region untouched so older firmware can recover it.
#define AURA_FIRMWARE_ASSET_LIMIT 0x620000
