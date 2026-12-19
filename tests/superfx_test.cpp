// Hand-assembled GSU programs checking the pipeline, prefixes, ALU flags,
// RAM/ROM access, plotting and the SNES-side register interface.
#include "../src/superfx.hpp"

#include <cstdio>
#include <initializer_list>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Rig {
    std::vector<uint8_t> rom = std::vector<uint8_t>(0x10000, 0x01);
    std::vector<uint8_t> ram = std::vector<uint8_t>(0x10000, 0x00);
    SuperFX gsu{SuperFX::Chip::GSU2, rom.data(), rom.size(), ram.data(), ram.size()};
    uint16_t pc = 0x8000;

    void at(uint16_t addr) { pc = addr; }
    void emit(std::initializer_list<int> bytes) {
        for (int b : bytes) rom[(pc++ - 0x8000) & 0xFFFF] = (uint8_t)b;
    }
    void go(uint16_t start = 0x8000, int64_t clocks = 2000000) {
        gsu.writeIO(0x303A, (uint8_t)(gsu.getSCMR() | 0x18));   // give the GSU the ROM and RAM buses
        gsu.writeIO(0x3034, 0x00);
        gsu.writeIO(0x301E, (uint8_t)start);
        gsu.writeIO(0x301F, (uint8_t)(start >> 8));
        gsu.run(clocks);
    }
    uint16_t R(int n) const { return gsu.reg(n); }
};

static void basicFlowAndDelaySlot() {
    Rig t;
    t.emit({0xF1, 0x34, 0x12});           // IWT R1,#$1234
    t.emit({0xA2, 0x05});                 // IBT R2,#5
    t.emit({0xB1, 0x13, 0x52});           // FROM R1 TO R3 ADD R2
    t.emit({0x05, 0x02});                 // BRA +2
    t.emit({0xD4});                       // INC R4   (delay slot, runs)
    t.emit({0xD5});                       // INC R5   (skipped)
    t.emit({0xD6});                       // INC R6   (target)
    t.emit({0x00, 0x01});                 // STOP NOP
    t.go();
    CHECK(t.R(3) == 0x1239, "ADD result %04x", t.R(3));
    CHECK(t.R(4) == 1 && t.R(5) == 0 && t.R(6) == 1, "delay slot R4=%d R5=%d R6=%d", t.R(4), t.R(5), t.R(6));
    CHECK(!t.gsu.running(), "still running after STOP");
    CHECK(t.gsu.irqLine(), "no IRQ after STOP");
    CHECK(t.gsu.readIO(0x3031) & 0x80, "SFR.IRQ not visible");
    CHECK(!t.gsu.irqLine(), "reading $3031 should drop IRQ");
}

static void stopIRQMask() {
    for (bool masked : {false, true}) {
        Rig t;
        t.emit({0x00, 0x01});
        t.gsu.writeIO(0x3037, masked ? 0x80 : 0);
        t.go();
        CHECK(!t.gsu.running(), "STOP did not halt (IRQ masked = %d)", masked);
        CHECK(t.gsu.irqLine() == !masked, "STOP IRQ line wrong (IRQ masked = %d)", masked);
        const uint8_t status = t.gsu.readIO(0x3031);
        CHECK(!!(status & 0x80) == !masked, "STOP status %02x (IRQ masked = %d)", status, masked);
        CHECK(!(t.gsu.readIO(0x3031) & 0x80) && !t.gsu.irqLine(), "STOP IRQ did not acknowledge");
    }
}

static void loopLinkJump() {
    Rig t;
    t.emit({0xAC, 0x0A});                 // IBT R12,#10
    t.emit({0xFD, 0x07, 0x80});           // IWT R13,#$8007
    t.emit({0x01, 0x01});                 // NOP NOP
    // $8007:
    t.emit({0xD0});                       // INC R0
    t.emit({0x3C, 0xD9});                 // LOOP ; INC R9 (delay slot)
    t.emit({0x94});                       // LINK #4
    t.emit({0xFF, 0x20, 0x80});           // IWT R15,#$8020
    t.emit({0x01});                       // NOP (delay)
    t.emit({0xD7, 0x00, 0x01});           // INC R7 ; STOP ; NOP
    t.at(0x8020);
    t.emit({0xD8});                       // INC R8
    t.emit({0x9B, 0x01});                 // JMP R11 ; NOP
    t.go();
    CHECK(t.R(0) == 10, "LOOP count %d", t.R(0));
    CHECK(t.R(9) == 10, "LOOP delay slot ran %d times", t.R(9));
    CHECK(t.R(8) == 1 && t.R(7) == 1, "LINK/JMP R8=%d R7=%d", t.R(8), t.R(7));
}

