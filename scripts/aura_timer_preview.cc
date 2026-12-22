#include "timer_render.h"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace aura::timer;

bool Write(const std::string& path, const std::vector<uint16_t>& frame) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n320 480\n255\n";
    for (const auto pixel : frame) {
        const unsigned r = pixel >> 11, g = pixel >> 5 & 63, b = pixel & 31;
        out.put(char((r << 3) | (r >> 2)));
        out.put(char((g << 2) | (g >> 4)));
        out.put(char((b << 3) | (b >> 2)));
    }
    return bool(out);
}

int main(int argc, char** argv) {
    if (argc != 2)
        return 1;
    const auto folder = std::string(argv[1]) + "/";
    const struct Sample { const char* name; int seconds; } samples[] = {
        {"timer-one-hour", 3600}, {"timer-44-44", 44*60+44}, {"timer-59-59", 3599}, {"timer-17-minutes", 1020},
        {"timer-running", 300}, {"timer-final-ten", 10}, {"timer-completed", 0},
    };
    std::vector<uint16_t> live(art::background, art::background + 320*480);
    for (int y=0; y<kDotSize; ++y)
        std::copy_n(kDot.data()+y*kDotSize, kDotSize, live.data()+(kDotY+y)*kWidth+kDotX);
    for (const auto& sample : samples) {
        DrawBand(live.data()+kBandY*kWidth, -1, sample.seconds, [](int,int){});
        if (!Write(folder + sample.name + ".ppm", live)) return 2;
    }
}
