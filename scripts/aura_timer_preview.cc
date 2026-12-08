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
    const struct Sample { const char* name; int seconds; int64_t elapsed; } samples[] = {
        {"timer-running", 360, 36 * kSecond},
        {"timer-one-hour", 3600, 0},
        {"timer-final-ten", 60, 50 * kSecond},
        {"timer-completed", 60, 60 * kSecond + 600000},
    };
    Controller timer;
    std::vector<uint16_t> live(kFrameBytes / 2);
    for (const auto& sample : samples) {
        timer.Start(sample.seconds, 0);
        DrawFrame(live.data(), Pose(timer.Read(sample.elapsed), sample.elapsed, true));
        if (!Write(folder + sample.name + ".ppm", live))
            return 2;
    }

    timer.Start(8, 0);
    auto previous = Pose(timer.Read(0), 0, true);
    DrawFrame(live.data(), previous);
    for (int i = 0; i <= 56; ++i) {
        const int64_t now = i * 200000LL;
        const auto next = Pose(timer.Read(now), now, true);
        DrawChanges(live.data(), previous, next, [](Rect) {});
        previous = next;
        char name[24];
        std::snprintf(name, sizeof(name), "frame-%03d.ppm", i);
        if (!Write(folder + name, live))
            return 3;
    }
}
