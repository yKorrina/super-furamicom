#include "library.hpp"

#include "system.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>

namespace fs = std::filesystem;

bool isRomFile(const std::string& path) {
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return ext == ".sfc" || ext == ".smc" || ext == ".swc" || ext == ".fig" || ext == ".st";
}

static std::string chipLabel(const Cartridge::Info& info) {
    std::string label;
    switch (info.mapper) {
    case Cartridge::Mapper::LoROM: label = "LoROM"; break;
    case Cartridge::Mapper::HiROM: label = "HiROM"; break;
    case Cartridge::Mapper::ExHiROM: label = "ExHiROM"; break;
    case Cartridge::Mapper::SuperFX: label = "SuperFX"; break;
    case Cartridge::Mapper::SA1: label = "SA-1"; break;
    case Cartridge::Mapper::SufamiTurbo: label = "Sufami Turbo"; break;
    }
    if (info.chip != Cartridge::Chip::None) label += std::string(" + ") + Cartridge::chipName(info.chip);
    return label;
}

static const char* countryName(uint8_t code) {
    switch (code) {
    case 0x00: return "Japan";
    case 0x01: return "USA";
    case 0x0B: return "China";
    case 0x0C: return "Indonesia";
    case 0x0D: return "Korea";
    case 0x0F: return "Canada";
    case 0x10: return "Brazil";
    case 0x11: return "Australia";
    default: return code >= 0x02 && code <= 0x0A ? "Europe" : "";
    }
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
        e.country = countryName(info.country);
        if (e.country.empty()) e.country = e.region;
        e.size = info.rom_size;
        e.battery = info.battery;
        if (e.battery) System::findSave(path, &e.has_save);
    }
    // Headers are often shouty and cut short at 21 letters, while ROM sets
    // name their files properly ("Mega Man X2 (USA).sfc"). Use the file name
    // when it reads like a title, without the tags in brackets.
    std::string name = fs::path(path).stem().string();
    for (;;) {
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (name.empty() || (name.back() != ')' && name.back() != ']')) break;
        const std::size_t open = name.find_last_of(name.back() == ')' ? '(' : '[');
        if (open == std::string::npos || open == 0) break;
        name.erase(open);
    }
    bool lower = false, upper = false;
    for (char ch : name) {
        lower |= ch >= 'a' && ch <= 'z';
        upper |= ch >= 'A' && ch <= 'Z';
    }
    // "Legend of Zelda, The - A Link..." reads better as "The Legend of Zelda - ..."
    const std::size_t the = name.find(", The");
    if (the != std::string::npos && (the + 5 == name.size() || name[the + 5] == ' '))
        name = "The " + name.substr(0, the) + name.substr(the + 5);
    const bool reads_well = name.size() > 3 && name.find(' ') != std::string::npos && (upper || !lower);
    if (reads_well || e.title.empty() || e.title.find_first_not_of(' ') == std::string::npos)
        e.title = name.empty() ? fs::path(path).stem().string() : name;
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
        std::string x = a.title + '\n' + a.file, y = b.title + '\n' + b.file;
        std::transform(x.begin(), x.end(), x.begin(), ::tolower);
        std::transform(y.begin(), y.end(), y.begin(), ::tolower);
        return x < y;
    });
    return games;
}

uint64_t libraryStamp(const std::vector<std::string>& folders) {
    uint64_t stamp = 1469598103934665603ull;
    const auto add = [&](uint64_t v) { stamp = (stamp ^ v) * 1099511628211ull; };
    for (const auto& folder : folders) {
        std::error_code ec;
        if (!fs::is_directory(folder, ec)) continue;
        fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
        int guard = 0;
        for (; it != end && !ec; it.increment(ec)) {
            if (++guard > 20000) break;
            if (!it->is_regular_file(ec)) continue;
            std::string ext = it->path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            if (ext != ".srm" && ext != ".sav" && !isRomFile(it->path().string())) continue;
            for (char ch : it->path().string()) add((uint8_t)ch);
            add((uint64_t)it->file_size(ec));
            add((uint64_t)fs::last_write_time(it->path(), ec).time_since_epoch().count());
        }
    }
    return stamp;
}
