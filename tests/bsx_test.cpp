// BS-X Satellaview: MCC mapper staging/commit, PSRAM, 32 KB SRAM, 8M Flash
// memory pack commands, expansion port time channel ($2188-$219F), and
// deterministic emulated-time ticking.

#include "../src/bsx.hpp"
#include "../src/runahead.hpp"
#include "../src/state.hpp"
#include "../src/system.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

std::vector<uint8_t> makeBios() {
    std::vector<uint8_t> bios(0x100000, 0xEA);
    std::memcpy(&bios[0x7FC0], "Satellaview BS-X     ", 21);
    bios[0x7FD5] = 0x30;
    bios[0x7FD6] = 0xE5;
    bios[0x7FD7] = 0x0A;
    bios[0x7FD8] = 0x05;
    bios[0x7FFC] = 0x00;
    bios[0x7FFD] = 0x80;
    // Reset code: write to SRAM at $10:5010, write to PSRAM at $40:0000,
    // read time channel 0 from $218E/$218F/$2192 into WRAM $0000..$0011, then halt.
    const uint8_t code[] = {
        0x78, 0x18, 0xFB, 0xE2, 0x30,             // SEI CLC XCE SEP #$30
        0xA9, 0x5A, 0x8F, 0x10, 0x50, 0x10,       // LDA #$5A, STA $105010 (SRAM)
        0xA9, 0xA5, 0x8F, 0x00, 0x00, 0x40,       // LDA #$A5, STA $400000 (PSRAM)
        0x9C, 0x8E, 0x21,                         // STZ $218E (ch2 lo = 0)
        0x9C, 0x8F, 0x21,                         // STZ $218F (ch2 hi = 0 -> tune time)
        0xA2, 0x00,                               // LDX #$00
        0xAD, 0x92, 0x21,                         // loop: LDA $2192
        0x95, 0x00,                               // STA $00,X
        0xE8,                                     // INX
        0xE0, 0x12,                               // CPX #18
        0xD0, 0xF6,                               // BNE loop
        0x80, 0xFE,                               // BRA *
    };
    std::memcpy(&bios[0x0000], code, sizeof code);
    return bios;
}

std::vector<uint8_t> makeFlash() {
    std::vector<uint8_t> flash(0x100000, 0xFF);
    std::memcpy(&flash[0x7FC0], "TEST BS GAME    ", 16);
    flash[0x7FD5] = 0x20;
    flash[0x7FDA] = 0x33;
    flash[0x0000] = 0x42;
    return flash;
}

bool writeImage(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
    std::ofstream out(path, std::ios::binary);
    return bool(out.write(reinterpret_cast<const char*>(data.data()), (std::streamsize)data.size()));
}

} // namespace

