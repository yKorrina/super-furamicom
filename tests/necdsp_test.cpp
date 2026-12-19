#include "../src/necdsp.hpp"

#include <cstdio>
#include <vector>

int main() {
    const auto ld = [](uint32_t imm, uint32_t dst) { return 3u << 22 | (imm & 0xFFFF) << 6 | dst; };
    const auto op = [](uint32_t p, uint32_t fn, uint32_t acc, uint32_t src, uint32_t dst) {
        return p << 20 | fn << 16 | acc << 15 | src << 4 | dst;
    };
    const auto jp = [](uint32_t brch, uint32_t na) { return 2u << 22 | brch << 13 | na << 2; };
    const std::vector<uint32_t> code = {
        ld(0x0000, 7),
        op(0, 0, 0, 8, 0),
        jp(0x0BE, 2),
        op(0, 0, 0, 9, 1),
        ld(0x1234, 3),
        op(1, 5, 0, 3, 0),
        op(0, 0, 0, 1, 6),
        jp(0x0BE, 7),
        jp(0x100, 1),
    };
    std::vector<uint8_t> image(NecDSP::firmwareSize(NecDSP::Model::uPD7725), 0);
    for (std::size_t i = 0; i < code.size(); ++i) {
        image[i * 3] = (uint8_t)code[i];
        image[i * 3 + 1] = (uint8_t)(code[i] >> 8);
        image[i * 3 + 2] = (uint8_t)(code[i] >> 16);
    }
    NecDSP dsp(NecDSP::Model::uPD7725);
    if (!dsp.loadFirmware(image)) { std::printf("FAIL: firmware rejected\n"); return 1; }

    int failures = 0;
    for (uint16_t value : {0x0001, 0x7000, 0xFFFF}) {
        dsp.run(200);
        if (!(dsp.readStatus() & 0x80)) { std::printf("FAIL: no request\n"); ++failures; }
        dsp.writeData((uint8_t)value);
        dsp.writeData((uint8_t)(value >> 8));
        dsp.run(200);
        if (!(dsp.readStatus() & 0x80)) { std::printf("FAIL: no result\n"); ++failures; }
        const uint16_t lo = dsp.readData();
        const uint16_t hi = dsp.readData();
        const uint16_t got = (uint16_t)(lo | (hi << 8));
        const uint16_t want = (uint16_t)(value + 0x1234);
        if (got != want) { std::printf("FAIL: %04X + 1234 gave %04X\n", value, got); ++failures; }
    }
    if (failures) return 1;
    std::printf("necdsp_test: ok\n");
    return 0;
}
