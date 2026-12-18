#include "dsp1.hpp"
#include "state.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kTau = 6.283185307179586;

// how many parameter words and result words each command uses
struct Shape { uint8_t params, results; };

Shape shapeOf(uint8_t cmd) {
    switch (cmd & 0x0F) {
    case 0x0: return (cmd & 0x10) ? Shape{2, 2} : Shape{2, 1};      // inverse / multiply
    case 0x1: case 0x5: return {4, 0};                               // attitude
    case 0x2: return {7, 4};                                         // parameter
    case 0x3: return {3, 3};                                         // subjective
    case 0x4: return (cmd & 0x10) ? Shape{6, 3} : Shape{2, 2};       // gyrate / triangle
    case 0x6: return {3, 3};                                         // project
    case 0x7: case 0xF:                                              // memory test / dump / size
        return (cmd & 0x10) ? Shape{1, 0} : Shape{1, 1};
    case 0x8:
        if (cmd == 0x08) return {3, 2};                              // radius
        if (cmd == 0x28) return {3, 1};                              // distance
        return {4, 1};                                               // range
    case 0x9: case 0xD: return {3, 3};                               // objective
    case 0xA: return {1, 4};                                         // raster
    case 0xB: return {3, 1};                                         // scalar
    case 0xC: return (cmd & 0x10) ? Shape{6, 3} : Shape{3, 2};       // polar / rotate
    default: return {2, 2};                                          // target
    }
}

double radians(int16_t angle) { return angle * (kTau / 65536.0); }

// chip-style Q15 sine/cosine
int16_t q15sin(int16_t a) { return (int16_t)std::lround(std::sin(radians(a)) * 32767.0); }
int16_t q15cos(int16_t a) { return (int16_t)std::lround(std::cos(radians(a)) * 32767.0); }
int16_t mul15(int a, int b) { return (int16_t)((a * b) >> 15); }

int16_t clip(double v) {
    if (v >= 32767.0) return 32767;
    if (v <= -32768.0) return -32768;
    return (int16_t)std::floor(v);
}

int16_t clipRound(double v) { return clip(std::floor(v + 0.5)); }

} // namespace

void DSP1::reset() {
    state = WaitCommand;
    status = RQM;
    dr = 0x0080;
    command = 0;
    command_count = 0;
    frozen = false;
    in.fill(0);
    out.fill(0);
    in_count = in_needed = 0;
    out_pos = out_count = 0;
    for (auto& m : mat) m = Matrix{};
    view = View{};
}

uint8_t DSP1::readData() {
    uint8_t v = 0;
    access(false, v);
    return v;
}

void DSP1::writeData(uint8_t value) {
    access(true, value);
}

// The data register is 16 bits wide but reached one byte at a time;
// DRS in the status register says which half comes next.
void DSP1::access(bool is_write, uint8_t& data) {
    if (frozen) return;
    const bool high = status & DRS;
    if (is_write) dr = high ? (uint16_t)((dr & 0x00FF) | (data << 8)) : (uint16_t)((dr & 0xFF00) | data);
    else data = high ? (uint8_t)(dr >> 8) : (uint8_t)dr;

    switch (state) {
    case WaitCommand: {
        const uint8_t c = (uint8_t)dr;
        if (!is_write || (c & 0xC0)) break;
        command = c;
        if (c == 0x1A || c == 0x2A || c == 0x3A) {      // these opcodes lock the chip up
            frozen = true;
            status &= (uint8_t)~RQM;
            break;
        }
        in_needed = shapeOf(c).params;
        in_count = 0;
        state = ReadParams;
        status &= (uint8_t)~DRC;
        break;
    }
    case ReadParams:
        status ^= DRS;
        if (status & DRS) break;                        // waiting for the high byte
        in[in_count++] = (int16_t)dr;
        if (in_count >= in_needed) runCommand();
        break;
    case WriteResults:
        status ^= DRS;
        if (status & DRS) break;
        if (++out_pos < out_count) {
            dr = (uint16_t)out[out_pos];
        } else if ((command & 0x0F) == 0x0A && dr != 0x8000) {
            ++in[0];                                    // raster keeps going one line at a time
            raster();
            out_pos = 0;
            dr = (uint16_t)out[0];
        } else {
            dr = 0x0080;
            state = WaitCommand;
            status |= DRC;
        }
        break;
    }
}

