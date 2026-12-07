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

    // Power on: everything back to its initial state
    void Reset();
    // Reset button: CPU and PPU registers reset, RAM/VRAM/cartridge RAM survive
    void SoftReset();

    // Runs the console for one CPU instruction (or interrupt / DMA).
    // The CPU drives time: each of its cycles calls tick().
    void Step();

    // One CPU cycle of everything that isn't the CPU: 3 PPU dots, NMI handoff.
    // Called by the CPU before each of its bus accesses.
    void tick();

    // Called by the CPU after each instruction: performs an OAM DMA requested by a $4014 write
    void RunPendingDMA();

    uint64_t cpu_cycles = 0;   // CPU cycles since reset (DMA needs get/put parity)

    bool nmi_line_prev = false; // PPU NMI output at the previous sample (edge detection)

    // Last value seen on the CPU data bus. Reads from unmapped addresses return it.
    uint8_t open_bus = 0x00;

private:
    // Controller shift registers, loaded from `controller` while strobe is high
    std::array<uint8_t, 2> controller_shift{};
    bool controller_strobe = false;

    // OAM DMA request from a $4014 write
    bool dma_request = false;
    uint8_t dma_page = 0x00;    // Source page (0xXX00 - 0xXXFF)
};
