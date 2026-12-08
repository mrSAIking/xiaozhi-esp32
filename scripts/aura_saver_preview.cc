#include "saver_format.h"
#include <fstream>
#include <iostream>
#include <iterator>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <vector>

using namespace aura::saver;
int main(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc != 3)
        return 1;
    std::ifstream media(argv[1], std::ios::binary);
    const std::vector<uint8_t> blob((std::istreambuf_iterator<char>(media)), {});
    const auto info = Validate(blob.data(), blob.size(), std::string(argv[2]) == "video" ? Kind::Video : Kind::Image);
    if (!info.frames)
        return 2;
    const size_t native = size_t(info.w) * info.h;
    std::vector<uint16_t> in(native), out(320 * 480);
    for (unsigned frame = 0; frame < info.frames; ++frame) {
        if (!std::cin.read(reinterpret_cast<char*>(in.data()), native * 2))
            return 3;
        Scale565(in.data(), info, [&](unsigned x, unsigned y, uint16_t c) { out[y * 320 + x] = c; });
        std::cout.write(reinterpret_cast<const char*>(out.data()), out.size() * 2);
    }
    return std::cout.good() ? 0 : 4;
}
