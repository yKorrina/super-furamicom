#pragma once

#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

class State {
public:
    State() : saving(true), out(&buf) { buf.reserve(320 * 1024); }
    explicit State(std::vector<uint8_t>& into) : saving(true), out(&into) {
        into.clear();
        if (into.capacity() < 320 * 1024) into.reserve(320 * 1024);
    }
    explicit State(const std::vector<uint8_t>& bytes) : saving(false), in(bytes.data()), in_size(bytes.size()) {}

    const bool saving;
    bool ok = true;

    template <class T>
    void io(T& v) {
        static_assert(std::is_trivially_copyable_v<T>, "plain data only");
        raw(&v, sizeof(T));
    }

    void io(std::vector<uint8_t>& v) {
        uint32_t n = (uint32_t)v.size();
        io(n);
        if (!saving && n != v.size()) {
            ok = false;
            return;
        }
        raw(v.data(), n);
    }

    template <class... T>
    void all(T&... v) { (io(v), ...); }

    void tag(const char* name) {
        uint32_t t = 0;
        std::memcpy(&t, name, 4);
        uint32_t got = t;
        io(got);
        if (got != t) ok = false;
    }

    void raw(void* p, std::size_t n) {
        if (n == 0) return;
        if (saving) {
            const auto* src = static_cast<const uint8_t*>(p);
            out->insert(out->end(), src, src + n);
        } else if (ok && pos + n <= in_size) {
            std::memcpy(p, in + pos, n);
            pos += n;
        } else {
            ok = false;
        }
    }

    // older states end early; sections added later check this first
    bool more() const { return saving || (ok && pos < in_size); }

    std::vector<uint8_t>& data() { return *out; }
    bool finished() const { return ok && pos == in_size; }

private:
    std::vector<uint8_t> buf;
    std::vector<uint8_t>* out = nullptr;
    const uint8_t* in = nullptr;
    std::size_t in_size = 0;
    std::size_t pos = 0;
};
