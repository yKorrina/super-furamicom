#include "spc7110.hpp"

#include "clock.hpp"
#include "mirror.hpp"
#include "state.hpp"

namespace {

// probability state machine shared by every context
constexpr uint8_t kProb[53] = {
    90, 37, 17, 8,  3,  1,  90, 63, 44, 32, 23, 17, 12, 9,  7,  5,  4,  3,  2,  90, 72, 58, 46, 38, 31, 25, 21,
    17, 14, 11, 9,  8,  7,  5,  4,  4,  3,  2,  2,  88, 77, 67, 59, 52, 46, 41, 37, 86, 79, 71, 65, 60, 55};
constexpr uint8_t kNextLps[53] = {
    1,  6,  8,  10, 12, 15, 7,  19, 21, 22, 23, 25, 26, 28, 29, 31, 32, 34, 35, 20, 39, 40, 42, 44, 45, 46, 25,
    26, 26, 27, 28, 29, 30, 31, 33, 33, 34, 35, 36, 39, 47, 48, 49, 50, 51, 44, 45, 47, 47, 48, 49, 50, 51};
constexpr uint8_t kNextMps[53] = {
    1,  2,  3,  4,  5,  5,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 5,  20, 21, 22, 23, 24, 25, 26, 27,
    28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 5,  40, 41, 42, 43, 44, 45, 46, 24, 48, 49, 50, 51, 52, 43};
constexpr uint8_t kMode2Context[15] = {0, 0, 0, 15, 17, 19, 21, 23, 25, 25, 25, 25, 25, 27, 29};

int neighbours(uint8_t a, uint8_t b, uint8_t c) {
    if (a == b && b == c) return 0;
    if (a == b) return 1;
    if (b == c) return 2;
    if (a == c) return 3;
    return 4;
}

// move `value` to the front of `list`, sliding the others back
void toFront(uint8_t* list, uint8_t value) {
    uint8_t x = value;
    for (int m = 0; m < 16; ++m) {
        const uint8_t t = list[m];
        list[m] = x;
        x = t;
        if (x == value) return;
    }
}

uint32_t extend16(uint16_t v) { return (uint32_t)(int32_t)(int16_t)v; }
uint32_t extend8(uint8_t v) { return (uint32_t)(int32_t)(int8_t)v; }

} // namespace

// ---------------------------------------------------------------- RTC-4513

RTC4513::RTC4513() {
    sim_seconds = clock_util::hostSeconds();
}

void RTC4513::reset() {
    step = Step::Off;
    index = 0;
}

void RTC4513::setOffset(int64_t seconds) {
    offset_seconds = seconds;
    sim_seconds = clock_util::hostSeconds() + offset_seconds;
    sim_clocks = 0;
}

void RTC4513::run(int64_t master_clocks) {
    sim_clocks += master_clocks;
    while (sim_clocks >= clock_util::kMasterClockHz) {
        sim_clocks -= clock_util::kMasterClockHz;
        ++sim_seconds;
    }
}

void RTC4513::latch() {
    const int64_t now = sim_seconds;
    const int64_t days = now >= 0 ? now / 86400 : (now - 86399) / 86400;
    const int64_t secs = now - days * 86400;
    int64_t year;
    int month, day;
    clock_util::civilFromDays(days, year, month, day);
    const int s = (int)(secs % 60), mi = (int)(secs / 60 % 60);
    int h = (int)(secs / 3600);
    bool pm = h >= 12;
    if (!(regs[15] & 4)) {          // 12-hour clock
        h %= 12;
        if (h == 0) h = 12;
    } else {
        pm = false;
    }
    const int yy = (int)(year % 100);
    const int week = (int)(((days + 4) % 7 + 7 + week_shift) % 7);
    regs[0] = (uint8_t)(s % 10);
    regs[1] = (uint8_t)(s / 10);
    regs[2] = (uint8_t)(mi % 10);
    regs[3] = (uint8_t)(mi / 10);
    regs[4] = (uint8_t)(h % 10);
    regs[5] = (uint8_t)(h / 10 | (pm ? 4 : 0));
    regs[6] = (uint8_t)(day % 10);
    regs[7] = (uint8_t)(day / 10);
    regs[8] = (uint8_t)(month % 10);
    regs[9] = (uint8_t)(month / 10);
    regs[10] = (uint8_t)(yy % 10);
    regs[11] = (uint8_t)(yy / 10);
    regs[12] = (uint8_t)week;
}

