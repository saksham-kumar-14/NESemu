#pragma once
#include "mapper.h"

// CNROM: PRG is fixed exactly like NROM (16KB mirrored or 32KB).
// Any write to 0x8000 - 0xFFFF selects which 8KB CHR bank the PPU sees at 0x0000 - 0x1FFF.
// Games: Donkey Kong (some releases), Arkanoid, Gradius, Solomon's Key, Paperboy.
class Mapper_003 : public Mapper {
public:
    Mapper_003(uint16_t prgBanks, uint16_t chrBanks) : Mapper(prgBanks, chrBanks) {}

    bool cpuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr >= 0x8000 && addr <= 0xFFFF) {
            mapped_addr = addr & (prgBanks > 1 ? 0x7FFF : 0x3FFF);
            return true;
        }
        return false;
    }

    bool cpuMapWrite(uint16_t addr, uint32_t &mapped_addr, uint8_t data = 0) override {
        if (addr >= 0x8000 && addr <= 0xFFFF) {
            // Bank select. Boards only wire the low bits, so wrap to the banks that exist.
            chrBankSelect = (chrBanks > 0) ? (data % chrBanks) : 0;
            mapped_addr = addr & (prgBanks > 1 ? 0x7FFF : 0x3FFF);
            // Handled by the mapper, ROM itself is not written
            return true;
        }
        return false;
    }

    bool ppuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr <= 0x1FFF) {
            mapped_addr = (uint32_t)chrBankSelect * 0x2000 + addr;
            return true;
        }
        return false;
    }

    bool ppuMapWrite(uint16_t addr, uint32_t &mapped_addr) override {
        // CHR is ROM on CNROM boards
        return false;
    }

    uint8_t chrBankSelect = 0;
};
