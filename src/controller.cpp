#include "controller.hpp"

#include "state.hpp"

#include <algorithm>
#include <cstdlib>

void ControllerPort::setDevice(Device d) {
    if (d == kind) return;
    kind = d;
    reset();
}

void ControllerPort::reset() {
    shift.fill(0xFFFFFFFF);
    acc_x = acc_y = 0;
    sensitivity = 0;
    left_dir = up_dir = false;
    fire_was = pause_was = turbo = false;
    aiming = latched = offscreen = false;
    strobe_on = false;
}

void ControllerPort::setInput(const PortInput& in) {
    now = in;
    if (kind == Device::Mouse) {
        // motion piles up until the game reads it
        acc_x = std::clamp(acc_x + in.dx, -32767, 32767);
        acc_y = std::clamp(acc_y + in.dy, -32767, 32767);
    }
}

// Fill the shift registers from the device's current state.
void ControllerPort::load() {
    switch (kind) {
    case Device::Pad:
        shift[0] = padWord(now.pads[0]);
        break;
    case Device::Multitap:
        for (int i = 0; i < 4; ++i) shift[i] = padWord(now.pads[i]);
        break;
    case Device::Mouse: {
        // the faster settings stretch quick movements
        const auto speed = [&](int32_t d) {
            const int32_t m = std::abs(d);
            if (sensitivity == 1 && m > 2) d = d * 3 / 2;
            if (sensitivity == 2 && m > 1) d = d * 2;
            return d;
        };
        const int32_t mx = speed(acc_x), my = speed(acc_y);
        if (mx) left_dir = mx < 0;
        if (my) up_dir = my < 0;
        const uint32_t cx = (uint32_t)std::min(std::abs(mx), 127), cy = (uint32_t)std::min(std::abs(my), 127);
        acc_x = acc_y = 0;
        shift[0] = (uint32_t)((now.buttons & PortInput::MouseRight) ? 1 : 0) << 23 |
                   (uint32_t)((now.buttons & PortInput::MouseLeft) ? 1 : 0) << 22 | (uint32_t)sensitivity << 20 | 1u << 16 |
                   (uint32_t)up_dir << 15 | cy << 8 | (uint32_t)left_dir << 7 | cx;
        break;
    }
    case Device::SuperScope: {
        const bool fire = now.buttons & PortInput::ScopeFire;
        const bool cursor = now.buttons & PortInput::ScopeCursor;
        const bool pause = now.buttons & PortInput::ScopePause;
        if (fire) turbo = now.buttons & PortInput::ScopeTurbo;     // the switch is read when firing
        const bool fire_bit = turbo ? fire : fire && !fire_was;
        const bool pause_bit = pause && !pause_was && !fire && !cursor;
        fire_was = fire;
        pause_was = pause;
        const bool saw_beam = latched;
        if (fire_bit || cursor) offscreen = !saw_beam;
        aiming = (fire_bit && !saw_beam) || cursor;
        latched = false;
        // eight report bits, then four more ID bits and the ID itself, all ones
        shift[0] = (uint32_t)fire_bit << 31 | (uint32_t)cursor << 30 | (uint32_t)turbo << 29 | (uint32_t)pause_bit << 28 |
                   (uint32_t)offscreen << 25 | 0x00FFFFFFu;
        break;
    }
    default:
        shift.fill(0);
        break;
    }
}

void ControllerPort::strobe(bool on) {
    const bool rising = on && !strobe_on;
    strobe_on = on;
    if (rising || on) {
        // pads follow the buttons while the strobe is held; the mouse and
        // the scope take their snapshot when it goes up
        if (kind == Device::Pad || kind == Device::Multitap || rising) load();
    }
}

uint8_t ControllerPort::clock(bool select) {
    switch (kind) {
    case Device::None:
        return 0;
    case Device::Multitap: {
        if (strobe_on) {
            load();
            return (uint8_t)((shift[0] >> 31) | 2);      // data2 reads high while strobed
        }
        const int a = select ? 0 : 2, b = select ? 1 : 3;
        const uint8_t bits = (uint8_t)((shift[a] >> 31) | (shift[b] >> 31) << 1);
        shift[a] = shift[a] << 1 | 1;
        shift[b] = shift[b] << 1 | 1;
        return bits;
    }
    case Device::Mouse:
        if (strobe_on) {
            // a clock while strobed steps the sensitivity: slow, normal, fast
            sensitivity = (uint8_t)((sensitivity + 1) % 3);
            shift[0] = (shift[0] & ~(3u << 20)) | (uint32_t)sensitivity << 20;
            return (uint8_t)(shift[0] >> 31);
        }
        break;
    default:
        if (strobe_on) {
            load();
            return (uint8_t)(shift[0] >> 31);
        }
        break;
    }
    const uint8_t bit = (uint8_t)(shift[0] >> 31);
    shift[0] = shift[0] << 1 | 1;
    return bit;
}

uint8_t ControllerPort::peek(bool select) const {
    if (kind == Device::None) return 0;
    if (kind == Device::Multitap) {
        if (strobe_on) return (uint8_t)((shift[0] >> 31) | 2);
        const int a = select ? 0 : 2, b = select ? 1 : 3;
        return (uint8_t)((shift[a] >> 31) | (shift[b] >> 31) << 1);
    }
    return (uint8_t)(shift[0] >> 31);
}

bool ControllerPort::scopeSees(int& x, int& y) const {
    if (kind != Device::SuperScope || latched) return false;
    const bool fire = now.buttons & PortInput::ScopeFire;
    const bool cursor = now.buttons & PortInput::ScopeCursor;
    const bool firing = (now.buttons & PortInput::ScopeTurbo) ? fire : (fire && !fire_was);
    if (!aiming && !firing && !cursor) return false;
    if (now.x < 0 || now.x >= 256 || now.y < 0 || now.y >= 239) return false;
    x = now.x;
    y = now.y;
    return true;
}

void ControllerPort::serialize(State& s) {
    s.tag("PORT");
    s.all(kind, strobe_on, shift, acc_x, acc_y, sensitivity, left_dir, up_dir);
    s.all(fire_was, pause_was, turbo, aiming, latched, offscreen);
}
