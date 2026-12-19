// Boots the sound unit through its ROM upload protocol, the same way a
// game does, then checks that a keyed-on voice makes sound and that the
// timers count.
#include "../src/apu.hpp"

#include <array>
#include <cstdio>
#include <functional>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static bool waitFor(APU& apu, const std::function<bool()>& done, int limit = 200000) {
    for (int i = 0; i < limit; ++i) {
        if (done()) return true;
        apu.addMasterClocks(200);
        apu.sync();
    }
    return false;
}

static void upload(APU& apu, uint16_t dest, const std::vector<uint8_t>& data, uint16_t entry) {
    CHECK(waitFor(apu, [&] { return apu.readPort(0) == 0xAA && apu.readPort(1) == 0xBB; }), "boot ROM never signalled ready");
    apu.writePort(1, 1);
    apu.writePort(2, dest & 0xFF);
    apu.writePort(3, dest >> 8);
    apu.writePort(0, 0xCC);
    CHECK(waitFor(apu, [&] { return apu.readPort(0) == 0xCC; }), "no ack for transfer start");
    uint8_t index = 0;
    for (uint8_t byte : data) {
        apu.writePort(1, byte);
        apu.writePort(0, index);
        const uint8_t want = index;
        CHECK(waitFor(apu, [&] { return apu.readPort(0) == want; }), "byte %u not acknowledged", want);
        ++index;
    }
    apu.writePort(1, 0);
    apu.writePort(2, entry & 0xFF);
    apu.writePort(3, entry >> 8);
    apu.writePort(0, (uint8_t)(index + 2));
    waitFor(apu, [&] { return apu.readPort(0) == (uint8_t)(index + 2); });
}

static void testVoiceMixGain() {
    std::array<uint8_t, 0x10000> ram{};
    DSP dsp;
    dsp.attachRAM(ram.data());
    dsp.reset();
    dsp.write(0x00, 0xC0); // voice volume: left -64
    dsp.write(0x01, 0x20); // right +32
    dsp.write(0x07, 0x40); // direct GAIN: half envelope
    dsp.write(0x0C, 0x80); // main volume: left -128
    dsp.write(0x1C, 0x40); // right +64
    dsp.write(0x3D, 0x01); // voice 0 uses noise
    dsp.write(0x4D, 0x01); // voice 0 feeds echo
    dsp.write(0x6D, 0x20); // echo writes at $2000
    dsp.write(0x6C, 0x00); // noise rate zero holds the initial sample
    dsp.write(0x4C, 0x01); // key on voice 0

    int16_t left = 0, right = 0;
    for (int i = 0; i < 12; ++i) dsp.sample(left, right);
    const int16_t echo_left = (int16_t)(ram[0x2000] | (ram[0x2001] << 8));
    const int16_t echo_right = (int16_t)(ram[0x2002] | (ram[0x2003] << 8));
    CHECK(dsp.voiceInfo(0).output == -16384, "unexpected voice output: %d", dsp.voiceInfo(0).output);
    CHECK(left == -8192 && right == -2048, "mixed sample: %d, %d", left, right);
    CHECK(echo_left == 8192 && echo_right == -4096, "echo input: %d, %d", echo_left, echo_right);
}

static void testTimerRetarget() {
    for (uint8_t target : {1, 0}) {
        APU apu;
        std::vector<uint8_t> program{
            0x8F, 0x20, 0xFC,       // MOV $FC,#$20
            0x8F, 0x84, 0xF1,       // MOV $F1,#$84: enable timer 2
        };
        program.insert(program.end(), 32, 0x00); // four divider ticks, past the new target
        program.insert(program.end(), {0x8F, target, 0xFC}); // MOV $FC,#target
        program.insert(program.end(), 16, 0x00); // two more divider ticks
        const uint8_t finish[] = {
            0xFA, 0xFF, 0xF5,       // MOV $F5,$FF: capture the early count
            0xE4, 0xFF,             // MOV A,$FF
            0xF0, 0xFC,             // BEQ: wait for the next count
            0xC4, 0xF6,             // MOV $F6,A
            0x8F, 0x55, 0xF4,       // MOV $F4,#$55: signal done
            0x2F, 0xFE,             // BRA $
        };
        program.insert(program.end(), finish, finish + sizeof finish);
        upload(apu, 0x0200, program, 0x0200);
        CHECK(waitFor(apu, [&] { return apu.readPort(0) == 0x55; }, 1000),
              "timer 2 did not reach target %u after wrapping", target);
        CHECK(apu.readPort(1) == 0 && apu.readPort(2) == 1, "timer 2 target %u: early count %u, late count %u",
              target, apu.readPort(1), apu.readPort(2));
    }
}

