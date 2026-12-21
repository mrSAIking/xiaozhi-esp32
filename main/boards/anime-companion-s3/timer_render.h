#pragma once
#include "timer_model.h"
#include "timer_art.h"
#include <algorithm>
#include <cstring>

namespace aura::timer {
constexpr int kBandY = 112, kBandHeight = 60, kWidth = 320;
constexpr size_t kBandBytes = kWidth * kBandHeight * sizeof(uint16_t);
constexpr int kGlyphWidth = 43;

inline uint16_t Ink(uint16_t bg, unsigned a) {
    // Warm near-black purple from the printed digits.
    const unsigned v = 255-a;
    return (((((bg >> 11)*v + 7*a)+127)/255) << 11) |
           (((((bg >> 5 & 63)*v + 10*a)+127)/255) << 5) |
           (((bg & 31)*v + 7*a + 127)/255);
}

// Each row is H:MM:SS. At the hour rollover recenter the narrower leading 1.
template<class Damage>
void DrawBand(uint16_t* pixels, int previous, int seconds, Damage damage) {
    if (previous == seconds) return;
    const bool full = previous < 0 || previous/3600 != seconds/3600;
    const auto* background = art::background + kWidth*kBandY;
    if (full) std::memcpy(pixels, background, kBandBytes);
    const int divisors[]{3600,0,600,60,0,10,1};
    int x = seconds == 3600 ? 30 : 22;
    for (int i=0; i<7; ++i) {
        const int div = divisors[i];
        const int mod = i==2 || i==5 ? 6 : 10;
        const int digit = div ? seconds/div%mod : 10;
        const int width = !div ? 18 : (i==0 && digit==1 ? 27 : 43);
        if (full || (div && previous/div%mod != digit)) {
            const auto* mask = art::glyphs[digit] + (kGlyphWidth-width)/2;
            for (int y=0; y<kBandHeight; ++y) {
                for (int col=0; col<width; ++col) {
                    const int offset = y*kWidth + x+col;
                    pixels[offset] = Ink(background[offset], mask[y*kGlyphWidth+col]);
                }
            }
            if (!full) damage(x,width);
        }
        x += width+4;
    }
    if (full) damage(0,kWidth);
}
}  // namespace aura::timer
