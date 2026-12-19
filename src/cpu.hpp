#ifndef CPU_HPP
#define CPU_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>

class State;

// Whatever a 65816 core is wired to. The S-CPU uses the main Bus, the SA-1
// coprocessor plugs in its own memory map.
class CPUBus {
public:
    virtual ~CPUBus() = default;
    virtual uint8_t read(uint32_t address) = 0;
    virtual void write(uint32_t address, uint8_t value) = 0;
    virtual void cpuWrite(uint32_t address, uint8_t value) { write(address, value); }

    // Vector fetches go through here so a coprocessor can redirect them.
    virtual uint8_t readVector(uint32_t address) { return read(address); }

    // Master clocks taken by one access to `address`.
    virtual int accessClocks(uint32_t address) const { (void)address; return 8; }

    // Time passing inside an instruction, reported just before each access.
    virtual void cycle(int clocks) { (void)clocks; }
};

class CPU {
public:
    static constexpr std::size_t kDebugHistory = 1024;

    CPU();
    ~CPU();

    void connectBus(CPUBus* b) { bus = b; }
    void reset();
    void serialize(State& s);

    // Runs one instruction (or one interrupt entry, or one idle slot while
    // waiting). Returns the number of master clocks that took.
    int step();

    // NMI is edge triggered; IRQ is a level that the owner keeps updated.
    void nmi() { nmi_pending = true; }
    void setIRQLine(bool asserted) { irq_line = asserted; }
    bool getIRQLine() const { return irq_line; }

    // Clocks charged for an internal (non-bus) cycle. 6 on the S-CPU.
    void setInternalClocks(int clocks) { io_clocks = clocks; }

    void enableTrace(const std::string& path, uint64_t max_lines = 500000);

    bool isHalted() const { return stopped; }
    bool isWaiting() const { return waiting; }
    uint32_t getProgramCounter() const { return ((uint32_t)PB << 16) | PC; }
    uint16_t getA() const { return A; }
    uint16_t getX() const { return X; }
    uint16_t getY() const { return Y; }
    uint16_t getSP() const { return S; }
    uint16_t getD() const { return D; }
    uint8_t getDB() const { return DB; }
    uint8_t getPB() const { return PB; }
    uint8_t getP() const { return P; }
    bool isEmulationMode() const { return E; }
    uint8_t getLastOpcode() const { return last_opcode; }
    uint64_t getInstructionCount() const { return instruction_count; }

    const std::array<uint32_t, kDebugHistory>& getPCHistory() const { return pc_history; }
    const std::array<uint16_t, kDebugHistory>& getAHistory() const { return a_history; }
    const std::array<uint16_t, kDebugHistory>& getXHistory() const { return x_history; }
    const std::array<uint16_t, kDebugHistory>& getYHistory() const { return y_history; }
    std::size_t getHistoryPos() const { return history_pos; }
    bool hasHistoryWrapped() const { return history_filled; }

    // Direct register access, used by the test harness and by save states.
    struct Registers {
        uint16_t a = 0, x = 0, y = 0, s = 0x01FF, d = 0, pc = 0;
        uint8_t pb = 0, db = 0, p = 0x34;
        bool e = true;
    };
    Registers getRegisters() const;
    void setRegisters(const Registers& r);

    static const char* mnemonic(uint8_t opcode);

private:
    CPUBus* bus = nullptr;

    uint16_t A = 0, X = 0, Y = 0, S = 0x01FF, D = 0, PC = 0;
    uint8_t PB = 0, DB = 0, P = 0x34;
    bool E = true;

    bool nmi_pending = false;
    bool irq_line = false;
    bool waiting = false;
    bool stopped = false;

    int clocks = 0;
    int io_clocks = 6;

    // Effective address of the current operand. When `wrap_bank` is set the
    // second byte of a 16-bit operand stays inside the same bank (direct page,
    // stack and immediate operands); otherwise it carries into the next bank.
    uint32_t ea = 0;
    bool wrap_bank = false;

    std::ofstream log_file;
    uint64_t instruction_count = 0;
    uint64_t max_trace_lines = 0;
    bool trace_enabled = false;
    uint8_t last_opcode = 0;
    std::array<uint32_t, kDebugHistory> pc_history{};
    std::array<uint16_t, kDebugHistory> a_history{};
    std::array<uint16_t, kDebugHistory> x_history{};
    std::array<uint16_t, kDebugHistory> y_history{};
    std::size_t history_pos = 0;
    bool history_filled = false;

    uint8_t rd(uint32_t address);
    void wr(uint32_t address, uint8_t value);
    void tick(int c) { clocks += c; bus->cycle(c); }
    void idle() { tick(io_clocks); }
    uint8_t fetch();
    uint16_t fetch16();

    bool m8() const { return (P & 0x20) != 0; }
    bool x8() const { return (P & 0x10) != 0; }

    // Stack. push/pull keep S inside page 1 in emulation mode, the *N forms
    // are used by 65816-only instructions that may step outside it.
    void push(uint8_t v);
    uint8_t pull();
    void pushN(uint8_t v);
    uint8_t pullN();
    void clampStack();

    uint16_t dpIndexed(uint8_t offset, uint16_t index) const;
    uint16_t dpNext(uint16_t address) const;
    void dpPenalty() { if (D & 0xFF) idle(); }

    // Addressing modes: they leave the operand location in `ea`.
    void amImmediate(bool wide);
    void amDirect();
    void amDirectX();
    void amDirectY();
    void amDirectIndirect();
    void amDirectIndirectX();
    void amDirectIndirectY(bool always_penalty);
    void amDirectIndirectLong();
    void amDirectIndirectLongY();
    void amAbsolute();
    void amAbsoluteX(bool always_penalty);
    void amAbsoluteY(bool always_penalty);
    void amLong();
    void amLongX();
    void amStack();
    void amStackIndirectY();

    uint16_t load(bool wide);
    void store(uint16_t value, bool wide);
    void storeRMW(uint16_t value, bool wide);

    void setNZ(uint16_t value, bool wide);
    uint16_t addWithCarry(uint16_t lhs, uint16_t rhs, bool wide);
    uint16_t subtractWithBorrow(uint16_t lhs, uint16_t rhs, bool wide);
    void compare(uint16_t reg, uint16_t value, bool wide);

    void setA(uint16_t value);
    uint16_t getAccumulator() const { return m8() ? (A & 0xFF) : A; }
    void setIndexWidthFromFlags();

    void branch(bool take);
    void interrupt(uint16_t native_vector, uint16_t emulation_vector, bool software);
    void execute(uint8_t opcode);
    void recordHistory(uint32_t pc_full, uint8_t opcode);
};

#endif
