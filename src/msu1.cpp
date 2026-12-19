#include "msu1.hpp"
#include "state.hpp"

#include <algorithm>
#include <cstring>

namespace {
constexpr uint32_t kCacheSize = 64 * 1024;
constexpr uint32_t kChunkFrames = 4096;
constexpr double kStep = 44100.0 / APU::kSampleRate;
}

bool MSU1::presentFor(const std::string& b) {
    std::ifstream f(b + ".msu", std::ios::binary);
    return (bool)f;
}

MSU1::MSU1(const std::string& b) : base(b) {
    data.open(base + ".msu", std::ios::binary);
    reset();
}

void MSU1::reset() {
    data_offset = seek_target = 0;
    data_cache.clear();
    cache_start = 0;
    audio.close();
    open_track = -1;
    track_number = track_latch = 0;
    audio_ok = audio_playing = audio_repeat = audio_error = false;
    volume = 255;
    loop_frame = total_frames = 0;
    position = 0;
    chunk.clear();
    chunk_start = 0;
}

uint8_t MSU1::dataByte() {
    if (data_offset < cache_start || data_offset >= cache_start + data_cache.size()) {
        cache_start = data_offset;
        data_cache.assign(kCacheSize, 0);
        data.clear();
        data.seekg(data_offset);
        data.read(reinterpret_cast<char*>(data_cache.data()), kCacheSize);
        data_cache.resize((std::size_t)std::max<std::streamsize>(0, data.gcount()));
        if (data_cache.empty()) {
            ++data_offset;
            return 0;
        }
    }
    return data_cache[data_offset++ - cache_start];
}

uint8_t MSU1::read(uint16_t address) {
    static const char ident[] = "S-MSU1";
    switch (address & 7) {
    case 0:
        return (uint8_t)((audio_repeat ? 0x20 : 0) | (audio_playing ? 0x10 : 0) | (audio_error ? 0x08 : 0) | 0x01);
    case 1:
        return dataByte();
    default:
        return (uint8_t)ident[(address & 7) - 2];
    }
}

void MSU1::write(uint16_t address, uint8_t value) {
    switch (address & 7) {
    case 0: case 1: case 2:
        seek_target = (seek_target & ~(0xFFu << ((address & 3) * 8))) | ((uint32_t)value << ((address & 3) * 8));
        break;
    case 3:
        seek_target = (seek_target & 0x00FFFFFFu) | ((uint32_t)value << 24);
        data_offset = seek_target;
        break;
    case 4:
        track_latch = (uint16_t)((track_latch & 0xFF00) | value);
        break;
    case 5:
        track_latch = (uint16_t)((track_latch & 0x00FF) | (value << 8));
        track_number = track_latch;
        openTrack();
        break;
    case 6:
        volume = value;
        break;
    case 7:
        if (!audio_ok) break;
        audio_playing = value & 1;
        audio_repeat = value & 2;
        break;
    }
}

void MSU1::openTrack() {
    audio.close();
    audio.clear();
    audio_playing = audio_repeat = false;
    position = 0;
    chunk.clear();
    audio.open(base + "-" + std::to_string(track_number) + ".pcm", std::ios::binary | std::ios::ate);
    open_track = track_number;
    audio_ok = false;
    if (audio) {
        const std::streamoff size = audio.tellg();
        char head[8] = {};
        audio.seekg(0);
        audio.read(head, 8);
        if (size >= 8 && std::memcmp(head, "MSU1", 4) == 0) {
            loop_frame = (uint32_t)(uint8_t)head[4] | ((uint32_t)(uint8_t)head[5] << 8) | ((uint32_t)(uint8_t)head[6] << 16) |
                         ((uint32_t)(uint8_t)head[7] << 24);
            total_frames = (uint32_t)((size - 8) / 4);
            audio_ok = true;
        }
    }
    audio_error = !audio_ok;
}

bool MSU1::frameAt(uint32_t frame, int16_t& l, int16_t& r) {
    if (frame >= total_frames) return false;
    if (chunk.empty() || frame < chunk_start || frame >= chunk_start + chunk.size() / 2) {
        chunk_start = frame;
        chunk.assign(kChunkFrames * 2, 0);
        audio.clear();
        audio.seekg(8 + (std::streamoff)frame * 4);
        audio.read(reinterpret_cast<char*>(chunk.data()), kChunkFrames * 4);
        const std::size_t got = (std::size_t)std::max<std::streamsize>(0, audio.gcount()) / 4;
        chunk.resize(got * 2);
        if (chunk.empty()) return false;
        // the files are little-endian; fix up on big-endian hosts
        const uint16_t probe = 1;
        if (*reinterpret_cast<const uint8_t*>(&probe) == 0)
            for (auto& s : chunk) s = (int16_t)(((uint16_t)s >> 8) | ((uint16_t)s << 8));
    }
    const std::size_t i = (frame - chunk_start) * 2;
    l = chunk[i];
    r = chunk[i + 1];
    return true;
}

void MSU1::mixSample(int& left, int& right) {
    if (!audio_playing) return;
    uint32_t frame = (uint32_t)position;
    if (frame + 1 >= total_frames) {
        if (audio_repeat && loop_frame < total_frames) {
            position = loop_frame;
            frame = loop_frame;
        } else {
            audio_playing = false;
            return;
        }
    }
    int16_t l0, r0, l1, r1;
    if (!frameAt(frame, l0, r0)) { audio_playing = false; return; }
    if (!frameAt(frame + 1, l1, r1)) { l1 = l0; r1 = r0; }
    const double t = position - frame;
    const int l = (int)(l0 + (l1 - l0) * t);
    const int r = (int)(r0 + (r1 - r0) * t);
    left += l * volume / 255;
    right += r * volume / 255;
    position += kStep;
}

void MSU1::serialize(State& s) {
    constexpr double no_track = -1.0;
    s.tag("MSU1");
    bool playing = audio_playing, repeat = audio_repeat;
    double at = open_track < 0 ? no_track : position;
    s.all(data_offset, seek_target, track_number, track_latch, playing, repeat, volume, at);
    if (!s.saving) {
        if (at == no_track) {
            if (audio.is_open()) audio.close();
            open_track = -1;
            audio_ok = audio_error = false;
            chunk.clear();
            at = 0.0;
        } else if (open_track != track_number) {
            openTrack();
        }
        audio_playing = audio_ok && playing;
        audio_repeat = repeat;
        position = at;
    }
}
