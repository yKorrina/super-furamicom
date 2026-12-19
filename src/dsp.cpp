#include "dsp.hpp"
#include "state.hpp"

#include <algorithm>

namespace {

// Contents of the S-DSP interpolation ROM (512 x 12 bits).
const int16_t kInterpTable[512] = {
    0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000,
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x002, 0x002, 0x002, 0x002, 0x002,
    0x002, 0x002, 0x003, 0x003, 0x003, 0x003, 0x003, 0x004, 0x004, 0x004, 0x004, 0x004, 0x005, 0x005, 0x005, 0x005,
    0x006, 0x006, 0x006, 0x006, 0x007, 0x007, 0x007, 0x008, 0x008, 0x008, 0x009, 0x009, 0x009, 0x00A, 0x00A, 0x00A,
    0x00B, 0x00B, 0x00B, 0x00C, 0x00C, 0x00D, 0x00D, 0x00E, 0x00E, 0x00F, 0x00F, 0x00F, 0x010, 0x010, 0x011, 0x011,
    0x012, 0x013, 0x013, 0x014, 0x014, 0x015, 0x015, 0x016, 0x017, 0x017, 0x018, 0x018, 0x019, 0x01A, 0x01B, 0x01B,
    0x01C, 0x01D, 0x01D, 0x01E, 0x01F, 0x020, 0x020, 0x021, 0x022, 0x023, 0x024, 0x024, 0x025, 0x026, 0x027, 0x028,
    0x029, 0x02A, 0x02B, 0x02C, 0x02D, 0x02E, 0x02F, 0x030, 0x031, 0x032, 0x033, 0x034, 0x035, 0x036, 0x037, 0x038,
    0x03A, 0x03B, 0x03C, 0x03D, 0x03E, 0x040, 0x041, 0x042, 0x043, 0x045, 0x046, 0x047, 0x049, 0x04A, 0x04C, 0x04D,
    0x04E, 0x050, 0x051, 0x053, 0x054, 0x056, 0x057, 0x059, 0x05A, 0x05C, 0x05E, 0x05F, 0x061, 0x063, 0x064, 0x066,
    0x068, 0x06A, 0x06B, 0x06D, 0x06F, 0x071, 0x073, 0x075, 0x076, 0x078, 0x07A, 0x07C, 0x07E, 0x080, 0x082, 0x084,
    0x086, 0x089, 0x08B, 0x08D, 0x08F, 0x091, 0x093, 0x096, 0x098, 0x09A, 0x09C, 0x09F, 0x0A1, 0x0A3, 0x0A6, 0x0A8,
    0x0AB, 0x0AD, 0x0AF, 0x0B2, 0x0B4, 0x0B7, 0x0BA, 0x0BC, 0x0BF, 0x0C1, 0x0C4, 0x0C7, 0x0C9, 0x0CC, 0x0CF, 0x0D2,
    0x0D4, 0x0D7, 0x0DA, 0x0DD, 0x0E0, 0x0E3, 0x0E6, 0x0E9, 0x0EC, 0x0EF, 0x0F2, 0x0F5, 0x0F8, 0x0FB, 0x0FE, 0x101,
    0x104, 0x107, 0x10B, 0x10E, 0x111, 0x114, 0x118, 0x11B, 0x11E, 0x122, 0x125, 0x129, 0x12C, 0x130, 0x133, 0x137,
    0x13A, 0x13E, 0x141, 0x145, 0x148, 0x14C, 0x150, 0x153, 0x157, 0x15B, 0x15F, 0x162, 0x166, 0x16A, 0x16E, 0x172,
    0x176, 0x17A, 0x17D, 0x181, 0x185, 0x189, 0x18D, 0x191, 0x195, 0x19A, 0x19E, 0x1A2, 0x1A6, 0x1AA, 0x1AE, 0x1B2,
    0x1B7, 0x1BB, 0x1BF, 0x1C3, 0x1C8, 0x1CC, 0x1D0, 0x1D5, 0x1D9, 0x1DD, 0x1E2, 0x1E6, 0x1EB, 0x1EF, 0x1F3, 0x1F8,
    0x1FC, 0x201, 0x205, 0x20A, 0x20F, 0x213, 0x218, 0x21C, 0x221, 0x226, 0x22A, 0x22F, 0x233, 0x238, 0x23D, 0x241,
    0x246, 0x24B, 0x250, 0x254, 0x259, 0x25E, 0x263, 0x267, 0x26C, 0x271, 0x276, 0x27B, 0x280, 0x284, 0x289, 0x28E,
    0x293, 0x298, 0x29D, 0x2A2, 0x2A6, 0x2AB, 0x2B0, 0x2B5, 0x2BA, 0x2BF, 0x2C4, 0x2C9, 0x2CE, 0x2D3, 0x2D8, 0x2DC,
    0x2E1, 0x2E6, 0x2EB, 0x2F0, 0x2F5, 0x2FA, 0x2FF, 0x304, 0x309, 0x30E, 0x313, 0x318, 0x31D, 0x322, 0x326, 0x32B,
    0x330, 0x335, 0x33A, 0x33F, 0x344, 0x349, 0x34E, 0x353, 0x357, 0x35C, 0x361, 0x366, 0x36B, 0x370, 0x374, 0x379,
    0x37E, 0x383, 0x388, 0x38C, 0x391, 0x396, 0x39B, 0x39F, 0x3A4, 0x3A9, 0x3AD, 0x3B2, 0x3B7, 0x3BB, 0x3C0, 0x3C5,
    0x3C9, 0x3CE, 0x3D2, 0x3D7, 0x3DC, 0x3E0, 0x3E5, 0x3E9, 0x3ED, 0x3F2, 0x3F6, 0x3FB, 0x3FF, 0x403, 0x408, 0x40C,
    0x410, 0x415, 0x419, 0x41D, 0x421, 0x425, 0x42A, 0x42E, 0x432, 0x436, 0x43A, 0x43E, 0x442, 0x446, 0x44A, 0x44E,
    0x452, 0x455, 0x459, 0x45D, 0x461, 0x465, 0x468, 0x46C, 0x470, 0x473, 0x477, 0x47A, 0x47E, 0x481, 0x485, 0x488,
    0x48C, 0x48F, 0x492, 0x496, 0x499, 0x49C, 0x49F, 0x4A2, 0x4A6, 0x4A9, 0x4AC, 0x4AF, 0x4B2, 0x4B5, 0x4B7, 0x4BA,
    0x4BD, 0x4C0, 0x4C3, 0x4C5, 0x4C8, 0x4CB, 0x4CD, 0x4D0, 0x4D2, 0x4D5, 0x4D7, 0x4D9, 0x4DC, 0x4DE, 0x4E0, 0x4E3,
    0x4E5, 0x4E7, 0x4E9, 0x4EB, 0x4ED, 0x4EF, 0x4F1, 0x4F3, 0x4F5, 0x4F6, 0x4F8, 0x4FA, 0x4FB, 0x4FD, 0x4FF, 0x500,
    0x502, 0x503, 0x504, 0x506, 0x507, 0x508, 0x50A, 0x50B, 0x50C, 0x50D, 0x50E, 0x50F, 0x510, 0x511, 0x511, 0x512,
    0x513, 0x514, 0x514, 0x515, 0x516, 0x516, 0x517, 0x517, 0x517, 0x518, 0x518, 0x518, 0x518, 0x518, 0x519, 0x519,
};

// Envelope/noise rate periods in samples; rate 0 never fires.
const uint16_t kRatePeriod[32] = {
    0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80,
    64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1,
};

inline int clamp16(int v) { return v < -32768 ? -32768 : (v > 32767 ? 32767 : v); }
inline int wrap16(int v) { return (int16_t)(uint16_t)v; }

// DSP register numbers
enum : uint8_t {
    MVOLL = 0x0C, MVOLR = 0x1C, EVOLL = 0x2C, EVOLR = 0x3C, KON = 0x4C, KOFF = 0x5C,
    FLG = 0x6C, ENDX = 0x7C, EFB = 0x0D, PMON = 0x2D, NON = 0x3D, EON = 0x4D,
    DIR = 0x5D, ESA = 0x6D, EDL = 0x7D,
};

} // namespace

