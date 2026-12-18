// MSU-1: the streaming add-on used by fan translations and homebrew. A ROM
// gets it when a "<name>.msu" data file sits next to it; CD-quality audio
// tracks come from "<name>-<n>.pcm" files.

#pragma once

#include "apu.hpp"

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

class State;

class MSU1 : public AudioSource {
public:
    explicit MSU1(const std::string& rom_path_without_extension);

    static bool presentFor(const std::string& rom_path_without_extension);

    void reset();
    void serialize(State& s);
    uint8_t read(uint16_t address);
    void write(uint16_t address, uint8_t value);

    // adds the audio track to one 32 kHz output sample
    void mixSample(int& left, int& right) override;

    bool playing() const { return audio_playing; }
    uint16_t track() const { return track_number; }

private:
    std::string base;
    std::ifstream data;
    uint32_t data_offset = 0;
    uint32_t seek_target = 0;
    std::vector<uint8_t> data_cache;
    uint32_t cache_start = 0;

    std::ifstream audio;
    uint16_t track_number = 0;
    int open_track = -1;
    uint16_t track_latch = 0;
    bool audio_ok = false;
    bool audio_playing = false;
    bool audio_repeat = false;
    bool audio_error = false;
    uint8_t volume = 255;
    uint32_t loop_frame = 0;
    uint32_t total_frames = 0;
    double position = 0.0;          // in 44.1 kHz frames
    std::vector<int16_t> chunk;     // decoded frames, stereo
    uint32_t chunk_start = 0;

    uint8_t dataByte();
    void openTrack();
    bool frameAt(uint32_t frame, int16_t& l, int16_t& r);
};