void RTC4513::restoreSettings(const uint8_t* bytes) {
    regs[13] = bytes[0] & 0x0F;
    regs[14] = bytes[1] & 0x0F;
    regs[15] = bytes[2] & 0x06;
    week_shift = (int8_t)(bytes[3] % 7);
}

void RTC4513::commit() {
    wrote_time = false;
    const auto bcd = [&](int lo, int hi, int hi_mask) { return regs[lo] % 10 + (regs[hi] & hi_mask) * 10; };
    const int s = bcd(0, 1, 7), mi = bcd(2, 3, 7);
    int h = bcd(4, 5, 3);
    if (!(regs[15] & 4)) {
        h %= 12;
        if (regs[5] & 4) h += 12;
    }
    const int day = bcd(6, 7, 3), month = bcd(8, 9, 1);
    const int yy = regs[10] % 10 + regs[11] % 10 * 10;
    if (month < 1 || month > 12 || day < 1 || day > 31 || h > 23 || mi > 59 || s > 59) return;
    const int64_t year = yy >= 70 ? 1900 + yy : 2000 + yy;
    const int64_t days = clock_util::daysFromCivil(year, month, day);
    const int64_t when = days * 86400 + h * 3600 + mi * 60 + s;
    sim_seconds = when;
    sim_clocks = 0;
    offset_seconds = when - clock_util::hostSeconds();
    const int ours = (int)(((days + 4) % 7 + 7) % 7);
    week_shift = (int8_t)(((regs[12] & 7) - ours + 7) % 7);
}

void RTC4513::select(bool on) {
    if (on) {
        if (step == Step::Off) {
            step = Step::Command;
            latch();
        }
        return;
    }
    if (wrote_time) commit();
    step = Step::Off;
    regs[15] &= 0x06;               // TEST and RESET clear when deselected
}

uint8_t RTC4513::read() {
    if (step != Step::Read) return 0;
    uint8_t v = regs[index];
    if (index == 1) v &= 0x07;      // time never lost
    if (index == 3 || index == 7 || index == 12) v &= 0x07;
    if (index == 5) v &= 0x07;
    if (index == 13) v &= 0x0B;     // no interrupt pending
    index = (index + 1) & 15;
    return v;
}

void RTC4513::write(uint8_t v) {
    v &= 0x0F;
    switch (step) {
    case Step::Command:
        if (v == 0x03 || v == 0x0C) {
            writing = v == 0x03;
            step = Step::Index;
        } else {
            step = Step::Off;
        }
        break;
    case Step::Index:
        index = v;
        step = writing ? Step::Write : Step::Read;
        break;
    case Step::Write:
        if (index < 13) wrote_time = true;
        if (index == 15 && (v & 1)) {   // RESET: seconds back to zero
            regs[0] = regs[1] = 0;
            wrote_time = true;
        }
        if (index == 13 && (v & 8)) {   // 30-second adjust
            const int s = regs[0] + regs[1] * 10;
            regs[0] = regs[1] = 0;
            if (s >= 30) {
                int mi = regs[2] + (regs[3] & 7) * 10 + 1;
                if (mi < 60) {
                    regs[2] = (uint8_t)(mi % 10);
                    regs[3] = (uint8_t)(mi / 10);
                }
            }
            wrote_time = true;
            v &= 7;
        }
        regs[index] = v;
        index = (index + 1) & 15;
        break;
    default:
        break;
    }
}

void RTC4513::serialize(State& s) {
    s.tag("R4513");
    s.all(step, index, regs, offset_seconds, week_shift, writing, wrote_time);
    if (!s.saving) {
        index &= 15;
        sim_seconds = clock_util::hostSeconds() + offset_seconds;
        sim_clocks = 0;
    }
}

void RTC4513::serializeClock(State& s) {
    s.tag("RCLK");
    s.all(sim_seconds, sim_clocks);
    if (!s.saving && (sim_clocks < 0 || sim_clocks >= clock_util::kMasterClockHz)) s.ok = false;
}

// ---------------------------------------------------------------- SPC7110

SPC7110::SPC7110(const std::vector<uint8_t>& rom, std::vector<uint8_t>& sram, bool with_rtc)
    : rom(rom), sram(sram), has_rtc(with_rtc) {
    data_size = rom.size() > 0x100000 ? rom.size() - 0x100000 : 0;
    std::size_t window = 1;
    while (window < data_size) window <<= 1;
    data_mask = window - 1;
    reset();
}

