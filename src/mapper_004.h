#pragma once
#include "mapper.h"

// MMC3 (TxROM). Games: Super Mario Bros. 2 and 3, Kirby's Adventure, Mega Man 3-6, Ninja Gaiden 2-3.
//
// Registers (even/odd address inside each 8KB range):
//   0x8000 even  bank select: bits 0-2 = which R0-R7 the next 0x8001 write sets,
//                bit 6 = PRG layout, bit 7 = CHR layout (swap the 2KB and 1KB halves)
//   0x8001 odd   bank data
//   0xA000 even  mirroring (0 = vertical, 1 = horizontal)
//   0xA001 odd   PRG-RAM protect (ignored: RAM is always enabled)
//   0xC000 even  IRQ latch (reload value)
//   0xC001 odd   IRQ reload (counter is reloaded at the next clock)
//   0xE000 even  IRQ disable + acknowledge
//   0xE001 odd   IRQ enable
//
// Scanline IRQ: the counter is clocked by rising edges of PPU address line A12. In the usual
// setup (background tiles at 0x0000, sprites at 0x1000) A12 rises once per scanline, when the
// PPU starts fetching sprite patterns. Short pulses are filtered out: A12 must have been low
// for a while, so the 8 sprite fetches of one line count as a single edge.
class Mapper_004 : public Mapper {
public:
    Mapper_004(uint16_t prgBanks, uint16_t chrBanks) : Mapper(prgBanks, chrBanks) {}

    // How long A12 must stay low (in PPU dots) before a rise counts. Between the sprite or
    // tile fetches of one line it is low for only ~4 dots; across lines, far longer.
    static constexpr uint64_t A12_FILTER_DOTS = 10;

    bool cpuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr < 0x8000) return false;
        uint32_t banks8k = (uint32_t)prgBanks * 2;
        uint32_t secondLast = banks8k - 2;
        uint32_t slot = (addr - 0x8000) / 0x2000;   // which 8KB window (0-3)
        bool swapped = bankSelect & 0x40;
        uint32_t bank;
        switch (slot) {
            case 0:  bank = swapped ? secondLast : regs[6]; break;
            case 1:  bank = regs[7]; break;
            case 2:  bank = swapped ? regs[6] : secondLast; break;
            default: bank = banks8k - 1; break;     // last bank, always fixed
        }
        mapped_addr = (bank % banks8k) * 0x2000 + (addr & 0x1FFF);
        return true;
    }

    bool cpuMapWrite(uint16_t addr, uint32_t &mapped_addr, uint8_t data = 0) override {
        if (addr < 0x8000) return false;
        mapped_addr = 0;
        bool even = (addr & 0x01) == 0;
        switch (addr & 0xE000) {
            case 0x8000:
                if (even) bankSelect = data;
                else      regs[bankSelect & 0x07] = data;
                break;
            case 0xA000:
                if (even) horizontalMirroring = data & 0x01;
                break;
            case 0xC000:
                if (even) irqLatch = data;
                else    { irqCounter = 0; irqReload = true; }
                break;
            case 0xE000:
                if (even) { irqEnabled = false; irqPending = false; }
                else      irqEnabled = true;
                break;
        }
        return true;
    }

    bool ppuMapRead(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr > 0x1FFF) return false;
        mapped_addr = chrAddress(addr);
        return true;
    }

    bool ppuMapWrite(uint16_t addr, uint32_t &mapped_addr) override {
        if (addr > 0x1FFF || !chrIsRam()) return false;
        mapped_addr = chrAddress(addr);
        return true;
    }

    Mirror mirror() override {
        return horizontalMirroring ? Mirror::HORIZONTAL : Mirror::VERTICAL;
    }

    bool irqState() override { return irqPending; }

    void ppuAddress(uint16_t addr, uint64_t dot) override {
        bool a12 = addr & 0x1000;
        if (a12 && !a12Prev) {
            if (dot - a12LowSince >= A12_FILTER_DOTS) clockCounter();
        } else if (!a12 && a12Prev) {
            a12LowSince = dot;
        }
        a12Prev = a12;
    }

    // One scanline counter clock (MMC3B/C "new" behaviour: IRQ whenever the counter is 0
    // after a clock, including after reloading a latch of 0)
    void clockCounter() {
        if (irqCounter == 0 || irqReload) {
            irqCounter = irqLatch;
            irqReload = false;
        } else {
            irqCounter--;
        }
        if (irqCounter == 0 && irqEnabled) {
            irqPending = true;
        }
    }

    uint8_t bankSelect = 0;
    uint8_t regs[8] = {0, 2, 4, 5, 6, 7, 0, 1};
    bool horizontalMirroring = false;

    uint8_t irqLatch = 0;
    uint8_t irqCounter = 0;
    bool irqReload = false;
    bool irqEnabled = false;
    bool irqPending = false;

private:
    uint32_t chrAddress(uint16_t addr) const {
        // CHR layout bit swaps the 0x0000 and 0x1000 halves
        uint16_t a = (bankSelect & 0x80) ? (addr ^ 0x1000) : addr;
        uint32_t bank1k;
        if (a < 0x0800)      bank1k = (regs[0] & 0xFE) | ((a >> 10) & 0x01);   // R0: 2KB
        else if (a < 0x1000) bank1k = (regs[1] & 0xFE) | ((a >> 10) & 0x01);   // R1: 2KB
        else                 bank1k = regs[2 + ((a - 0x1000) >> 10)];          // R2-R5: 1KB each
        return (bank1k * 0x0400 + (addr & 0x03FF)) % chrSize();
    }

    bool a12Prev = false;
    uint64_t a12LowSince = 0;
};
