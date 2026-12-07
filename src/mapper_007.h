#pragma once
#include "mapper.h"

// AxROM: one 32KB PRG bank at 0x8000-0xFFFF and single-screen mirroring.
// Writes to 0x8000-0xFFFF: bits 0-2 = PRG bank, bit 4 = which 1KB of VRAM all four
// nametables show. CHR is 8KB of CHR-RAM.
// Games: Battletoads, Marble Madness, Wizards & Warriors, R.C. Pro-Am.
class Mapper_007 : public Mapper {
public:
    Mapper_007(uint16_t prgBanks, uint16_t chrBanks) : Mapper(prgBanks, chrBanks) {}

    bool cpuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr >= 0x8000) {
            mapped_addr = ((uint32_t)prgBank * 0x8000 + (addr & 0x7FFF)) % prgSize();
            return true;
        }
        return false;
    }

    bool cpuMapWrite(uint16_t addr, uint32_t &mapped_addr, uint8_t data = 0) override {
        if (addr >= 0x8000) {
            prgBank = data & 0x07;
            upperScreen = data & 0x10;
            mapped_addr = 0;
            return true;
        }
        return false;
    }

    bool ppuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr <= 0x1FFF) {
            mapped_addr = addr;
            return true;
        }
        return false;
    }

    bool ppuMapWrite(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr <= 0x1FFF && chrIsRam()) {
            mapped_addr = addr;
            return true;
        }
        return false;
    }

    Mirror mirror() override {
        return upperScreen ? Mirror::ONESCREEN_HI : Mirror::ONESCREEN_LO;
    }

    uint8_t prgBank = 0;
    bool upperScreen = false;
};
