#pragma once

// The Purple inverse warp in firmware 7aacf96, for the visual comparison only.
inline avatar::Delta BaselinePurpleOffset(const avatar::Pose& p, int mode, int x, int y) {
    using avatar::SmoothStep;
    // Transform the lattice point back to the portrait's original pixel space.
    const float scale = mode == 2 ? 4.625f : 2.f;
    const float u = x * scale + (mode == 2 ? -378.f : 42.f);
    const float v = y * scale + (mode == 2 ? -24.f : -16.f);
    const int side = u >= 362;
    const float inward = side ? 724.f-u : u;
    const float reach = SmoothStep((v-380.f)/670.f);
    const float center = 200.f-105.f*reach;
    const float sleeve = reach * (1.f-SmoothStep((v-1120.f)/62.f)) *
        (1.f-SmoothStep((std::abs(inward-center)-34.f)/44.f));
    // A broad constant displacement across the chest translates the logo intact.
    const float chest = SmoothStep((v-320.f)/70.f) * (1.f-SmoothStep((v-495.f)/165.f)) *
        (1.f-SmoothStep((std::abs(u-362.f)-60.f)/95.f));
    return {int(std::round(256.f*p.arm[side]*sleeve)),
            int(std::round(256.f*p.breath*chest))};
}