static void ramAccess() {
    Rig t;
    t.emit({0xF1, 0x00, 0x01});           // IWT R1,#$0100
    t.emit({0xF0, 0xEF, 0xBE});           // IWT R0,#$BEEF
    t.emit({0x31});                       // STW (R1)
    t.emit({0x12, 0x41});                 // TO R2 LDW (R1)
    t.emit({0xF5, 0x01, 0x01});           // IWT R5,#$0101
    t.emit({0x3D, 0x35});                 // ALT1 STB (R5)  -> writes $EF to $0101
    t.emit({0x3E, 0xF0, 0x00, 0x02});     // SM ($0200),R0
    t.emit({0x3D, 0xA3, 0x80});           // LMS R3,($0100)
    t.emit({0xF0, 0x34, 0x12});           // IWT R0,#$1234
    t.emit({0x90});                       // SBK -> $0100
    t.emit({0x00, 0x01});
    t.go();
    CHECK(t.R(2) == 0xBEEF, "LDW %04x", t.R(2));
    CHECK(t.ram[0x200] == 0xEF && t.ram[0x201] == 0xBE, "SM bytes %02x %02x", t.ram[0x200], t.ram[0x201]);
    CHECK(t.R(3) == 0xEFEF, "LMS read %04x", t.R(3));
    CHECK(t.ram[0x100] == 0x34 && t.ram[0x101] == 0x12, "SBK to last address %02x %02x", t.ram[0x100], t.ram[0x101]);
}

static void romBuffer() {
    Rig t;
    t.rom[0x0010] = 0x9A;
    t.rom[0x0011] = 0x85;
    t.emit({0xFE, 0x10, 0x80});           // IWT R14,#$8010
    t.emit({0xEF});                       // GETB -> R0
    t.emit({0xDE});                       // INC R14
    t.emit({0x11, 0x3F, 0xEF});           // TO R1 ALT3 GETBS
    t.emit({0x3D, 0xEF});                 // ALT1 GETBH (R0 high = $85)
    t.emit({0x00, 0x01});
    t.go();
    CHECK(t.R(1) == 0xFF85, "GETBS %04x", t.R(1));
    CHECK(t.R(0) == 0x859A, "GETB/GETBH %04x", t.R(0));
}

static void aluFlags() {
    Rig t;
    t.emit({0xF7, 0x00, 0xA5});           // IWT R7,#$A500
    t.emit({0xF8, 0x00, 0x3C});           // IWT R8,#$3C00
    t.emit({0x19, 0x70});                 // TO R9 MERGE -> $A53C
    t.emit({0xF6, 0x00, 0x40});           // IWT R6,#$4000 (0.5)
    t.emit({0xF0, 0x00, 0x30});           // IWT R0,#$3000
    t.emit({0x1A, 0x9F});                 // TO R10 FMULT  -> $3000*$4000 >> 16 = $0C00
    t.emit({0xF2, 0xFF, 0xFF});           // IWT R2,#$FFFF
    t.emit({0x22, 0x3D, 0x96});           // WITH R2 ALT1 DIV2 -> 0
    t.emit({0xF3, 0x80, 0x00});           // IWT R3,#$0080
    t.emit({0x23, 0x95});                 // WITH R3 SEX -> $FF80
    t.emit({0xF4, 0x05, 0x00});           // IWT R4,#5
    t.emit({0x24, 0x3F, 0x64});           // WITH R4 ALT3 CMP R4 -> Z set, CY set
    t.emit({0x00, 0x01});
    t.go();
    CHECK(t.R(9) == 0xA53C, "MERGE %04x", t.R(9));
    CHECK(t.R(10) == 0x0C00, "FMULT %04x", t.R(10));
    CHECK(t.R(2) == 0, "DIV2 of -1 %04x", t.R(2));
    CHECK(t.R(3) == 0xFF80, "SEX %04x", t.R(3));
    CHECK((t.gsu.getSFR() & 0x06) == 0x06, "CMP equal flags sfr=%04x", t.gsu.getSFR());
}

static void moveForms() {
    Rig t;
    t.emit({0xF1, 0x80, 0x00});           // IWT R1,#$0080
    t.emit({0x21, 0x15});                 // WITH R1 TO R5 -> MOVE R5,R1 (no flags)
    t.emit({0x26, 0xB1});                 // WITH R6 FROM R1 -> MOVES R6,R1 (OV from bit 7)
    t.emit({0x00, 0x01});
    t.go();
    CHECK(t.R(5) == 0x80, "MOVE %04x", t.R(5));
    CHECK(t.R(6) == 0x80 && (t.gsu.getSFR() & 0x10), "MOVES r6=%04x sfr=%04x", t.R(6), t.gsu.getSFR());
}