static void testFlashPersistence() {
    namespace fs = std::filesystem;
    const fs::path dir = "bsx-flash-persistence-test";
    std::error_code ec;
    if (!fs::create_directory(dir, ec)) {
        expect(false, "create flash persistence fixtures directory");
        return;
    }
    const auto write = [](const fs::path& path, const std::vector<uint8_t>& bytes) {
        std::ofstream out(path, std::ios::binary);
        return bool(out.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size()));
    };
    const auto read = [](const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const auto pack = dir / "game.bs", sram = dir / "game.srm";
    const auto original = makeFlash();
    std::vector<uint8_t> battery(0x8008, 0);
    battery[0x10] = 0x5A;
    const auto test = [&] {
        if (!write(dir / "bios.sfc", makeBios()) || !write(pack, original) || !write(sram, battery)) {
            expect(false, "write synthetic flash persistence fixtures");
            return;
        }
        auto sys = std::make_unique<System>();
        std::string error;
        if (!sys->load(pack.string(), error)) {
            expect(false, "open original BS-X pack");
            return;
        }
        const auto command = [&](uint8_t op, uint8_t data) {
            sys->cart->write(0x015000, 0x00);
            sys->cart->write(0x025000, 0x80);
            sys->cart->write(0x0D5000, 0x80);
            sys->cart->write(0x0E5000, 0x80);
            sys->cart->write(0xC00010, op);
            sys->cart->write(0xC00010, data);
            sys->cart->write(0xC00010, 0xFF);
        };
        command(0x10, 0x3C);
        expect(sys->flushSave(), "flush committed flash without SRAM changes");
        fs::path sidecar;
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.path().extension() == ".flash") sidecar = entry.path();
        }
        auto saved = read(sidecar);
        expect(saved.size() == original.size() && saved[0x10] == 0x3C, "sidecar stores the programmed byte");
        expect(read(pack) == original && read(sram) == battery, "flash save leaves the pack and existing SRAM file untouched");
        if (!sys->load(pack.string(), error)) {
            expect(false, "reopen the programmed BS-X pack");
            return;
        }
        expect(sys->cart->flashData() == saved, "reopening mounts the saved flash");
        RunAhead ahead;
        ahead.frame(*sys, 1, 0, 0);
        command(0x20, 0xD0);
        expect(sys->cart->flashData()[0x10] == 0xFF, "speculative sector erase changes the live pack");
        ahead.flushSave(*sys);
        expect(read(sidecar) == saved, "speculative erase does not reach disk");
        expect(ahead.active() && sys->cart->flashData()[0x10] == 0xFF, "flushing keeps the displayed speculative state");
        ahead.settle(*sys);
        expect(sys->cart->flashData() == saved, "settling restores the committed flash");
        command(0x20, 0xD0);
        expect(ahead.flushSave(*sys), "committed erase replaces the existing sidecar");
        if (!sys->load(pack.string(), error)) {
            expect(false, "reopen the erased BS-X pack");
            return;
        }
        expect(sys->cart->flashData()[0x10] == 0xFF && sys->cart->flashData()[0] == 0xFF, "committed erase survives reload");
        const auto expectPartialFlush = [&](const fs::path& blocked, const fs::path& writable) {
            auto temp = blocked;
            temp += ".tmp";
            if (!fs::create_directory(temp, ec)) {
                expect(false, "block one save output");
                return;
            }
            const auto before = read(blocked);
            const auto before_writable = read(writable);
            expect(!sys->flushSave(), "a partial save reports failure");
            expect(read(blocked) == before && read(writable) != before_writable,
                   "a failed write does not prevent the other save");
            fs::remove(temp, ec);
            expect(sys->flushSave() && read(blocked) != before, "the failed write is retried");
        };
        command(0x10, 0x3C);
        sys->cart->write(0x105010, 0xA5);
        expectPartialFlush(sidecar, sram);
        command(0x20, 0xD0);
        sys->cart->write(0x105010, 0x5A);
        expectPartialFlush(sram, sidecar);
        auto different = original;
        different[0x10] = 0xA5;
        if (!write(pack, different) || !sys->load(pack.string(), error)) {
            expect(false, "open a replacement pack at the same path");
            return;
        }
        expect(sys->cart->flashData() == different, "a replacement pack does not mount the old sidecar");
    };
    test();
    fs::remove_all(dir, ec);
}

