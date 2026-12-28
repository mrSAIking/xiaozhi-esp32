#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace aura {
constexpr int kAlarmRate = 24000;
constexpr unsigned kAlarmBlocks = 500;
using AlarmBlock = std::array<int16_t, kAlarmRate / 100>;

// Fit to AURA_Timer_Complete.wav. Each 10 ms block starts at the exact
// phase and envelope so oscillator roundoff never accumulates across blocks.
inline void RenderAlarmBlock(unsigned block, AlarmBlock& pcm) {
    struct Note { unsigned start, centihertz; };
    constexpr Note notes[] = {
        {0,52325}, {32,65925}, {64,78399}, {102,104650},
        {235,65925}, {267,78399}, {302,104650}
    };
    constexpr float tau = 6.28318530718f;
    pcm.fill(0);
    for (const auto& note : notes) {
        if (block < note.start) break;
        const unsigned age = block - note.start;
        if (age >= 165) continue;
        const float phase = (age * note.centihertz % 10000) * (tau / 10000);
        const float step = note.centihertz * (tau / (100 * kAlarmRate));
        const float ds = sinf(step), dc = cosf(step);
        float s = sinf(phase), c = cosf(phase);
        // Exponential 18 ms attack, 430 ms decay, final 120 ms linear release.
        float attack = expf(-float(age) / 1.8f);
        float level = 15942.7f * expf(-float(age) / 43.f);
        for (unsigned i = 0; i < pcm.size(); ++i) {
            const float release = age < 153 ? 1.f : ((165 - age) * 240 - i) / 2880.f;
            // sin(x) + 0.23 sin(2x) + 0.07 sin(3x)
            const float wave = s * (1.21f + 0.46f * c - 0.28f * s * s);
            const float mix = pcm[i] + level * (1.f - attack) * release * wave;
            pcm[i] = static_cast<int16_t>(std::clamp(mix, -32768.f, 32767.f));
            const float next = s * dc + c * ds;
            c = c * dc - s * ds;
            s = next;
            attack *= 0.9976878623f;
            level *= 0.9999031055f;
        }
    }
}
}  // namespace aura
