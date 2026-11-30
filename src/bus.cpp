#include "bus.h"

void Bus::cpuWrite(uint16_t addr, uint8_t data) {
    if (cart && cart->romLoad && cart->cpuWrite(addr, data)) {
        // Cartridge handled the write (e.g. mapper config)
    } else if (addr <= 0x1FFF) {
        RAM[addr & 0x07FF] = data;
    } else if (addr <= 0x3FFF) {
        ppu.cpuWrite(addr & 0x0007, data);
    } else if (addr == 0x4014) {
        // Writing XX starts copying 0xXX00 - 0xXXFF into OAM. The CPU is halted meanwhile.
        dma_page = data;
        dma_addr = 0x00;
        dma_transfer = true;
        dma_dummy = true;
    } else if (addr == 0x4016) {
        // Bit 0 high = keep reloading the shift registers, falling edge = freeze them
        controller_strobe = data & 0x01;
        if (controller_strobe) {
            controller_shift = controller;
        }
    }
    // 0x4000 - 0x4013, 0x4015, 0x4017: APU, not emulated yet
}

uint8_t Bus::cpuRead(uint16_t addr) {
    uint8_t data = 0x00;
    if (cart && cart->romLoad && cart->cpuRead(addr, data)) {
        return data;
    } else if (addr <= 0x1FFF) {
        return RAM[addr & 0x07FF];
    } else if (addr <= 0x3FFF) {
        return ppu.cpuRead(addr & 0x0007);
    } else if (addr == 0x4016 || addr == 0x4017) {
        uint8_t port = addr & 0x0001;
        if (controller_strobe) {
            controller_shift[port] = controller[port];
        }
        // Buttons come out one per read, A first. After 8 reads official pads return 1.
        uint8_t bit = controller_shift[port] & 0x01;
        controller_shift[port] = (controller_shift[port] >> 1) | 0x80;
        // Upper bits are open bus; 0x40 is what most games see
        return 0x40 | bit;
    }
    return 0x00;
}

void Bus::Reset() {
    if (cart && cart->romLoad) {
        // Make sure PPU sees the cartridge even if it was attached directly
        ppu.ConnectCartridge(cart);
    }
    ppu.Reset();
    cpu.Reset();
    // Reset sequence takes 7 CPU cycles before the first instruction
    cpu.cycles = 7;

    system_clock = 0;
    cpu_cycle = 0;
    dma_transfer = false;
    dma_dummy = true;
    controller_strobe = false;
    controller_shift.fill(0x00);
}

void Bus::Clock() {
    ppu.Clock();

    // CPU runs at 1/3 the PPU clock (NTSC)
    if (system_clock % 3 == 0) {
        if (dma_transfer) {
            // CPU is suspended. DMA alternates read ("get") and write ("put") cycles,
            // after waiting for an odd cycle to line up: 513 or 514 cycles total.
            if (dma_dummy) {
                if (cpu_cycle % 2 == 1) {
                    dma_dummy = false;
                }
            } else if (cpu_cycle % 2 == 0) {
                dma_data = cpuRead((dma_page << 8) | dma_addr);
            } else {
                // Goes through 0x2004 so it starts at the current OAMADDR, like hardware
                ppu.cpuWrite(0x0004, dma_data);
                dma_addr++;
                if (dma_addr == 0x00) {
                    // Wrapped past 0xFF: all 256 bytes copied
                    dma_transfer = false;
                    dma_dummy = true;
                }
            }
        } else {
            cpu.Clock();
        }
        cpu_cycle++;
    }

    // Hand any NMI raised by the PPU to the CPU. It is serviced at the next instruction boundary.
    if (ppu.nmi) {
        ppu.nmi = false;
        cpu.nmi_pending = true;
    }

    system_clock++;
}