void SPC7110::reset() {
    dir_base = 0;
    dir_index = 0;
    dec_offset = 0;
    r4807 = r4808 = 0;
    dec_length = 0;
    dec_mode_reg = 0;
    dec_status = 0;
    ptr = 0;
    adjust = 0;
    step = 0;
    port_mode = 0;
    adjust_written = 0;
    port_on = dec_on = false;
    dividend.fill(0);
    multiplier.fill(0);
    divisor.fill(0);
    result.fill(0);
    remainder.fill(0);
    math_mode = 0;
    math_status = 0;
    sram_enable = 0;
    data_bank = {{0, 1, 2}};
    r4834 = 0;
    rtc_select = 0;
    dec = Decoder{};
    clock.reset();
}

uint8_t SPC7110::dataRom(uint32_t offset) const {
    if (data_size == 0) return 0x00;
    const unsigned size_code = r4834 & 3;
    if (size_code != 3 && (offset & 0x400000)) return 0x00;
    const uint32_t mask = (0x100000u << size_code) - 1;
    return rom[0x100000 + mirrorOffset(offset & mask & data_mask, data_size)];
}

uint8_t SPC7110::mappedRom(uint8_t bank, uint16_t addr) const {
    // bank is $C0-$FF here
    if (bank < 0xD0) {
        const std::size_t program = rom.size() < 0x100000 ? rom.size() : 0x100000;
        return rom[((std::size_t)(bank & 0x0F) << 16 | addr) % program];
    }
    const uint32_t chunk = data_bank[(bank - 0xD0) >> 4] & 7;
    return dataRom(chunk << 20 | (uint32_t)(bank & 0x0F) << 16 | addr);
}

// One binary decision of the adaptive arithmetic decoder.
int SPC7110::core(int con, int decoded) {
    decoded = (decoded << 1) ^ dec.ctx_invert[con];
    const int state = dec.ctx_index[con];
    dec.top = (uint8_t)(dec.top - kProb[state]);
    if ((dec.val >> 8) > dec.top) {
        dec.val = (uint16_t)(dec.val - ((dec.top + 1) << 8));
        dec.top = (uint8_t)(kProb[state] - 1);
        if (dec.top > 79) dec.ctx_invert[con] ^= 1;
        decoded ^= 1;
        dec.ctx_index[con] = kNextLps[state];
    } else if (dec.top <= 126) {
        dec.ctx_index[con] = kNextMps[state];
    }
    while (dec.top <= 126) {
        if (dec.in_count == 0) {
            dec.val = (uint16_t)((dec.val & 0xFF00) | dataRom(dec.src++));
            dec.in_count = 8;
        }
        dec.top = (uint8_t)((dec.top << 1) + 1);
        dec.val = (uint16_t)(dec.val << 1);
        --dec.in_count;
    }
    return decoded;
}

// Pixels are coded as ranks in a most-recently-seen list built from the
// pixel to the left (a), the one above (b) and the previous above (c).
uint8_t SPC7110::pixelOrder(uint8_t a, uint8_t b, int bits, int decoded) {
    toFront(dec.order.data(), a);
    uint8_t real[16];
    for (int m = 0; m < 16; ++m) real[m] = dec.order[m];
    toFront(real, dec.c);
    toFront(real, b);
    toFront(real, a);
    dec.c = b;
    (void)bits;
    return real[decoded];
}

void SPC7110::startDecompression(int mode, uint32_t source) {
    dec = Decoder{};
    dec.mode = mode;
    dec.src = source;
    dec.val = (uint16_t)(dataRom(dec.src++) << 8);
    for (int i = 0; i < 16; ++i) dec.order[i] = (uint8_t)i;
}

