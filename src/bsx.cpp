#include "bsx.hpp"

#include "clock.hpp"
#include "state.hpp"

#include <algorithm>

namespace {

// Sharp 8M Memory Pack vendor info table returned in command 0x75 mode
uint8_t vendorByte(uint32_t offset) {
    const uint32_t idx = offset & 0xFFFF;
    if (idx >= 0xFF00 && idx < 0xFF10) {
        static const uint8_t kInfo[16] = {
            0x4D, 0x00, 0x50, 0x00, 0x00, 0x00, 0x2A, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        };
        return kInfo[idx - 0xFF00];
    }
    if (idx < 0x10) {
        static const uint8_t kInfo[16] = {
            0x4D, 0x00, 0x50, 0x00, 0x00, 0x00, 0x2A, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        };
        return kInfo[idx];
    }
    return 0x00;
}

} // namespace

BSX::BSX(const std::vector<uint8_t>& bios, std::vector<uint8_t>& sram, std::vector<uint8_t> flash_data)
    : bios(bios), sram(sram), psram(0x80000, 0x00), flash(std::move(flash_data)) {
    sim_seconds = hostSeconds();
    reset();
}

int64_t BSX::hostSeconds() {
    return clock_util::hostSeconds();
}

int64_t BSX::clockOffset() const { return sim_seconds - hostSeconds(); }

void BSX::setClockOffset(int64_t seconds) {
    saved_offset = seconds;
    sim_seconds = hostSeconds() + seconds;
    sim_clocks = 0;
}

void BSX::reset() {
    mcc_staged.fill(0);
    mcc_staged[0x07] = 0x80; // BIOS at $00-$1F
    mcc_staged[0x08] = 0x80; // BIOS at $80-$9F
    mcc = mcc_staged;
    flash_mode = FlashMode::Array;
    flash_status = 0x80;
    flash_page_buf = 0;
    stream = {};
    r2194 = 0;
    r2196 = 0;
    r2197 = 0x80;
    r2198 = 0;
    r2199 = 0;
    sim_seconds = hostSeconds() + saved_offset;
    sim_clocks = 0;
}

void BSX::run(int64_t master_clocks) {
    sim_clocks += master_clocks;
    while (sim_clocks >= clock_util::kMasterClockHz) {
        sim_clocks -= clock_util::kMasterClockHz;
        ++sim_seconds;
    }
}

uint8_t BSX::flashRead(uint32_t offset) {
    if (flash.empty()) return 0xFF;
    switch (flash_mode) {
    case FlashMode::Status:
        return flash_status;
    case FlashMode::Vendor:
        return vendorByte(offset);
    case FlashMode::Array:
    default:
        return flash[offset % flash.size()];
    }
}

void BSX::flashWrite(uint32_t offset, uint8_t value) {
    if (flash.empty()) return;
    if (flash_mode == FlashMode::WriteByte) {
        flash[offset % flash.size()] &= value;
        flash_status = 0x80;
        flash_mode = FlashMode::Status;
        return;
    }
    if (flash_mode == FlashMode::EraseConfirm) {
        if (value == 0xD0) {
            // 64 KB sector erase (or chip erase if triggered via 0xA7)
            if (flash_page_buf == 0xA7) {
                std::fill(flash.begin(), flash.end(), 0xFF);
            } else {
                const std::size_t base = (offset % flash.size()) & ~std::size_t(0xFFFF);
                const std::size_t end = std::min(base + 0x10000, flash.size());
                std::fill(flash.begin() + (std::ptrdiff_t)base, flash.begin() + (std::ptrdiff_t)end, 0xFF);
            }
        }
        flash_status = 0x80;
        flash_mode = FlashMode::Status;
        return;
    }
    if (flash_mode == FlashMode::ResetConfirm) {
        flash_status = 0x80;
        flash_mode = FlashMode::Array;
        return;
    }
    switch (value) {
    case 0x00:
    case 0xFF:
        flash_mode = FlashMode::Array;
        break;
    case 0x10:
    case 0x40:
        flash_mode = FlashMode::WriteByte;
        break;
    case 0x20:
    case 0xA7:
        flash_page_buf = value;
        flash_mode = FlashMode::EraseConfirm;
        break;
    case 0x38:
        flash_mode = FlashMode::ResetConfirm;
        break;
    case 0x50:
        flash_status = 0x80;
        break;
    case 0x70:
        flash_status = 0x80;
        flash_mode = FlashMode::Status;
        break;
    case 0x72:
        flash_page_buf ^= 1;
        break;
    case 0x75:
        flash_mode = FlashMode::Vendor;
        break;
    default:
        break;
    }
}

