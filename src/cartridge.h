// cartridge.h
#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <memory>
#include "mapper.h"

class Cartridge {
public:
    bool romLoad = false;
    std::uint8_t mapperID = 0;
    Mirror mirror = Mirror::HORIZONTAL; // Hardware mirroring from the iNES header

    std::uint8_t prgBanks = 0; // Stored to pass to mapper
    std::uint8_t chrBanks = 0; // Stored to pass to mapper

    std::shared_ptr<Mapper> pMapper; // Polymorphic pointer to the active mapper

    std::vector<std::uint8_t> PRGMemory;
    std::vector<std::uint8_t> CHRMemory;   // CHR-ROM, or 8KB of CHR-RAM when the header says 0 banks
    std::vector<std::uint8_t> PRGRam;      // 8KB work/save RAM at 0x6000 - 0x7FFF

    Cartridge(const std::string& filename);

    // CPU Bus Methods
    bool cpuRead(uint16_t addr, uint8_t& data);
    bool cpuWrite(uint16_t addr, uint8_t data);

    // PPU Bus Methods
    uint8_t ppuRead(uint16_t addr);
    void ppuWrite(uint16_t addr, uint8_t data);

    // Effective nametable mirroring (mapper override, else header)
    Mirror GetMirror();
};