void DSP1::runCommand() {
    ++command_count;
    out.fill(0);
    out_count = shapeOf(command).results;
    const int16_t a = in[0], b = in[1], c = in[2], d = in[3];

    switch (command) {
    case 0x00: out[0] = mul15(a, b); break;
    case 0x20: out[0] = (int16_t)(mul15(a, b) + 1); break;
    case 0x10: case 0x30: inverse(a, b, out[0], out[1]); break;
    case 0x04: case 0x24:                                       // triangle
        out[0] = mul15(q15sin(a), b);
        out[1] = mul15(q15cos(a), b);
        break;
    case 0x08: {                                                // radius (32-bit)
        const int32_t r = (int32_t)((uint32_t)(a * a + b * b + c * c) << 1);
        out[0] = (int16_t)r;
        out[1] = (int16_t)(r >> 16);
        break;
    }
    case 0x18: out[0] = (int16_t)((a * a + b * b + c * c - d * d) >> 15); break;
    case 0x38: out[0] = (int16_t)(((a * a + b * b + c * c - d * d) >> 15) + 1); break;
    case 0x28: out[0] = clip(std::sqrt((double)a * a + (double)b * b + (double)c * c)); break;
    case 0x0C: case 0x2C: {                                     // rotate
        const int s = q15sin(a), k = q15cos(a);
        out[0] = (int16_t)(mul15(c, s) + mul15(b, k));
        out[1] = (int16_t)(mul15(c, k) - mul15(b, s));
        break;
    }
    case 0x1C: case 0x3C: polar(); break;
    case 0x02: case 0x12: case 0x22: case 0x32: parameter(); break;
    case 0x0A: raster(); break;
    case 0x06: case 0x16: case 0x26: case 0x36: project(); break;
    case 0x0E: case 0x1E: case 0x2E: case 0x3E: target(); break;
    case 0x01: case 0x05: case 0x31: case 0x35: attitude(mat[0]); break;
    case 0x11: case 0x15: attitude(mat[1]); break;
    case 0x21: case 0x25: attitude(mat[2]); break;
    case 0x0D: case 0x09: case 0x39: case 0x3D: objective(mat[0]); break;
    case 0x1D: case 0x19: objective(mat[1]); break;
    case 0x2D: case 0x29: objective(mat[2]); break;
    case 0x03: case 0x33: subjective(mat[0]); break;
    case 0x13: subjective(mat[1]); break;
    case 0x23: subjective(mat[2]); break;
    case 0x0B: case 0x3B: scalar(mat[0]); break;
    case 0x1B: scalar(mat[1]); break;
    case 0x2B: scalar(mat[2]); break;
    case 0x14: case 0x34: gyrate(); break;
    case 0x0F: case 0x07: out[0] = 0x0000; break;               // memory test passes
    case 0x2F: case 0x27: out[0] = 0x0100; break;               // memory size
    default: break;                                             // data ROM dump: not available
    }

    if (out_count > 0) {
        out_pos = 0;
        dr = (uint16_t)out[0];
        state = WriteResults;
    } else {
        dr = 0x0080;
        state = WaitCommand;
        status |= DRC;
    }
}