void DSP::reset() {
    regs.fill(0);
    regs[FLG] = 0xE0;
    for (auto& v : voice) v = Voice{};
    rate_counter = 0;
    noise = 0x4000;
    poll_phase = false;
    kon_latch = 0;
    fir_left.fill(0);
    fir_right.fill(0);
    fir_pos = 0;
    echo_offset = 0;
    echo_length = 0;
}

void DSP::write(uint8_t address, uint8_t value) {
    if (address & 0x80) return;               // upper half is read-only mirror
    regs[address] = value;
    if (address == KON) kon_latch = value;
    if (address == ENDX) regs[ENDX] = 0;      // any write clears the end flags
}

bool DSP::rateTick(int rate) const {
    if (rate <= 0) return false;
    // the three period families are staggered against each other
    static const uint16_t offset_by_family[3] = {536, 0, 1040};
    const uint16_t offset = offset_by_family[rate % 3];
    return ((rate_counter + offset) % kRatePeriod[rate]) == 0;
}

void DSP::keyOn(int v) {
    Voice& s = voice[v];
    const uint16_t entry = (uint16_t)((regs[DIR] << 8) + vreg(v, 4) * 4);
    s.block = (uint16_t)(ram[entry] | (ram[(uint16_t)(entry + 1)] << 8));
    s.nibble_byte = 1;
    s.position = 0;
    s.prev1 = s.prev2 = 0;
    std::fill(std::begin(s.ring), std::end(s.ring), (int16_t)0);
    s.write_pos = 8;                          // first decode lands at slot 0
    s.start_delay = 5;
    s.env = 0;
    s.phase = Phase::Attack;
    s.active = true;
    regs[ENDX] &= (uint8_t)~(1 << v);
}

