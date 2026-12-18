// Finds ROM files in the configured folders and reads their headers.

#pragma once

#include "cartridge.hpp"

#include <cstdint>
#include <string>
#include <vector>

struct GameEntry {
    std::string path;
    std::string file;      // file name only
    std::string title;     // from the header, or the file name
    std::string chip;      // "LoROM", "SuperFX", ...
    std::string region;    // "NTSC" or "PAL"
    std::string country;   // "USA", "Japan", "Europe", ...
    std::size_t size = 0;
    bool battery = false;
    bool has_save = false;
    bool valid = false;
};

std::vector<GameEntry> scanLibrary(const std::vector<std::string>& folders);
// changes when ROM or save files are added, removed or rewritten
uint64_t libraryStamp(const std::vector<std::string>& folders);
GameEntry describeGame(const std::string& path);
bool isRomFile(const std::string& path);
