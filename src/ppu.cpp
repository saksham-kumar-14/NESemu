#include "ppu.h"
#include <cstdint>

PPU::PPU() {
    Reset();
}

void PPU::Reset() {
    ctrl.reg = 0x00;
    mask.reg = 0x00;
    status.reg = 0x00;
    oam_addr = 0x00;

    vram_addr.reg = 0x0000;
    tram_addr.reg = 0x0000;
    fine_x = 0x00;
    address_latch = 0;
    ppu_data_buffer = 0x00;

    scanline = 0;
    cycle = 0;
    frame_complete = false;
    nmi = false;

    nametable.fill(0x00);
    pallete_table.fill(0x00);
    oam_memory.fill(0x00);
}

void PPU::cpuWrite(uint16_t addr, uint8_t data) {
    // incoming address from CPU Bus is already masked (addr & 0x0007)
    switch (addr) {
        case 0x0000: // 0x2000: PPUCTRL
        {
            uint8_t prev_generate_nmi = ctrl.generate_nmi;
            ctrl.reg = data;

            // Bits 0-1 also pick the base nametable inside t
            tram_addr.nametable_x = ctrl.nametable_x;
            tram_addr.nametable_y = ctrl.nametable_y;

            // Turning NMI on while already in VBLANK raises an NMI right away
            if(prev_generate_nmi == 0 and ctrl.generate_nmi == 1 and status.vertical_blank == 1){
                nmi = true;
            }
            break;
        }

        case 0x0001: // 0x2001: PPUMASK
            mask.reg = data;
            break;

        case 0x0002: // 0x2002: PPUSTATUS  read only
            break;

        case 0x0003: // 0x2003: OAMADDR
            oam_addr = data;
            break;

        case 0x0004: // 0x2004: OAMDATA
            oam_memory[oam_addr] = data;
            oam_addr++; // auto increments on every write
            break;

        case 0x0005: // 0x2005: PPUSCROLL
            if (address_latch == 0) {
                // First write: X scroll. Upper 5 bits = tile column, lower 3 = pixel inside tile
                fine_x = data & 0x07;
                tram_addr.coarse_x = data >> 3;
                address_latch = 1;
            } else {
                // Second write: Y scroll. Upper 5 bits = tile row, lower 3 = pixel row inside tile
                tram_addr.fine_y = data & 0x07;
                tram_addr.coarse_y = data >> 3;
                address_latch = 0;
            }
            break;

        case 0x0006: // 0x2006: PPUADDR
            if (address_latch == 0) {
                // First write: High Byte (only 6 bits, bit 14 of t gets cleared)
                tram_addr.reg = ((data & 0x3F) << 8) | (tram_addr.reg & 0x00FF);
                address_latch = 1;
            } else {
                // Second write: Low Byte, then t is copied into v
                tram_addr.reg = (tram_addr.reg & 0xFF00) | data;
                vram_addr = tram_addr;
                address_latch = 0;
            }
            break;

        case 0x0007: // 0x2007: PPUDATA
            // Force mask to 14-bit PPU range right here to prevent downstream array overflow
            ppuWrite(vram_addr.reg & 0x3FFF, data);

            // Auto-increment pointer
            vram_addr.reg += (ctrl.increment_mode ? 32 : 1);
            vram_addr.reg &= 0x3FFF; // Keep the actual register bound to 14-bit space
            break;
    }
}

uint8_t PPU::cpuRead(uint16_t addr) {
    uint8_t data = 0x00;
    switch (addr) {
        case 0x0000: // 0x2000: PPUCTRL (Write Only)
            break;

        case 0x0001: // 0x2001: PPUMASK (Write Only)
            break;

        case 0x0002: // 0x2002: PPUSTATUS
            // Mask out the lower 5 bits to return open bus state data if needed
            data = (status.reg & 0xE0) | (ppu_data_buffer & 0x1F);

            // Reading status clears VBLANK flag and resets the 0x2006 latch address state
            status.vertical_blank = 0;
            address_latch = 0;
            break;

        case 0x0003: // 0x2003: OAMADDR (Write Only)
            break;

        case 0x0004: // 0x2004: OAMDATA
            data = oam_memory[oam_addr];
            break;

        case 0x0005: // 0x2005: PPUSCROLL (Write Only)
            break;

        case 0x0006: // 0x2006: PPUADDR (Write Only)
            break;

        case 0x0007: // 0x2007: PPUDATA
            // Clean the address pointer to ensure clear routing
            uint16_t clean_addr = vram_addr.reg & 0x3FFF;

            if (clean_addr >= 0x3F00) {
                // Palette reads are not delayed, but the buffer still gets
                // filled with the nametable byte "underneath" the palette
                data = ppuRead(clean_addr);
                ppu_data_buffer = ppuRead(clean_addr - 0x1000);
            } else {
                // Everything else returns last read's value, then refills the buffer
                data = ppu_data_buffer;
                ppu_data_buffer = ppuRead(clean_addr);
            }

            // auto increment the address pointer
            vram_addr.reg += (ctrl.increment_mode ? 32 : 1);
            vram_addr.reg &= 0x3FFF; // Maintain 14-bit bounds
            break;
    }
    return data;
}