void DSP::decodeGroup(int v) {
    Voice& s = voice[v];
    const uint8_t header = ram[s.block];
    const int shift = header >> 4;
    const int filter = (header >> 2) & 3;

    s.write_pos = (s.write_pos + 4) % 12;
    for (int i = 0; i < 4; ++i) {
        const uint8_t byte = ram[(uint16_t)(s.block + s.nibble_byte + (i >> 1))];
        int nib = (i & 1) ? (byte & 0x0F) : (byte >> 4);
        if (nib >= 8) nib -= 16;

        int x = (shift <= 12) ? ((nib * (1 << shift)) >> 1) : (nib < 0 ? -2048 : 0);
        const int a = s.prev1, b = s.prev2;
        switch (filter) {
        case 1: x += a + ((-a) >> 4); break;                                // 15/16
        case 2: x += 2 * a + ((-3 * a) >> 5) - b + (b >> 4); break;         // 61/32, -15/16
        case 3: x += 2 * a + ((-13 * a) >> 6) - b + ((3 * b) >> 4); break;  // 115/64, -13/16
        default: break;
        }
        // clamp to 16 bits, then keep 15 (the top bit is lost on the way into the buffer)
        x = wrap16(clamp16(x) * 2) >> 1;
        s.prev2 = s.prev1;
        s.prev1 = (int16_t)x;
        s.ring[s.write_pos + i] = (int16_t)x;
    }

    s.nibble_byte += 2;
    if (s.nibble_byte > 8) {
        s.nibble_byte = 1;
        if (header & 0x01) {
            regs[ENDX] |= (uint8_t)(1 << v);
            if (!(header & 0x02)) {           // end without loop: silence the voice
                s.phase = Phase::Release;
                s.env = 0;
            }
            const uint16_t entry = (uint16_t)((regs[DIR] << 8) + vreg(v, 4) * 4 + 2);
            s.block = (uint16_t)(ram[entry] | (ram[(uint16_t)(entry + 1)] << 8));
        } else {
            s.block = (uint16_t)(s.block + 9);
        }
    }
}

