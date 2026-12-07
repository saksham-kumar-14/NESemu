#include "ppu.h"
#include <cstdint>

PPU::PPU() {
    Reset();
}

void PPU::SoftReset() {
    ctrl.reg = 0x00;
    mask.reg = 0x00;
    address_latch = 0;
    ppu_data_buffer = 0x00;
    tram_addr.reg = 0x0000;
    fine_x = 0x00;
    odd_frame = false;
    skip_odd_dot = false;
    nmi = false;
}

void PPU::Reset() {
    io_latch = 0x00;
    io_refresh_frame.fill(0);
    frame_count = 0;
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
    odd_frame = false;
    skip_odd_dot = false;
    frame_complete = false;

    bg_next_tile_id = bg_next_tile_attrib = 0x00;
    bg_next_tile_lsb = bg_next_tile_msb = 0x00;
    bg_shifter_pattern_lo = bg_shifter_pattern_hi = 0x0000;
    bg_shifter_attrib_lo = bg_shifter_attrib_hi = 0x0000;
    screen_pixels.fill(0xFF000000);

    sprite_count = 0;
    sprite_zero_on_line = false;
    sprite_pattern_lo.fill(0x00);
    sprite_pattern_hi.fill(0x00);
    nmi = false;

    nametable.fill(0x00);
    pallete_table.fill(0x00);
    oam_memory.fill(0x00);
}

uint8_t PPU::ioLatch() {
    // Bits that haven't been refreshed for ~600ms have decayed to 0
    for (int bit = 0; bit < 8; ++bit) {
        if (frame_count - io_refresh_frame[bit] > IO_DECAY_FRAMES) {
            io_latch &= ~(1 << bit);
        }
    }
    return io_latch;
}

void PPU::refreshIoLatch(uint8_t value, uint8_t bits) {
    io_latch = (io_latch & ~bits) | (value & bits);
    for (int bit = 0; bit < 8; ++bit) {
        if (bits & (1 << bit)) io_refresh_frame[bit] = frame_count;
    }
}

void PPU::cpuWrite(uint16_t addr, uint8_t data) {
    // Any write puts the value on the PPU's data bus and refreshes the whole decay register
    refreshIoLatch(data, 0xFF);

    // incoming address from CPU Bus is already masked (addr & 0x0007)
    switch (addr) {
        case 0x0000: // 0x2000: PPUCTRL
        {
            uint8_t prev_generate_nmi = ctrl.generate_nmi;
            ctrl.reg = data;

            // Bits 0-1 also pick the base nametable inside t
            tram_addr.nametable_x = ctrl.nametable_x;
            tram_addr.nametable_y = ctrl.nametable_y;

            // Turning NMI on while already in VBLANK raises the NMI output right away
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
                // Outside rendering, v drives the PPU address bus (mappers can see it)
                addressOnBus(vram_addr.reg & 0x3FFF);
                address_latch = 0;
            }
            break;

        case 0x0007: // 0x2007: PPUDATA
            // Force mask to 14-bit PPU range right here to prevent downstream array overflow
            busWrite(vram_addr.reg & 0x3FFF, data);

            // Auto-increment pointer
            vram_addr.reg += (ctrl.increment_mode ? 32 : 1);
            vram_addr.reg &= 0x3FFF; // Keep the actual register bound to 14-bit space
            // The incremented v goes back on the address bus (e.g. $0FFF -> $1000 raises A12)
            addressOnBus(vram_addr.reg);
            break;
    }
}

uint8_t PPU::cpuRead(uint16_t addr) {
    uint8_t data = 0x00;
    uint8_t driven = 0x00;  // bits the PPU actually drives; the rest come from the decay register
    switch (addr) {
        case 0x0000: // 0x2000: PPUCTRL (Write Only)
            break;

        case 0x0001: // 0x2001: PPUMASK (Write Only)
            break;

        case 0x0002: // 0x2002: PPUSTATUS
            // Only the top 3 bits are real; the low 5 are PPU open bus
            data = status.reg & 0xE0;
            driven = 0xE0;

            // Reading status clears VBLANK flag and resets the 0x2006 latch address state
            status.vertical_blank = 0;
            address_latch = 0;

            // Race with the VBLANK flag: a read on the dot right before it gets set sees 0,
            // and the flag (and so the NMI) is never set for this frame
            if (scanline == 241 && cycle == 1) {
                suppress_vbl = true;
            }
            break;

        case 0x0003: // 0x2003: OAMADDR (Write Only)
            break;

        case 0x0004: // 0x2004: OAMDATA
            data = oam_memory[oam_addr];
            // Bits 2-4 of the attribute byte don't exist in OAM and read back as 0
            if ((oam_addr & 0x03) == 0x02) data &= 0xE3;
            driven = 0xFF;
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
                // Palette entries are 6 bits; the top 2 are PPU open bus
                addressOnBus(clean_addr);
                data = ppuRead(clean_addr) & (mask.grayscale ? 0x30 : 0x3F);
                driven = 0x3F;
                ppu_data_buffer = ppuRead(clean_addr - 0x1000);
            } else {
                // Everything else returns last read's value, then refills the buffer
                data = ppu_data_buffer;
                driven = 0xFF;
                ppu_data_buffer = busRead(clean_addr);
            }

            // auto increment the address pointer
            vram_addr.reg += (ctrl.increment_mode ? 32 : 1);
            vram_addr.reg &= 0x3FFF; // Maintain 14-bit bounds
            addressOnBus(vram_addr.reg);
            break;
    }
    // Undriven bits read back whatever is left in the decay register; driven bits refresh it
    data = (data & driven) | (ioLatch() & ~driven);
    refreshIoLatch(data, driven);
    return data;
}