uint8_t SPC7110::decodeByte() {
    switch (dec.mode) {
    case 0: {
        for (int half = 0; half < 2; ++half) {
            const int base = half * 15;
            int d = core(base, 0);
            d = core(base + 1 + d, d);
            d = core(base + 3 + d, d);
            d = core(base + 7 + d, d);
            dec.out = (dec.out << 4) ^ (((dec.out >> 12) ^ (uint32_t)d) & 0x0F);
        }
        return (uint8_t)dec.out;
    }
    case 1: {
        if (dec.buf_index++ & 1) return dec.plane1;
        for (int px = 0; px < 8; ++px) {
            const uint8_t a = (uint8_t)((dec.out >> 2) & 3);
            const uint8_t b = (uint8_t)((dec.out >> 14) & 3);
            int con = neighbours(a, b, dec.c);
            int d = core(con, 0);
            d = core(con * 2 + 5 + d, d);
            dec.out = (dec.out << 2) + pixelOrder(a, b, 2, d);
        }
        uint8_t p0 = 0, p1 = 0;
        for (int i = 0; i < 8; ++i) {
            p0 = (uint8_t)(p0 << 1 | ((dec.out >> (15 - 2 * i)) & 1));
            p1 = (uint8_t)(p1 << 1 | ((dec.out >> (14 - 2 * i)) & 1));
        }
        dec.plane1 = p1;
        return p0;
    }
    default: {
        const uint32_t at = dec.buf_index++;
        if (at & 0x10) return dec.planes[at & 0x0F];
        if (at & 1) return dec.plane1;
        for (int px = 0; px < 8; ++px) {
            const uint8_t a = (uint8_t)(dec.out & 0x0F);
            const uint8_t b = (uint8_t)((dec.out >> 28) & 0x0F);
            const int first = core(0, 0);
            int d = core(first + 1, first);
            const int con = first ? d + 11 : neighbours(a, b, dec.c) + 3 + d * 5;
            d = core(con, d);
            d = core(kMode2Context[con] + (d & 1), d);
            dec.out = (dec.out << 4) + pixelOrder(a, b, 4, d);
        }
        uint8_t p[4] = {};
        for (int i = 0; i < 8; ++i)
            for (int k = 0; k < 4; ++k) p[k] = (uint8_t)(p[k] << 1 | ((dec.out >> (31 - 4 * i - k)) & 1));
        dec.planes[at & 0x0F] = p[2];
        dec.planes[(at & 0x0F) + 1] = p[3];
        dec.plane1 = p[1];
        return p[0];
    }
    }
}

uint8_t SPC7110::nextDecompressed() {
    return dec_on ? decodeByte() : 0x00;
}

void SPC7110::beginFromDirectory() {
    const uint32_t entry = dir_base + (uint32_t)dir_index * 4;
    const int mode = dataRom(entry) & 3;
    const uint32_t source = (uint32_t)dataRom(entry + 1) << 16 | (uint32_t)dataRom(entry + 2) << 8 | dataRom(entry + 3);
    startDecompression(mode == 3 ? 0 : mode, source);
    // the offset counts bytes in mode 0, byte pairs in mode 1, quads in mode 2
    uint32_t skip = dec_offset;
    if (mode == 1) skip <<= 1;
    if (mode == 2) skip <<= 2;
    while (skip--) decodeByte();
    dec_on = true;
    dec_status = 0x80;
}

uint32_t SPC7110::signedStep() const {
    return (port_mode & 4) ? extend16(step) : step;
}

uint32_t SPC7110::signedAdjust() const {
    return (port_mode & 8) ? extend16(adjust) : adjust;
}

// $4810: read at the pointer (plus the adjust value if enabled), then step
// either the pointer or the adjust value
uint8_t SPC7110::portRead() {
    if (!port_on) return 0x00;
    uint32_t at = ptr;
    if (port_mode & 2) at += signedAdjust();
    const uint8_t v = dataRom(at & 0xFFFFFF);
    const uint32_t inc = (port_mode & 1) ? signedStep() : 1;
    if (port_mode & 0x10) adjust = (uint16_t)(adjust + inc);
    else ptr = (ptr + inc) & 0xFFFFFF;
    return v;
}

// $481A: read at pointer + adjust; mode 3 then moves the pointer there
uint8_t SPC7110::adjustedRead() {
    if (!port_on) return 0x00;
    const uint8_t v = dataRom((ptr + signedAdjust()) & 0xFFFFFF);
    if (((port_mode >> 5) & 3) == 3) ptr = (ptr + signedAdjust()) & 0xFFFFFF;
    return v;
}

void SPC7110::adjustWritten(int which) {
    adjust_written |= (uint8_t)(1 << which);
    if (adjust_written != 3) return;
    adjust_written = 0;
    port_on = true;
    switch ((port_mode >> 5) & 3) {
    case 1: ptr = (ptr + ((port_mode & 8) ? extend8((uint8_t)adjust) : (uint8_t)adjust)) & 0xFFFFFF; break;
    case 2: ptr = (ptr + signedAdjust()) & 0xFFFFFF; break;
    default: break;
    }
}

