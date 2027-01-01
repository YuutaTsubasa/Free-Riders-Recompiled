#include "xex_image.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("usage: image_dump input.xex output-directory");
        std::ifstream stream(argv[1], std::ios::binary);
        if (!stream) throw std::runtime_error("cannot open XEX");
        std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{stream}, {});
        auto image = sfr::write_image_dump(bytes, argv[2]);
        std::cout << "Decoded entry=0x" << std::hex << image.entry_point << '\n';
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
