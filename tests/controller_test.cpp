// The serial protocols of the things that plug into the controller ports.

#include "../src/rewind.hpp"
#include "../src/system.hpp"

#include <cstdio>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// read n bits from a data line of a port, first bit in the top position
uint32_t readBits(Bus& bus, int port, int n, int line = 0) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v = v << 1 | ((bus.read(0x4016 + port) >> line) & 1);
    return v;
}

void strobe(Bus& bus) {
    bus.write(0x4016, 1);
    bus.write(0x4016, 0);
}

void testCounterLatch() {
    System sys;
    Bus& bus = sys.bus;
    const auto readCounter = [&](uint32_t reg) {
        const int low = bus.read(reg);
        return low | ((bus.read(reg) & 1) << 8);
    };
    bus.advance(80);
    bus.write(0x4201, 0x00);
    expect(readCounter(0x213C) == 20 && readCounter(0x213D) == 0,
           "WRIO falling edge latches H/V");

    bus.advance(1364);
    bus.write(0x000000, 0xA5);
    expect(bus.read(0x2137) == 0xA5, "SLHV returns CPU open bus with WRIO low");
    expect(readCounter(0x213C) == 20 && readCounter(0x213D) == 0,
           "SLHV preserves both counters while WRIO is low");

    bus.write(0x4201, 0x80);
    expect(readCounter(0x213C) == 20 && readCounter(0x213D) == 0,
           "WRIO rising edge does not latch H/V");
    bus.write(0x000000, 0x5A);
    expect(bus.read(0x2137) == 0x5A, "SLHV returns CPU open bus with WRIO high");
    expect(readCounter(0x213C) == bus.hClock() / 4 && readCounter(0x213D) == 1,
           "SLHV latches both counters while WRIO is high");
}

void testAutoJoyTiming() {
    System sys;
    Bus& bus = sys.bus;
    const auto reach = [&](int line, int clock) {
        while (bus.vLine() < line || (bus.vLine() == line && bus.hClock() < clock)) bus.advance(1);
    };
    const auto busy = [&] { return (bus.read(0x4212) & 1) != 0; };
    const auto joy = [&](int port) {
        const int low = bus.read(0x4218 + 2 * port);
        return low | (bus.read(0x4219 + 2 * port) << 8);
    };
    bus.setPads(0x8C30, 0x4000);
    bus.write(0x4200, 1);
    reach(225, 0);
    expect((bus.read(0x4212) & 0x81) == 0x80, "auto-joy: VBlank starts before polling");
    reach(225, 299);
    expect(!busy(), "auto-joy: idle before the first divider edge");
    reach(225, 300);
    expect(busy(), "auto-joy: polling begins on the first in-window divider edge");
    bus.write(0x4016, 0);
    expect(readBits(bus, 0, 2) == 3, "auto-joy: CPU cannot release the automatic latch");
    reach(225, 600);
    expect(joy(0) == 0 && joy(1) == 0, "auto-joy: sampling precedes publishing the first bit");
    const auto state = sys.saveState();
    reach(228, 432);
    sys.restoreState(state);
    reach(225, 684);
    expect(joy(0) == 1 && joy(1) == 0, "auto-joy: restore retains and publishes the sampled bit");
    reach(228, 431);
    expect(busy() && joy(0) == (0x8C30 >> 1), "auto-joy: busy through the final sample");
    reach(228, 432);
    expect(!busy() && joy(0) == 0x8C30 && joy(1) == 0x4000,
           "auto-joy: busy clears when the last bit is published after 4224 clocks");

    bus.reset();
    bus.setPads(0xB000, 0);
    bus.write(0x4200, 1);
    reach(225, 684);
    bus.write(0x4200, 0);
    expect(!busy(), "auto-joy: disabling polling immediately suppresses busy");
    reach(225, 813);
    bus.write(0x4200, 1);
    reach(228, 433);
    expect(!busy() && joy(0) == 1, "auto-joy: re-enabling after cancellation does not restart the poll");

    bus.reset();
    bus.setPads(0xB000, 0);
    bus.write(0x4200, 1);
    reach(225, 700);
    bus.write(0x4200, 0);
    reach(225, 710);
    bus.write(0x4200, 1);
    expect(!busy(), "auto-joy: disabling between edges cancels immediately");
    reach(228, 433);
    expect(joy(0) == 1, "auto-joy: cancellation between edges preserves the partial result");
}