static void plotting() {
    Rig t;
    t.gsu.writeIO(0x303A, 0x19);          // SCMR: 4bpp, height 128, RON+RAN
    t.gsu.writeIO(0x3038, 0x00);          // SCBR
    t.emit({0xA0, 0x05});                 // IBT R0,#5
    t.emit({0x4E});                       // COLOR
    t.emit({0xA1, 0x03, 0xA2, 0x02});     // IBT R1,#3 ; IBT R2,#2
    t.emit({0x4C});                       // PLOT (3,2)
    t.emit({0xA1, 0x09, 0xA2, 0x0A});     // IBT R1,#9 ; IBT R2,#10
    t.emit({0x4C});                       // PLOT (9,10)
    t.emit({0xA1, 0x03, 0xA2, 0x02});
    t.emit({0x13, 0x3D, 0x4C});           // TO R3 ALT1 RPIX
    t.emit({0x00, 0x01});
    t.go();
    CHECK(t.ram[4] == 0x10 && t.ram[5] == 0 && t.ram[20] == 0x10 && t.ram[21] == 0, "plot (3,2) planes %02x %02x %02x %02x",
          t.ram[4], t.ram[5], t.ram[20], t.ram[21]);
    CHECK(t.ram[17 * 32 + 4] == 0x40, "plot (9,10) at tile 17: %02x", t.ram[17 * 32 + 4]);
    CHECK(t.R(3) == 5, "RPIX %d", t.R(3));
}

static void cacheAndTiming() {
    Rig t;
    t.emit({0x02});                       // CACHE
    t.emit({0xAC, 0x64});                 // IBT R12,#100
    t.emit({0xFD, 0x06, 0x80});           // IWT R13,#$8006
    t.emit({0xD0, 0x3C, 0x01});           // $8006: INC R0 ; LOOP ; NOP
    t.emit({0x00, 0x01});
    t.go(0x8000, 200);                    // far too little time to finish
    CHECK(t.gsu.running(), "loop finished impossibly fast (R0=%d)", t.R(0));
    t.gsu.run(100000);
    CHECK(!t.gsu.running() && t.R(0) == 100, "loop result %d", t.R(0));
    CHECK(t.gsu.getCBR() == 0x8000, "CBR %04x", t.gsu.getCBR());
    CHECK(t.gsu.readIO(0x3100) == 0x02, "cache window read %02x", t.gsu.readIO(0x3100));
    CHECK(t.gsu.stats().cache_misses == 1, "cache misses %llu", (unsigned long long)t.gsu.stats().cache_misses);
    // forcing GO off from the SNES resets CBR
    t.gsu.writeIO(0x3030, 0x20);
    t.gsu.writeIO(0x3030, 0x00);
    CHECK(t.gsu.getCBR() == 0, "CBR after forced stop %04x", t.gsu.getCBR());
}

static void programBankWriteFlushesCache() {
    for (uint8_t bank : {0, 1}) {
        Rig t;
        t.emit({0x02, 0xA1, 0x11, 0x00, 0x01}); // CACHE ; IBT R1,#$11 ; STOP
        t.rom[0x8001] = 0xA1;
        t.rom[0x8002] = 0x22;
        t.rom[0x8003] = 0x00;
        t.go();
        CHECK(t.R(1) == 0x11 && t.gsu.stats().cache_misses == 1, "initial cache fill failed");

        t.gsu.writeIO(0x3034, bank);
        t.gsu.writeIO(0x301E, 0x01);
        t.gsu.writeIO(0x301F, 0x80);
        t.gsu.run(100000);
        CHECK(t.R(1) == (bank ? 0x22 : 0x11), "PBR write %d: R1=%04x", bank, t.R(1));
        CHECK(t.gsu.stats().cache_misses == 2 && t.gsu.getCBR() == 0x8000,
              "PBR write %d did not refill the same cache window", bank);
    }
}

static void longJump() {
    Rig t;
    t.emit({0xF1, 0x00, 0x00});           // IWT R1,#0 (bank)
    t.emit({0xF2, 0x00, 0x90});           // IWT R2,#$9000
    t.emit({0x22, 0x3D, 0x99});           // WITH R2 ALT1 LJMP R9 -> bank R9 (0), pc R2
    t.emit({0x01});                       // delay slot
    t.at(0x9000);
    t.emit({0xD3, 0x00, 0x01});           // INC R3 ; STOP
    t.go();
    CHECK(t.R(3) == 1 && !t.gsu.running(), "LJMP landed: R3=%d", t.R(3));
}

static void waitsForTheBus() {
    Rig t;
    t.emit({0xF1, 0x34, 0x12});           // IWT R1,#$1234
    t.emit({0x00, 0x01});                 // STOP NOP
    t.gsu.writeIO(0x303A, 0x00);          // the S-CPU keeps the ROM bus
    t.gsu.writeIO(0x3034, 0x00);
    t.gsu.writeIO(0x301E, 0x00);
    t.gsu.writeIO(0x301F, 0x80);
    t.gsu.run(100000);
    CHECK(t.gsu.running() && t.R(1) == 0, "ran without the ROM bus: R1=%04X", t.R(1));
    t.gsu.writeIO(0x303A, 0x10);          // hand it over
    t.gsu.run(100000);
    CHECK(!t.gsu.running() && t.R(1) == 0x1234, "didn't continue after RON: R1=%04X", t.R(1));
}

int main() {
    waitsForTheBus();
    basicFlowAndDelaySlot();
    stopIRQMask();
    loopLinkJump();
    ramAccess();
    romBuffer();
    aluFlags();
    moveForms();
    plotting();
    cacheAndTiming();
    programBankWriteFlushesCache();
    longJump();
    std::printf("superfx_test: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
