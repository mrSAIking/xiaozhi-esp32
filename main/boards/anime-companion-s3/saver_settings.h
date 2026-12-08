#pragma once

#include "saver_format.h"

struct cJSON;

namespace aura::saver {
enum class Style : uint8_t { Calendar, Video, Image };
struct Settings {
    bool enabled = true, loop = true;
    Style style = Style::Calendar;
    uint8_t quality = 1, fps = 5, jpeg = 48;

    constexpr uint32_t Encode() const {
        return 0xa5000000u | unsigned(enabled) | (unsigned(loop)<<1) |
            (unsigned(style)<<2) | (unsigned(quality)<<4) | (unsigned(fps)<<6) | (unsigned(jpeg)<<10);
    }
    static constexpr Settings Decode(uint32_t value, bool legacy) {
        Settings s{legacy};
        if ((value & 0xfffe0000u) != 0xa5000000u)
            return s;
        const unsigned style = value>>2 & 3, quality = value>>4 & 3;
        const unsigned fps = value>>6 & 15, jpeg = value>>10 & 127;
        if (style > 2 || quality > 2 || fps < 1 || fps > 10 || jpeg < 20 || jpeg > 90)
            return s;
        return {bool(value&1), bool(value&2), static_cast<Style>(style), uint8_t(quality), uint8_t(fps), uint8_t(jpeg)};
    }
};

void InitSettings(bool legacy);
Settings Current();
Style EffectiveStyle(Style style);
const char* Configure(const cJSON* json);
void SetActive(const char* active);
void Snapshot(cJSON* result);
}  // namespace aura::saver
