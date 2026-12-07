#pragma once
#include "mapper.h"

// UxROM: a 16KB switchable PRG bank at 0x8000-0xBFFF, the last 16KB fixed at 0xC000-0xFFFF.
// Any write to 0x8000-0xFFFF selects the bank. CHR is almost always 8KB of CHR-RAM.
// Games: Mega Man, Castlevania, Contra, Duck Tales, Metal Gear.
class Mapper_002 : public Mapper {
public:
    Mapper_002(uint16_t prgBanks, uint16_t chrBanks) : Mapper(prgBanks, chrBanks) {}

    bool cpuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr >= 0x8000 && addr <= 0xBFFF) {
            mapped_addr = (uint32_t)(prgBank % prgBanks) * 0x4000 + (addr & 0x3FFF);
            return true;
        }
        if (addr >= 0xC000) {
            mapped_addr = (uint32_t)(prgBanks - 1) * 0x4000 + (addr & 0x3FFF);
            return true;
        }
        return false;
    }

    bool cpuMapWrite(uint16_t addr, uint32_t &mapped_addr, uint8_t data = 0) override {
        if (addr >= 0x8000) {
            prgBank = data;
            mapped_addr = 0;
            return true;    // ROM itself is never written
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

    uint8_t prgBank = 0;
};
