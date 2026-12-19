#pragma once

#include <array>
#include <cstdint>

class State;

// Sharp S-RTC real time clock, talked to one nibble at a time.
class SRTC {
public:
    SRTC();
    void reset();
    void run(int64_t master_clocks);
    void serialize(State& s);
    void serializeClock(State& s);
    uint8_t read();
    void write(uint8_t value);

    int64_t offset() const { return offset_seconds; }
    void setOffset(int64_t seconds);

private:
    enum class Mode : uint8_t { Idle, Command, Read, Write };
    Mode mode = Mode::Idle;
    int index = -1;
    std::array<uint8_t, 13> digits{};
    int64_t offset_seconds = 0;
    int64_t sim_seconds = 0;
    int64_t sim_clocks = 0;

    static int64_t hostSeconds();
    void latch();
    void commit();
};