void BSX::fillTimePacket(Stream& st) const {
    const int64_t now = sim_seconds;
    const int64_t days = now >= 0 ? now / 86400 : (now - 86399) / 86400;
    const int64_t secs = now - days * 86400;
    int64_t year = 1996;
    int month = 1, day = 1;
    clock_util::civilFromDays(days, year, month, day);
    const int sec = (int)(secs % 60);
    const int min = (int)(secs / 60 % 60);
    const int hour = (int)(secs / 3600);
    const int dow = (int)(((days + 4) % 7 + 7) % 7) + 1; // 1 = Sunday .. 7 = Saturday
    st.packet.fill(0);
    st.packet[0] = 0x00;
    st.packet[1] = 0x00;
    st.packet[2] = 0x00;
    st.packet[3] = 0x00;
    st.packet[4] = 0x00;
    st.packet[5] = 0x01;
    st.packet[6] = 0x01;
    st.packet[7] = 0x00;
    st.packet[8] = 0x00;
    st.packet[9] = 0x00;
    st.packet[10] = (uint8_t)sec;
    st.packet[11] = (uint8_t)min;
    st.packet[12] = (uint8_t)hour;
    st.packet[13] = (uint8_t)dow;
    st.packet[14] = (uint8_t)day;
    st.packet[15] = (uint8_t)month;
    st.packet[16] = (uint8_t)(year & 0xFF);
    st.packet[17] = (uint8_t)((year >> 8) & 0xFF);
}

void BSX::tuneStream(int idx) {
    Stream& st = stream[idx];
    const uint16_t channel = (uint16_t)(st.ch_lo | ((st.ch_hi & 0x3F) << 8));
    st.pos = 0;
    if (channel == 0x0000) {
        // Logical channel 0 = Broadcast Time Channel
        fillTimePacket(st);
        st.queue_count = 1;
        st.status_byte = 0x00;
        st.active = true;
    } else {
        st.queue_count = 0;
        st.status_byte = 0x00;
        st.active = false;
    }
}

bool BSX::readB(uint8_t reg, uint8_t& value) {
    if (reg < 0x88 || reg >= 0xA0) return false;
    switch (reg) {
    case 0x88: value = stream[0].ch_lo; return true;
    case 0x89: value = stream[0].ch_hi; return true;
    case 0x8A: value = stream[0].queue_count; return true;
    case 0x8B:
        value = stream[0].status_byte;
        return true;
    case 0x8C: {
        Stream& st = stream[0];
        if (!st.active) { value = 0x00; return true; }
        if (st.pos == 0) fillTimePacket(st);
        value = st.packet[st.pos];
        if (++st.pos >= 18) {
            st.pos = 0;
            if (st.queue_count > 0) --st.queue_count;
        }
        return true;
    }
    case 0x8D: value = stream[0].active ? 0x01 : 0x00; return true;

    case 0x8E: value = stream[1].ch_lo; return true;
    case 0x8F: value = stream[1].ch_hi; return true;
    case 0x90: value = stream[1].queue_count; return true;
    case 0x91:
        value = stream[1].status_byte;
        return true;
    case 0x92: {
        Stream& st = stream[1];
        if (!st.active) { value = 0x00; return true; }
        if (st.pos == 0) fillTimePacket(st);
        value = st.packet[st.pos];
        if (++st.pos >= 18) {
            st.pos = 0;
            if (st.queue_count > 0) --st.queue_count;
        }
        return true;
    }
    case 0x93: value = stream[1].active ? 0x01 : 0x00; return true;

    case 0x94: value = r2194; return true;
    case 0x96: value = r2196; return true;
    case 0x97: value = r2197; return true;
    case 0x98: value = r2198; return true;
    case 0x99: value = r2199; return true;
    default: value = 0x00; return true;
    }
}

bool BSX::writeB(uint8_t reg, uint8_t value) {
    if (reg < 0x88 || reg >= 0xA0) return false;
    switch (reg) {
    case 0x88: stream[0].ch_lo = value; return true;
    case 0x89: stream[0].ch_hi = value; tuneStream(0); return true;
    case 0x8B:
        stream[0].pos = 0;
        if (value == 0) tuneStream(0);
        return true;
    case 0x8C:
        stream[0].pos = 0;
        return true;

    case 0x8E: stream[1].ch_lo = value; return true;
    case 0x8F: stream[1].ch_hi = value; tuneStream(1); return true;
    case 0x91:
        stream[1].pos = 0;
        if (value == 0) tuneStream(1);
        return true;
    case 0x92:
        stream[1].pos = 0;
        return true;

    case 0x94: r2194 = value; return true;
    case 0x97: r2197 = value; return true;
    case 0x98: r2198 = value; return true;
    case 0x99: r2199 = value; return true;
    default: return true;
    }
}

