#pragma once
#include <cstdint>
#include <cmath>

namespace aura {
// Three rising bell strikes per second, with a resolving fifth phrase.
// Phases restart only at zero amplitude. Peak is bounded by 28500.
inline int16_t AlarmSample(unsigned sample) {
    constexpr unsigned notes[][3] = {
        {880,1109,1319}, {988,1175,1480}, {880,1109,1319},
        {988,1175,1480}, {1319,1109,880}
    };
    unsigned second = sample / 24000, t = sample % 24000;
    unsigned note = t < 6000 ? 0 : t < 12000 ? 1 : 2;
    t -= note * 6000;
    unsigned length = note == 2 ? 12000 : 6000;
    float attack = t < 192 ? t / 192.f : 1.f;
    float decay = float(length - 1 - t) / length;
    float envelope = attack * attack * (3 - 2 * attack) * decay * (2 - decay);
    unsigned phase = (t * notes[second][note]) % 24000;
    float x = sinf(phase * (6.283185307f / 24000));
    return int16_t(28500 * envelope * x * (1.42f - 0.56f * x * x));
}
}
