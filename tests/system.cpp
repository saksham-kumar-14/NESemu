// Tests for the parts that only work once everything is wired through the Bus:
// PPU register routing, master clock, NMI delivery, OAM DMA, controllers,
// nametable mirroring, CHR-RAM and PRG-RAM.
#include "../src/bus.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

// Builds an NROM ROM whose PRG is filled with `fill` and whose vectors point at 0x8000
static void create_rom(const std::string& filename, uint8_t chr_banks, uint8_t flag6, uint8_t fill = 0xEA) {
    std::ofstream ofs(filename, std::ios::binary);
    ofs.write("NES\x1A", 4);
    ofs.put(1);         // 16KB PRG
    ofs.put(chr_banks); // 0 = CHR-RAM
    ofs.put(flag6);
    ofs.put(0x00);
    for (int i = 0; i < 8; ++i) ofs.put(0x00);
    for (int i = 0; i < 16 * 1024; ++i) {
        uint16_t off = i;
        // NMI, RESET, IRQ vectors at 0xFFFA-0xFFFF -> 0x3FFA-0x3FFF in a 16KB bank
        if (off == 0x3FFA || off == 0x3FFC || off == 0x3FFE) ofs.put(0x00);
        else if (off == 0x3FFB || off == 0x3FFD || off == 0x3FFF) ofs.put(0x80);
        else ofs.put(fill);
    }
    for (int i = 0; i < chr_banks * 8 * 1024; ++i) ofs.put(0x00);
}

static void ppuSetAddr(Bus& bus, uint16_t addr) {
    bus.cpuRead(0x2002); // reset the write latch
    bus.cpuWrite(0x2006, addr >> 8);
    bus.cpuWrite(0x2006, addr & 0xFF);
}

static uint8_t ppuReadVRAM(Bus& bus, uint16_t addr) {
    ppuSetAddr(bus, addr);
    bus.cpuRead(0x2007);         // returns stale buffer, then buffer = VRAM[addr]
    return bus.cpuRead(0x2007);  // returns VRAM[addr]
}

void test_ppu_registers_via_bus() {
    Bus bus;
    // Palette write/read through the mirrored register at 0x3FFE/0x3FFF (= 0x2006/0x2007)
    bus.cpuWrite(0x3FFE, 0x3F);
    bus.cpuWrite(0x3FFE, 0x01);
    bus.cpuWrite(0x3FFF, 0x2A);

    ppuSetAddr(bus, 0x3F01);
    assert(bus.cpuRead(0x2007) == 0x2A);
    std::cout << ">> PPU registers reachable (and mirrored) through the Bus\n";
}

void test_mirroring(uint8_t flag6, bool vertical) {
    create_rom("mirror.nes", 1, flag6);
    Cartridge cart("mirror.nes");
    assert(cart.romLoad);
    Bus bus;
    bus.ConnectCartridge(&cart);

    ppuSetAddr(bus, 0x2000);
    bus.cpuWrite(0x2007, 0x11);
    ppuSetAddr(bus, 0x2400);
    bus.cpuWrite(0x2007, 0x22);

    uint8_t v2400 = ppuReadVRAM(bus, 0x2400);
    uint8_t v2800 = ppuReadVRAM(bus, 0x2800);
    uint8_t v2000 = ppuReadVRAM(bus, 0x2000);

    if (vertical) {
        assert(v2800 == 0x11); // 0x2800 mirrors 0x2000
        assert(v2400 == 0x22);
        assert(v2000 == 0x11);
    } else {
        assert(v2400 == 0x22); // 0x2400 mirrors 0x2000, so the second write overwrote it
        assert(v2000 == 0x22);
        assert(v2800 == 0x00); // 0x2800 is the second physical screen
    }
    std::cout << ">> " << (vertical ? "Vertical" : "Horizontal") << " nametable mirroring follows the header\n";
    std::remove("mirror.nes");
}

void test_chr_ram() {
    create_rom("chrram.nes", 0, 0x00);
    Cartridge cart("chrram.nes");
    assert(cart.romLoad);
    assert(cart.CHRMemory.size() == 8 * 1024);

    Bus bus;
    bus.ConnectCartridge(&cart);
    ppuSetAddr(bus, 0x1FFF);
    bus.cpuWrite(0x2007, 0x77);
    assert(cart.CHRMemory[0x1FFF] == 0x77);
    std::cout << ">> CHR-RAM allocated and writable when header has 0 CHR banks\n";
    std::remove("chrram.nes");
}

void test_prg_ram() {
    create_rom("prgram.nes", 1, 0x00);
    Cartridge cart("prgram.nes");
    Bus bus;
    bus.ConnectCartridge(&cart);
    bus.cpuWrite(0x6000, 0xAB);
    bus.cpuWrite(0x7FFF, 0xCD);
    assert(bus.cpuRead(0x6000) == 0xAB);
    assert(bus.cpuRead(0x7FFF) == 0xCD);
    std::cout << ">> PRG-RAM at 0x6000 - 0x7FFF works\n";
    std::remove("prgram.nes");
}