bool BSX::read(uint32_t address, uint8_t& value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    const uint8_t b = bank & 0x7F;

    // MCC registers: $00-$0F:5000-$5FFF
    if (bank < 0x10 && a >= 0x5000 && a < 0x6000) {
        value = mcc[bank] & 0x80;
        return true;
    }
    // 32 KB battery-backed SRAM: $10-$17:5000-$5FFF
    if (bank >= 0x10 && bank < 0x18 && a >= 0x5000 && a < 0x6000) {
        if (sram.empty()) return false;
        value = sram[(((std::size_t)(bank - 0x10) << 12) | (a & 0x0FFF)) % sram.size()];
        return true;
    }

    const bool use_psram = (mcc[0x01] & 0x80) != 0;
    const bool hirom = (mcc[0x02] & 0x80) != 0;
    const bool psram_lo = (mcc[0x03] & 0x80) != 0;
    const bool psram_hi = (mcc[0x04] & 0x80) != 0;
    const bool map40_flash = (mcc[0x05] & 0x80) != 0;
    const bool map50_flash = (mcc[0x06] & 0x80) != 0;
    const bool bios_lo = (mcc[0x07] & 0x80) != 0;
    const bool bios_hi = (mcc[0x08] & 0x80) != 0;

    // Banks $00-$1F:8000-$FFFF -> BIOS when r07=1
    if (bank < 0x20 && a >= 0x8000 && bios_lo && !bios.empty()) {
        value = bios[(((std::size_t)bank << 15) | (a & 0x7FFF)) % bios.size()];
        return true;
    }
    // Banks $80-$9F:8000-$FFFF -> BIOS when r08=1
    if (bank >= 0x80 && bank < 0xA0 && a >= 0x8000 && bios_hi && !bios.empty()) {
        value = bios[(((std::size_t)(bank - 0x80) << 15) | (a & 0x7FFF)) % bios.size()];
        return true;
    }

    // Banks $20-$3F:6000-$7FFF -> PSRAM (when r03=1)
    if (bank >= 0x20 && bank < 0x40 && a >= 0x6000 && a < 0x8000 && psram_lo) {
        value = psram[(((std::size_t)(bank - 0x20) << 13) | (a & 0x1FFF)) & 0x7FFFF];
        return true;
    }
    // Banks $A0-$BF:6000-$7FFF -> PSRAM (when r04=1)
    if (bank >= 0xA0 && bank < 0xC0 && a >= 0x6000 && a < 0x8000 && psram_hi) {
        value = psram[(((std::size_t)(bank - 0xA0) << 13) | (a & 0x1FFF)) & 0x7FFFF];
        return true;
    }

    // Banks $40-$4F:0000-$FFFF -> PSRAM (r05=0) or Flash (r05=1)
    if (bank >= 0x40 && bank < 0x50) {
        const uint32_t off = ((uint32_t)(bank & 0x0F) << 16) | a;
        if (!map40_flash) {
            value = psram[off & 0x7FFFF];
            return true;
        }
        if (hasFlash()) {
            value = flashRead(off);
            return true;
        }
        return false;
    }
    // Banks $50-$5F:0000-$FFFF -> PSRAM (r06=0) or Flash (r06=1)
    if (bank >= 0x50 && bank < 0x60) {
        const uint32_t off = ((uint32_t)(bank & 0x0F) << 16) | a;
        if (!map50_flash) {
            value = psram[off & 0x7FFFF];
            return true;
        }
        if (hasFlash()) {
            value = flashRead(off);
            return true;
        }
        return false;
    }
    // Banks $60-$6F:0000-$FFFF -> PSRAM
    if (bank >= 0x60 && bank < 0x70) {
        value = psram[(((uint32_t)(bank & 0x0F) << 16) | a) & 0x7FFFF];
        return true;
    }
    // Banks $70-$77:0000-$FFFF -> PSRAM
    if (bank >= 0x70 && bank < 0x78) {
        value = psram[(((uint32_t)(bank - 0x70) << 16) | a) & 0x7FFFF];
        return true;
    }

    // Banks $00-$3F / $80-$BF : $8000-$FFFF (when not overridden by BIOS)
    if (b < 0x40 && a >= 0x8000) {
        const uint32_t off = hirom ? (((uint32_t)b << 16) | a) : (((uint32_t)b << 15) | (a & 0x7FFF));
        if (use_psram) {
            value = psram[off & 0x7FFFF];
            return true;
        }
        if (hasFlash()) {
            value = flashRead(off);
            return true;
        }
        return false;
    }

    // Banks $C0-$FF:0000-$FFFF -> Flash (or PSRAM if r01=1)
    if (bank >= 0xC0) {
        const uint32_t off = hirom ? (((uint32_t)(bank & 0x3F) << 16) | a) : (((uint32_t)(bank & 0x3F) << 15) | (a & 0x7FFF));
        if (use_psram) {
            value = psram[off & 0x7FFFF];
            return true;
        }
        if (hasFlash()) {
            value = flashRead(off);
            return true;
        }
        return false;
    }

    return false;
}

