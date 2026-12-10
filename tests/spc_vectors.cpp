// Runs the SPC700 single-step JSON vectors against src/spc700.cpp.
// usage: spc_vectors <vector dir> [max per file]
#include "../src/spc700.hpp"
#include "json_lite.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct FlatBus : SPC700Bus {
    uint8_t mem[0x10000] = {};
    int accesses = 0;
    uint8_t read(uint16_t a) override { ++accesses; return mem[a]; }
    void write(uint16_t a, uint8_t v) override { ++accesses; mem[a] = v; }
    void idle() override { ++accesses; }
};

SPC700::Registers regsFrom(const JsonValue& s) {
    SPC700::Registers r;
    r.pc = (uint16_t)s["pc"].asInt();
    r.a = (uint8_t)s["a"].asInt();
    r.x = (uint8_t)s["x"].asInt();
    r.y = (uint8_t)s["y"].asInt();
    r.sp = (uint8_t)s["sp"].asInt();
    r.psw = (uint8_t)s["psw"].asInt();
    return r;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <vector dir> [max per file]\n", argv[0]);
        return 2;
    }
    const std::string dir = argv[1];
    const int max_per_file = argc > 2 ? std::atoi(argv[2]) : 1000000;
    long total = 0, failed = 0, cycle_fail = 0;
    for (int op = 0; op < 256; ++op) {
        char name[16];
        std::snprintf(name, sizeof name, "%02x.json", op);
        std::ifstream in(dir + "/" + name, std::ios::binary);
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string data = ss.str();
        JsonReader reader(data.data(), data.size());
        if (!reader.enterArray()) continue;
        int file_fail = 0, file_total = 0, file_cycle = 0;
        std::string first;
        JsonValue t;
        while (file_total < max_per_file && reader.nextElement(t)) {
            FlatBus bus;
            SPC700 cpu;
            cpu.connectBus(&bus);
            for (const auto& c : t["initial"]["ram"].items)
                bus.mem[(uint16_t)c.items[0].asInt()] = (uint8_t)c.items[1].asInt();
            cpu.setRegisters(regsFrom(t["initial"]));
            const int took = cpu.step();
            const SPC700::Registers want = regsFrom(t["final"]);
            const SPC700::Registers got = cpu.getRegisters();
            std::ostringstream why;
            auto chk = [&](const char* l, int g, int w) { if (g != w) why << " " << l << "=" << std::hex << g << "/" << w; };
            chk("pc", got.pc, want.pc); chk("a", got.a, want.a); chk("x", got.x, want.x);
            chk("y", got.y, want.y); chk("sp", got.sp, want.sp); chk("psw", got.psw, want.psw);
            for (const auto& c : t["final"]["ram"].items) {
                const uint16_t a = (uint16_t)c.items[0].asInt();
                if (bus.mem[a] != (uint8_t)c.items[1].asInt())
                    why << " [" << std::hex << a << "]=" << (int)bus.mem[a] << "/" << c.items[1].asInt();
            }
            const int want_cycles = (int)t["cycles"].items.size();
            // SLEEP/STOP never finish; the vectors just stop after a few cycles
            const bool bad_cycles = took != want_cycles && op != 0xEF && op != 0xFF;
            ++file_total;
            if (!why.str().empty() || bad_cycles) {
                if (!why.str().empty()) ++file_fail; else ++file_cycle;
                if (first.empty()) {
                    std::ostringstream m;
                    m << t["name"].text << ":" << why.str() << " cyc=" << std::dec << took << "/" << want_cycles;
                    first = m.str();
                }
            }
        }
        total += file_total;
        failed += file_fail;
        cycle_fail += file_cycle;
        if (file_fail || file_cycle)
            std::printf("%02x %-6s %4d bad %4d cyc /%4d  e.g. %s\n", op, SPC700::mnemonic((uint8_t)op), file_fail, file_cycle, file_total, first.c_str());
    }
    std::printf("SPC700: %ld/%ld state ok, %ld cycle-count mismatches\n", total - failed, total, cycle_fail);
    return failed ? 1 : 0;
}
