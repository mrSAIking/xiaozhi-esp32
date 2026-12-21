#pragma once

#include <cstdint>

struct cJSON;

namespace aura::saver {
// Keep the saved Image value, so existing clients and preferences keep their meaning.
enum class Style : uint8_t { Calendar = 0, Image = 2 };
struct Settings {
    bool enabled = true;
    Style style = Style::Calendar;
    uint8_t jpeg = 48;

    constexpr uint32_t Encode() const {
        return 0xa6000000u | unsigned(enabled) | (unsigned(style) << 2) | (unsigned(jpeg) << 10);
    }
    static constexpr Settings Decode(uint32_t value, bool legacy_calendar) {
        if ((value & 0xfffe0000u) != 0xa5000000u && (value & 0xfffe03f2u) != 0xa6000000u)
            return {legacy_calendar};
        const unsigned style = (value >> 2) & 3;
        const unsigned jpeg = (value >> 10) & 127;
        return {bool(value & 1), style == unsigned(Style::Image) ? Style::Image : Style::Calendar,
                uint8_t(jpeg >= 20 && jpeg <= 90 ? jpeg : 48)};
    }
};

void InitSettings(bool legacy_calendar);
Settings Current();
Style EffectiveStyle(Style style);
const char* Configure(const cJSON* json);
void SetActive(const char* active);
void Snapshot(cJSON* result);
}  // namespace aura::saver