void SPC7110::multiply() {
    const uint16_t a = (uint16_t)(dividend[0] | dividend[1] << 8);
    const uint16_t b = (uint16_t)(multiplier[0] | multiplier[1] << 8);
    const uint32_t r = (math_mode & 1) ? (uint32_t)((int32_t)(int16_t)a * (int32_t)(int16_t)b) : (uint32_t)a * b;
    for (int i = 0; i < 4; ++i) result[i] = (uint8_t)(r >> (i * 8));
    math_status = 0;
}

void SPC7110::divide() {
    const uint32_t n = (uint32_t)dividend[0] | (uint32_t)dividend[1] << 8 | (uint32_t)dividend[2] << 16 | (uint32_t)dividend[3] << 24;
    const uint16_t d = (uint16_t)(divisor[0] | divisor[1] << 8);
    uint32_t q = 0;
    uint16_t r = (uint16_t)n;
    if (d != 0) {
        if (math_mode & 1) {
            const int64_t sn = (int32_t)n, sd = (int16_t)d;
            q = (uint32_t)(sn / sd);
            r = (uint16_t)(sn % sd);
        } else {
            q = n / d;
            r = (uint16_t)(n % d);
        }
    }
    for (int i = 0; i < 4; ++i) result[i] = (uint8_t)(q >> (i * 8));
    remainder[0] = (uint8_t)r;
    remainder[1] = (uint8_t)(r >> 8);
    math_status = 0;
}

bool SPC7110::read(uint32_t address, uint8_t& v) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (bank == 0x50) {
        v = nextDecompressed();
        --dec_length;
        return true;
    }
    if (bank >= 0x40 && bank < 0x80) {
        v = mappedRom(bank | 0x80, a);
        return true;
    }
    if (bank >= 0xC0) {
        v = mappedRom(bank, a);
        return true;
    }
    if (a >= 0x8000) {
        v = mappedRom(0xC0 | (bank & 0x3F), a);
        return true;
    }
    if (a >= 0x6000) {
        if (!(sram_enable & 0x80) || sram.empty()) return false;
        v = sram[(a - 0x6000) % sram.size()];
        return true;
    }
    if (a < 0x4800 || a > 0x4842) return false;
    switch (a) {
    case 0x4800: v = nextDecompressed(); --dec_length; return true;
    case 0x4801: v = (uint8_t)dir_base; return true;
    case 0x4802: v = (uint8_t)(dir_base >> 8); return true;
    case 0x4803: v = (uint8_t)(dir_base >> 16); return true;
    case 0x4804: v = dir_index; return true;
    case 0x4805: v = (uint8_t)dec_offset; return true;
    case 0x4806: v = (uint8_t)(dec_offset >> 8); return true;
    case 0x4807: v = r4807; return true;
    case 0x4808: v = r4808; return true;
    case 0x4809: v = (uint8_t)dec_length; return true;
    case 0x480A: v = (uint8_t)(dec_length >> 8); return true;
    case 0x480B: v = dec_mode_reg; return true;
    case 0x480C: v = dec_status; return true;
    case 0x4810: v = portRead(); return true;
    case 0x4811: v = (uint8_t)ptr; return true;
    case 0x4812: v = (uint8_t)(ptr >> 8); return true;
    case 0x4813: v = (uint8_t)(ptr >> 16); return true;
    case 0x4814: v = (uint8_t)adjust; return true;
    case 0x4815: v = (uint8_t)(adjust >> 8); return true;
    case 0x4816: v = (uint8_t)step; return true;
    case 0x4817: v = (uint8_t)(step >> 8); return true;
    case 0x4818: v = port_mode; return true;
    case 0x481A: v = adjustedRead(); return true;
    case 0x4820: case 0x4821: case 0x4822: case 0x4823: v = dividend[a - 0x4820]; return true;
    case 0x4824: case 0x4825: v = multiplier[a - 0x4824]; return true;
    case 0x4826: case 0x4827: v = divisor[a - 0x4826]; return true;
    case 0x4828: case 0x4829: case 0x482A: case 0x482B: v = result[a - 0x4828]; return true;
    case 0x482C: case 0x482D: v = remainder[a - 0x482C]; return true;
    case 0x482E: v = math_mode; return true;
    case 0x482F: v = math_status; return true;
    case 0x4830: v = sram_enable; return true;
    case 0x4831: case 0x4832: case 0x4833: v = data_bank[a - 0x4831]; return true;
    case 0x4834: v = r4834; return true;
    case 0x4840: v = rtc_select; return true;
    case 0x4841: v = has_rtc ? clock.read() : 0; return true;
    case 0x4842: v = 0x80; return true;
    default: return false;
    }
}

