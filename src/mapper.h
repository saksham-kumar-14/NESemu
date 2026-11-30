#pragma once
#include <cstdint>

// Nametable mirroring layouts.
// HARDWARE means "use whatever the iNES header says" (fixed solder pads on the board).
// Mappers that can switch mirroring at runtime (e.g. MMC1) return one of the others.
enum class Mirror {
    HARDWARE,
    HORIZONTAL,
    VERTICAL,
    ONESCREEN_LO,
    ONESCREEN_HI,
};

class Mapper {
protected:
    uint8_t prgBanks = 0;
    uint8_t chrBanks = 0;

public:
    Mapper(uint8_t prgBanks, uint8_t chrBanks) : prgBanks(prgBanks), chrBanks(chrBanks) {}
    virtual ~Mapper() = default;

    // Transform CPU bus address into PRG ROM physical address
    virtual bool cpuMapRead(uint16_t addr, uint32_t &mapped_addr) = 0;
    virtual bool cpuMapWrite(uint16_t addr, uint32_t &mapped_addr, uint8_t data = 0) = 0;

    virtual bool ppuMapRead(uint16_t addr, uint32_t &mapped_addr) = 0;
    virtual bool ppuMapWrite(uint16_t addr, uint32_t &mapped_addr) = 0;

    // Mirroring mode controlled by the mapper (if any)
    virtual Mirror mirror() { return Mirror::HARDWARE; }
};
