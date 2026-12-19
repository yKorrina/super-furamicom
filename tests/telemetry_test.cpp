#include "apu.hpp"
#include "bus.hpp"
#include "heatmap_grid.hpp"
#include "ppu.hpp"

#include <cstdio>

int main() {
    PPU ppu;
    APU apu;
    Bus bus(ppu, apu);
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };

    bus.write(0x7E0000, 0x21);
    expect(bus.read(0x7E0000) == 0x21, "untraced WRAM still works");
    bus.write(0x2140, 0x0F);
    bus.read(0x2140);
    bus.decayTrace();
    expect(!bus.traceEnabled() && !bus.trace().has_access && !bus.trace().has_b_access &&
           !bus.trace().wram_r[0] && !bus.trace().bus_w[0x0021] && !bus.trace().bbus_r[0x40],
           "disabled tracing records nothing");

    bus.setTraceEnabled(true);
    expect(bus.traceEnabled() && !bus.trace().has_access, "a new trace starts empty");
    bus.write(0x7F0020, 0x5A);
    const auto& t = bus.trace();
    expect(t.last_addr == 0x7F0020 && t.last_data == 0x5A && t.last_write &&
           t.wram_w[2049] == 1 && t.bus_w[0x7F00] == 1, "upper WRAM write");
    bus.write(0x800020, 0x37);
    expect(bus.read(0x7E0020) == 0x37 && t.last_addr == 0x7E0020 &&
           t.last_data == 0x37 && !t.last_write && t.wram_w[1] == 1 &&
           t.wram_r[1] == 1 && t.bus_w[0x8000] == 1 && t.bus_r[0x7E00] == 1, "mirrored WRAM read/write");
    bus.peek(0x7E0020);
    expect(t.wram_r[1] == 1, "debugger peeks are not bus traffic");
    bus.write(0x2181, 0x20);
    bus.write(0x2180, 0x68);
    expect(t.has_b_access && t.last_b_addr == 0x80 && t.last_b_data == 0x68 &&
           t.last_b_write && t.bbus_w[0x80] == 1 && t.wram_w[1] == 2, "WRAM port write");
    bus.write(0x2181, 0x20);
    expect(bus.read(0x802180) == 0x68 && t.last_b_addr == 0x80 && t.last_b_data == 0x68 &&
           !t.last_b_write && t.bbus_r[0x80] == 1 && t.wram_r[1] == 2 &&
           t.bus_r[0x8021] == 1, "mirrored WRAM port read");

    for (int i = 0; i < 300; ++i) bus.read(0xFFFFFF);
    expect(t.bus_r[0xFFFF] == 255, "full 24-bit page counter saturates");

    bus.write(0x4300, 0);
    bus.write(0x4301, 0x40);
    bus.write(0x4302, 0x20);
    bus.write(0x4303, 0);
    bus.write(0x4304, 0x7E);
    bus.write(0x4305, 1);
    bus.write(0x4306, 0);
    bus.write(0x420B, 1);
    expect(t.dma_mask_frame == 1 && t.last_b_addr == 0x40 && t.last_b_data == 0x68 &&
           t.bbus_w[0x40] == 1, "DMA reaches both buses and latches the channel");
    bus.write(0x2100, 0x0F);
    expect(t.ppu.seen && t.ppu.write && t.ppu.addr == 0 && t.ppu.data == 0x0F &&
           t.apu.seen && t.apu.write && t.apu.addr == 0x40 && t.apu.data == 0x68,
           "PPU and APU keep distinct most recent bus samples");
    bus.write(0x4207, 32);
    bus.write(0x4208, 0);
    bus.write(0x4200, 0x90);
    bus.advance(225 * 1364 + 16);
    expect(t.nmi_seen && t.irq_seen, "interrupt activity is latched");

    bus.decayTrace();
    expect(t.bus_r[0xFFFF] == 239 && t.bbus_r[0x80] == 0 && t.wram_w[1] == 1 &&
           !t.dma_mask_frame && !t.nmi_seen && !t.irq_seen && t.has_access, "decay fades heat and clears activity latches");
    bus.setTraceEnabled(false);
    bus.write(0x7E0020, 0xFF);
    bus.setTraceEnabled(true);
    expect(!bus.trace().has_access && !bus.trace().bus_w[0x7E00], "restarting tracing discards stale activity");
    bus.softReset();
    expect(bus.trace().reset_seen, "soft reset latches a reset pulse");
    bus.decayTrace();
    expect(!bus.trace().reset_seen, "decay clears the reset pulse");

    apu.clearAudio();
    int left = 0, right = 0;
    expect(!apu.recentStereoPeak(left, right), "empty audio queue has no DAC sample");
    apu.queueSamples({-32768, 23, 500, -1024});
    expect(apu.recentStereoPeak(left, right) && left == 32768 && right == 1024 &&
           apu.bufferedFrames() == 2, "stereo peaks preserve separate channels without consuming samples");

    const HeatmapGrid compact{5, 2}, full{5, 5};
    uint8_t reads[25]{}, writes[25]{};
    reads[12] = 255;
    reads[14] = 10;
    writes[24] = 11;
    reads[11] = writes[8] = 255;
    const auto bucket = compact.span(1);
    const auto busy = compact.totals(bucket, bucket, reads, writes);
    expect(bucket.begin == 2 && bucket.end == 5 && compact.cell(bucket.begin) == 1 && compact.cell(4) == 1,
           "compact grid maps every page back to its displayed bucket");
    expect(busy.reads == 265 && busy.writes == 11, "compact totals include every covered page and exclude neighbors");
    const auto empty = compact.totals(compact.span(0), compact.span(0), reads, writes);
    expect(!empty.reads && !empty.writes, "inactive cells have zero totals");
    const auto single = full.totals(full.span(2), full.span(2), reads, writes);
    expect(single.reads == 255 && !single.writes, "one page per cell retains exact counts");
    if (!failures) std::puts("telemetry_test: ok");
    return failures != 0;
}
