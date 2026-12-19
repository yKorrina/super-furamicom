#include "rewind.hpp"

#include <algorithm>
#include <cstring>

namespace {

// Each step back is stored as the XOR of two neighbouring states, packed as
// runs: [zero count][literal count][literal bytes...] with 7-bit varints.

void putVarint(std::vector<uint8_t>& out, std::size_t v) {
    while (v >= 0x80) {
        out.push_back((uint8_t)(v | 0x80));
        v >>= 7;
    }
    out.push_back((uint8_t)v);
}

std::size_t getVarint(const std::vector<uint8_t>& in, std::size_t& pos) {
    std::size_t v = 0;
    int shift = 0;
    while (pos < in.size()) {
        const uint8_t b = in[pos++];
        if (shift < 64) v |= (std::size_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) break;
        shift += 7;
    }
    return v;
}

std::vector<uint8_t> pack(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    std::vector<uint8_t> out;
    out.reserve(4096);
    const std::size_t n = a.size();
    const uint8_t* pa = a.data();
    const uint8_t* pb = b.data();
    std::size_t i = 0;
    while (i < n) {
        std::size_t zeros = 0;
        while (i + zeros + 8 <= n) {
            uint64_t wa, wb;
            std::memcpy(&wa, pa + i + zeros, 8);
            std::memcpy(&wb, pb + i + zeros, 8);
            if (wa != wb) break;
            zeros += 8;
        }
        while (i + zeros < n && pa[i + zeros] == pb[i + zeros]) ++zeros;
        std::size_t lit = 0;
        while (i + zeros + lit < n) {
            const std::size_t j = i + zeros + lit;
            if (pa[j] == pb[j] && (j + 1 >= n || pa[j + 1] == pb[j + 1]) && (j + 2 >= n || pa[j + 2] == pb[j + 2])) break;
            ++lit;
        }
        putVarint(out, zeros);
        putVarint(out, lit);
        const std::size_t at = out.size();
        out.resize(at + lit);
        const std::size_t base = i + zeros;
        for (std::size_t k = 0; k < lit; ++k) out[at + k] = (uint8_t)(pa[base + k] ^ pb[base + k]);
        i += zeros + lit;
    }
    return out;
}

void unpack(const std::vector<uint8_t>& delta, std::vector<uint8_t>& state) {
    std::size_t pos = 0, i = 0;
    while (pos < delta.size() && i < state.size()) {
        i += getVarint(delta, pos);
        const std::size_t lit = getVarint(delta, pos);
        for (std::size_t k = 0; k < lit && i < state.size() && pos < delta.size(); ++k) state[i++] ^= delta[pos++];
    }
}

} // namespace

void Rewind::clear() {
    latest.clear();
    deltas.clear();
    bytes = 0;
}

void Rewind::push(const std::vector<uint8_t>& state) {
    if (!latest.empty() && latest.size() == state.size()) {
        deltas.push_back(pack(latest, state));
        bytes += deltas.back().size();
    } else {
        deltas.clear();
        bytes = 0;
    }
    latest = state;
    trim();
}

bool Rewind::pop(std::vector<uint8_t>& state) {
    if (deltas.empty()) return false;
    unpack(deltas.back(), latest);
    bytes -= deltas.back().size();
    deltas.pop_back();
    state = latest;
    return true;
}

bool Rewind::peek(std::size_t steps, std::vector<uint8_t>& state) const {
    if (latest.empty()) return false;
    state = latest;
    const std::size_t n = std::min(steps, deltas.size());
    for (std::size_t i = 0; i < n; ++i) unpack(deltas[deltas.size() - 1 - i], state);
    return true;
}

void Rewind::trim() {
    while (deltas.size() > capacity) {
        bytes -= deltas.front().size();
        deltas.pop_front();
    }
}
