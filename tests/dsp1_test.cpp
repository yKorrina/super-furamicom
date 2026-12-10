// Talks to the DSP-1 through its data/status ports like a game would.
#include "../src/dsp1.hpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static std::vector<int16_t> run(DSP1& d, uint8_t cmd, std::vector<int16_t> params, int results) {
    d.writeData(cmd);
    for (int16_t p : params) {
        d.writeData((uint8_t)p);
        d.writeData((uint8_t)((uint16_t)p >> 8));
    }
    std::vector<int16_t> out;
    for (int i = 0; i < results; ++i) {
        const uint8_t lo = d.readData();
        const uint8_t hi = d.readData();
        out.push_back((int16_t)(lo | (hi << 8)));
    }
    return out;
}

int main() {
    DSP1 d;
    d.reset();
    CHECK(d.readStatus() & 0x80, "RQM not set after reset");

    auto r = run(d, 0x00, {0x4000, 0x4000}, 1);
    CHECK(r[0] == 0x2000, "multiply %04X", (uint16_t)r[0]);

    r = run(d, 0x10, {0x4000, 0}, 2);
    CHECK(r[0] == 0x4000 && r[1] == 2, "inverse %04X e%d", (uint16_t)r[0], r[1]);

    r = run(d, 0x04, {0x4000, 0x1000}, 2);
    CHECK(std::abs(r[0] - 0x0FFF) <= 1 && std::abs(r[1]) <= 1, "triangle %d %d", r[0], r[1]);

    r = run(d, 0x28, {3, 4, 0}, 1);
    CHECK(r[0] == 5, "distance %d", r[0]);

    // projection set-up looking straight down the Y axis from above
    r = run(d, 0x02, {0, 0, 0, 256, 128, 0, 0x2000}, 4);
    CHECK(r[0] == 0, "Vof %d", r[0]);
    r = run(d, 0x0A, {0}, 4);
    CHECK(r[0] > 0 && r[3] > 0, "raster An %d Dn %d", r[0], r[3]);
    // raster keeps producing lines until $8000 is written over the last word
    for (int i = 0; i < 6; ++i) d.readData();
    d.writeData(0x00);
    d.writeData(0x80);
    r = run(d, 0x00, {0x2000, 0x4000}, 1);
    CHECK(r[0] == 0x1000, "multiply after raster %04X", (uint16_t)r[0]);

    std::printf("dsp1_test: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
