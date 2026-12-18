#include "apu.hpp"
#include "state.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {

// The 64-byte boot program that the S-SMP maps at $FFC0. It waits for the
// main CPU to start a transfer on the ports, copies the data into sound RAM
// and jumps to it.
const uint8_t kBootROM[64] = {
    0xCD, 0xEF, 0xBD, 0xE8, 0x00, 0xC6, 0x1D, 0xD0,
    0xFC, 0x8F, 0xAA, 0xF4, 0x8F, 0xBB, 0xF5, 0x78,
    0xCC, 0xF4, 0xD0, 0xFB, 0x2F, 0x19, 0xEB, 0xF4,
    0xD0, 0xFC, 0x7E, 0xF4, 0xD0, 0x0B, 0xE4, 0xF5,
    0xCB, 0xF4, 0xD7, 0x00, 0xFC, 0xD0, 0xF3, 0xAB,
    0x01, 0x10, 0xEF, 0x7E, 0xF4, 0x10, 0xEB, 0xBA,
    0xF6, 0xDA, 0x00, 0xBA, 0xF4, 0xC4, 0xF4, 0xDD,
    0x5D, 0xD0, 0xDB, 0x1F, 0x00, 0x00, 0xC0, 0xFF,
};

} // namespace

APU::APU() {
    core.connectBus(this);
    dsp.attachRAM(aram.data());
    reset();
}

void APU::reset() {
    // sound RAM powers up with a loose pattern rather than zeros; a few
    // drivers read uninitialised bytes, so keep it deterministic
    for (std::size_t i = 0; i < aram.size(); ++i) aram[i] = (i & 0x20) ? 0xFF : 0x00;
    to_smp.fill(0);
    to_cpu.fill(0);
    for (auto& t : timers) t = TimerState{};
    dsp_addr = 0;
    aux[0] = aux[1] = 0;
    ipl_visible = true;
    cycle = 0;
    debt = 0;
    dsp.reset();
    core.reset();
    clearAudio();
    samples_made = 0;
    dropped_frames = 0;
    peak = 0;
}

void APU::sync() {
    while (debt > 0) {
        const int used = core.step();
        debt -= (int64_t)used * master_hz;
    }
}

void APU::tick() {
    ++cycle;
    if ((cycle & 15) == 0) {
        for (int n = 0; n < 3; ++n) {
            TimerState& t = timers[n];
            if (n < 2 && (cycle & 127) != 0) continue;   // timers 0/1 run at 8 kHz, timer 2 at 64 kHz
            if (!t.enabled) continue;
            if (++t.stage >= t.target) {
                t.stage = 0;
                t.counter = (uint8_t)((t.counter + 1) & 0x0F);
            }
        }
    }
    if ((cycle & 31) == 0) {
        int16_t l, r;
        dsp.sample(l, r);
        if (extra) {
            int ml = l, mr = r;
            extra->mixSample(ml, mr);
            l = (int16_t)std::clamp(ml, -32768, 32767);
            r = (int16_t)std::clamp(mr, -32768, 32767);
        }
        ++samples_made;
        stage[stage_count * 2] = l;
        stage[stage_count * 2 + 1] = r;
        if (++stage_count == kStageFrames) flushStage();
    }
}

void APU::setCapture(std::vector<int16_t>* sink) {
    flushStage();
    capture = sink;
}

void APU::queueSamples(const std::vector<int16_t>& stereo) {
    pushFrames(stereo.data(), stereo.size() / 2);
}

void APU::flushStage() {
    if (capture) capture->insert(capture->end(), stage.begin(), stage.begin() + (std::ptrdiff_t)(stage_count * 2));
    else pushFrames(stage.data(), stage_count);
    stage_count = 0;
}

void APU::pushFrames(const int16_t* stereo, std::size_t frames) {
    std::lock_guard<std::mutex> guard(fifo_lock);
    for (std::size_t i = 0; i < frames; ++i) {
        const int16_t l = stereo[i * 2], r = stereo[i * 2 + 1];
        if (fifo_count == kFifoFrames) {                  // consumer fell behind: drop oldest
            fifo_read = (fifo_read + 1) % kFifoFrames;
            --fifo_count;
            ++dropped_frames;
        }
        const std::size_t slot = (fifo_read + fifo_count) % kFifoFrames;
        fifo[slot * 2] = l;
        fifo[slot * 2 + 1] = r;
        ++fifo_count;
        scope[scope_pos] = (int16_t)((l + r) / 2);
        scope_pos = (scope_pos + 1) % kScopeSize;
        peak = std::max(peak, std::max(std::abs((int)l), std::abs((int)r)));
    }
}

