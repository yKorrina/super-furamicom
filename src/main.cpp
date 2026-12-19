// Super Furamicom - command line entry point.
//
//   furamicom                      open the game list
//   furamicom game.sfc             start a game straight away
//   furamicom --headless N game    run N frames without a window (testing)

#include "analog.hpp"
#include "app.hpp"
#include "crt.hpp"
#include "netplay.hpp"
#include "system.hpp"
#include "version.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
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
        "  --load-state FILE      start from a save state\n"
        "  --headless [N]         run without a window and exit\n"
        "  --frames N             number of headless frames to run\n"
        "  --screenshot FILE      with --headless: save the last frame (.bmp)\n"
        "  --pad1-script SPEC     with --headless: pad input, e.g. \"60:1000,70:0\"\n"
        "                         (frame:hex mask; 1000 = Start, 0080 = A, 8000 = B)\n"
        "  --wav FILE             with --headless: record the sound output\n"
        "  --screenshot-every N   with --headless: also save every Nth frame\n"
        "  --video KIND           rgb, component, svideo or composite: screenshots go\n"
        "                         through that signal and back, like a TV shows it\n"
        "                         (--video-out is an alias)\n"
        "  --crt                  apply the CRT filter to headless screenshots\n"
        "  --crt-preset KIND      consumer, pvm, arcade or living (implies --crt)\n"
        "  --signal FILE          with --headless: write the raw analog signal\n"
        "                         (32-bit floats, volts, one sample per master clock)\n"
        "  --port1 KIND           pad or mouse\n"
        "  --port2 KIND           pad, mouse, scope or multitap\n"
        "  --mouse-script SPEC    with --headless: \"frame:dx/dy/buttons,...\" (1 = left, 2 = right)\n"
        "  --scope-script SPEC    with --headless: \"frame:x/y/buttons,...\" (1 fire, 2 cursor, 4 pause)\n"
        "  --pad2-script SPEC     with --headless: like --pad1-script, for the second port\n"
        "  --netplay-host PORT    with --headless: wait for a second copy to join\n"
        "  --netplay-join A:PORT  with --headless: join a hosted game\n"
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

struct Headless {
    std::string rom, shot, script, script2, wav, trace, signal, state;
    std::string port1 = "pad", port2 = "pad", mouse_script, scope_script;
    int frames = 1, shot_every = 0;
    int video_out = -1;
    bool crt = false;
    crt::Preset crt_preset = crt::Preset::ConsumerTV;
    std::string net_host, net_join;
};

Device deviceNamed(const std::string& n) {
    if (n == "mouse") return Device::Mouse;
    if (n == "scope" || n == "superscope") return Device::SuperScope;
    if (n == "multitap" || n == "mp5") return Device::Multitap;
    if (n == "none") return Device::None;
    return Device::Pad;
}

// "frame:a/b/c,frame:a/b/c" -> the three numbers from each frame on
std::map<int, std::array<int, 3>> parseTriples(const std::string& spec) {
    std::map<int, std::array<int, 3>> out;
    std::size_t pos = 0;
    while (pos < spec.size()) {
        std::size_t comma = spec.find(',', pos);
        if (comma == std::string::npos) comma = spec.size();
        int f = 0, a = 0, b = 0, c = 0;
        if (std::sscanf(spec.substr(pos, comma - pos).c_str(), "%d:%d/%d/%d", &f, &a, &b, &c) == 4) out[f] = {a, b, c};
        pos = comma + 1;
    }
    return out;
}

bool saveBitmap(const std::string& path, uint32_t* pixels, int width, int height) {
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels, width, height, 32, width * 4,
                                                              SDL_PIXELFORMAT_ARGB8888);
    const bool saved = surface && SDL_SaveBMP(surface, path.c_str()) == 0;
    if (!saved) std::fprintf(stderr, "can't save %s: %s\n", path.c_str(), SDL_GetError());
    if (surface) SDL_FreeSurface(surface);
    return saved;
}

bool saveFrame(System& sys, const std::string& path, const uint32_t* picture) {
    const int lines = sys.ppu.visibleLines();
    const bool hires = picture || sys.ppu.frameUsedHiRes();
    const uint32_t* src = picture ? picture : sys.ppu.frame();
    const int w = hires ? 512 : 256;
    std::vector<uint32_t> px((std::size_t)w * lines);
    for (int y = 0; y < lines; ++y)
        for (int x = 0; x < w; ++x) px[(std::size_t)y * w + x] = src[y * PPU::kWidth + (hires ? x : x * 2)];
    return saveBitmap(path, px.data(), w, lines);
}

