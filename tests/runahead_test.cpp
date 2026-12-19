// Run-ahead must not change what the game does: after the same input the real
// frames, and every sample of sound, are the same as without it.

#include "../src/runahead.hpp"
#include "../src/system.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <vector>

namespace {

std::vector<uint8_t> makeRom() {
    std::vector<uint8_t> rom(0x8000, 0xEA);
    auto put = [&](uint32_t offset, std::initializer_list<int> bytes) {
        for (int b : bytes) rom[offset++] = (uint8_t)b;
    };
    const char title[] = "RUN AHEAD TEST       ";
    for (int i = 0; i < 21; ++i) rom[0x7FC0 + i] = (uint8_t)title[i];
    put(0x7FD5, {0x20, 0x00, 0x08, 0x00, 0x01, 0x00, 0x00});
    put(0x7FEA, {0x40, 0x80});                         // NMI
    put(0x7FFC, {0x00, 0x80});                         // reset
    put(0x0000, {
        0x78, 0x18, 0xFB, 0xE2, 0x30,                  // SEI CLC XCE SEP #$30
        0xA9, 0x81, 0x8D, 0x00, 0x42,                  // NMI and joypad reading on
        0xA9, 0x0F, 0x8D, 0x00, 0x21,                  // screen on
        0xCB,                                          // loop: WAI
        0xAD, 0x12, 0x42, 0x29, 0x01, 0xD0, 0xF9,      // wait for the joypad read
        0xAD, 0x18, 0x42, 0x18, 0x65, 0x10, 0x85, 0x10,// $10 += pad low
        0xAD, 0x19, 0x42, 0x45, 0x11, 0x2A, 0x85, 0x11,// $11 = rol($11 ^ pad high)
        0x9C, 0x21, 0x21,                              // backdrop color from both
        0xA5, 0x10, 0x8D, 0x22, 0x21,
        0xA5, 0x11, 0x8D, 0x22, 0x21,
        0x80, 0xD9,                                    // BRA loop
    });
    put(0x0040, {0xAD, 0x10, 0x42, 0x40});             // NMI: LDA $4210, RTI
    return rom;
}

struct Run {
    std::vector<uint32_t> ram;       // $10/$11 after each real frame
    std::size_t samples = 0;
    std::vector<int16_t> sound;
    int reruns = 0;
};

Run play(int ahead) {
    System sys;
    sys.cart = std::make_unique<Cartridge>();
    std::string error;
    sys.cart->loadFromMemory(makeRom(), error);
    sys.bus.attach(sys.cart.get());
    sys.powerCycle();

    RunAhead ra;
    Run r;
    std::mt19937 rng(5);
    uint16_t pad = 0;
    int hold = 0;
    std::vector<int16_t> out(4096 * 2);
    const auto takeSound = [&] {
        const std::size_t samples = sys.apu.takeSamples(out.data(), 4096);
        r.samples += samples;
        r.sound.insert(r.sound.end(), out.begin(), out.begin() + samples * 2);
    };
    for (int f = 0; f < 600; ++f) {
        if (--hold <= 0) {
            hold = 1 + (int)(rng() % 20);
            pad = (uint16_t)(rng() & 0xFFF0);
        }
        ra.frame(sys, ahead, pad, 0);
        takeSound();
        if (ra.active()) {
            System real;
            real.cart = std::make_unique<Cartridge>();
            real.cart->loadFromMemory(makeRom(), error);
            real.bus.attach(real.cart.get());
            real.loadState(ra.realState(), error);
            r.ram.push_back(real.bus.wramData()[0x10] | (real.bus.wramData()[0x11] << 8));
        } else {
            r.ram.push_back(sys.bus.wramData()[0x10] | (sys.bus.wramData()[0x11] << 8));
        }
    }
    ra.settle(sys);
    sys.apu.setCapture(nullptr);   // flushes what's still staged
    takeSound();
    r.reruns = ra.reruns();
    return r;
}

bool batterySaveUsesRealFrame() {
    namespace fs = std::filesystem;
    const std::string name = "furamicom-runahead-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const fs::path dir = fs::temp_directory_path() / name;
    if (!fs::create_directory(dir)) return false;
    struct Cleanup {
        const fs::path& dir;
        ~Cleanup() { std::error_code error; fs::remove_all(dir, error); }
    } cleanup{dir};
    const auto rom_path = (dir / (name + ".sfc")).string();
    auto rom = makeRom();
    rom[0x7FD6] = 0x02; // ROM + RAM + battery
    rom[0x7FD8] = 1;    // 2 KiB SRAM
    const uint8_t nmi[] = {0xAD, 0x10, 0x42, 0xAF, 0, 0, 0x70, 0x1A, 0x8F, 0, 0, 0x70, 0x40};
    std::copy(nmi, nmi + sizeof nmi, rom.begin() + 0x40); // increment $700000 on NMI
    {
        std::ofstream out(rom_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(rom.data()), rom.size());
        if (!out) return false;
    }
    if (!std::ofstream(dir / (name + ".msu"), std::ios::binary)) return false;

    System sys;
    std::string error;
    if (!sys.load(rom_path, error) || !sys.cart->hasBattery() || !sys.cart->msu1()) return false;
    RunAhead ra;
    const auto savedByte = [&] { return std::ifstream(sys.savePath(), std::ios::binary).get(); };
    const auto msuStatus = [&] {
        uint8_t status = 0;
        return sys.cart->read(0x002000, status) ? int(status) : -1;
    };
    ra.frame(sys, 0, 0, 0);
    ra.frame(sys, 2, 0, 0);
    const auto speculative = sys.cart->saveRAM()[0];
    const auto shown = sys.saveState();
    const int before = msuStatus();
    const bool flushed = ra.flushSave(sys);
    const int after = msuStatus();
    std::printf("MSU-1 status before/after battery flush: %02X/%02X\n", unsigned(before), unsigned(after));
    if (!flushed || before != 0x01 || after != before ||
        ra.flushSave(sys) || !ra.active() || shown != sys.saveState()) return false;
    const int saved = savedByte();
    ra.frame(sys, 2, 0, 0);
    ra.settle(sys);
    const auto real = (uint8_t)(sys.cart->saveRAM()[0] - 1);
    std::printf("battery save: real %u, speculative %u, saved %d\n", unsigned(real), unsigned(speculative), saved);
    if (real == speculative || saved != real || !sys.flushSave() || savedByte() != sys.cart->saveRAM()[0])
        return false;
    const auto unselected = sys.saveState();
    if (!sys.cart->write(0x002005, 0) || msuStatus() != 0x09) return false;
    const auto missing_track_zero = sys.saveState();
    sys.restoreState(unselected);
    if (msuStatus() != 0x01) return false;
    sys.restoreState(missing_track_zero);
    return msuStatus() == 0x09;
}

} // namespace