std::size_t APU::takeSamples(int16_t* stereo, std::size_t frames) {
    std::lock_guard<std::mutex> guard(fifo_lock);
    const std::size_t n = std::min(frames, fifo_count);
    for (std::size_t i = 0; i < n; ++i) {
        stereo[i * 2] = fifo[fifo_read * 2];
        stereo[i * 2 + 1] = fifo[fifo_read * 2 + 1];
        fifo_read = (fifo_read + 1) % kFifoFrames;
    }
    fifo_count -= n;
    // pad an underrun with the last value to avoid a click
    const int16_t hold_l = n ? stereo[(n - 1) * 2] : 0;
    const int16_t hold_r = n ? stereo[(n - 1) * 2 + 1] : 0;
    for (std::size_t i = n; i < frames; ++i) {
        stereo[i * 2] = hold_l;
        stereo[i * 2 + 1] = hold_r;
    }
    return n;
}

std::size_t APU::bufferedFrames() const {
    std::lock_guard<std::mutex> guard(fifo_lock);
    return fifo_count;
}

void APU::clearAudio() {
    std::lock_guard<std::mutex> guard(fifo_lock);
    fifo_read = fifo_count = 0;
    stage_count = 0;
    scope.fill(0);
    scope_pos = 0;
}

void APU::copyScope(int16_t* out, std::size_t count) const {
    std::lock_guard<std::mutex> guard(fifo_lock);
    count = std::min(count, kScopeSize);
    for (std::size_t i = 0; i < count; ++i)
        out[i] = scope[(scope_pos + kScopeSize - count + i) % kScopeSize];
}

uint8_t APU::read(uint16_t address) {
    tick();
    if ((address & 0xFFF0) == 0x00F0) return readIO(address);
    if (address >= 0xFFC0 && ipl_visible) return kBootROM[address - 0xFFC0];
    return aram[address];
}

void APU::write(uint16_t address, uint8_t value) {
    tick();
    aram[address] = value;                                // RAM underneath always takes the write
    if ((address & 0xFFF0) == 0x00F0) writeIO(address, value);
}

uint8_t APU::readIO(uint16_t address) {
    switch (address) {
    case 0xF2: return dsp_addr;
    case 0xF3: return dsp.read(dsp_addr & 0x7F);
    case 0xF4: case 0xF5: case 0xF6: case 0xF7: return to_smp[address - 0xF4];
    case 0xF8: case 0xF9: return aux[address - 0xF8];
    case 0xFD: case 0xFE: case 0xFF: {
        TimerState& t = timers[address - 0xFD];
        const uint8_t v = t.counter;
        t.counter = 0;
        return v;
    }
    default: return 0x00;                                 // $F0/$F1/$FA-$FC are write-only
    }
}

void APU::writeIO(uint16_t address, uint8_t value) {
    switch (address) {
    case 0xF1:
        for (int n = 0; n < 3; ++n) {
            const bool on = value & (1 << n);
            if (on && !timers[n].enabled) {
                timers[n].stage = 0;
                timers[n].counter = 0;
            }
            timers[n].enabled = on;
        }
        if (value & 0x10) to_smp[0] = to_smp[1] = 0;
        if (value & 0x20) to_smp[2] = to_smp[3] = 0;
        ipl_visible = value & 0x80;
        break;
    case 0xF2: dsp_addr = value; break;
    case 0xF3: dsp.write(dsp_addr, value); break;
    case 0xF4: case 0xF5: case 0xF6: case 0xF7: to_cpu[address - 0xF4] = value; break;
    case 0xF8: case 0xF9: aux[address - 0xF8] = value; break;
    case 0xFA: case 0xFB: case 0xFC:
        timers[address - 0xFA].target = value ? value : 256;
        break;
    default: break;
    }
}

void APU::serialize(State& s) {
    s.tag("APU ");
    s.all(aram, to_smp, to_cpu, timers, dsp_addr, aux, ipl_visible, cycle, debt, master_hz);
    core.serialize(s);
    dsp.serialize(s);
}