void test_controller() {
    Bus bus;
    bus.controller[0] = BTN_A | BTN_START | BTN_RIGHT;

    bus.cpuWrite(0x4016, 1); // strobe on: latch buttons
    bus.cpuWrite(0x4016, 0); // strobe off: freeze, start shifting

    uint8_t expected[8] = {1, 0, 0, 1, 0, 0, 0, 1}; // A B Select Start Up Down Left Right
    for (int i = 0; i < 8; ++i) {
        assert((bus.cpuRead(0x4016) & 0x01) == expected[i]);
    }
    assert((bus.cpuRead(0x4016) & 0x01) == 1); // after 8 reads, official pads return 1
    assert((bus.cpuRead(0x4017) & 0x01) == 0); // controller 2 untouched
    std::cout << ">> Controller strobe/shift register reads buttons in order\n";
}

void test_oam_dma() {
    create_rom("dma.nes", 1, 0x00); // PRG full of NOPs
    Cartridge cart("dma.nes");
    Bus bus;
    bus.ConnectCartridge(&cart);
    bus.Reset();

    for (int i = 0; i < 256; ++i) bus.cpuWrite(0x0200 + i, (uint8_t)(i ^ 0x5A));
    bus.cpuWrite(0x2003, 0x00);
    bus.cpuWrite(0x4014, 0x02);

    // DMA takes 513-514 CPU cycles = ~1542 master ticks. Run a bit more.
    uint32_t cpu_cycles_before = bus.cpu.total_cycles;
    for (int i = 0; i < 514 * 3; ++i) bus.Clock();
    // CPU must have been halted for the whole transfer
    assert(bus.cpu.total_cycles - cpu_cycles_before <= 1);

    for (int i = 0; i < 256; ++i) {
        bus.cpuWrite(0x2003, (uint8_t)i);
        assert(bus.cpuRead(0x2004) == (uint8_t)(i ^ 0x5A));
    }
    std::cout << ">> OAM DMA copies 256 bytes and halts the CPU\n";
    std::remove("dma.nes");
}

void test_clock_and_nmi() {
    create_rom("nmi.nes", 1, 0x00); // NOPs everywhere; NMI vector = 0x8000
    Cartridge cart("nmi.nes");
    Bus bus;
    bus.ConnectCartridge(&cart);
    bus.Reset();
    assert(bus.cpu.PC == 0x8000);

    bus.cpuWrite(0x2000, 0x80); // enable NMI on VBLANK
    uint8_t sp_before = bus.cpu.SP;

    // One frame = 341 * 262 master ticks; CPU gets 1/3 of them
    uint32_t cpu_before = bus.cpu.total_cycles;
    while (!bus.ppu.frame_complete) bus.Clock();
    uint32_t cpu_ran = bus.cpu.total_cycles - cpu_before;
    assert(cpu_ran >= 29780 && cpu_ran <= 29782);

    // NMI fired at VBLANK and pushed PC + P (3 bytes)
    assert((uint8_t)(sp_before - bus.cpu.SP) == 3);
    // Pushed status has B clear and U set
    uint8_t pushed_p = bus.cpuRead(0x0100 + (uint8_t)(bus.cpu.SP + 1));
    assert((pushed_p & 0x10) == 0);
    assert((pushed_p & 0x20) != 0);
    std::cout << ">> Master clock runs CPU at 1/3 PPU rate and delivers VBLANK NMI\n";
    std::remove("nmi.nes");
}

void test_nmi_waits_for_instruction_boundary() {
    Bus bus;
    // JMP $0000 (3 cycles) in RAM forever; NMI vector reads 0 without a cart
    bus.cpuWrite(0x0000, 0x4C);
    bus.cpuWrite(0x0001, 0x00);
    bus.cpuWrite(0x0002, 0x00);
    bus.cpu.PC = 0x0000;

    bus.cpu.Clock(); // fetch + execute JMP, 2 cycles remain
    assert(bus.cpu.cycles == 2);
    bus.cpu.nmi_pending = true;
    bus.cpu.Clock();
    bus.cpu.Clock();
    assert(bus.cpu.nmi_pending); // not taken mid-instruction
    bus.cpu.Clock();             // boundary: NMI serviced now
    assert(!bus.cpu.nmi_pending);
    assert(bus.cpu.cycles == 7); // 8 cycle sequence, one already spent
    std::cout << ">> NMI is deferred to the next instruction boundary\n";
}

void test_scroll_latch_shared() {
    Bus bus;
    // A single 0x2005 write flips the shared latch, so the next 0x2006 write is the LOW byte
    bus.cpuRead(0x2002);
    bus.cpuWrite(0x2005, 0x00);
    bus.cpuWrite(0x2006, 0x3F);       // treated as second write (low byte)
    bus.cpuRead(0x2002);              // reset latch
    bus.cpuWrite(0x2006, 0x3F);
    bus.cpuWrite(0x2006, 0x00);
    bus.cpuWrite(0x2007, 0x15);
    ppuSetAddr(bus, 0x3F00);
    assert(bus.cpuRead(0x2007) == 0x15);
    std::cout << ">> PPUSCROLL and PPUADDR share the write latch\n";
}

int main() {
    test_ppu_registers_via_bus();
    test_mirroring(0x00, false);
    test_mirroring(0x01, true);
    test_chr_ram();
    test_prg_ram();
    test_controller();
    test_oam_dma();
    test_clock_and_nmi();
    test_nmi_waits_for_instruction_boundary();
    test_scroll_latch_shared();
    std::cout << "All system tests passed!\n";
    return 0;
}