void testAutoJoyRewind() {
    System sys;
    Bus& bus = sys.bus;
    Rewind rewind;
    bus.write(0x4200, 1);
    rewind.push(sys.saveState());
    bus.advance(1);
    const auto idle = sys.saveState();
    rewind.push(idle);
    while (bus.vLine() < 225 || bus.hClock() < 300) bus.advance(1);
    expect((bus.read(0x4212) & 1) != 0, "auto-joy: rewind fixture reaches an active poll");
    rewind.push(sys.saveState());
    std::vector<uint8_t> previous;
    expect(rewind.count() == 3 && rewind.pop(previous) && previous == idle,
           "auto-joy: in-flight checkpoint does not discard rewind history");
}

void testAutoJoyLatchWindow() {
    System sys;
    Bus& bus = sys.bus;
    const auto reach = [&](int clock) {
        while (bus.vLine() < 225 || bus.hClock() < clock) bus.advance(1);
    };
    bus.setPads(0x8000, 0);
    bus.write(0x4200, 1);
    reach(350);
    bus.write(0x4200, 0);
    expect(readBits(bus, 0, 2) == 2, "auto-joy: clearing enable releases the automatic latch immediately");
    bus.write(0x4016, 0);
    expect(readBits(bus, 0, 1) == 0, "auto-joy: $4016 cannot reassert the disabled automatic latch");
    reach(360);
    bus.write(0x4200, 1);
    expect(readBits(bus, 0, 2) == 3, "auto-joy: re-enabling within the latch window latches again");
    reach(428);
    expect(readBits(bus, 0, 2) == 2, "auto-joy: the second divider edge releases the latch");

    bus.reset();
    bus.setPads(0, 0);
    strobe(bus);
    bus.setPads(0x8000, 0);
    reach(350);
    bus.write(0x4200, 1);
    expect(!(bus.read(0x4212) & 1) && readBits(bus, 0, 2) == 0,
           "auto-joy: enabling after a disabled start does not start a poll");
}

} // namespace