int main() {
    const Run plain = play(0), one = play(1), two = play(2);
    const Run three = play(3), four = play(4);
    int failures = 0;
    if (one.ram != plain.ram || two.ram != plain.ram) {
        std::printf("FAIL: the real frames differ with run-ahead\n");
        ++failures;
    }
    if (one.samples != plain.samples || two.samples != plain.samples) {
        std::printf("FAIL: sound %zu / %zu / %zu samples\n", plain.samples, one.samples, two.samples);
        ++failures;
    }
    if (one.reruns == 0 || one.reruns > 200) {
        std::printf("FAIL: %d reruns in 600 frames\n", one.reruns);
        ++failures;
    }
    if (three.ram != plain.ram || four.ram != plain.ram) {
        std::printf("FAIL: the real frames differ with 3 or 4 frames of run-ahead\n");
        ++failures;
    }
    if (one.sound != plain.sound || two.sound != plain.sound ||
        three.sound != plain.sound || four.sound != plain.sound) {
        std::printf("FAIL: audio samples differ with run-ahead\n");
        ++failures;
    }
    if (!batterySaveUsesRealFrame()) {
        std::printf("FAIL: battery saves must contain real-frame SRAM\n");
        ++failures;
    }
    if (failures) return 1;
    std::printf("runahead_test: ok (%d of 600 frames run again)\n", one.reruns);
    return 0;
}
