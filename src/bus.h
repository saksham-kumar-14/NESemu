#pragma once
#include "cartridge.h"
#include "cpu.h"
#include "ppu.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

/*
    Memory map handled by Bus:
    0x0000 - 0x07FF : 2KB internal RAM
    0x0800 - 0x1FFF : Mirror of 0x0000 - 0x07FF
    0x2000 - 0x3FFF : PPU registers (8 registers, mirrored every 8 bytes)
    0x4000 - 0x4013 : APU registers (not emulated yet, writes ignored)
    0x4014          : OAM DMA (copy a 256 byte page into PPU sprite memory)
    0x4015          : APU status (not emulated yet)
    0x4016          : Controller 1 (read) / controller strobe (write)
    0x4017          : Controller 2 (read) / APU frame counter (write)
    0x4020 - 0xFFFF : Cartridge (PRG RAM at 0x6000 - 0x7FFF, PRG ROM at 0x8000 - 0xFFFF)
*/

// Controller button bits, in the order the NES shifts them out
enum Button : uint8_t {
    BTN_A      = 1 << 0,
    BTN_B      = 1 << 1,
    BTN_SELECT = 1 << 2,
    BTN_START  = 1 << 3,
    BTN_UP     = 1 << 4,
    BTN_DOWN   = 1 << 5,
    BTN_LEFT   = 1 << 6,
    BTN_RIGHT  = 1 << 7,
};

class Bus {
public:
    CPU6502 cpu;
    PPU ppu;
    Cartridge* cart = nullptr;

    static constexpr size_t RAMsize = 2048; // 2KB
    std::array<uint8_t, RAMsize> RAM{};

    // Live button state for each controller (set by the frontend, see Button)
    std::array<uint8_t, 2> controller{};

    Bus() {
        RAM.fill(0x00);
        cpu.integrateBus(this);
    }

    void ConnectCartridge(Cartridge* c) {
        cart = c;
        ppu.ConnectCartridge(c);
    }

    void cpuWrite(uint16_t addr, uint8_t data);
    uint8_t cpuRead(uint16_t addr);

    // Power-on / reset button
    void Reset();

    // One master clock tick = one PPU dot. The CPU runs every 3rd tick.
    void Clock();

    uint64_t system_clock = 0; // Total master ticks since reset

private:
    // Controller shift registers, loaded from `controller` while strobe is high
    std::array<uint8_t, 2> controller_shift{};
    bool controller_strobe = false;

    // OAM DMA state
    bool dma_transfer = false;  // A DMA is in progress (CPU is halted)
    bool dma_dummy = true;      // Still waiting to line up on an even CPU cycle
    uint8_t dma_page = 0x00;    // Source page (0xXX00 - 0xXXFF)
    uint8_t dma_addr = 0x00;    // Byte offset inside the page
    uint8_t dma_data = 0x00;    // Byte read on the last "get" cycle
    uint64_t cpu_cycle = 0;     // CPU cycles since reset (DMA needs get/put parity)
};