int main() {
    testCounterLatch();
    testAutoJoyTiming();
    testAutoJoyRewind();
    testAutoJoyLatchWindow();
    System sys;
    Bus& bus = sys.bus;
    bus.reset();

    // a pad: 16 bits, then ones
    bus.setPads(0x8C30, 0);
    strobe(bus);
    expect(readBits(bus, 0, 16) == 0x8C30 && readBits(bus, 0, 4) == 0xF, "pad bits");

    // a mouse: buttons, speed and ID, then signed motion as direction + size
    bus.port(0).setDevice(Device::Mouse);
    PortInput m;
    m.dx = 5;
    m.dy = -3;
    m.buttons = PortInput::MouseLeft;
    bus.setInput(0, m);
    strobe(bus);
    uint32_t word = readBits(bus, 0, 32);
    expect((word >> 16) == 0x0041, "mouse: left button and ID");
    expect(((word >> 8) & 0xFF) == 0x83 && (word & 0xFF) == 0x05, "mouse: up 3, right 5");
    expect(readBits(bus, 0, 1) == 1, "mouse: ones after 32 bits");
    bus.setInput(0, PortInput{});
    strobe(bus);
    word = readBits(bus, 0, 32);
    expect((word & 0xFFFF) == 0x8000, "mouse: motion cleared, direction kept");
    // motion that's never read piles up
    m.dx = 100;
    m.dy = 0;
    bus.setInput(0, m);
    bus.setInput(0, m);
    strobe(bus);
    word = readBits(bus, 0, 32);
    expect((word & 0x7F) == 127, "mouse: big moves saturate");
    // a clock while strobed steps the speed setting
    bus.write(0x4016, 1);
    bus.read(0x4016);
    bus.write(0x4016, 0);
    strobe(bus);
    word = readBits(bus, 0, 16);
    expect(((word >> 4) & 3) == 1, "mouse: speed setting steps");

    // multitap in port 2: detection, then players 2-5
    bus.port(1).setDevice(Device::Multitap);
    PortInput tap;
    tap.pads = {0x1000, 0x0800, 0x0400, 0x0200};
    bus.setInput(1, tap);
    bus.write(0x4201, 0xFF);
    bus.write(0x4016, 1);
    const uint32_t a = readBits(bus, 1, 8, 1);
    bus.write(0x4016, 0);
    const uint32_t b = readBits(bus, 1, 8, 1);
    expect(a == 0xFF && b != 0xFF, "multitap detected");
    strobe(bus);
    expect(readBits(bus, 1, 16, 0) == 0x1000, "multitap: player 2");
    strobe(bus);
    expect(readBits(bus, 1, 16, 1) == 0x0800, "multitap: player 3");
    bus.write(0x4201, 0x7F);
    expect(readBits(bus, 1, 16, 0) == 0x0400, "multitap: player 4");
    strobe(bus);
    expect(readBits(bus, 1, 16, 1) == 0x0200, "multitap: player 5");

    // Super Scope: fire reports once per press, cursor while held
    bus.port(1).setDevice(Device::SuperScope);
    PortInput gun;
    gun.x = 100;
    gun.y = 80;
    gun.buttons = PortInput::ScopeFire;
    bus.setInput(1, gun);
    strobe(bus);
    word = readBits(bus, 1, 16);
    expect((word >> 15) == 1 && (word & 0xFF) == 0xFF, "scope: fire and ID");
    int x = 0, y = 0;
    expect(bus.port(1).scopeSees(x, y) && x == 100 && y == 80, "scope: aims while firing");
    strobe(bus);
    word = readBits(bus, 1, 16);
    expect((word >> 15) == 0, "scope: fire held reports once");
    expect((word >> 9 & 1) == 1, "scope: offscreen when it never saw the beam");
    gun.buttons = PortInput::ScopeCursor;
    bus.setInput(1, gun);
    strobe(bus);
    word = readBits(bus, 1, 16);
    expect((word >> 14 & 3) == 1, "scope: cursor held");

    // the whole frame: a latch where the gun points, through auto-read
    System machine;
    std::vector<uint8_t> rom(0x8000, 0xEA);
    rom[0x7FFC] = 0x00;
    rom[0x7FFD] = 0x80;
    const uint8_t code[] = {0x78, 0x18, 0xFB, 0xE2, 0x30, 0xA9, 0x81, 0x8D, 0x00, 0x42, 0xA9, 0xFF, 0x8D, 0x01, 0x42, 0x80, 0xFE};
    std::copy(code, code + sizeof code, rom.begin());
    const char title[] = "SCOPE TEST           ";
    std::copy(title, title + 21, rom.begin() + 0x7FC0);
    machine.cart = std::make_unique<Cartridge>();
    std::string error;
    machine.cart->loadFromMemory(rom, error);
    machine.bus.attach(machine.cart.get());
    machine.powerCycle();
    machine.bus.port(1).setDevice(Device::SuperScope);
    gun.buttons = PortInput::ScopeCursor;
    gun.x = 120;
    gun.y = 100;
    for (int f = 0; f < 4; ++f) {
        machine.bus.setInput(1, gun);
        machine.runFrame();
    }
    machine.bus.read(0x213F);    // reset the read flip-flops
    const uint16_t hl = machine.bus.read(0x213C), hh = machine.bus.read(0x213C) & 1;
    const uint16_t vl = machine.bus.read(0x213D), vh = machine.bus.read(0x213D) & 1;
    const int h = hl | hh << 8, v = vl | vh << 8;
    expect(h == 120 + 40 && v == 101, "scope latches the counters where it points");
    expect(((machine.bus.read(0x421B) >> 6) & 1) == 1, "auto-read sees the cursor button");

    // single-shot fire must latch on the same frame it is pressed, not report offscreen
    machine.powerCycle();
    machine.bus.port(1).setDevice(Device::SuperScope);
    machine.bus.setInput(1, PortInput{});
    machine.runFrame();
    while (machine.bus.vLine() != 0) machine.bus.advance(4);
    machine.bus.read(0x213F);
    PortInput shot;
    shot.buttons = PortInput::ScopeFire;
    shot.x = 140;
    shot.y = 90;
    machine.bus.setInput(1, shot);
    machine.runFrame();
    const uint8_t stat = machine.bus.read(0x213F);
    const uint16_t shl = machine.bus.read(0x213C), shh = machine.bus.read(0x213C) & 1;
    const uint16_t svl = machine.bus.read(0x213D), svh = machine.bus.read(0x213D) & 1;
    while (machine.bus.vLine() < 229) machine.bus.advance(4);
    const uint8_t sbits = machine.bus.read(0x421B);
    expect((stat & 0x40) != 0, "scope: single-shot fire latches PPU counters on the press frame");
    expect((shl | shh << 8) == 140 + 40 && (svl | svh << 8) == 91, "scope: single-shot fire latches aim coords");
    expect((sbits & 0x80) != 0 && (sbits & 0x02) == 0, "scope: single-shot fire reports on-screen");

    if (failures) return 1;
    std::printf("controller_test: ok\n");
    return 0;
}