void PPU::addressOnBus(uint16_t addr) {
    if (cart != nullptr && cart->romLoad) {
        cart->ppuAddress(addr, dot_count);
    }
}

uint8_t PPU::busRead(uint16_t addr) {
    addressOnBus(addr);
    return ppuRead(addr);
}

void PPU::busWrite(uint16_t addr, uint8_t data) {
    addressOnBus(addr);
    ppuWrite(addr, data);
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
        case Mirror::FOUR_SCREEN:  bank = screen;               break; // cartridge VRAM for 2-3
        default:                   bank = screen & 0x01;        break;
    }
    return bank * 0x0400 + offset;
}

void PPU::incrementScrollX() {
    if (!renderingEnabled()) return;
    // 32 tiles per nametable row; crossing the edge moves into the neighbouring nametable
    if (vram_addr.coarse_x == 31) {
        vram_addr.coarse_x = 0;
        vram_addr.nametable_x ^= 1;
    } else {
        vram_addr.coarse_x++;
    }
}

void PPU::incrementScrollY() {
    if (!renderingEnabled()) return;
    if (vram_addr.fine_y < 7) {
        // Still inside the same tile row
        vram_addr.fine_y++;
        return;
    }
    vram_addr.fine_y = 0;
    if (vram_addr.coarse_y == 29) {
        // 30 visible tile rows; rows 30-31 are the attribute table, so wrap to the next nametable
        vram_addr.coarse_y = 0;
        vram_addr.nametable_y ^= 1;
    } else if (vram_addr.coarse_y == 31) {
        // Games can set Y scroll into attribute memory; that wraps without switching nametable
        vram_addr.coarse_y = 0;
    } else {
        vram_addr.coarse_y++;
    }
}

void PPU::transferAddressX() {
    if (!renderingEnabled()) return;
    vram_addr.nametable_x = tram_addr.nametable_x;
    vram_addr.coarse_x    = tram_addr.coarse_x;
}

void PPU::transferAddressY() {
    if (!renderingEnabled()) return;
    vram_addr.fine_y      = tram_addr.fine_y;
    vram_addr.nametable_y = tram_addr.nametable_y;
    vram_addr.coarse_y    = tram_addr.coarse_y;
}

void PPU::loadBackgroundShifters() {
    // The next tile goes into the low byte; the high byte is still being drawn
    bg_shifter_pattern_lo = (bg_shifter_pattern_lo & 0xFF00) | bg_next_tile_lsb;
    bg_shifter_pattern_hi = (bg_shifter_pattern_hi & 0xFF00) | bg_next_tile_msb;

    // The palette is per tile, so expand its 2 bits to 8 identical bits to shift in step
    bg_shifter_attrib_lo = (bg_shifter_attrib_lo & 0xFF00) | ((bg_next_tile_attrib & 0b01) ? 0xFF : 0x00);
    bg_shifter_attrib_hi = (bg_shifter_attrib_hi & 0xFF00) | ((bg_next_tile_attrib & 0b10) ? 0xFF : 0x00);
}

void PPU::updateShifters() {
    if (mask.render_background) {
        bg_shifter_pattern_lo <<= 1;
        bg_shifter_pattern_hi <<= 1;
        bg_shifter_attrib_lo <<= 1;
        bg_shifter_attrib_hi <<= 1;
    }
}

