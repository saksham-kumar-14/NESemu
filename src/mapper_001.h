#pragma once
#include "mapper.h"

// MMC1 (SxROM). Games: The Legend of Zelda, Metroid, Mega Man 2, Final Fantasy, Kid Icarus.
//
// The CPU talks to it through a 5-bit SERIAL port: each write to 0x8000-0xFFFF shifts bit 0
// of the value into a shift register. On the 5th write the 5 bits are copied into one of four
// internal registers, chosen by the address of that 5th write:
//   0x8000-0x9FFF  control   bits 0-1 mirroring, 2-3 PRG mode, 4 CHR mode
//   0xA000-0xBFFF  CHR bank 0
//   0xC000-0xDFFF  CHR bank 1
//   0xE000-0xFFFF  PRG bank
// A write with bit 7 set resets the shift register and sets PRG mode 3.
class Mapper_001 : public Mapper {
public:
    Mapper_001(uint16_t prgBanks, uint16_t chrBanks) : Mapper(prgBanks, chrBanks) {}

    void cpuClock() override { cycle++; }

    bool cpuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr < 0x8000) return false;

        // 512KB boards (SUROM) use CHR bank 0 bit 4 to pick which 256KB half is visible
        uint32_t outer = (prgBanks > 16) ? (chrBank0 & 0x10) : 0;
        uint32_t bank;
        bool high = addr >= 0xC000;
        switch ((control >> 2) & 0x03) {
            case 0:
            case 1:  // one 32KB bank, low bit of the bank number ignored
                bank = (prgBank & 0x0E) | (high ? 1 : 0);
                break;
            case 2:  // first bank fixed at 0x8000, switchable bank at 0xC000
                bank = high ? (prgBank & 0x0F) : 0;
                break;
            default: // 3: switchable bank at 0x8000, last bank fixed at 0xC000 (power-on mode)
                bank = high ? 0x0F : (prgBank & 0x0F);
                break;
        }
        bank |= outer;
        mapped_addr = (bank * 0x4000 + (addr & 0x3FFF)) % prgSize();
        return true;
    }

    bool cpuMapWrite(uint16_t addr, uint32_t &mapped_addr, uint8_t data = 0) override {
        if (addr < 0x8000) return false;
        mapped_addr = 0;

        // The serial port ignores a write on the cycle right after another write. This is
        // what happens with read-modify-write instructions (which write twice in a row);
        // some games rely on it.
        bool consecutive = has_written && cycle == last_write_cycle + 1;
        has_written = true;
        last_write_cycle = cycle;
        if (consecutive) return true;

        if (data & 0x80) {
            shift = 0x10;
            control |= 0x0C;
            return true;
        }

        // The 0x10 starting value is a marker: once it has shifted down to bit 0,
        // this is the 5th write
        bool fifth = shift & 0x01;
        shift = (shift >> 1) | ((data & 0x01) << 4);
        if (fifth) {
            switch ((addr >> 13) & 0x03) {
                case 0: control  = shift; break;
                case 1: chrBank0 = shift; break;
                case 2: chrBank1 = shift; break;
                case 3: prgBank  = shift; break;
            }
            shift = 0x10;
        }
        return true;
    }

    bool ppuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr > 0x1FFF) return false;
        mapped_addr = chrAddress(addr);
        return true;
    }

    bool ppuMapWrite(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr > 0x1FFF || !chrIsRam()) return false;
        mapped_addr = chrAddress(addr);
        return true;
    }

    Mirror mirror() override {
        switch (control & 0x03) {
            case 0:  return Mirror::ONESCREEN_LO;
            case 1:  return Mirror::ONESCREEN_HI;
            case 2:  return Mirror::VERTICAL;
            default: return Mirror::HORIZONTAL;
        }
    }

    uint8_t shift = 0x10;
    uint8_t control = 0x0C;     // power on: PRG mode 3 (last bank fixed at 0xC000)
    uint8_t chrBank0 = 0;
    uint8_t chrBank1 = 0;
    uint8_t prgBank = 0;

private:
    uint32_t chrAddress(uint16_t addr) const {
        uint32_t base;
        if (control & 0x10) {
            // Two independent 4KB banks
            base = (addr < 0x1000 ? chrBank0 : chrBank1) * 0x1000u;
        } else {
            // One 8KB bank, low bit ignored
            base = (chrBank0 & 0x1E) * 0x1000u;
        }
        return (base + (addr & (control & 0x10 ? 0x0FFF : 0x1FFF))) % chrSize();
    }

    uint64_t cycle = 0;
    uint64_t last_write_cycle = 0;
    bool has_written = false;
};