int16_t DSP::interpolated(const Voice& s) const {
    const int whole = s.position >> 12;
    const auto at = [&](int k) { return (int)s.ring[(s.write_pos + whole + k + 12) % 12]; };
    if (!interpolate) return (int16_t)(clamp16(at(0) * 2) & ~1);
    const int f = (s.position >> 4) & 0xFF;
    int out = (kInterpTable[255 - f] * at(-3)) >> 10;
    out += (kInterpTable[511 - f] * at(-2)) >> 10;
    out += (kInterpTable[256 + f] * at(-1)) >> 10;
    out = wrap16(out);
    out += (kInterpTable[f] * at(0)) >> 10;
    return (int16_t)(clamp16(out) & ~1);
}

void DSP::runEnvelope(int v) {
    Voice& s = voice[v];
    int env = s.env;
    if (s.phase == Phase::Release) {
        env -= 8;
        s.env = (uint16_t)std::max(env, 0);
        return;
    }

    const uint8_t adsr1 = vreg(v, 5);
    const uint8_t adsr2 = vreg(v, 6);
    const uint8_t gain = vreg(v, 7);
    int rate = 31;
    const auto exp_down = [&] { env -= ((env - 1) >> 8) + 1; };

    if (adsr1 & 0x80) {
        switch (s.phase) {
        case Phase::Attack:
            rate = ((adsr1 & 0x0F) << 1) + 1;
            env += (rate == 31) ? 0x400 : 0x20;
            break;
        case Phase::Decay:
            rate = ((adsr1 >> 3) & 0x0E) + 16;
            exp_down();
            break;
        default:
            rate = adsr2 & 0x1F;
            exp_down();
            break;
        }
    } else if (gain & 0x80) {
        rate = gain & 0x1F;
        switch ((gain >> 5) & 3) {
        case 0: env -= 0x20; break;                           // linear down
        case 1: exp_down(); break;                            // exponential down
        case 2: env += 0x20; break;                           // linear up
        default: env += (s.env < 0x600) ? 0x20 : 0x08; break; // bent line up
        }
    } else {
        env = (gain & 0x7F) << 4;                             // direct level
    }

    // phase changes are decided every sample, even when the rate doesn't fire
    if (s.phase == Phase::Decay && (env >> 8) == (adsr2 >> 5)) s.phase = Phase::Sustain;
    if (env > 0x7FF || env < 0) {
        env = env < 0 ? 0 : 0x7FF;
        if (s.phase == Phase::Attack) s.phase = Phase::Decay;
    }
    if (rateTick(rate) || !(adsr1 & 0x80 || gain & 0x80)) s.env = (uint16_t)env;
}

int16_t DSP::echoRead(uint16_t address) const {
    return (int16_t)(ram[address] | (ram[(uint16_t)(address + 1)] << 8));
}

void DSP::echoWrite(uint16_t address, int16_t value) {
    ram[address] = (uint8_t)value;
    ram[(uint16_t)(address + 1)] = (uint8_t)((uint16_t)value >> 8);
}

