#include "saver_format.h"
#include <fstream>
#include <iterator>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2)
        return 1;
    std::ifstream media(argv[1], std::ios::binary);
    const std::vector<uint8_t> blob((std::istreambuf_iterator<char>(media)), {});
    return aura::saver::ValidImage(blob.data(), blob.size()) ? 0 : 2;
}
