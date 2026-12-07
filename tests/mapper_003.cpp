#include "../src/mapper_003.h"
#include "../src/bus.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>

void testMapperUnit() {
    Mapper_003 mapper(2, 4); // 32KB PRG, 4 x 8KB CHR
    uint32_t mapped = 0;

    assert(mapper.cpuMapRead(0x8000, mapped) && mapped == 0x0000);
    assert(mapper.cpuMapRead(0xFFFF, mapped) && mapped == 0x7FFF);
    assert(!mapper.cpuMapRead(0x6000, mapped));

    assert(mapper.ppuMapRead(0x0010, mapped) && mapped == 0x0010);  // bank 0 at power on

    assert(mapper.cpuMapWrite(0x8000, mapped, 2));
    assert(mapper.ppuMapRead(0x0010, mapped) && mapped == 0x4010);  // bank 2
    assert(mapper.ppuMapRead(0x1FFF, mapped) && mapped == 0x5FFF);

    assert(mapper.cpuMapWrite(0xC123, mapped, 5));                  // 5 wraps to bank 1
    assert(mapper.ppuMapRead(0x0000, mapped) && mapped == 0x2000);

    assert(!mapper.ppuMapWrite(0x0000, mapped));                    // CHR-ROM is read only
    std::cout << ">> Mapper_003 bank select and address translation\n";
}

void testThroughBus() {
    // ROM with 4 CHR banks; every byte of bank N is N
    {
        std::ofstream ofs("cnrom.nes", std::ios::binary);
        ofs.write("NES\x1A", 4);
        ofs.put(2);           // 32KB PRG
        ofs.put(4);           // 4 x 8KB CHR
        ofs.put(0x30);        // mapper 3 (low nibble in flags 6)
        ofs.put(0x00);
        for (int i = 0; i < 8; ++i) ofs.put(0x00);
        for (int i = 0; i < 32 * 1024; ++i) ofs.put(0xEA);
        for (int bank = 0; bank < 4; ++bank)
            for (int i = 0; i < 8 * 1024; ++i) ofs.put((char)bank);
    }
    Cartridge cart("cnrom.nes");
    assert(cart.romLoad);
    assert(cart.mapperID == 3);

    Bus bus;
    bus.ConnectCartridge(&cart);

    auto readCHR = [&](uint16_t addr) {
        bus.cpuRead(0x2002);
        bus.cpuWrite(0x2006, addr >> 8);
        bus.cpuWrite(0x2006, addr & 0xFF);
        bus.cpuRead(0x2007);         // fill read buffer
        return bus.cpuRead(0x2007);
    };

    assert(readCHR(0x0100) == 0);
    for (uint8_t bank = 0; bank < 4; ++bank) {
        bus.cpuWrite(0x8000, bank);  // the game writes the bank number to ROM space
        assert(readCHR(0x0100) == bank);
        assert(readCHR(0x1F00) == bank);
    }
    std::cout << ">> CHR bank switching visible to the PPU through the Bus\n";
    std::remove("cnrom.nes");
}

int main() {
    testMapperUnit();
    testThroughBus();
    std::cout << "Mapper 003 tests passed!\n";
    return 0;
}