void PPU::fetchBackground() {
    // Each tile takes 8 dots: 2 for each of the 4 memory fetches
    switch ((cycle - 1) % 8) {
        case 0: {
            // Previous tile's fetches are complete, queue it up for drawing
            loadBackgroundShifters();
            // Nametable byte: v's low 12 bits are exactly (nametable, coarse Y, coarse X)
            bg_next_tile_id = busRead(0x2000 | (vram_addr.reg & 0x0FFF));
            break;
        }
        case 2: {
            // Attribute byte: one byte covers a 4x4 tile (32x32 pixel) area at the
            // end of the nametable (0x23C0), 2 bits per 2x2 tile quadrant
            bg_next_tile_attrib = busRead(0x23C0
                | (vram_addr.nametable_y << 11)
                | (vram_addr.nametable_x << 10)
                | ((vram_addr.coarse_y >> 2) << 3)
                | (vram_addr.coarse_x >> 2));
            if (vram_addr.coarse_y & 0x02) bg_next_tile_attrib >>= 4; // bottom half
            if (vram_addr.coarse_x & 0x02) bg_next_tile_attrib >>= 2; // right half
            bg_next_tile_attrib &= 0x03;
            break;
        }
        case 4: {
            // Pattern low bitplane: table base + tile * 16 bytes + pixel row
            bg_next_tile_lsb = busRead((ctrl.background_pattern << 12)
                + ((uint16_t)bg_next_tile_id << 4)
                + vram_addr.fine_y);
            break;
        }
        case 6: {
            // Pattern high bitplane: 8 bytes after the low one
            bg_next_tile_msb = busRead((ctrl.background_pattern << 12)
                + ((uint16_t)bg_next_tile_id << 4)
                + vram_addr.fine_y + 8);
            break;
        }
        case 7: {
            incrementScrollX();
            break;
        }
    }
}

// Reverses the bits of a byte, used for horizontally flipped sprites
static uint8_t flipByte(uint8_t b) {
    b = (b & 0xF0) >> 4 | (b & 0x0F) << 4;
    b = (b & 0xCC) >> 2 | (b & 0x33) << 2;
    b = (b & 0xAA) >> 1 | (b & 0x55) << 1;
    return b;
}

void PPU::evaluateSprites() {
    // Hardware evaluates during dots 65-256 of line N, picking the sprites that cover line N+1
    // (a sprite's Y byte is its top minus 1, so line N+1 is row N - y inside it).
    // The whole scan is done here at dot 65, but the dot each step would happen on is tracked
    // so the overflow flag can be raised at the right moment. The result is swapped in at 257.
    next_sprite_count = 0;
    next_sprite_zero = false;
    overflow_dot = -1;
    int height = ctrl.sprite_size ? 16 : 8;
    auto inRange = [&](uint8_t y) {
        int diff = scanline - (int)y;
        return diff >= 0 && diff < height;
    };

    int dot = 65;       // each sprite check costs 2 dots (read + write to secondary OAM)
    int n = 0;          // sprite index in OAM
    for (; n < 64 && next_sprite_count < 8; ++n) {
        if (inRange(oam_memory[n * 4 + 0])) {
            // OAM order is kept, so lower index = higher priority
            next_sprites[next_sprite_count++] = {
                oam_memory[n * 4 + 0], oam_memory[n * 4 + 1],
                oam_memory[n * 4 + 2], oam_memory[n * 4 + 3],
            };
            if (n == 0) next_sprite_zero = true;
            dot += 8;   // copying the other 3 bytes takes 6 more dots
        } else {
            dot += 2;
        }
    }

    if (next_sprite_count == 8) {
        // Looking for a 9th sprite. Hardware bug: after a miss it advances to the next
        // sprite AND to the next byte inside it, so it compares tile, attribute or X bytes
        // as if they were Y. This causes both false positives and missed overflows.
        int m = 0;
        for (; n < 64 && dot <= 256; ++n, dot += 2) {
            if (inRange(oam_memory[n * 4 + m])) {
                overflow_dot = dot;
                break;
            }
            m = (m + 1) & 0x03;
        }
    }
}

uint16_t PPU::spritePatternAddress(int slot) {
    if (slot >= sprite_count) {
        // Empty slot: hardware fetches tile $FF anyway (for 8x16 that's table $1000)
        return ctrl.sprite_size ? 0x1FF0 : ((ctrl.sprite_pattern << 12) | 0x0FF0);
    }

    const SpriteEntry& sprite = sprite_scanline[slot];
    bool flip_v = sprite.attribute & 0x80;
    uint8_t row = scanline - sprite.y;  // row within the sprite (0-7 or 0-15) on the next line

    if (!ctrl.sprite_size) {
        // 8x8: pattern table from PPUCTRL bit 3
        if (flip_v) row = 7 - row;
        return (ctrl.sprite_pattern << 12) | (sprite.tile << 4) | row;
    }
    // 8x16: bit 0 of the tile picks the table, the top half is the even tile,
    // the bottom half is the next one. Vertical flip swaps the halves too.
    if (flip_v) row = 15 - row;
    uint16_t table = sprite.tile & 0x01;
    uint16_t tile = (sprite.tile & 0xFE) + (row >= 8 ? 1 : 0);
    return (table << 12) | (tile << 4) | (row & 0x07);
}