int main() {
    testFlashPersistence();

    // 1. MCC staging/commit, SRAM, PSRAM, Flash commands
    {
        const auto bios = makeBios();
        std::vector<uint8_t> sram(0x8000, 0);
        BSX bsx(bios, sram, makeFlash());

        // MCC staging: write r01=0x80 (PSRAM), not active until $0E written
        bsx.write(0x015000, 0x80);
        uint8_t v = 0;
        expect(bsx.read(0x015000, v) && v == 0x00, "MCC staged write not active before $0E");
        bsx.write(0x0E5000, 0x80);
        expect(bsx.read(0x015000, v) && v == 0x80, "MCC $0E commits staged registers");

        // Switch back to Flash (r01=0, r02=1 HiROM, r0D=1 flash write enable)
        bsx.write(0x015000, 0x00);
        bsx.write(0x025000, 0x80);
        bsx.write(0x0D5000, 0x80);
        bsx.write(0x0E5000, 0x80);

        expect(bsx.read(0xC00000, v) && v == 0x42, "Flash array read at $C0:0000");

        // Vendor info command 0x75 -> "M\0P\0\0\0*\0"
        bsx.write(0xC00000, 0x75);
        uint8_t m = 0, p = 0, kind = 0;
        bsx.read(0xC0FF00, m);
        bsx.read(0xC0FF02, p);
        bsx.read(0xC0FF06, kind);
        expect(m == 0x4D && p == 0x50 && kind == 0x2A, "Flash 0x75 vendor info MP 8M");

        // Status register 0x70 -> 0x80 (ready)
        bsx.write(0xC00000, 0x70);
        bsx.read(0xC00000, v);
        expect(v == 0x80, "Flash 0x70 status ready");

        // Return to array mode 0xFF
        bsx.write(0xC00000, 0xFF);
        bsx.read(0xC00000, v);
        expect(v == 0x42, "Flash 0xFF returns to array");

        // Program byte (0x10) clears bits in 0xFF cell, then 0xFF back to array
        bsx.write(0xC00010, 0x10);
        bsx.write(0xC00010, 0x3C);
        bsx.write(0xC00010, 0xFF);
        bsx.read(0xC00010, v);
        expect(v == 0x3C, "Flash 0x10 byte program");

        // Sector erase (0x20 + 0xD0) restores 0xFF
        bsx.write(0xC00010, 0x20);
        bsx.write(0xC00010, 0xD0);
        bsx.write(0xC00010, 0xFF);
        bsx.read(0xC00010, v);
        expect(v == 0xFF, "Flash 0x20/0xD0 sector erase");

        State saved;
        bsx.serialize(saved);
        auto bad = saved.data();
        const int64_t clocks = 21477272;
        std::memcpy(bad.data() + bad.size() - 2 * sizeof(clocks), &clocks, sizeof(clocks));
        const auto bytes = std::move(bad);
        State input(bytes);
        bsx.serialize(input);
        expect(!input.finished(), "BS-X rejects a clock remainder of one second");
    }

    // 2. Full system run: BIOS + Flash load, SRAM/PSRAM, $2188-$219F time channel & emulated time
    {
        auto sys = std::make_unique<System>();
        sys->cart = std::make_unique<Cartridge>();
        std::string error;
        expect(sys->cart->loadBsx(makeBios(), makeFlash(), error), "Cartridge::loadBsx loads");
        expect(sys->cart->info().mapper == Cartridge::Mapper::BSX && sys->cart->info().title == "TEST BS GAME", "BS-X flash title");
        sys->bus.attach(sys->cart.get());
        sys->powerCycle();
        sys->runFrame();

        expect(sys->cart->saveRAM()[0x10] == 0x5A, "BS-X 32KB SRAM written at $10:5010");
        uint8_t ps = 0;
        expect(sys->cart->read(0x400000, ps) && ps == 0xA5, "BS-X PSRAM written at $40:0000");

        const uint8_t* w = sys->bus.wramData();
        const uint16_t year = (uint16_t)(w[16] | (w[17] << 8));
        expect(w[5] == 0x01 && w[6] == 0x01 && year >= 1995 && year <= 2100 && w[15] >= 1 && w[15] <= 12,
               "BS-X time channel packet valid");

        // Emulated time advances deterministically by 1 second after 21,477,272 master clocks
        const uint8_t sec0 = w[10];
        const auto saved = sys->saveState();
        sys->cart->run(21477272);
        uint8_t b = 0;
        sys->cart->writeB(0x8E, 0);
        sys->cart->writeB(0x8F, 0);
        uint8_t pkt[18] = {};
        for (int i = 0; i < 18; ++i) sys->cart->readB(0x92, pkt[i]);
        expect(pkt[10] == (sec0 + 1) % 60, "BS-X clock advances with emulated time");

        // Save state restores the earlier second deterministically
        expect(sys->loadState(saved, error), "BS-X save state loads");
        sys->cart->writeB(0x8E, 0);
        sys->cart->writeB(0x8F, 0);
        for (int i = 0; i < 18; ++i) sys->cart->readB(0x92, pkt[i]);
        expect(pkt[10] == sec0, "BS-X save state restores emulated clock");
        (void)b;

        sys->cart->run(21477272ll * 2);
        sys->softReset();
        sys->cart->writeB(0x8E, 0);
        sys->cart->writeB(0x8F, 0);
        for (int i = 0; i < 18; ++i) sys->cart->readB(0x92, pkt[i]);
        expect(pkt[10] == (sec0 + 2) % 60, "BS-X reset preserves emulated clock");
    }

    {
        auto sys = std::make_unique<System>();
        sys->cart = std::make_unique<Cartridge>();
        std::string error;
        expect(sys->cart->loadBsx(makeBios(), makeFlash(), error), "load BS-X for run-ahead power cycle");
        sys->bus.attach(sys->cart.get());
        sys->powerCycle();
        const auto seconds = [&] {
            sys->cart->writeB(0x8E, 0);
            sys->cart->writeB(0x8F, 0);
            uint8_t second = 0;
            for (int i = 0; i <= 10; ++i) sys->cart->readB(0x92, second);
            return second;
        };
        const int before = seconds();
        sys->cart->run(21477272 - 500000);
        RunAhead ahead;
        ahead.frame(*sys, 1, 0, 0);
        expect(seconds() == (before + 1) % 60, "the speculative frame crosses the RTC second boundary");
        ahead.powerCycle(*sys);
        expect(seconds() == before, "power cycle keeps only committed RTC time");
    }

    {
        namespace fs = std::filesystem;
        const fs::path dir = "bsx-pack-fingerprint-test";
        std::error_code ec;
        if (!fs::create_directory(dir, ec)) {
            std::puts("FAIL: create BS-X pack fingerprint fixtures directory");
            return 1;
        }
        auto first = makeFlash(), second = first;
        second[0] ^= 0x80;
        const auto a = dir / "first.bs", b = dir / "second.bs", bios_path = dir / "bios.sfc";
        if (writeImage(bios_path, makeBios()) && writeImage(a, first) && writeImage(b, second)) {
            auto sys = std::make_unique<System>();
            std::string error;
            bool bios_loaded = sys->load(bios_path.string(), error);
            expect(bios_loaded, "load the BIOS to get a version-1 state header");
            const auto bios_state = sys->saveState();
            if (sys->load(a.string(), error)) {
                const auto saved = sys->saveState();
                const auto fingerprint = sys->romCRC();
                expect(sys->loadState(saved, error), "the same pack accepts its save state");
                if (bios_loaded) {
                    auto legacy = saved;
                    std::memcpy(legacy.data(), bios_state.data(), 3 * sizeof(uint32_t));
                    expect(sys->loadState(legacy, error), "the same pack accepts a legacy BIOS-only version-1 state");
                    auto wrong = saved;
                    std::memcpy(wrong.data() + 2 * sizeof(uint32_t), bios_state.data() + 2 * sizeof(uint32_t), sizeof(uint32_t));
                    expect(!sys->loadState(wrong, error), "version-2 states do not accept the BIOS-only fingerprint");
                }
                if (sys->load(b.string(), error)) {
                    expect(sys->romCRC() != fingerprint, "equal-sized packs have distinct game fingerprints");
                    expect(!sys->loadState(saved, error) && error == "The save state belongs to a different game.",
                           "a different pack rejects the save state");
                } else {
                    expect(false, "load second BS-X pack fixture");
                }
            } else {
                expect(false, "load first BS-X pack fixture");
            }
        } else {
            expect(false, "write BS-X pack fixtures");
        }
        fs::remove_all(dir, ec);
    }

    if (failures) return 1;
    std::printf("bsx_test: ok\n");
    return 0;
}
