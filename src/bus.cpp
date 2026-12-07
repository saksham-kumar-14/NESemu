#include "bus.h"

void Bus::cpuWrite(uint16_t addr, uint8_t data) {
    open_bus = data;

    if (cart && cart->romLoad && cart->cpuWrite(addr, data)) {
        // Cartridge handled the write (e.g. mapper config)
    } else if (addr <= 0x1FFF) {
        RAM[addr & 0x07FF] = data;
    } else if (addr <= 0x3FFF) {
        ppu.cpuWrite(addr & 0x0007, data);
    } else if (addr == 0x4014) {
        // Writing XX copies 0xXX00 - 0xXXFF into OAM. The CPU halts after this instruction.
        dma_page = data;
        dma_request = true;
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
    uint8_t data = open_bus;   // nothing drives the bus -> the last value lingers

    if (cart && cart->romLoad && cart->cpuRead(addr, data)) {
        // Cartridge answered
    } else if (addr <= 0x1FFF) {
        data = RAM[addr & 0x07FF];
    } else if (addr <= 0x3FFF) {
        data = ppu.cpuRead(addr & 0x0007);
    } else if (addr == 0x4016 || addr == 0x4017) {
        uint8_t port = addr & 0x0001;
        if (controller_strobe) {
            controller_shift[port] = controller[port];
        }
        // Buttons come out one per read, A first. After 8 reads official pads return 1.
        uint8_t bit = controller_shift[port] & 0x01;
        controller_shift[port] = (controller_shift[port] >> 1) | 0x80;
        // Only bit 0 (and bits 1-4 on expansion devices) are driven; the rest is open bus
        data = (open_bus & 0xE0) | bit;
    }
    // 0x4000 - 0x4015 reads: APU, not emulated; open bus

    open_bus = data;
    return data;
}

void Bus::Reset() {
    if (cart && cart->romLoad) {
        // Make sure PPU sees the cartridge even if it was attached directly
        ppu.ConnectCartridge(cart);
    }
    ppu.Reset();
    cpu_cycles = 0;
    open_bus = 0x00;
    nmi_line_prev = false;
    dma_request = false;
    controller_strobe = false;
    controller_shift.fill(0x00);

    cpu.Reset();
    // Reset sequence takes 7 CPU cycles before the first instruction
    for (int i = 0; i < 7; ++i) cpu.Tick();
}

void Bus::SoftReset() {
    ppu.SoftReset();
    dma_request = false;
    cpu.SoftReset();
    for (int i = 0; i < 7; ++i) cpu.Tick();
}

void Bus::Step() {
    cpu.Step();
}

void Bus::tick() {
    // NTSC: 3 PPU dots per CPU cycle. The CPU samples the PPU's NMI output once per
    // cycle, one dot in; a rising edge latches an NMI. If VBLANK is cleared ($2002 read)
    // or NMI disabled before the sample, the edge never happens and there's no NMI.
    ppu.Clock();
    bool nmi_line = ppu.nmiOutput();
    if (nmi_line && !nmi_line_prev) {
        cpu.nmi_pending = true;
    }
    nmi_line_prev = nmi_line;

    // Mapper: per-cycle clock, and its IRQ output is a level the CPU sees directly
    // (the APU's IRQ will be OR-ed in here in Phase 5)
    if (cart && cart->romLoad) {
        cart->cpuClock();
        cpu.irq_line = cart->irqState();
    }

    // The CPU decides whether to take an interrupt after an instruction from what it has
    // latched by this point of the instruction's last cycle.
    cpu.PollInterrupts();
    ppu.Clock();
    ppu.Clock();

    cpu_cycles++;
}

void Bus::RunPendingDMA() {
    if (!dma_request) return;
    dma_request = false;

    // 1 cycle to halt the CPU, +1 to line up so reads ("get") land on even cycles.
    // Then 256 x (read from RAM, write to $2004): 513 or 514 cycles in total.
    cpu.Tick();
    if (cpu_cycles % 2 == 1) cpu.Tick();

    for (int i = 0; i < 256; ++i) {
        cpu.Tick();
        uint8_t data = cpuRead((dma_page << 8) | i);
        cpu.Tick();
        // Goes through 0x2004 so it starts at the current OAMADDR, like hardware
        ppu.cpuWrite(0x0004, data);
    }
}