void PPU::fetchSprite(int dot) {
    // Each slot: 2 garbage nametable reads, then the pattern low and high bytes
    int slot = dot / 8;
    switch (dot % 8) {
        case 0:
        case 2:
            busRead(0x2000 | (vram_addr.reg & 0x0FFF));
            break;
        case 4: {
            uint8_t lo = busRead(spritePatternAddress(slot));
            if (slot < sprite_count && (sprite_scanline[slot].attribute & 0x40)) lo = flipByte(lo);
            sprite_pattern_lo[slot] = lo;
            break;
        }
        case 6: {
            uint8_t hi = busRead(spritePatternAddress(slot) + 8);
            if (slot < sprite_count && (sprite_scanline[slot].attribute & 0x40)) hi = flipByte(hi);
            sprite_pattern_hi[slot] = hi;
            break;
        }
    }
}

void PPU::renderPixel() {
    int x = cycle - 1;
    int y = scanline;

    // ---------- Background ----------
    uint8_t bg_pixel = 0x00;   // 2-bit colour inside the tile (0 = transparent)
    uint8_t bg_palette = 0x00; // which of the 4 background palettes

    if (mask.render_background && (mask.render_background_left || x >= 8)) {
        // fine_x selects which bit of the 16-bit shifters is "now"
        uint16_t bit_mux = 0x8000 >> fine_x;

        uint8_t p0 = (bg_shifter_pattern_lo & bit_mux) > 0;
        uint8_t p1 = (bg_shifter_pattern_hi & bit_mux) > 0;
        bg_pixel = (p1 << 1) | p0;

        uint8_t pal0 = (bg_shifter_attrib_lo & bit_mux) > 0;
        uint8_t pal1 = (bg_shifter_attrib_hi & bit_mux) > 0;
        bg_palette = (pal1 << 1) | pal0;
    }

    // ---------- Sprites ----------
    uint8_t fg_pixel = 0x00;
    uint8_t fg_palette = 0x00;    // 4-7: sprite palettes live at 0x3F10
    bool fg_behind_bg = false;
    bool fg_is_sprite_zero = false;

    if (mask.render_sprites && (mask.render_sprites_left || x >= 8)) {
        // First opaque sprite in OAM order wins
        for (int i = 0; i < sprite_count; ++i) {
            int dx = x - sprite_scanline[i].x;
            if (dx < 0 || dx >= 8) continue;

            uint8_t p0 = (sprite_pattern_lo[i] >> (7 - dx)) & 0x01;
            uint8_t p1 = (sprite_pattern_hi[i] >> (7 - dx)) & 0x01;
            uint8_t pixel = (p1 << 1) | p0;
            if (pixel == 0) continue;   // transparent, look at the next sprite

            fg_pixel = pixel;
            fg_palette = (sprite_scanline[i].attribute & 0x03) + 4;
            fg_behind_bg = sprite_scanline[i].attribute & 0x20;
            fg_is_sprite_zero = (i == 0 && sprite_zero_on_line);
            break;
        }
    }

    // ---------- Priority mux ----------
    uint8_t pixel = 0x00;
    uint8_t palette = 0x00;
    if (bg_pixel == 0 && fg_pixel == 0) {
        // Both transparent: backdrop
    } else if (bg_pixel == 0) {
        pixel = fg_pixel; palette = fg_palette;
    } else if (fg_pixel == 0) {
        pixel = bg_pixel; palette = bg_palette;
    } else {
        // Both opaque: the sprite's priority bit decides
        if (fg_behind_bg) { pixel = bg_pixel; palette = bg_palette; }
        else              { pixel = fg_pixel; palette = fg_palette; }

        // Sprite-0 hit: opaque sprite 0 over opaque background. Never at x = 255,
        // and the clipping checks above already removed x < 8 when clipping is on.
        if (fg_is_sprite_zero && mask.render_background && mask.render_sprites && x != 255) {
            status.sprite_zero_hit = 1;
        }
    }

    // Colour 0 of every palette shows the universal background colour at 0x3F00
    uint16_t palette_addr = 0x3F00;
    if (pixel != 0) {
        palette_addr += (palette << 2) + pixel;
    }

    uint8_t colour = ppuRead(palette_addr) & (mask.grayscale ? 0x30 : 0x3F);
    screen_pixels[y * 256 + x] = NES_SYSTEM_PALETTE[colour];
}