static void testSampleClock() {
    for (bool pal : {false, true}) {
        APU apu;
        apu.setPAL(pal);
        apu.addMasterClocks(pal ? 21281370 : 21477272);
        apu.sync();
        CHECK(apu.samplesMade() == 32040, "%s: made %llu samples in one second",
              pal ? "PAL" : "NTSC", (unsigned long long)apu.samplesMade());
    }
}

int main() {
    testSampleClock();
    testVoiceMixGain();
    testTimerRetarget();
    APU apu;
    // program at $0200, directory at $0300, BRR sample at $0400 -> one upload of $0200-$0408
    std::vector<uint8_t> image(0x209, 0);
    auto put = [&](uint16_t addr, std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) image[addr++ - 0x200] = b;
    };
    auto dsp = [](uint8_t reg, uint8_t val) { return std::vector<uint8_t>{0x8F, reg, 0xF2, 0x8F, val, 0xF3}; };
    std::vector<uint8_t> prog;
    for (auto pair : std::vector<std::pair<uint8_t, uint8_t>>{
             {0x6C, 0x20}, {0x0C, 0x7F}, {0x1C, 0x7F}, {0x5D, 0x03}, {0x00, 0x7F}, {0x01, 0x7F},
             {0x02, 0x00}, {0x03, 0x10}, {0x04, 0x00}, {0x05, 0x8F}, {0x06, 0xE0}, {0x4C, 0x01}}) {
        auto b = dsp(pair.first, pair.second);
        prog.insert(prog.end(), b.begin(), b.end());
    }
    // timer 0 target 1 -> 8 kHz count; enable timer 0 (keep IPL mapped)
    for (uint8_t b : {0x8F, 0x01, 0xFA, 0x8F, 0x81, 0xF1}) prog.push_back(b);
    // MOV A,#$55 ; MOV $F4,A ; BRA $
    for (uint8_t b : {0xE8, 0x55, 0xC4, 0xF4, 0x2F, 0xFE}) prog.push_back(b);
    for (std::size_t i = 0; i < prog.size(); ++i) image[i] = prog[i];
    put(0x300, {0x00, 0x04, 0x00, 0x04});
    put(0x400, {0xC3, 0x77, 0x77, 0x77, 0x77, 0x99, 0x99, 0x99, 0x99});

    upload(apu, 0x0200, image, 0x0200);
    CHECK(waitFor(apu, [&] { return apu.readPort(0) == 0x55; }), "uploaded program did not run");

    // let it play for ~50 ms
    for (int i = 0; i < 1000; ++i) { apu.addMasterClocks(1074); apu.sync(); }
    CHECK(apu.peakLevel() > 2000, "voice produced no output (peak %d)", apu.peakLevel());
    CHECK(apu.dspRegister(0x08) > 0x40, "ENVX stayed low: %02x", apu.dspRegister(0x08));
    CHECK(apu.dspRegister(0x7C) & 1, "ENDX not set after looping block");
    const auto info = apu.sound().voiceInfo(0);
    CHECK(info.playing && !info.releasing, "voice state wrong");
    CHECK(apu.timer(0).enabled, "timer 0 not enabled");

    // keep only the newest 512 frames
    std::vector<int16_t> all(8192 * 2);
    const std::size_t got = apu.takeSamples(all.data(), 8192);
    CHECK(got >= 512, "fifo had %zu frames", got);
    const int16_t* frames = all.data() + (got - 512) * 2;
    int crossings = 0;
    for (int i = 1; i < 512; ++i) if ((frames[i * 2] < 0) != (frames[i * 2 - 2] < 0)) ++crossings;
    CHECK(crossings > 4, "output does not look like a tone (%d crossings)", crossings);

    std::printf("apu_test: %s (peak %d, envx %02x)\n", failures ? "FAILED" : "ok", apu.peakLevel(), apu.dspRegister(0x08));
    return failures ? 1 : 0;
}
