// Super Furamicom - command line entry point.
//
//   furamicom                      open the game list
//   furamicom game.sfc             start a game straight away
//   furamicom --headless N game    run N frames without a window (testing)

#include "app.hpp"
#include "system.hpp"
#include "version.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

void usage() {
    std::printf(
        "Super Furamicom %s\n"
        "\n"
        "usage: furamicom [options] [rom]\n"
        "\n"
        "  --fullscreen           start in fullscreen\n"
        "  --visualizer           open the Visualizer window with the game\n"
        "  --manipulator          open the Manipulator window with the game\n"
        "  --trace FILE           write a CPU instruction trace\n"
        "\n"
        "testing without a window:\n"
        "  --headless N           run N frames and exit\n"
        "  --screenshot FILE      with --headless: save the last frame (.bmp)\n"
        "  --pad1-script SPEC     with --headless: pad input, e.g. \"60:1000,70:0\"\n"
        "                         (frame:hex mask; 1000 = Start, 0080 = A, 8000 = B)\n"
        "  --wav FILE             with --headless: record the sound output\n"
        "  --screenshot-every N   with --headless: also save every Nth frame\n"
        "  --version              print the version\n",
        SF_VERSION_STRING);
}

std::map<int, uint16_t> parseScript(const std::string& spec) {
    std::map<int, uint16_t> script;
    std::size_t pos = 0;
    while (pos < spec.size()) {
        std::size_t comma = spec.find(',', pos);
        if (comma == std::string::npos) comma = spec.size();
        const std::string item = spec.substr(pos, comma - pos);
        const std::size_t colon = item.find(':');
        if (colon != std::string::npos)
            script[std::atoi(item.substr(0, colon).c_str())] = (uint16_t)std::strtoul(item.substr(colon + 1).c_str(), nullptr, 16);
        pos = comma + 1;
    }
    return script;
}

void writeWav(const std::string& path, const std::vector<int16_t>& samples) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const uint32_t bytes = (uint32_t)(samples.size() * 2);
    const auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    const auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f);
    u32(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32(APU::kSampleRate); u32(APU::kSampleRate * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f);
    u32(bytes);
    std::fwrite(samples.data(), 2, samples.size(), f);
    std::fclose(f);
}

void saveFrame(System& sys, const std::string& path) {
    const int lines = sys.ppu.visibleLines();
    const bool hires = sys.ppu.frameUsedHiRes();
    const int w = hires ? 512 : 256;
    std::vector<uint32_t> px((std::size_t)w * lines);
    for (int y = 0; y < lines; ++y)
        for (int x = 0; x < w; ++x) px[(std::size_t)y * w + x] = sys.ppu.frame()[y * PPU::kWidth + (hires ? x : x * 2)];
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(px.data(), w, lines, 32, w * 4, SDL_PIXELFORMAT_ARGB8888);
    if (s) {
        SDL_SaveBMP(s, path.c_str());
        SDL_FreeSurface(s);
    }
}

int runHeadless(const std::string& rom, int frames, const std::string& shot, const std::string& script_spec,
                const std::string& wav_path, const std::string& trace, int shot_every) {
    System sys;
    std::string error;
    if (!sys.load(rom, error)) {
        std::fprintf(stderr, "can't load %s: %s\n", rom.c_str(), error.c_str());
        return 1;
    }
    if (!trace.empty()) sys.cpu.enableTrace(trace);
    const auto script = parseScript(script_spec);
    std::vector<int16_t> wav;
    int16_t buffer[4096];
    uint16_t pad = 0;
    for (int f = 0; f < frames; ++f) {
        const auto it = script.find(f);
        if (it != script.end()) pad = it->second;
        sys.bus.setPads(pad, 0);
        sys.runFrame();
        std::size_t got;
        while ((got = sys.apu.takeSamples(buffer, 2048)) > 0) {
            if (!wav_path.empty()) wav.insert(wav.end(), buffer, buffer + got * 2);
            if (got < 2048) break;
        }
        if (shot_every > 0 && !shot.empty() && (f + 1) % shot_every == 0) {
            char suffix[32];
            std::snprintf(suffix, sizeof suffix, "_%05d.bmp", f + 1);
            const std::size_t dot = shot.find_last_of('.');
            saveFrame(sys, (dot == std::string::npos ? shot : shot.substr(0, dot)) + suffix);
        }
    }
    sys.flushSave();
    const auto& info = sys.cart->info();
    std::printf("%s | %s | %d frames | PC %06X\n", info.title.c_str(), sys.cart->mapperName().c_str(), frames,
                sys.cpu.getProgramCounter());
    if (!wav_path.empty()) writeWav(wav_path, wav);
    if (!shot.empty()) saveFrame(sys, shot);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // a GUI program has no console; borrow the one we were started from, if any
    if (argc > 1 && AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
#endif
    App::Options options;
    int headless = -1;
    std::string shot, script, wav;
    int shot_every = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--help" || a == "-h" || a == "/?") { usage(); return 0; }
        else if (a == "--version") { std::printf("%s\n", SF_VERSION_STRING); return 0; }
        else if (a == "--fullscreen") options.fullscreen = true;
        else if (a == "--visualizer" || a == "--visualize") options.visualizer = true;
        else if (a == "--manipulator") options.manipulator = true;
        else if (a == "--trace") options.trace_path = next();
        else if (a == "--headless" || a == "--headless-frames") headless = std::atoi(next().c_str());
        else if (a == "--screenshot" || a == "--dump-frame") shot = next();
        else if (a == "--pad1-script") script = next();
        else if (a == "--wav") wav = next();
        else if (a == "--screenshot-every") shot_every = std::atoi(next().c_str());
        else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "unknown option %s (try --help)\n", a.c_str()); return 2; }
        else options.rom = a;
    }
    if (headless >= 0) {
        if (options.rom.empty()) { std::fprintf(stderr, "--headless needs a ROM\n"); return 2; }
        return runHeadless(options.rom, headless, shot, script, wav, options.trace_path, shot_every);
    }
    App app;
    return app.run(options);
}