void writeSignalInfo(const std::string& path, const analog::Signal& s, int frames) {
    FILE* f = std::fopen((path + ".txt").c_str(), "w");
    if (!f) return;
    std::fprintf(f, "format: 32-bit little-endian float, volts, channels interleaved\n");
    std::fprintf(f, "channels:");
    for (int c = 0; c < s.channels; ++c) std::fprintf(f, " %s", s.names[c]);
    std::fprintf(f, "\nsample rate: %.0f Hz (one sample per master clock)\n", s.sample_rate);
    std::fprintf(f, "samples per line: %d\nlines per frame: %d\nframes: %d\n", analog::kLineSamples, analog::kFrameLines, frames);
    std::fprintf(f, "line layout: sync 0-%d, burst %d-%d, picture %d-%d\n", analog::kSyncEnd - 1, analog::kBurstStart,
                 analog::kBurstEnd - 1, analog::kPictureStart, analog::kPictureStart + analog::kPictureSamples - 1);
    std::fprintf(f, "frame layout: vertical sync on lines 0-8, PPU line 1 on line %d\n", analog::kFirstPictureLine);
    std::fclose(f);
}

int runHeadless(const Headless& h) {
    auto sys_ptr = std::make_unique<System>();
    System& sys = *sys_ptr;
    std::string error;
    if (!sys.load(h.rom, error)) {
        std::fprintf(stderr, "can't load %s: %s\n", h.rom.c_str(), error.c_str());
        return 1;
    }
    if (!h.state.empty()) {
        std::ifstream in(h.state, std::ios::binary);
        const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!sys.loadState(data, error)) {
            std::fprintf(stderr, "can't load %s: %s\n", h.state.c_str(), error.c_str());
            return 1;
        }
    }
    if (!h.trace.empty()) sys.cpu.enableTrace(h.trace);
    const auto script = parseScript(h.script);
    const auto script2 = parseScript(h.script2);
    const auto mouse_script = parseTriples(h.mouse_script);
    const auto scope_script = parseTriples(h.scope_script);
    sys.bus.port(0).setDevice(deviceNamed(h.port1));
    sys.bus.port(1).setDevice(deviceNamed(h.port2));
    std::array<int, 3> mouse{}, scope{{-1, -1, 0}};
    uint16_t pad2 = 0;
    analog::Encoder encoder;
    analog::Decoder decoder;
    analog::Signal signal;
    std::vector<uint32_t> picture;
    crt::Filter crt_filter;
    std::vector<uint32_t> crt_picture;
    const auto crt_params = crt::presetParams(h.crt_preset);
    if (h.crt) {
        decoder.saturation = crt_params.saturation;
        decoder.noise = crt_params.noise;
    }
    FILE* signal_file = h.signal.empty() ? nullptr : std::fopen(h.signal.c_str(), "wb");
    const int video_out = h.video_out >= 0 ? h.video_out : (signal_file ? 3 : -1);
    const auto analogFrame = [&](bool decode_picture) {
        encoder.encode(sys.ppu.rawFrame(), sys.ppu.visibleLines(), sys.ppu.interlace(), (analog::Output)video_out, signal);
        if (decode_picture) {
            picture.resize((std::size_t)PPU::kWidth * sys.ppu.visibleLines());
            decoder.decode(signal, sys.ppu.visibleLines(), picture.data(), PPU::kWidth);
        }
    };
    const auto savePicture = [&](const std::string& path, int frame) {
        const uint32_t* src = video_out >= 0 ? picture.data() : nullptr;
        if (!h.crt) return saveFrame(sys, path, src);
        const int lines = sys.ppu.visibleLines();
        const int w = PPU::kWidth * 2, height = lines * 3;
        crt_picture.resize((std::size_t)w * height);
        crt_filter.apply(src ? src : sys.ppu.frame(), PPU::kWidth, lines, PPU::kWidth,
                         crt_picture.data(), w, height, w, crt_params, sys.ppu.interlace(), uint32_t(frame));
        return saveBitmap(path, crt_picture.data(), w, height);
    };
    bool shots_ok = true;
    const int frames = h.frames;
    Netplay net;
    if (!h.net_host.empty() || !h.net_join.empty()) {
        std::string err;
        bool ok;
        if (!h.net_host.empty()) {
            ok = net.host((uint16_t)std::atoi(h.net_host.c_str()), err);
        } else {
            const std::size_t colon = h.net_join.rfind(':');
            ok = net.join(h.net_join.substr(0, colon), (uint16_t)std::atoi(h.net_join.substr(colon + 1).c_str()), err);
        }
        if (!ok) {
            std::fprintf(stderr, "netplay: %s\n", err.c_str());
            return 1;
        }
    }
    std::vector<int16_t> wav;
    int16_t buffer[4096];
    uint16_t pad = 0;
    for (int f = 0; f < frames; ++f) {
        const auto it = script.find(f);
        if (it != script.end()) pad = it->second;
        if (net.active()) {
            uint16_t p1 = 0, p2 = 0;
            while (!net.pump(sys, pad, p1, p2)) {
                if (net.phase() == Netplay::Phase::Failed) {
                    std::fprintf(stderr, "netplay: %s\n", net.status().c_str());
                    return 1;
                }
                SDL_Delay(1);
            }
            sys.bus.setPads(p1, p2);
            sys.runFrame();
            net.frameDone(sys);
        } else {
            if (const auto m = mouse_script.find(f); m != mouse_script.end()) mouse = m->second;
            if (const auto c = scope_script.find(f); c != scope_script.end()) scope = c->second;
            if (const auto p2 = script2.find(f); p2 != script2.end()) pad2 = p2->second;
            for (int port = 0; port < 2; ++port) {
                PortInput in = PortInput::pad(port == 0 ? pad : pad2);
                switch (sys.bus.port(port).device()) {
                case Device::Mouse:
                    in.dx = (int16_t)mouse[0];
                    in.dy = (int16_t)mouse[1];
                    in.buttons = (uint8_t)mouse[2];
                    break;
                case Device::SuperScope:
                    in.x = (int16_t)scope[0];
                    in.y = (int16_t)scope[1];
                    in.buttons = (uint8_t)scope[2];
                    break;
                case Device::Multitap:
                    in.pads = {pad2, pad2, pad2, pad2};
                    break;
                default:
                    break;
                }
                sys.bus.setInput(port, in);
            }
            sys.runFrame();
        }
        std::size_t got;
        while ((got = sys.apu.takeSamples(buffer, 2048)) > 0) {
            if (!h.wav.empty()) wav.insert(wav.end(), buffer, buffer + got * 2);
            if (got < 2048) break;
        }
        const bool want_shot = h.shot_every > 0 && !h.shot.empty() && (f + 1) % h.shot_every == 0;
        const bool decode_picture = want_shot || (!h.shot.empty() && f + 1 == frames);
        if (video_out >= 0 && (signal_file || decode_picture)) analogFrame(decode_picture);
        if (signal_file) {
            std::vector<float> interleaved((std::size_t)analog::kFrameLines * analog::kLineSamples * signal.channels);
            for (std::size_t n = 0; n < (std::size_t)analog::kFrameLines * analog::kLineSamples; ++n)
                for (int c = 0; c < signal.channels; ++c) interleaved[n * signal.channels + c] = signal.ch[c][n];
            std::fwrite(interleaved.data(), sizeof(float), interleaved.size(), signal_file);
        }
        if (want_shot) {
            char suffix[32];
            std::snprintf(suffix, sizeof suffix, "_%05d.bmp", f + 1);
            const std::size_t dot = h.shot.find_last_of('.');
            shots_ok &= savePicture((dot == std::string::npos ? h.shot : h.shot.substr(0, dot)) + suffix, f);
        }
    }
    if (signal_file) {
        std::fclose(signal_file);
        writeSignalInfo(h.signal, signal, frames);
    }
    sys.flushSave();
    const auto& info = sys.cart->info();
    uint32_t sum = 2166136261u;
    for (std::size_t i = 0; i < 0x20000; ++i) sum = (sum ^ sys.bus.wramData()[i]) * 16777619u;
    std::printf("%s | %s | %d frames | PC %06X | RAM %08X\n", info.title.c_str(), sys.cart->mapperName().c_str(), frames,
                sys.cpu.getProgramCounter(), sum);
    if (!h.wav.empty()) writeWav(h.wav, wav);
    if (!h.shot.empty()) {
        if (video_out >= 0 && picture.empty()) analogFrame(true);
        shots_ok &= savePicture(h.shot, frames > 0 ? frames - 1 : 0);
    }
    return shots_ok ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // a GUI program has no console; borrow the one we were started from unless output is already redirected
    if (argc > 1) {
        auto hasStream = [](DWORD which) {
            HANDLE h = GetStdHandle(which);
            return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
        };
        const bool out_ok = hasStream(STD_OUTPUT_HANDLE);
        const bool err_ok = hasStream(STD_ERROR_HANDLE);
        if ((!out_ok || !err_ok) && AttachConsole(ATTACH_PARENT_PROCESS)) {
            if (!out_ok) std::freopen("CONOUT$", "w", stdout);
            if (!err_ok) std::freopen("CONOUT$", "w", stderr);
        }
    }
