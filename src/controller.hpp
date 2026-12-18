// What's plugged into a controller port, and the serial protocol it speaks
// over the strobe, clock and two data lines.

#pragma once

#include <array>
#include <cstdint>

class State;

enum class Device : uint8_t { Pad, Mouse, SuperScope, Multitap, None };

// One port's input for one frame, filled in by the front end.
struct PortInput {
    std::array<uint16_t, 4> pads{};   // a pad uses pads[0]; the multitap all four
    int16_t dx = 0, dy = 0;           // mouse motion this frame, in counts
    uint8_t buttons = 0;              // see the constants below
    int16_t x = -1, y = -1;           // where the Super Scope points, in picture pixels

    static constexpr uint8_t MouseLeft = 1, MouseRight = 2;
    static constexpr uint8_t ScopeFire = 1, ScopeCursor = 2, ScopePause = 4, ScopeTurbo = 8;

    bool operator==(const PortInput& o) const {
        return pads == o.pads && dx == o.dx && dy == o.dy && buttons == o.buttons && x == o.x && y == o.y;
    }
    bool operator!=(const PortInput& o) const { return !(*this == o); }
    static PortInput pad(uint16_t p) {
        PortInput in;
        in.pads[0] = p;
        return in;
    }
};

// both ports for one frame
using Inputs = std::array<PortInput, 2>;
inline Inputs padsOnly(uint16_t p1, uint16_t p2) { return {{PortInput::pad(p1), PortInput::pad(p2)}}; }

class ControllerPort {
public:
    void setDevice(Device d);
    Device device() const { return kind; }
    void setInput(const PortInput& in);
    const PortInput& input() const { return now; }
    void reset();
    void serialize(State& s);

    // the strobe line ($4016 bit 0), and one clock pulse; `select` is the
    // port's I/O line ($4201 bit 6 or 7). Returns data1 in bit 0, data2 in bit 1.
    void strobe(bool on);
    uint8_t clock(bool select);
    // what the lines show without clocking (while the strobe is held)
    uint8_t peek(bool select) const;

    // Super Scope: the line and dot where it will see the beam this frame
    bool scopeSees(int& x, int& y) const;
    void scopeLatched() { latched = true; }

private:
    Device kind = Device::Pad;
    PortInput now;
    bool strobe_on = false;

    std::array<uint32_t, 4> shift{};  // one per pad behind a multitap
    int32_t acc_x = 0, acc_y = 0;     // mouse motion not yet read out
    uint8_t sensitivity = 0;
    bool left_dir = false, up_dir = false;

    // Super Scope
    bool fire_was = false, pause_was = false, turbo = false;
    bool aiming = false;              // fire or cursor reported at the last strobe
    bool latched = false;             // the gun saw the beam since that strobe
    bool offscreen = false;

    void load();
    static uint32_t padWord(uint16_t p) { return (uint32_t)p << 16 | 0xFFFF; }
};
