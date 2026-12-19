// The S-CPU's surroundings: address decoding, work RAM, the H/V counters,
// NMI/IRQ generation, DMA/HDMA, the multiply/divide unit and the joypad
// ports. Time is kept in master clocks (21.477 MHz NTSC).

#pragma once

#include "controller.hpp"
#include "cpu.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class State;

class PPU;
class APU;
class Cartridge;

class Bus : public CPUBus {
public:
    struct DMAChannel {
        uint8_t control = 0xFF;      // $43x0
        uint8_t bbus = 0xFF;         // $43x1
        uint16_t a_addr = 0xFFFF;    // $43x2-3
        uint8_t a_bank = 0xFF;       // $43x4
        uint16_t count = 0x0000;     // $43x5-6 (also HDMA indirect address)
        uint8_t indirect_bank = 0xFF;// $43x7
        uint16_t table = 0xFFFF;     // $43x8-9
        uint8_t line = 0xFF;         // $43xA
        uint8_t spare = 0xFF;        // $43xB / $43xF
        bool do_transfer = false;
        bool finished = true;
    };

    struct Trace {
        struct Port {
            uint8_t addr = 0, data = 0;
            bool write = false, seen = false;
        };
        uint32_t last_addr = 0;
        uint8_t last_data = 0, last_b_addr = 0, last_b_data = 0, dma_mask_frame = 0;
        bool last_write = false, last_b_write = false, nmi_seen = false, irq_seen = false;
        bool has_access = false, has_b_access = false, reset_seen = false;
        Port ppu, apu;
        std::array<uint8_t, 4096> wram_r{}, wram_w{};
        std::array<uint8_t, 65536> bus_r{}, bus_w{};
        std::array<uint8_t, 256> bbus_r{}, bbus_w{};
    };

    void setTraceEnabled(bool on);
    bool traceEnabled() const { return trace_enabled; }
    const Trace& trace() const;
    void decayTrace();

    Bus(PPU& ppu, APU& apu);

    void attach(Cartridge* cart);
    void reset();                   // power on: registers and work RAM
    void serialize(State& s);
    void softReset();               // reset button: registers only

    // What work RAM holds at power on. Real consoles come up with a mostly
    // repeating bit pattern; a few games read it before writing it.
    enum class PowerOnRAM { Pattern, Zero, Random };
    void setPowerOnRAM(PowerOnRAM fill) { power_on_ram = fill; }
    void setPAL(bool pal);
    bool isPAL() const { return lines_per_frame == 312; }

    // CPUBus
    uint8_t read(uint32_t address) override;
    void write(uint32_t address, uint8_t value) override;
    void cpuWrite(uint32_t address, uint8_t value) override;
    uint8_t readVector(uint32_t address) override;
    int accessClocks(uint32_t address) const override;
    void cycle(int clocks) override;

    int advance(int clocks);
    bool irqLine() const;
    bool takeNMI() { const bool n = nmi_edge; nmi_edge = false; return n; }
    bool frameDone() const { return frame_ready; }
    void clearFrameDone() { frame_ready = false; }
    int hClock() const { return h; }
    int vLine() const { return v; }
    uint64_t frameCount() const { return frames; }

    // input: bit 15 = B ... bit 4 = R, the order the pads shift out
    void setPads(uint16_t pad1, uint16_t pad2) {
        ports[0].setInput(PortInput::pad(pad1));
        ports[1].setInput(PortInput::pad(pad2));
    }
    void setInput(int port, const PortInput& in) { ports[port & 1].setInput(in); }
    ControllerPort& port(int n) { return ports[n & 1]; }
    // the controller ports' state, kept after everything else in a save state
    void serializePorts(State& s);
    void serializeAutoJoy(State& s);

    const uint8_t* wramData() const { return wram.data(); }
    const DMAChannel& dma(int n) const { return channels[n & 7]; }
    uint8_t hdmaEnabled() const { return hdma_enable; }
    uint8_t nmitimen() const { return irq_control; }
    uint8_t openBus() const { return mdr; }
    bool fastROM() const { return fast_rom; }
    bool hBlank() const { return h < 4 || h >= 1096; }
    bool vBlank() const { return in_vblank; }
    // peek without side effects (for the debugger views)
    uint8_t peek(uint32_t address);

private:
    PPU& ppu;
    APU& apu;
    Cartridge* cartridge = nullptr;
    Cartridge* clocked_cart = nullptr;     // only set when a chip needs time

    std::vector<uint8_t> wram;
    uint32_t wram_addr = 0;
    PowerOnRAM power_on_ram = PowerOnRAM::Pattern;
    void resetRegisters();
    uint8_t mdr = 0;

    // timing
    int h = 0, v = 0;
    int lines_per_frame = 262;
    int visible_lines = 224;
    int stall = 0;
    int event_at = 0;              // next h with something to do (0 = work it out again)
    uint64_t frames = 0;
    bool frame_ready = false;
    bool in_vblank = false;

    // interrupts
    uint8_t irq_control = 0;       // $4200
    uint16_t htime = 0x1FF, vtime = 0x1FF;
    bool nmi_flag = false;         // $4210 bit 7
    bool irq_flag = false;         // $4211 bit 7
    uint16_t irq_hold_until = 0;    // h-clock when TIMEUP can acknowledge it
    bool nmi_edge = false;
    bool nmi_poll_pending = false;

    // math unit
    uint8_t mul_a = 0xFF;
    uint16_t dividend = 0xFFFF;
    uint16_t quotient = 0, product = 0;

    // I/O
    uint8_t wrio = 0xFF;
    bool fast_rom = false;
    bool trace_enabled = false;
    std::unique_ptr<Trace> trace_data;
    void traceAccess(uint32_t address, uint8_t value, bool write);
    void traceBAccess(uint8_t reg, uint8_t value, bool write);
    void raiseNMI();
    uint8_t hdma_enable = 0;
    std::array<DMAChannel, 8> channels{};
    uint8_t cpu_dma_request = 0;
    bool cpu_dma_armed = false;
    uint8_t dma_pending = 0;
    bool dma_transferring = false;
    int hdma_request = 0;

    // controller ports
    std::array<ControllerPort, 2> ports;
    std::array<uint16_t, 4> auto_read{};   // JOY1, JOY2, JOY3, JOY4
    bool strobe = false;
    void setJoyLatch(bool auto_latch);
    int autoJoyClock() const;
    void autoJoyStep(int phase);
    void scopeCheck();
    bool autojoy_active = false;
    uint8_t autojoy_sample = 0;

    uint8_t readIO(uint16_t a);
    void writeIO(uint16_t a, uint8_t value);
    uint8_t readB(uint8_t reg);
    void writeB(uint8_t reg, uint8_t value);
    uint8_t readA(uint32_t address);
    void writeA(uint32_t address, uint8_t value);
    bool transferDMA(uint32_t address, uint8_t reg, bool to_a, uint8_t dma_mask = 0);
    uint8_t readCart(uint32_t address);

    int runDMA(uint8_t mask, int alignment = 0);
    int serviceDMAHDMA(bool during_dma_startup = false);
    void cancelDMA(uint8_t mask);
    void hdmaInit(bool bus_owned = false);
    void hdmaLine(bool bus_owned = false);
    void hdmaReload(int n);
    void startVBlank();
    void startFrame();
    int irqPoint() const;
    int nextEvent() const;
    void handleEvent(int point);
};
