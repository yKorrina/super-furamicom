// Runs the 65816 core against per-instruction test vectors in the
// SingleStepTests format (initial state, final state, touched memory).
// Usage: cpu_vectors <dir with XX.n.json / XX.e.json files> [max per file]
#include "../src/cpu.hpp"
#include "json_lite.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

namespace {
class FlatBus : public CPUBus {
public:
    std::unordered_map<uint32_t, uint8_t> mem;
    uint8_t read(uint32_t a) override {
        auto it = mem.find(a & 0xFFFFFF);
        return it == mem.end() ? 0 : it->second;
    }
    void write(uint32_t a, uint8_t v) override { mem[a & 0xFFFFFF] = v; }
    int accessClocks(uint32_t) const override { return 1; }
};

CPU::Registers regsFrom(const JsonValue& s) {
    CPU::Registers r;
    r.pc = (uint16_t)s["pc"].asInt();
    r.s = (uint16_t)s["s"].asInt();
    r.p = (uint8_t)s["p"].asInt();
    r.a = (uint16_t)s["a"].asInt();
    r.x = (uint16_t)s["x"].asInt();
    r.y = (uint16_t)s["y"].asInt();
    r.db = (uint8_t)s["dbr"].asInt();
    r.d = (uint16_t)s["d"].asInt();
    r.pb = (uint8_t)s["pbr"].asInt();
    r.e = s["e"].asInt() != 0;
    return r;
}
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <vector dir> [max per file] [opcode filter]\n", argv[0]);
        return 2;
    }
    const std::string dir = argv[1];
    const int max_per_file = argc > 2 ? std::atoi(argv[2]) : 1000000;
    const int only = argc > 3 ? (int)std::strtol(argv[3], nullptr, 16) : -1;

    int total = 0, failed = 0;
    for (int op = 0; op < 256; op++) {
        if (only >= 0 && op != only) continue;
        for (const char* mode : {"n", "e"}) {
            char name[64];
            std::snprintf(name, sizeof(name), "%s/%02x.%s.json", dir.c_str(), op, mode);
            std::ifstream in(name, std::ios::binary);
            if (!in) continue;
            std::stringstream ss;
            ss << in.rdbuf();
            const std::string data = ss.str();
            JsonReader reader(data.data(), data.size());
            if (!reader.enterArray()) continue;

            int file_fail = 0, file_total = 0;
            std::string first_failure;
            JsonValue test;
            while (file_total < max_per_file && reader.nextElement(test)) {
                FlatBus bus;
                CPU cpu;
                cpu.connectBus(&bus);
                for (const auto& cell : test["initial"]["ram"].items)
                    bus.mem[(uint32_t)cell.items[0].asInt()] = (uint8_t)cell.items[1].asInt();
                cpu.setRegisters(regsFrom(test["initial"]));
                cpu.step();
                // block moves repeat one byte per step; vectors check the finished move
                const uint8_t op0 = bus.mem[((uint32_t)regsFrom(test["initial"]).pb << 16) | regsFrom(test["initial"]).pc];
                if (op0 == 0x44 || op0 == 0x54)
                    for (int guard = 0; guard < 70000 && cpu.getRegisters().pc == regsFrom(test["initial"]).pc; ++guard)
                        cpu.step();

                const CPU::Registers want = regsFrom(test["final"]);
                const CPU::Registers got = cpu.getRegisters();
                std::ostringstream why;
                auto chk = [&](const char* label, long long g, long long w) {
                    if (g != w) why << " " << label << "=" << std::hex << g << "/" << w;
                };
                chk("pc", got.pc, want.pc); chk("s", got.s, want.s); chk("p", got.p, want.p);
                chk("a", got.a, want.a); chk("x", got.x, want.x); chk("y", got.y, want.y);
                chk("db", got.db, want.db); chk("d", got.d, want.d); chk("pb", got.pb, want.pb);
                chk("e", got.e, want.e);
                for (const auto& cell : test["final"]["ram"].items) {
                    const uint32_t a = (uint32_t)cell.items[0].asInt();
                    const uint8_t v = (uint8_t)cell.items[1].asInt();
                    const uint8_t g = bus.read(a);
                    if (g != v) why << " [" << std::hex << a << "]=" << (int)g << "/" << (int)v;
                }
                file_total++;
                if (!why.str().empty()) {
                    file_fail++;
                    if (first_failure.empty()) first_failure = test["name"].text + ":" + why.str();
                }
                test = JsonValue{};
            }
            total += file_total;
            failed += file_fail;
            if (file_fail) {
                std::printf("%02X.%s %4d/%4d failed  e.g. %s\n", op, mode, file_fail, file_total,
                            first_failure.c_str());
            }
        }
    }
    std::printf("65816: %d/%d passed\n", total - failed, total);
    return failed ? 1 : 0;
}