void DSP1::inverse(int16_t c, int16_t e, int16_t& oc, int16_t& oe) const {
    if (c == 0) {
        oc = 0x7FFF;
        oe = 0x002F;
        return;
    }
    // value = c/32768 * 2^e ; want oc/32768 * 2^oe = 1/value with 0.5 <= |oc/32768| < 1
    const double value = (c / 32768.0) * std::ldexp(1.0, e);
    int exp = 0;
    const double frac = std::frexp(1.0 / value, &exp);  // frac in [0.5, 1)
    int mant = (int)std::lround(frac * 32768.0);
    if (mant >= 32768) { mant = 16384; ++exp; }
    if (mant <= -32768) { mant = -16384; ++exp; }
    oc = (int16_t)mant;
    oe = (int16_t)exp;
}

void DSP1::parameter() {
    const double fx = in[0], fy = in[1], fz = in[2];
    const double lfe = in[3];
    View& v = view;
    v.les = in[4];
    v.sin_aas = std::sin(radians(in[5]));
    v.cos_aas = std::cos(radians(in[5]));
    v.sin_azs = std::sin(radians(in[6]));
    v.cos_azs = std::cos(radians(in[6]));

    v.nx = -v.sin_azs * v.sin_aas;
    v.ny = v.sin_azs * v.cos_aas;
    v.nz = v.cos_azs;
    v.hx = v.cos_aas;
    v.hy = v.sin_aas;
    v.vx = -v.cos_azs * v.sin_aas;
    v.vy = v.cos_azs * v.cos_aas;
    v.vz = -v.sin_azs;

    // eye sits Lfe away from the focus point, the screen Les in front of the eye
    v.eye_x = fx + lfe * v.nx;
    v.eye_y = fy + lfe * v.ny;
    v.eye_z = fz + lfe * v.nz;
    v.screen_x = v.eye_x - v.les * v.nx;
    v.screen_y = v.eye_y - v.les * v.ny;
    v.screen_z = v.eye_z - v.les * v.nz;

    // where the line of sight meets the ground
    const double reach = (std::fabs(v.cos_azs) > 1e-9) ? v.eye_z * v.sin_azs / v.cos_azs : 0.0;
    v.ground_x = v.eye_x + reach * v.sin_aas;
    v.ground_y = v.eye_y - reach * v.cos_aas;

    v.v_offset = v.les * v.cos_azs;
    v.sec_azs = (std::fabs(v.cos_azs) > 1e-9) ? 1.0 / v.cos_azs : 32767.0;
    const double horizon = (std::fabs(v.sin_azs) > 1e-9) ? -v.v_offset / v.sin_azs : -32768.0;

    out[0] = 0;                                         // Vof
    out[1] = clipRound(horizon);                        // Vva
    out[2] = clip(v.ground_x);                          // Cx
    out[3] = clip(v.ground_y);                          // Cy
}

void DSP1::raster() {
    const View& v = view;
    const double denom = in[0] * v.sin_azs + v.v_offset;
    const double scale = (std::fabs(denom) > 1e-9) ? 256.0 * v.eye_z / denom : 32767.0;
    out[0] = clip(scale * v.cos_aas);
    out[1] = clip(-scale * v.sec_azs * v.sin_aas);
    out[2] = clip(scale * v.sin_aas);
    out[3] = clip(scale * v.sec_azs * v.cos_aas);
}

void DSP1::project() {
    const View& v = view;
    const double dx = in[0] - v.screen_x, dy = in[1] - v.screen_y, dz = in[2] - v.screen_z;
    double depth = v.les - (dx * v.nx + dy * v.ny + dz * v.nz);
    if (std::fabs(depth) < 1e-6) depth = depth < 0 ? -1e-6 : 1e-6;
    const double scale = v.les / depth;
    out[0] = clip((dx * v.hx + dy * v.hy) * scale);
    out[1] = clip((dx * v.vx + dy * v.vy + dz * v.vz) * scale);
    out[2] = clip(scale * 256.0);                       // 0x0100 = 1:1
}

