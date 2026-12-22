#pragma once
#include <algorithm>
#include <iterator>
#include <cstdint>
#include <string_view>

namespace aura {
struct Light {
    bool enabled = true, rainbow = true;
    int level = 100;
    unsigned color = 0xffffff;

    bool Apply(std::string_view action, int percent) {
        if (action == "off") {
            enabled = false;
            return true;
        }
        if (action == "rainbow") rainbow = true;
        else if (action == "brightness") {
            if (percent < 0 || percent > 100) return false;
            if (!percent) return Apply("off", 0);
            level = percent;
        } else if (action == "brighter") level = std::min(100, level + 10);
        else if (action == "dimmer") level = std::max(1, level - 10);
        else if (action != "on") {
            constexpr struct { std::string_view name; unsigned rgb; } palette[] = {
                {"red",0xff0000}, {"green",0x00ff00}, {"blue",0x0000ff}, {"yellow",0xffff00},
                {"white",0xffffff}, {"purple",0x8000ff}, {"pink",0xff69b4}, {"orange",0xff8000}
            };
            auto entry = std::find_if(std::begin(palette), std::end(palette),
                                      [&](auto c){ return c.name == action; });
            if (entry == std::end(palette)) return false;
            rainbow = false;
            color = entry->rgb;
        }
        enabled = true;
        return true;
    }

    unsigned Pixel(uint64_t ms, unsigned limit) const {
        if (!enabled || !limit) return 0;
        unsigned peak = std::max(1u, (limit * level + 50) / 100);
        if (!rainbow) {
            auto channel = [&](int shift){ return (((color >> shift) & 255) * peak + 127) / 255; };
            return channel(16) << 16 | channel(8) << 8 | channel(0);
        }
        unsigned hue = ms % 6000, up = (hue % 1000 * peak + 500) / 1000, down = peak - up;
        unsigned colors[] = {peak<<16 | up<<8, down<<16 | peak<<8, peak<<8 | up,
                             down<<8 | peak, up<<16 | peak, peak<<16 | down};
        return colors[hue / 1000];
    }
};
}
