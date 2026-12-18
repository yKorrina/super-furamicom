#include "srtc.hpp"

#include "state.hpp"

#include <ctime>

namespace {

int64_t daysFromCivil(int64_t y, int m, int d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void civilFromDays(int64_t z, int64_t& y, int& m, int& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    d = (int)(doy - (153 * mp + 2) / 5 + 1);
    m = (int)(mp < 10 ? mp + 3 : mp - 9);
    y = yoe + era * 400 + (m <= 2);
}

} // namespace

void SRTC::reset() {
    mode = Mode::Idle;
    index = -1;
}

int64_t SRTC::hostSeconds() {
    const std::time_t t = std::time(nullptr);
    const std::tm* lt = std::localtime(&t);
    if (!lt) return (int64_t)t;
    return daysFromCivil(lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday) * 86400 + lt->tm_hour * 3600 + lt->tm_min * 60 + lt->tm_sec;
}

void SRTC::latch() {
    const int64_t now = hostSeconds() + offset_seconds;
    const int64_t days = now >= 0 ? now / 86400 : (now - 86399) / 86400;
    const int64_t secs = now - days * 86400;
    int64_t year;
    int month, day;
    civilFromDays(days, year, month, day);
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
    const int64_t when = daysFromCivil(year, month, day) * 86400 + h * 3600 + mi * 60 + s;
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
}
