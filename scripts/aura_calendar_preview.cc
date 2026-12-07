#include "calendar_render.h"
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    using namespace aura::calendar;
    if (argc != 3)
        return 1;
    struct Sample { const char* name; DateTime time; bool night; };
    const Sample samples[] = {
        {"calendar-day-preview", {2026, 10, 21, 3, 10, 24}, false},
        {"calendar-night-preview", {2026, 10, 21, 3, 22, 24}, true},
        {"calendar-six-rows-preview", {2026, 11, 30, 1, 10, 24}, false},
    };
    for (const auto& sample : samples) {
        const std::string name = sample.night ? "calendar-night" : "calendar-day";
        std::ifstream in(std::string(argv[1]) + "/" + name + ".rgb565", std::ios::binary);
        std::vector<uint16_t> frame(kWidth * kHeight);
        if (!in.read(reinterpret_cast<char*>(frame.data()), kFrameBytes))
            return 2;
        DrawClock(frame.data(), sample.time, {}, sample.night);
        DrawMonth(frame.data(), sample.time, sample.night);
        std::ofstream out(std::string(argv[2]) + "/" + sample.name + ".ppm", std::ios::binary);
        out << "P6\n" << kWidth << " " << kHeight << "\n255\n";
        for (auto pixel : frame) {
            const unsigned r = pixel >> 11, g = pixel >> 5 & 63, b = pixel & 31;
            out.put(char((r << 3) | (r >> 2)));
            out.put(char((g << 2) | (g >> 4)));
            out.put(char((b << 3) | (b >> 2)));
        }
        if (!out)
            return 3;
    }
}