void DSP1::target() {
    const View& v = view;
    const double h = in[0], vv = in[1];
    const double denom = vv * v.sin_azs + v.v_offset;
    const double k = (std::fabs(denom) > 1e-9) ? v.eye_z / denom : 0.0;
    const double across = k * h;
    const double along = k * v.sec_azs * vv;
    out[0] = clip(v.ground_x + across * v.cos_aas - along * v.sin_aas);
    out[1] = clip(v.ground_y - across * v.sin_aas + along * v.cos_aas);
}

void DSP1::attitude(Matrix& m) {
    const double s = (double)(in[0] >> 1);               // the chip halves the scale first
    const double sz = std::sin(radians(in[1])), cz = std::cos(radians(in[1]));
    const double sy = std::sin(radians(in[2])), cy = std::cos(radians(in[2]));
    const double sx = std::sin(radians(in[3])), cx = std::cos(radians(in[3]));
    m.m[0][0] = s * cz * cy;
    m.m[0][1] = s * (sz * cx + cz * sx * sy);
    m.m[0][2] = s * (sz * sx - cz * cx * sy);
    m.m[1][0] = -s * sz * cy;
    m.m[1][1] = s * (cz * cx - sz * sx * sy);
    m.m[1][2] = s * (cz * sx + sz * cx * sy);
    m.m[2][0] = s * sy;
    m.m[2][1] = -s * sx * cy;
    m.m[2][2] = s * cx * cy;
}

void DSP1::objective(const Matrix& m) {
    for (int col = 0; col < 3; ++col) {
        const double sum = (m.m[0][col] * in[0] + m.m[1][col] * in[1] + m.m[2][col] * in[2]) / 32768.0;
        out[col] = clip(sum);
    }
}

void DSP1::subjective(const Matrix& m) {
    for (int row = 0; row < 3; ++row) {
        const double sum = (m.m[row][0] * in[0] + m.m[row][1] * in[1] + m.m[row][2] * in[2]) / 32768.0;
        out[row] = clip(sum);
    }
}

void DSP1::scalar(const Matrix& m) {
    out[0] = clip((in[0] * m.m[0][0] + in[1] * m.m[1][0] + in[2] * m.m[2][0]) / 32768.0);
}

void DSP1::gyrate() {
    // angular velocity (U, F, L) applied to the attitude angles (Az, Ax, Ay)
    const double az = in[0], ax = in[1], ay = in[2];
    const double u = in[3], f = in[4], l = in[5];
    const double sy = std::sin(radians(in[2])), cy = std::cos(radians(in[2]));
    const double sx = std::sin(radians(in[1])), cx = std::cos(radians(in[1]));
    const double secx = (std::fabs(cx) > 1e-9) ? 1.0 / cx : 32767.0;
    out[0] = clip(az + (u * cy - f * sy) * secx);
    out[1] = clip(ax + u * sy + f * cy);
    out[2] = clip(ay - (u * cy + f * sy) * sx * secx + l);
}

void DSP1::polar() {
    double x = in[3], y = in[4], z = in[5];
    const double sz = std::sin(radians(in[0])), cz = std::cos(radians(in[0]));
    const double sy = std::sin(radians(in[1])), cy = std::cos(radians(in[1]));
    const double sx = std::sin(radians(in[2])), cx = std::cos(radians(in[2]));
    double nx = y * sz + x * cz, ny = y * cz - x * sz;    // about Z
    x = nx; y = ny;
    const double nz = x * sy + z * cy;                    // about Y
    nx = x * cy - z * sy;
    z = nz; x = nx;
    ny = z * sx + y * cx;                                 // about X
    const double fz = z * cx - y * sx;
    out[0] = clip(x);
    out[1] = clip(ny);
    out[2] = clip(fz);
}

void DSP1::serialize(State& s) {
    s.tag("DSP1");
    s.all(state, status, dr, command, command_count, frozen, in, out, in_count, in_needed, out_pos, out_count, mat, view);
}