bool SPC7110::write(uint32_t address, uint8_t v) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (bank >= 0x40 && !(bank >= 0x80 && bank < 0xC0)) return false;
    if (a >= 0x8000) return false;
    if (a >= 0x6000) {
        if (!(sram_enable & 0x80) || sram.empty()) return false;
        sram[(a - 0x6000) % sram.size()] = v;
        return true;
    }
    if (a < 0x4800 || a > 0x4842) return false;
    switch (a) {
    case 0x4801: dir_base = (dir_base & 0xFFFF00) | v; break;
    case 0x4802: dir_base = (dir_base & 0xFF00FF) | (uint32_t)v << 8; break;
    case 0x4803: dir_base = (dir_base & 0x00FFFF) | (uint32_t)v << 16; break;
    case 0x4804: dir_index = v; break;
    case 0x4805: dec_offset = (uint16_t)((dec_offset & 0xFF00) | v); break;
    case 0x4806:
        dec_offset = (uint16_t)((dec_offset & 0x00FF) | v << 8);
        dec_status = 0;
        beginFromDirectory();
        break;
    case 0x4807: r4807 = v; break;
    case 0x4808: r4808 = v; break;
    case 0x4809: dec_length = (uint16_t)((dec_length & 0xFF00) | v); break;
    case 0x480A: dec_length = (uint16_t)((dec_length & 0x00FF) | v << 8); break;
    case 0x480B: dec_mode_reg = v; break;
    case 0x4811: ptr = (ptr & 0xFFFF00) | v; break;
    case 0x4812: ptr = (ptr & 0xFF00FF) | (uint32_t)v << 8; break;
    case 0x4813:
        ptr = (ptr & 0x00FFFF) | (uint32_t)v << 16;
        if (v) port_on = true;
        break;
    case 0x4814: adjust = (uint16_t)((adjust & 0xFF00) | v); adjustWritten(0); break;
    case 0x4815: adjust = (uint16_t)((adjust & 0x00FF) | v << 8); adjustWritten(1); break;
    case 0x4816: step = (uint16_t)((step & 0xFF00) | v); break;
    case 0x4817: step = (uint16_t)((step & 0x00FF) | v << 8); break;
    case 0x4818: port_mode = v & 0x7F; break;
    case 0x4820: case 0x4821: case 0x4822: case 0x4823: dividend[a - 0x4820] = v; break;
    case 0x4824: multiplier[0] = v; break;
    case 0x4825: multiplier[1] = v; multiply(); break;
    case 0x4826: divisor[0] = v; break;
    case 0x4827: divisor[1] = v; divide(); break;
    case 0x482E: math_mode = v & 1; break;
    case 0x4830: sram_enable = v; break;
    case 0x4831: case 0x4832: case 0x4833: data_bank[a - 0x4831] = v; break;
    case 0x4834: r4834 = v; break;
    case 0x4840:
        rtc_select = v & 1;
        if (has_rtc) clock.select(v & 1);
        break;
    case 0x4841: if (has_rtc) clock.write(v); break;
    default: break;
    }
    return true;
}

void SPC7110::serialize(State& s) {
    s.tag("7110");
    s.all(dir_base, dir_index, dec_offset, r4807, r4808, dec_length, dec_mode_reg, dec_status);
    s.all(ptr, adjust, step, port_mode, adjust_written, port_on, dec_on);
    s.all(dividend, multiplier, divisor, result, remainder, math_mode, math_status);
    s.all(sram_enable, data_bank, r4834, rtc_select);
    s.all(dec.mode, dec.src, dec.val, dec.top, dec.in_count, dec.out, dec.buf_index, dec.c, dec.plane1, dec.planes, dec.order,
          dec.ctx_index, dec.ctx_invert);
    if (!s.saving) {
        if (dec.mode < 0 || dec.mode > 2) dec.mode = 0;
        for (uint8_t& idx : dec.ctx_index) if (idx >= 53) idx = 0;
    }
    if (has_rtc) clock.serialize(s);
}
