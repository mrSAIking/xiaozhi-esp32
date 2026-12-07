#include "calendar_render.h"
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    using namespace aura::calendar;
    if (argc != 3)
        return 1;
    for (bool night : {false, true}) {
        const std::string name = night ? "calendar-night" : "calendar-day";
        std::ifstream in(std::string(argv[1]) + "/" + name + ".rgb565", std::ios::binary);
        std::vector<uint16_t> frame(kWidth * kHeight);
        if (!in.read(reinterpret_cast<char*>(frame.data()), kFrameBytes))
            return 2;
        const DateTime sample{2026, 12, 7, 1, night ? 23 : 11, 24};
        DrawClock(frame.data(), sample, {}, night, true);
        DrawMonth(frame.data(), sample, night);
        std::ofstream out(std::string(argv[2]) + "/" + name + ".ppm", std::ios::binary);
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
