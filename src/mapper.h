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
    FOUR_SCREEN,    // board has 2KB of extra VRAM: all 4 nametables are separate
};

class Mapper {
protected:
    uint16_t prgBanks = 0;  // 16KB units
    uint16_t chrBanks = 0;  // 8KB units, 0 = the board has 8KB of CHR-RAM

    uint32_t prgSize() const { return (uint32_t)prgBanks * 0x4000; }
    uint32_t chrSize() const { return chrBanks ? (uint32_t)chrBanks * 0x2000 : 0x2000; }
    bool chrIsRam() const { return chrBanks == 0; }

public:
    Mapper(uint16_t prgBanks, uint16_t chrBanks) : prgBanks(prgBanks), chrBanks(chrBanks) {}
    virtual ~Mapper() = default;

    // Transform CPU bus address into PRG ROM physical address.
    // Writes to 0x8000-0xFFFF are how games talk to the mapper (bank switching etc.).
    virtual bool cpuMapRead(uint16_t addr, uint32_t &mapped_addr) = 0;
    virtual bool cpuMapWrite(uint16_t addr, uint32_t &mapped_addr, uint8_t data = 0) = 0;

    // Transform PPU address (0x0000-0x1FFF) into a CHR ROM/RAM physical address
    virtual bool ppuMapRead(uint16_t addr, uint32_t &mapped_addr) = 0;
    virtual bool ppuMapWrite(uint16_t addr, uint32_t &mapped_addr) = 0;

    // Mirroring mode controlled by the mapper (if any)
    virtual Mirror mirror() { return Mirror::HARDWARE; }

    // The mapper's /IRQ output (level). The Bus feeds it to the CPU every cycle.
    virtual bool irqState() { return false; }

    // Called once per CPU cycle (before the cycle's bus access)
    virtual void cpuClock() {}

    // Called for every address the PPU puts on its bus (pattern, nametable and
    // $2006/$2007 accesses), with a running PPU dot counter. MMC3 counts scanlines
    // by watching address line A12 here.
    virtual void ppuAddress(uint16_t addr, uint64_t dot) { (void)addr; (void)dot; }
};