#endif
    App::Options options;
    Headless h;
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--help" || a == "-h" || a == "/?") { usage(); return 0; }
        else if (a == "--version") { std::printf("%s\n", SF_VERSION_STRING); return 0; }
        else if (a == "--fullscreen") options.fullscreen = true;
        else if (a == "--visualizer" || a == "--visualize") options.visualizer = true;
        else if (a == "--manipulator") options.manipulator = true;
        else if (a == "--trace") options.trace_path = next();
        else if (a == "--load-state") options.state_path = next();
        else if (a == "--headless") {
            headless = true;
            if (i + 1 < argc) {
                const std::string count = argv[i + 1];
                if (!count.empty() && count.find_first_not_of("0123456789") == std::string::npos)
                    h.frames = std::atoi(next().c_str());
            }
        }
        else if (a == "--headless-frames" || a == "--frames") {
            if (a == "--headless-frames") headless = true;
            const auto count = next();
            if (count.empty() || count.find_first_not_of("0123456789") != std::string::npos) {
                std::fprintf(stderr, "%s needs a nonnegative frame count\n", a.c_str());
                return 2;
            }
            h.frames = std::atoi(count.c_str());
        }
        else if (a == "--screenshot" || a == "--dump-frame") h.shot = next();
        else if (a == "--pad1-script") h.script = next();
        else if (a == "--pad2-script") h.script2 = next();
        else if (a == "--port1") h.port1 = next();
        else if (a == "--port2") h.port2 = next();
        else if (a == "--mouse-script") h.mouse_script = next();
        else if (a == "--scope-script") h.scope_script = next();
        else if (a == "--wav") h.wav = next();
        else if (a == "--screenshot-every") h.shot_every = std::atoi(next().c_str());
        else if (a == "--signal") h.signal = next();
        else if (a == "--netplay-host") h.net_host = next();
        else if (a == "--netplay-join") h.net_join = next();
        else if (a == "--video-out" || a == "--video") {
            const std::string k = next();
            if (k == "rgb") h.video_out = 0;
            else if (k == "component") h.video_out = 1;
            else if (k == "svideo" || k == "s-video") h.video_out = 2;
            else if (k == "composite") h.video_out = 3;
            else { std::fprintf(stderr, "unknown video signal '%s' (try --help)\n", k.c_str()); return 2; }
        }
        else if (a == "--crt") h.crt = true;
        else if (a == "--crt-preset") {
            const std::string p = next();
            if (p == "consumer") h.crt_preset = crt::Preset::ConsumerTV;
            else if (p == "pvm") h.crt_preset = crt::Preset::PVM;
            else if (p == "arcade") h.crt_preset = crt::Preset::Arcade;
            else if (p == "living") h.crt_preset = crt::Preset::LivingRoom;
            else { std::fprintf(stderr, "unknown CRT preset '%s' (try --help)\n", p.c_str()); return 2; }
            h.crt = true;
        }
        else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "unknown option %s (try --help)\n", a.c_str()); return 2; }
        else options.rom = a;
    }
    std::string base;
    if (char* p = SDL_GetBasePath()) {
        base = p;
        SDL_free(p);
    }
    Cartridge::setFirmwareFolders({base, base + "firmware/"});
    if (headless) {
        if (options.rom.empty()) { std::fprintf(stderr, "--headless needs a ROM\n"); return 2; }
        h.rom = options.rom;
        h.trace = options.trace_path;
        h.state = options.state_path;
        return runHeadless(h);
    }
    auto app = std::make_unique<App>();
    return app->run(options);
}
