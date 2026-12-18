// DSP-1 commands evaluated directly, used when no dsp1b.rom is available.
// Results can differ from the real chip in the last bit or two.

#pragma once

#include <array>
#include <cstdint>

class State;

class DSP1 {
public:
    void reset();
    void serialize(State& s);

    uint8_t readData();
    void writeData(uint8_t value);
    uint8_t readStatus() const { return status; }

    uint8_t lastCommand() const { return command; }
    uint32_t commandsRun() const { return command_count; }

private:
    enum Stage : uint8_t { WaitCommand, ReadParams, WriteResults };
    enum : uint8_t { RQM = 0x80, DRS = 0x10, DRC = 0x04 };

    struct Matrix { double m[3][3] = {}; };

    struct View {
        double les = 0;
        double sin_aas = 0, cos_aas = 1;
        double sin_azs = 0, cos_azs = 1;
        double nx = 0, ny = 0, nz = 1;          // screen normal, toward the eye
        double hx = 1, hy = 0;                  // screen right
        double vx = 0, vy = 1, vz = 0;          // screen up
        double eye_x = 0, eye_y = 0, eye_z = 0;
        double screen_x = 0, screen_y = 0, screen_z = 0;
        double ground_x = 0, ground_y = 0;      // Cx/Cy
        double v_offset = 0;
        double sec_azs = 1;
    };

    Stage state = WaitCommand;
    uint8_t status = RQM;
    uint16_t dr = 0x0080;
    uint8_t command = 0;
    uint32_t command_count = 0;
    bool frozen = false;

    std::array<int16_t, 8> in{};
    std::array<int16_t, 4> out{};
    int in_count = 0, in_needed = 0;
    int out_pos = 0, out_count = 0;

    Matrix mat[3];
    View view;

    void access(bool is_write, uint8_t& data);
    void runCommand();

    void parameter();
    void raster();
    void project();
    void target();
    void attitude(Matrix& m);
    void objective(const Matrix& m);
    void subjective(const Matrix& m);
    void scalar(const Matrix& m);
    void gyrate();
    void polar();
    void inverse(int16_t c, int16_t e, int16_t& oc, int16_t& oe) const;
};
