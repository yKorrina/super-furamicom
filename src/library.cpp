#include "library.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>

namespace fs = std::filesystem;

bool isRomFile(const std::string& path) {
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return ext == ".sfc" || ext == ".smc" || ext == ".swc" || ext == ".fig";
}

static std::string chipLabel(const Cartridge::Info& info) {
    std::string label;
    switch (info.mapper) {
    case Cartridge::Mapper::LoROM: label = "LoROM"; break;
    case Cartridge::Mapper::HiROM: label = "HiROM"; break;
    case Cartridge::Mapper::ExHiROM: label = "ExHiROM"; break;
    case Cartridge::Mapper::SuperFX: label = "SuperFX"; break;
    case Cartridge::Mapper::SA1: label = "SA-1"; break;
    }
    if (info.has_dsp1) label += " + DSP-1";
    return label;
}

GameEntry describeGame(const std::string& path) {
    GameEntry e;
    e.path = path;
    e.file = fs::path(path).filename().string();
    Cartridge::Info info;
    if (Cartridge::probe(path, info)) {
        e.valid = true;
        e.title = info.title;
        e.chip = chipLabel(info);
        e.region = info.region == Cartridge::Region::PAL ? "PAL" : "NTSC";
        e.size = info.rom_size;
        e.battery = info.battery;
    }
    // headers are often blank or shouty; prefer a readable file name then
    const std::string stem = fs::path(path).stem().string();
    if (e.title.empty() || e.title.find_first_not_of(' ') == std::string::npos) e.title = stem;
    return e;
}

std::vector<GameEntry> scanLibrary(const std::vector<std::string>& folders) {
    std::vector<GameEntry> games;
    std::set<std::string> seen;
    for (const auto& folder : folders) {
        std::error_code ec;
        if (!fs::is_directory(folder, ec)) continue;
        fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
        int depth_guard = 0;
        for (; it != end && !ec; it.increment(ec)) {
            if (++depth_guard > 20000) break;
            if (!it->is_regular_file(ec)) continue;
            const std::string p = it->path().string();
            if (!isRomFile(p)) continue;
            const std::string canon = fs::weakly_canonical(it->path(), ec).string();
            if (!seen.insert(canon.empty() ? p : canon).second) continue;
            games.push_back(describeGame(p));
        }
    }
    std::sort(games.begin(), games.end(), [](const GameEntry& a, const GameEntry& b) {
        std::string x = a.file, y = b.file;
        std::transform(x.begin(), x.end(), x.begin(), ::tolower);
        std::transform(y.begin(), y.end(), y.begin(), ::tolower);
        return x < y;
    });
    return games;
}