void PPU::Clock() {
    dot_count++;
    bool visible_line = (scanline >= 0 and scanline <= 239);
    bool prerender_line = (scanline == 261);

    // Visible scanlines (0 - 239) and the pre-render scanline (261) run the fetch pipeline.
    // The pre-render line draws nothing, but it fetches the first two tiles of line 0.
    if ((visible_line or prerender_line) and renderingEnabled()) {

        // 2-257: tiles for this line. 321-337: first two tiles of the next line.
        if ((cycle >= 2 and cycle <= 257) or (cycle >= 321 and cycle <= 337)) {
            updateShifters();
            fetchBackground();
        }

        // End of the visible part of the line: move down one pixel row
        if (cycle == 256) {
            incrementScrollY();
        }

        // Reset horizontal position to the left edge (from t) for the next line
        if (cycle == 257) {
            loadBackgroundShifters();
            transferAddressX();
        }

        // Unused nametable fetches at the end of the line (MMC5 uses them to count)
        if (cycle == 338 or cycle == 340) {
            bg_next_tile_id = busRead(0x2000 | (vram_addr.reg & 0x0FFF));
        }

        // Sprites for the next line: scanned from dot 65, overflow flagged on its dot,
        // and swapped in at 257. The pre-render line finds none: nothing is drawn on line 0.
        if (visible_line && cycle == 65) {
            evaluateSprites();
        }
        if (visible_line && cycle == overflow_dot) {
            status.sprite_overflow = 1;
        }
        if (cycle == 257) {
            if (visible_line) {
                sprite_scanline = next_sprites;
                sprite_count = next_sprite_count;
                sprite_zero_on_line = next_sprite_zero;
            } else {
                sprite_count = 0;
            }
            overflow_dot = -1;
        }
        // 8 slots x 8 dots of sprite fetches. Empty slots still fetch (tile $FF), which
        // is what makes A12 toggle every line for the MMC3 scanline counter.
        if (cycle >= 257 and cycle <= 320) {
            fetchSprite(cycle - 257);
        }
        // OAMADDR is reset to 0 while the PPU uses OAM for sprite fetches
        if (cycle >= 257 and cycle <= 320) {
            oam_addr = 0;
        }

        // Pre-render line repeatedly copies vertical scroll from t, ready for the new frame
        if (prerender_line and cycle >= 280 and cycle <= 304) {
            transferAddressY();
        }
    }

    // Output one pixel per dot on the visible area
    if (visible_line and cycle >= 1 and cycle <= 256) {
        renderPixel();
    }

    // post render scanline (240)
    if(scanline == 240){
        // idle buffer it is
    }

    // VBLANK scanlines 241 to 260
    if(scanline == 241 and cycle == 1){
        if (!suppress_vbl) {
            status.vertical_blank = 1;  // VBLANK STARTS!!!!!
            if(ctrl.generate_nmi) {
                nmi = true;
            }
        }
        suppress_vbl = false;
    }

    // pre render scanline (261)
    if(prerender_line){
        if(cycle == 1){
            // end of VBLANK. clear flags to prepare for next visible frame
            status.vertical_blank = 0;
            status.sprite_zero_hit = 0;
            status.sprite_overflow = 0;
        }

    }

    // Odd frames with rendering on are one dot shorter: the pre-render line jumps from
    // dot 339 straight to line 0. Whether rendering is on is latched at dot 338
    // (measured with ppu_vbl_nmi/10-even_odd_timing), so a $2001 write after that is too late.
    if (prerender_line) {
        if (cycle == 338) {
            skip_odd_dot = odd_frame and renderingEnabled();
        } else if (cycle == 339 and skip_odd_dot) {
            cycle = 340;
            skip_odd_dot = false;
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
            frame_count++;

            odd_frame = !odd_frame;
        }
    }
}

void PPU::drawDebugPatterntable(uint8_t table_index, uint8_t palette) {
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

                    // Colour through the game's own palette, same as the renderer
                    uint16_t palette_addr = 0x3F00;
                    if (pixel_color != 0) {
                        palette_addr += ((palette & 0x03) << 2) + pixel_color;
                    }
                    uint8_t system_color = ppuRead(palette_addr) & 0x3F;

                    int x = (tileX * 8) + col;
                    int y = (tileY * 8) + row;

                    pattern_pixels[y * 128 + x] = NES_SYSTEM_PALETTE[system_color];
                }
            }
        }
    }
}
