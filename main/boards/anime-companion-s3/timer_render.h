#pragma once
#include "timer_model.h"
#include "timer_art.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace aura::timer {
constexpr int kBandY = 112, kBandHeight = 60, kWidth = 320;
constexpr size_t kBandBytes = kWidth * kBandHeight * sizeof(uint16_t);
constexpr int kGlyphWidth = 43;

// The same 6x6 flash sprite is used by LVGL and the host preview.
constexpr int kDotSize = 6, kDotX = kWidth-10-kDotSize, kDotY = 10;
inline constexpr auto kDot = [] {
    std::array<uint16_t,kDotSize*kDotSize> pixels{};
    constexpr uint16_t purple = ((0x8b >> 3) << 11) | ((0x5c >> 2) << 5) | (0xf6 >> 3);
    for (int y=0; y<kDotSize; ++y) {
        for (int x=0; x<kDotSize; ++x) {
            const int dx = 2*x+1-kDotSize, dy = 2*y+1-kDotSize;
            pixels[y*kDotSize+x] = dx*dx+dy*dy <= kDotSize*kDotSize
                ? purple : art::background[(kDotY+y)*kWidth+kDotX+x];
        }
    }
    return pixels;
}();

inline uint16_t Ink(uint16_t bg, unsigned a) {
    // Warm near-black purple from the printed digits.
    const unsigned v = 255-a;
    return (((((bg >> 11)*v + 7*a)+127)/255) << 11) |
           (((((bg >> 5 & 63)*v + 10*a)+127)/255) << 5) |
           (((bg & 31)*v + 7*a + 127)/255);
}

// Each row is H:MM:SS. Center the narrower 1 inside its fixed-width cell.
template<class Damage>
void DrawBand(uint16_t* pixels, int previous, int seconds, Damage damage) {
    if (previous == seconds) return;
    const bool full = previous < 0;
    const auto* background = art::background + kWidth*kBandY;
    if (full) std::memcpy(pixels, background, kBandBytes);
    const int divisors[]{3600,0,600,60,0,10,1};
    int x = (kWidth - (5*kGlyphWidth + 2*18 + 6*4))/2;
    for (int i=0; i<7; ++i) {
        const int div = divisors[i];
        const int mod = i==2 || i==5 ? 6 : 10;
        const int digit = div ? seconds/div%mod : 10;
        const int width = !div ? 18 : kGlyphWidth;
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