void DSP::sample(int16_t& out_left, int16_t& out_right) {
    rate_counter = (rate_counter == 0) ? 0x77FF : (uint16_t)(rate_counter - 1);

    if (rateTick(regs[FLG] & 0x1F)) {
        const int feedback = (noise ^ (noise >> 1)) & 1;
        noise = (uint16_t)((noise >> 1) | (feedback << 14));
    }

    poll_phase = !poll_phase;
    if (poll_phase) {
        for (int v = 0; v < 8; ++v) {
            if (kon_latch & (1 << v)) keyOn(v);
            if (regs[KOFF] & (1 << v)) voice[v].phase = Phase::Release;
        }
        kon_latch = 0;
    }
    if (regs[FLG] & 0x80) {                   // soft reset holds every voice silent
        for (auto& s : voice) { s.phase = Phase::Release; s.env = 0; }
    }

    int main_l = 0, main_r = 0, echo_l = 0, echo_r = 0;
    for (int v = 0; v < 8; ++v) {
        Voice& s = voice[v];
        const uint8_t bit = (uint8_t)(1 << v);

        int step = ((vreg(v, 3) & 0x3F) << 8) | vreg(v, 2);
        if (v > 0 && (regs[PMON] & bit)) {
            step += ((voice[v - 1].out >> 5) * step) >> 10;
            step = std::clamp(step, 0, 0x3FFF);
        }

        int out = 0;
        if (s.start_delay > 0) {
            if (--s.start_delay == 0) decodeGroup(v);
            s.position = 0;
        } else if (s.active) {
            const int raw = (regs[NON] & bit) ? wrap16(noise * 2) : interpolated(s);
            out = ((raw * s.env) >> 11) & ~1;
            runEnvelope(v);
            const unsigned next = s.position + (unsigned)step;
            if (next >= 0x4000) decodeGroup(v);
            s.position = (uint16_t)(next & 0x3FFF);
        }

        s.out = (int16_t)out;
        regs[(v << 4) | 8] = (uint8_t)(s.env >> 4);
        regs[(v << 4) | 9] = (uint8_t)(out >> 8);

        if (!(voice_mask & bit)) continue;
        const int l = (out * (int8_t)vreg(v, 0)) >> 7;
        const int r = (out * (int8_t)vreg(v, 1)) >> 7;
        main_l = clamp16(main_l + l);
        main_r = clamp16(main_r + r);
        if (regs[EON] & bit) {
            echo_l = clamp16(echo_l + l);
            echo_r = clamp16(echo_r + r);
        }
    }

    if (echo_offset == 0) echo_length = (uint16_t)((regs[EDL] & 0x0F) * 0x800);
    const uint16_t echo_addr = (uint16_t)((regs[ESA] << 8) + echo_offset);
    fir_pos = (fir_pos + 1) & 7;
    fir_left[fir_pos] = (int16_t)(echoRead(echo_addr) >> 1);
    fir_right[fir_pos] = (int16_t)(echoRead((uint16_t)(echo_addr + 2)) >> 1);

    int fir_l = 0, fir_r = 0;
    for (int tap = 0; tap < 8; ++tap) {
        const int slot = (fir_pos + 1 + tap) & 7;            // tap 0 = oldest
        const int coef = (int8_t)regs[(tap << 4) | 0x0F];
        fir_l += (fir_left[slot] * coef) >> 6;
        fir_r += (fir_right[slot] * coef) >> 6;
        if (tap == 6) { fir_l = wrap16(fir_l); fir_r = wrap16(fir_r); }
    }
    fir_l = clamp16(fir_l) & ~1;
    fir_r = clamp16(fir_r) & ~1;

    if (!(regs[FLG] & 0x20)) {
        echoWrite(echo_addr, (int16_t)(clamp16(echo_l + ((fir_l * (int8_t)regs[EFB]) >> 7)) & ~1));
        echoWrite((uint16_t)(echo_addr + 2), (int16_t)(clamp16(echo_r + ((fir_r * (int8_t)regs[EFB]) >> 7)) & ~1));
    }
    echo_offset = (uint16_t)(echo_offset + 4);
    if (echo_offset >= echo_length) echo_offset = 0;

    int l = (main_l * (int8_t)regs[MVOLL]) >> 7;
    int r = (main_r * (int8_t)regs[MVOLR]) >> 7;
    if (echo_allowed) {
        l += (fir_l * (int8_t)regs[EVOLL]) >> 7;
        r += (fir_r * (int8_t)regs[EVOLR]) >> 7;
    }
    if (regs[FLG] & 0x40) l = r = 0;          // mute
    out_left = (int16_t)clamp16(l);
    out_right = (int16_t)clamp16(r);
}

DSP::VoiceInfo DSP::voiceInfo(int v) const {
    const Voice& s = voice[v & 7];
    VoiceInfo info;
    info.playing = s.active && (s.env > 0 || s.start_delay > 0);
    info.releasing = s.phase == Phase::Release;
    info.source = vreg(v, 4);
    info.pitch = (uint16_t)(((vreg(v, 3) & 0x3F) << 8) | vreg(v, 2));
    info.envelope = s.env;
    info.output = s.out;
    info.block_address = s.block;
    return info;
}

void DSP::serialize(State& s) {
    s.all(regs, voice, rate_counter, noise, poll_phase, kon_latch, fir_left, fir_right, fir_pos, echo_offset, echo_length);
}
