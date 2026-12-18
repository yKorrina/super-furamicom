#include "../src/system.hpp"

#include <cstdio>
#include <vector>

int main() {
    std::vector<uint8_t> rom(0x8000, 0xEA);
    auto put = [&](uint32_t offset, std::initializer_list<int> bytes) {
        for (int b : bytes) rom[offset++] = (uint8_t)b;
    };
    const char title[] = "PPU MIDLINE TEST     ";
    for (int i = 0; i < 21; ++i) rom[0x7FC0 + i] = (uint8_t)title[i];
    put(0x7FD5, {0x20, 0x00, 0x08, 0x00, 0x01, 0x00, 0x00});
    put(0x7FFC, {0x00, 0x80});
    put(0x0000, {
        0x78, 0x18, 0xFB, 0xE2, 0x30,
        0xA9, 0x0F, 0x8D, 0x00, 0x21,
        0x9C, 0x2C, 0x21,
        0x9C, 0x21, 0x21, 0xA9, 0x1F, 0x8D, 0x22, 0x21, 0x9C, 0x22, 0x21,
        0x9C, 0x21, 0x21, 0x9C, 0x22, 0x21, 0xA9, 0x7C, 0x8D, 0x22, 0x21,
        0x80, 0xE8,
    });

    System sys;
    sys.cart = std::make_unique<Cartridge>();
    std::string error;
    if (!sys.cart->loadFromMemory(rom, error)) { std::printf("load: %s\n", error.c_str()); return 1; }
    sys.bus.attach(sys.cart.get());
    sys.powerCycle();
    for (int f = 0; f < 4; ++f) sys.runFrame();

    int failures = 0;
    for (int row = 20; row < 200; row += 30) {
        const uint32_t* line = sys.ppu.frame() + row * PPU::kWidth;
        int red = 0, blue = 0;
        for (int x = 0; x < PPU::kWidth; ++x) {
            if (line[x] == 0xFFFF0000u) ++red;
            if (line[x] == 0xFF0000FFu) ++blue;
        }
        if (red < 40 || blue < 40) {
            std::printf("FAIL row %d: red %d blue %d\n", row, red, blue);
            ++failures;
        }
    }
    if (failures) return 1;
    std::printf("ppu_test: ok\n");
    return 0;
}
