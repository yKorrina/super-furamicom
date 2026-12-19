#include "srtc.hpp"

#include "clock.hpp"
#include "state.hpp"

SRTC::SRTC() {
    sim_seconds = hostSeconds();
}

void SRTC::reset() {
    mode = Mode::Idle;
    index = -1;
    sim_seconds = hostSeconds() + offset_seconds;
    sim_clocks = 0;
}

void SRTC::setOffset(int64_t seconds) {
    offset_seconds = seconds;
    sim_seconds = hostSeconds() + offset_seconds;
    sim_clocks = 0;
}

void SRTC::run(int64_t master_clocks) {
    sim_clocks += master_clocks;
    while (sim_clocks >= clock_util::kMasterClockHz) {
        sim_clocks -= clock_util::kMasterClockHz;
        ++sim_seconds;
    }
}

int64_t SRTC::hostSeconds() {
    return clock_util::hostSeconds();
}

void SRTC::latch() {
    const int64_t now = sim_seconds;
    const int64_t days = now >= 0 ? now / 86400 : (now - 86399) / 86400;
    const int64_t secs = now - days * 86400;
    int64_t year;
    int month, day;
    clock_util::civilFromDays(days, year, month, day);
    const int s = (int)(secs % 60), mi = (int)(secs / 60 % 60), h = (int)(secs / 3600);
    digits = {{(uint8_t)(s % 10), (uint8_t)(s / 10), (uint8_t)(mi % 10), (uint8_t)(mi / 10), (uint8_t)(h % 10), (uint8_t)(h / 10),
               (uint8_t)(day % 10), (uint8_t)(day / 10), (uint8_t)month, (uint8_t)(year % 10), (uint8_t)(year / 10 % 10),
               (uint8_t)(year / 100 % 100 - 10), (uint8_t)(((days + 4) % 7 + 7) % 7)}};
}

void SRTC::commit() {
    const int s = digits[0] + digits[1] * 10, mi = digits[2] + digits[3] * 10, h = digits[4] + digits[5] * 10;
    const int day = digits[6] + digits[7] * 10, month = digits[8];
    const int64_t year = 1000 + digits[11] * 100 + digits[10] * 10 + digits[9];
    if (month < 1 || month > 12 || day < 1 || day > 31) return;
    const int64_t when = clock_util::daysFromCivil(year, month, day) * 86400 + h * 3600 + mi * 60 + s;
    sim_seconds = when;
    sim_clocks = 0;
    offset_seconds = when - hostSeconds();
}

uint8_t SRTC::read() {
    if (mode != Mode::Read) return 0x00;
    if (index < 0) {
        latch();
        index = 0;
        return 0x0F;
    }
    const uint8_t v = digits[index++];
    if (index >= 13) index = -1;
    return v;
}

void SRTC::write(uint8_t v) {
    v &= 0x0F;
    if (v == 0x0E) { mode = Mode::Command; return; }
    if (v == 0x0D) { mode = Mode::Read; index = -1; return; }
    switch (mode) {
    case Mode::Command:
        if (v == 0x00) { mode = Mode::Write; index = 0; }
        else mode = Mode::Idle;
        break;
    case Mode::Write:
        if (index >= 0 && index < 12) {
            digits[index++] = v;
            if (index == 12) commit();
        }
        break;
    default:
        break;
    }
}

void SRTC::serialize(State& s) {
    s.tag("SRTC");
    s.all(mode, index, digits, offset_seconds);
    if (!s.saving) {
        if (index < -1 || index >= 13) index = -1;
        sim_seconds = hostSeconds() + offset_seconds;
        sim_clocks = 0;
    }
}

void SRTC::serializeClock(State& s) {
    s.tag("SCLK");
    s.all(sim_seconds, sim_clocks);
    if (!s.saving && (sim_clocks < 0 || sim_clocks >= clock_util::kMasterClockHz)) s.ok = false;
}