uint8_t PPU::ppuRead(uint16_t addr) {
    addr &= 0x3FFF; // Cap at 14-bit PPU boundary

    if (addr >= 0x0000 && addr <= 0x1FFF) {
        // CHR ROM/RAM space on the Cartridge (Pattern Tables)
        // Handled by - return cartridge->ppuRead(addr);
        if (cart != nullptr) {
            return cart->ppuRead(addr);
        }
        return 0x00;
    }
    else if (addr >= 0x2000 && addr <= 0x3EFF) {
        // Nametable Space (4 logical screens folded onto 2KB of physical VRAM)
        return nametable[mirrorNametable(addr)];
    }
    else if (addr >= 0x3F00 && addr <= 0x3FFF) {
        // Palette Address space mirroring rule
        addr &= 0x001F;

        // Palette mirroring trick: 0x3F10, 0x3F14, 0x3F18, 0x3F1C mirror down to 0x3F00, 0x3F04...
        if (addr == 0x0010) addr = 0x0000;
        if (addr == 0x0014) addr = 0x0004;
        if (addr == 0x0018) addr = 0x0008;
        if (addr == 0x001C) addr = 0x000C;

        return pallete_table[addr];
    }
    return 0x00;
}

void PPU::ppuWrite(uint16_t addr, uint8_t data) {
    addr &= 0x3FFF;

    if (addr >= 0x0000 && addr <= 0x1FFF) {
        // CHR RAM configuration writes (if cartridge supports it)
        // Handled by - cartridge->ppuWrite(addr, data);
        if (cart != nullptr) {
            cart->ppuWrite(addr, data);
        }
    }
    else if (addr >= 0x2000 && addr <= 0x3EFF) {
        nametable[mirrorNametable(addr)] = data;
    }
    else if (addr >= 0x3F00 && addr <= 0x3FFF) {
        addr &= 0x001F;
        if (addr == 0x0010) addr = 0x0000;
        if (addr == 0x0014) addr = 0x0004;
        if (addr == 0x0018) addr = 0x0008;
        if (addr == 0x001C) addr = 0x000C;

        pallete_table[addr] = data;
    }
}

uint16_t PPU::mirrorNametable(uint16_t addr) {
    // 0x3000 - 0x3EFF mirrors 0x2000 - 0x2EFF, so keep the low 12 bits.
    // Logical layout:  [0: 0x2000][1: 0x2400]
    //                  [2: 0x2800][3: 0x2C00]
    addr &= 0x0FFF;
    uint16_t screen = addr / 0x0400;   // which logical nametable (0-3)
    uint16_t offset = addr & 0x03FF;   // byte inside that nametable

    Mirror mode = (cart != nullptr) ? cart->GetMirror() : Mirror::VERTICAL;
    uint16_t bank = 0;                 // which physical 1KB bank (0 or 1)
    switch (mode) {
        case Mirror::VERTICAL:     bank = screen & 0x01;        break; // 0,1,0,1 (side-scrollers)
        case Mirror::HORIZONTAL:   bank = (screen >> 1) & 0x01; break; // 0,0,1,1 (vertical scrollers)
        case Mirror::ONESCREEN_LO: bank = 0;                    break;
        case Mirror::ONESCREEN_HI: bank = 1;                    break;
        default:                   bank = screen & 0x01;        break;
    }
    return bank * 0x0400 + offset;
}

void PPU::Clock() {
    // Visible scanlines (from 0 to 239)
    if(scanline >= 0 and scanline <= 239){
        if(cycle >= 1 and cycle <= 256){

        }
    }

    // post render scanline (240)
    if(scanline == 240){
        // idle buffer it is
    }

    // VBLANK scanlines 241 to 260
    if(scanline == 241 and cycle == 1){
        status.vertical_blank = 1;  // VBLANK STARTS!!!!!

        if(ctrl.generate_nmi) {
            nmi = true;
        }
    }

    // pre render scanline (261)
    if(scanline == 261){
        if(cycle == 1){
            // end of VBLANK. clear flags to prepare for next visible frame
            status.vertical_blank = 0;
            status.sprite_zero_hit = 0;
            status.sprite_overflow = 0;
        }
    }

    // advance the clock pipeline matrix
    cycle++;
    if(cycle >= 341){
        cycle = 0;
        scanline++;
        if(scanline >= 262){
            scanline = 0;
            frame_complete = true;
        }
    }

}

void PPU::drawDebugPatterntable(uint8_t table_index) {
    for(uint16_t tileY = 0; tileY < 16; ++tileY) {
        for(uint16_t tileX = 0; tileX < 16; ++tileX) {

            // byte offset in memory for this specific tile
            uint16_t offset = tileY * 256 + tileX * 16;

            // 8x8 is the tile
            for(uint16_t row = 0; row < 8; ++row) {
                // reads two bitplanes
                uint16_t address = (table_index * 0x1000) + offset + row;
                uint8_t lsb_bitplane = ppuRead(address);
                uint8_t msb_bitplane = ppuRead(address + 8);

                for(uint16_t col = 0; col < 8; ++col) {
                    uint8_t lsb = (lsb_bitplane & (0x80 >> col)) > 0;
                    uint8_t msb = (msb_bitplane & (0x80 >> col)) > 0;
                    uint8_t pixel_color = (msb << 1) | lsb;

                    uint8_t system_color = 0x0F; // Black
                    if (pixel_color == 1) system_color = 0x2D; // Dark Gray
                    if (pixel_color == 2) system_color = 0x00; // Light Gray
                    if (pixel_color == 3) system_color = 0x30; // White

                    int x = (tileX * 8) + col;
                    int y = (tileY * 8) + row;

                    screen_pixels[y * 256 + x] = NES_SYSTEM_PALETTE[system_color];
                }
            }


        }
    }
}
