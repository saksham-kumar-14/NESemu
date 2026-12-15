#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <memory>
#include "mapper.h"

class Cartridge {
public:
    bool romLoad = false;
    std::uint16_t mapperID = 0;
    Mirror mirror = Mirror::HORIZONTAL; // Hardware mirroring from the header
    bool nes2 = false;                  // header is NES 2.0 (otherwise iNES)
    bool battery = false;               // PRG-RAM is battery backed: saved to a .sav file

    std::uint16_t prgBanks = 0; // 16KB units, passed to the mapper
    std::uint16_t chrBanks = 0; // 8KB units (0 = CHR-RAM), passed to the mapper

    std::shared_ptr<Mapper> pMapper; // Polymorphic pointer to the active mapper

    std::vector<std::uint8_t> PRGMemory;
    std::vector<std::uint8_t> CHRMemory;   // CHR-ROM, or 8KB of CHR-RAM when the header says 0 banks
    std::vector<std::uint8_t> PRGRam;      // 8KB work/save RAM at 0x6000 - 0x7FFF

    Cartridge(const std::string& filename);             // load a .nes file (and its .sav)
    Cartridge(const std::uint8_t* data, size_t size);   // load from memory (e.g. in a browser)

    // CPU Bus Methods
    bool cpuRead(uint16_t addr, uint8_t& data);
    bool cpuWrite(uint16_t addr, uint8_t data);

    // PPU Bus Methods
    uint8_t ppuRead(uint16_t addr);
    void ppuWrite(uint16_t addr, uint8_t data);

    // Effective nametable mirroring (four-screen wiring, else mapper, else header)
    Mirror GetMirror();

    // Mapper hooks, forwarded by the Bus and PPU
    bool irqState() { return pMapper->irqState(); }
    void cpuClock() { pMapper->cpuClock(); }
    void ppuAddress(uint16_t addr, uint64_t dot) { pMapper->ppuAddress(addr, dot); }

    // Battery-backed RAM lives in "<rom name>.sav" next to the ROM.
    // It is loaded automatically; call SaveBattery() when the game exits.
    std::string savePath;
    bool SaveBattery();

private:
    bool load(const std::uint8_t* data, size_t size);   // parse an iNES / NES 2.0 image
};
