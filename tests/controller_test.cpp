// The serial protocols of the things that plug into the controller ports.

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

} // namespace

int main() {
    testCounterLatch();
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

    if (failures) return 1;
    std::printf("controller_test: ok\n");
    return 0;
}
