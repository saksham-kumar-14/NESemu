#include "cartridge.h"
#include "mapper_000.h"
#include "mapper_001.h"
#include "mapper_002.h"
#include "mapper_003.h"
#include "mapper_004.h"
#include "mapper_007.h"
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>

Cartridge::Cartridge(const std::string& filename) {
    std::ifstream file(filename, std::ios::binary);
    if (!file.is_open()) {
        std::cerr << "Failed to open ROM: " << filename << '\n';
        romLoad = false;
        return;
    }
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    if (!load(bytes.data(), bytes.size())) return;

    if (battery) {
        // "game.nes" -> "game.sav"
        size_t dot = filename.find_last_of('.');
        size_t slash = filename.find_last_of("/\\");
        bool has_ext = dot != std::string::npos && (slash == std::string::npos || dot > slash);
        savePath = (has_ext ? filename.substr(0, dot) : filename) + ".sav";

        std::ifstream save(savePath, std::ios::binary);
        if (save.is_open()) {
            save.read(reinterpret_cast<char*>(PRGRam.data()), PRGRam.size());
        }
    }
}

Cartridge::Cartridge(const std::uint8_t* data, size_t size) {
    load(data, size);
}

bool Cartridge::load(const std::uint8_t* data, size_t size) {
    romLoad = false;

    // Reads `count` bytes from the image into `dest`; false if the image is too short
    size_t pos = 0;
    auto take = [&](void* dest, size_t count) {
        if (pos + count > size) return false;
        std::memcpy(dest, data + pos, count);
        pos += count;
        return true;
    };

    std::uint8_t header[16];
    if (!take(header, 16) || header[0] != 'N' || header[1] != 'E' || header[2] != 'S' || header[3] != 0x1A) {
        std::cerr << "Invalid header\n";
        return false;
    }

    std::uint8_t flag6 = header[6]; // Mirroring, battery, trainer, four-screen, mapper low nibble
    std::uint8_t flag7 = header[7]; // Mapper high nibble, NES 2.0 identifier

    // NES 2.0 marks itself with bits 2-3 of flag 7 = 0b10. It extends iNES with more mapper
    // bits and bigger ROM sizes in bytes 8-9.
    nes2 = (flag7 & 0x0C) == 0x08;

    // Old dumping tools wrote text like "DiskDude!" into bytes 7-15. For an iNES header
    // with junk in bytes 12-15, flag 7 is unreliable, so ignore its mapper nibble.
    bool junk = !nes2 && (header[12] || header[13] || header[14] || header[15]);
    if (junk) flag7 = 0;

    prgBanks = header[4];
    chrBanks = header[5];
    mapperID = (flag7 & 0xF0) | (flag6 >> 4);
    if (nes2) {
        mapperID |= (header[8] & 0x0F) << 8;
        // Byte 9 holds the high bits of the sizes (the exponent form, 0xF, isn't supported)
        if ((header[9] & 0x0F) == 0x0F || (header[9] & 0xF0) == 0xF0) {
            std::cerr << "NES 2.0 exponent ROM sizes are not supported\n";
            return false;
        }
        prgBanks |= (header[9] & 0x0F) << 8;
        chrBanks |= (header[9] & 0xF0) << 4;
    }

    // Flag 6 bit 0: 0 = horizontal (vertical arrangement), 1 = vertical (horizontal arrangement).
    // Bit 3 overrides both: the board has its own extra VRAM for four separate nametables.
    if (flag6 & 0x08)      mirror = Mirror::FOUR_SCREEN;
    else if (flag6 & 0x01) mirror = Mirror::VERTICAL;
    else                   mirror = Mirror::HORIZONTAL;

    battery = flag6 & 0x02;

    bool trainer = flag6 & 0x04;
    if (trainer) {
        pos += 512;
    }

    // Loading program
    PRGMemory.resize((size_t)prgBanks * 1024 * 16);
    bool complete = take(PRGMemory.data(), PRGMemory.size());
    if (chrBanks > 0) {
        CHRMemory.resize((size_t)chrBanks * 1024 * 8);
        complete = complete && take(CHRMemory.data(), CHRMemory.size());
    } else {
        // 0 CHR banks means the board has 8KB of CHR-RAM instead of ROM
        CHRMemory.resize(1024 * 8, 0x00);
    }

    if (!complete || prgBanks == 0) {
        std::cerr << "ROM file is truncated\n";
        return false;
    }

    PRGRam.resize(1024 * 8, 0x00);

    // Deciding the mapper
    switch (mapperID) {
        case 0: pMapper = std::make_shared<Mapper_000>(prgBanks, chrBanks); break;  // NROM
        case 1: pMapper = std::make_shared<Mapper_001>(prgBanks, chrBanks); break;  // MMC1
        case 2: pMapper = std::make_shared<Mapper_002>(prgBanks, chrBanks); break;  // UxROM
        case 3: pMapper = std::make_shared<Mapper_003>(prgBanks, chrBanks); break;  // CNROM
        case 4: pMapper = std::make_shared<Mapper_004>(prgBanks, chrBanks); break;  // MMC3
        case 7: pMapper = std::make_shared<Mapper_007>(prgBanks, chrBanks); break;  // AxROM
        default:
            std::cerr << "Mapper " << (int)mapperID << " not supported yet!\n";
            return false; // Fail load if mapper is unknown
    }

    romLoad = true;
    return true;
}

bool Cartridge::SaveBattery() {
    if (!romLoad || !battery || savePath.empty()) return false;
    std::ofstream save(savePath, std::ios::binary | std::ios::trunc);
    if (!save.is_open()) {
        std::cerr << "Could not write save file " << savePath << "\n";
        return false;
    }
    save.write(reinterpret_cast<const char*>(PRGRam.data()), PRGRam.size());
    return (bool)save;
}

bool Cartridge::cpuRead(uint16_t addr, uint8_t& data) {
    if (addr >= 0x6000 && addr <= 0x7FFF) {
        data = PRGRam[addr & 0x1FFF];
        return true;
    }

    uint32_t mapped_addr = 0;
    // Ask the mapper to translate the address
    if (pMapper->cpuMapRead(addr, mapped_addr)) {
        data = PRGMemory[mapped_addr];
        return true;
    }
    return false;
}

bool Cartridge::cpuWrite(uint16_t addr, uint8_t data) {
    if (addr >= 0x6000 && addr <= 0x7FFF) {
        PRGRam[addr & 0x1FFF] = data;
        return true;
    }

    uint32_t mapped_addr = 0;
    // Ask the mapper to translate the address
    if (pMapper->cpuMapWrite(addr, mapped_addr, data)) {
        // Mapper register write (bank switching etc.); PRG-ROM itself is never written
        return true;
    }
    return false;
}

uint8_t Cartridge::ppuRead(uint16_t addr) {
    uint32_t mapped_addr = 0;
    if (pMapper->ppuMapRead(addr, mapped_addr)) {
        return CHRMemory[mapped_addr];
    }
    return 0x00;
}

void Cartridge::ppuWrite(uint16_t addr, uint8_t data) {
    uint32_t mapped_addr = 0;
    if (pMapper->ppuMapWrite(addr, mapped_addr)) {
        CHRMemory[mapped_addr] = data;
    }
}

Mirror Cartridge::GetMirror() {
    // Four-screen boards are wired that way; the mapper's mirroring control does nothing
    if (mirror == Mirror::FOUR_SCREEN) return mirror;
    Mirror m = pMapper ? pMapper->mirror() : Mirror::HARDWARE;
    return (m == Mirror::HARDWARE) ? mirror : m;
}
