#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

class Rewind {
public:
    void setCapacity(std::size_t states) { capacity = states; trim(); }
    void clear();
    void push(const std::vector<uint8_t>& state);
    bool pop(std::vector<uint8_t>& state);
    // the state `steps` pushes back (or the oldest kept), without removing anything
    bool peek(std::size_t steps, std::vector<uint8_t>& state) const;
    std::size_t count() const { return deltas.size() + (latest.empty() ? 0 : 1); }
    std::size_t memoryUsed() const { return bytes + latest.size(); }

private:
    std::vector<uint8_t> latest;
    std::deque<std::vector<uint8_t>> deltas;
    std::size_t capacity = 600;
    std::size_t bytes = 0;

    void trim();
};