bool BSX::write(uint32_t address, uint8_t value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    const uint8_t b = bank & 0x7F;

    // MCC registers: $00-$0F:5000-$5FFF
    if (bank < 0x10 && a >= 0x5000 && a < 0x6000) {
        mcc_staged[bank] = value & 0x80;
        if (bank == 0x0E) mcc = mcc_staged;
        return true;
    }
    // 32 KB battery-backed SRAM: $10-$17:5000-$5FFF
    if (bank >= 0x10 && bank < 0x18 && a >= 0x5000 && a < 0x6000) {
        if (sram.empty()) return false;
        sram[(((std::size_t)(bank - 0x10) << 12) | (a & 0x0FFF)) % sram.size()] = value;
        return true;
    }

    const bool use_psram = (mcc[0x01] & 0x80) != 0;
    const bool hirom = (mcc[0x02] & 0x80) != 0;
    const bool psram_lo = (mcc[0x03] & 0x80) != 0;
    const bool psram_hi = (mcc[0x04] & 0x80) != 0;
    const bool map40_flash = (mcc[0x05] & 0x80) != 0;
    const bool map50_flash = (mcc[0x06] & 0x80) != 0;
    const bool bios_lo = (mcc[0x07] & 0x80) != 0;
    const bool bios_hi = (mcc[0x08] & 0x80) != 0;
    const bool flash_we = (mcc[0x0D] & 0x80) != 0;

    if (bank >= 0x20 && bank < 0x40 && a >= 0x6000 && a < 0x8000 && psram_lo) {
        psram[(((std::size_t)(bank - 0x20) << 13) | (a & 0x1FFF)) & 0x7FFFF] = value;
        return true;
    }
    if (bank >= 0xA0 && bank < 0xC0 && a >= 0x6000 && a < 0x8000 && psram_hi) {
        psram[(((std::size_t)(bank - 0xA0) << 13) | (a & 0x1FFF)) & 0x7FFFF] = value;
        return true;
    }

    if (bank >= 0x40 && bank < 0x50) {
        const uint32_t off = ((uint32_t)(bank & 0x0F) << 16) | a;
        if (!map40_flash) {
            psram[off & 0x7FFFF] = value;
            return true;
        }
        if (hasFlash() && flash_we) {
            flashWrite(off, value);
            return true;
        }
        return false;
    }
    if (bank >= 0x50 && bank < 0x60) {
        const uint32_t off = ((uint32_t)(bank & 0x0F) << 16) | a;
        if (!map50_flash) {
            psram[off & 0x7FFFF] = value;
            return true;
        }
        if (hasFlash() && flash_we) {
            flashWrite(off, value);
            return true;
        }
        return false;
    }
    if (bank >= 0x60 && bank < 0x70) {
        psram[(((uint32_t)(bank & 0x0F) << 16) | a) & 0x7FFFF] = value;
        return true;
    }
    if (bank >= 0x70 && bank < 0x78) {
        psram[(((uint32_t)(bank - 0x70) << 16) | a) & 0x7FFFF] = value;
        return true;
    }

    if (b < 0x40 && a >= 0x8000) {
        if ((bank < 0x20 && bios_lo) || (bank >= 0x80 && bank < 0xA0 && bios_hi)) return true;
        const uint32_t off = hirom ? (((uint32_t)b << 16) | a) : (((uint32_t)b << 15) | (a & 0x7FFF));
        if (use_psram) {
            psram[off & 0x7FFFF] = value;
            return true;
        }
        if (hasFlash() && flash_we) {
            flashWrite(off, value);
            return true;
        }
        return false;
    }

    if (bank >= 0xC0) {
        const uint32_t off = hirom ? (((uint32_t)(bank & 0x3F) << 16) | a) : (((uint32_t)(bank & 0x3F) << 15) | (a & 0x7FFF));
        if (use_psram) {
            psram[off & 0x7FFFF] = value;
            return true;
        }
        if (hasFlash() && flash_we) {
            flashWrite(off, value);
            return true;
        }
        return false;
    }

    return false;
}

void BSX::serialize(State& s) {
    s.tag("BSX ");
    s.io(psram);
    s.io(flash);
    s.all(mcc_staged, mcc, flash_mode, flash_status, flash_page_buf);
    for (auto& st : stream) {
        s.all(st.ch_lo, st.ch_hi, st.queue_count, st.status_byte, st.pos, st.active, st.packet);
        if (!s.saving && st.pos >= 18) st.pos = 0;
    }
    s.all(r2194, r2196, r2197, r2198, r2199, sim_seconds, sim_clocks, saved_offset);
    if (!s.saving && (sim_clocks < 0 || sim_clocks >= clock_util::kMasterClockHz)) s.ok = false;
}
