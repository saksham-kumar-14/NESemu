#pragma once
#include "cartridge.h"
#include <cstdint>
#include <array>
#include <iostream>

class PPU {
public:
    PPU();
    ~PPU() = default;

    // The CPU uses these to talk to the PPU registers (mirrored between 0x2000 - 0x3FFF)
    void cpuWrite(uint16_t addr, uint8_t data);
    uint8_t cpuRead(uint16_t addr);

    void Clock();

    void Reset();

    bool frame_complete = false;

    // Set when the PPU raises an NMI. The Bus forwards it to the CPU and clears it.
    // The PPU never touches the CPU directly, so an NMI can't land mid-instruction.
    bool nmi = false;

    Cartridge* cart = nullptr;
    void ConnectCartridge(Cartridge* cartridge) {
        cart = cartridge;
    }

    // Finished picture, ARGB8888, written one pixel per dot on visible scanlines
    std::array<uint32_t, 256 * 240> screen_pixels{};

    // Debug view of one 128x128 pattern table (16x16 tiles), see drawDebugPatterntable()
    std::array<uint32_t, 128 * 128> pattern_pixels{};

    static constexpr uint32_t NES_SYSTEM_PALETTE[64] = {
        0xFF545454, 0xFF001E74, 0xFF081090, 0xFF300088, 0xFF440064, 0xFF5C0030, 0xFF540400, 0xFF3C1800,
        0xFF202A00, 0xFF083A00, 0xFF004000, 0xFF003C00, 0xFF00323C, 0xFF000000, 0xFF000000, 0xFF000000,
        0xFF989698, 0xFF084CC4, 0xFF3032EC, 0xFF5C1EE4, 0xFF8814B0, 0xFFA01464, 0xFF982220, 0xFF783C00,
        0xFF545A00, 0xFF287200, 0xFF087C00, 0xFF007628, 0xFF006678, 0xFF000000, 0xFF000000, 0xFF000000,
        0xFFECEEEC, 0xFF4C9AEC, 0xFF787CEC, 0xFFB062EC, 0xFFE454EC, 0xFFEC58B4, 0xFFEC6A64, 0xFFD48820,
        0xFFA0AA00, 0xFF74C400, 0xFF4CD020, 0xFF38CC6C, 0xFF38B4CC, 0xFF3C3C3C, 0xFF000000, 0xFF000000,
        0xFFECEEEC, 0xFFA8CCEC, 0xFFBCBCEC, 0xFFD4B2EC, 0xFFECAEEC, 0xFFECAED4, 0xFFECB4B0, 0xFFE4C490,
        0xFFCCD278, 0xFFB4DE78, 0xFFA8E290, 0xFF98E2B4, 0xFFA0D6E4, 0xFFA0A2A0, 0xFF000000, 0xFF000000
    };

    // Pass 0 for the Left pattern table, 1 for the Right pattern table.
    // Draws into pattern_pixels using background palette `palette` (0-3).
    void drawDebugPatterntable(uint8_t table_index, uint8_t palette = 0);

private:
    std::array<uint8_t, 2048> nametable;        // 2KB Internal VRAM for Nametables (enough for 2 physical screens)
    std::array<uint8_t, 32> pallete_table;      // 32 Bytes for Palettes (0x3F00 - 0x3FFF)
    std::array<uint8_t, 256> oam_memory;        // 256 Bytes of Object Attribute Memory for Sprites (64 sprites * 4 bytes each)

    // Memory Mapped REgisters
    // 0x2000: PPUCTRL
    union PPUCTRL {
        struct {
            uint8_t nametable_x: 1;             // Base nametable x-scroll (0 = $2000, 1 = $2400)
            uint8_t nametable_y: 1;             // Base nametable y-scroll (0 = $2000, 1 = $2800)
            uint8_t increment_mode: 1;          // VRAM address increment per 0x2007 read/write (0: +1, 1: +32)
            uint8_t sprite_pattern: 1;          // Sprite pattern table address for 8x8 sprites (0: $0000, 1: $1000)
            uint8_t background_pattern: 1;      // Background pattern table address (0: $0000, 1: $1000)
            uint8_t sprite_size: 1;             // Sprite size (0: 8x8, 1: 8x16)
            uint8_t master_slave: 1;            // Master/slave select (not used in NES)
            uint8_t generate_nmi: 1;            // Enable VBLANK NMI generation (0: off, 1: on)
        };
        uint8_t reg;
    } ctrl;

    // 0x2001: PPUMASK
    union PPUMASK {
        struct {
            uint8_t grayscale: 1;               // Grayscale mode (0: normal, 1: monochrome)
            uint8_t render_background_left: 1;  // Show background in leftmost 8 pixels of screen
            uint8_t render_sprites_left: 1;     // Show sprites in leftmost 8 pixels of screen
            uint8_t render_background: 1;       // Enable background rendering
            uint8_t render_sprites: 1;          // Enable sprite rendering
            uint8_t emphasize_red: 1;           // Color emphasis
            uint8_t emphasize_green: 1;         // Color emphasis
            uint8_t emphasize_blue: 1;          // Color emphasis
        };
        uint8_t reg;
    } mask;

    // 0x2002: PPUSTATUS
    union PPUSTATUS {
        struct {
            uint8_t open_bus: 5;                // Unused bits (returns garbage/last written data values)
            uint8_t sprite_overflow: 1;         // Set if > 8 sprites appear on a single scanline
            uint8_t sprite_zero_hit: 1;         // Set if Sprite 0 opaque pixel collides with background opaque pixel
            uint8_t vertical_blank: 1;          // Set when PPU enters VBLANK phase
        };
        uint8_t reg;
    } status;

    // 0x2003: OAMADDR
    uint8_t oam_addr = 0x00;

    // Internal Timing Clocks & Interface Tracking Latches
    int16_t scanline = 0;
    int16_t cycle = 0;
    bool odd_frame = false;        // NTSC skips one dot on odd frames while rendering

    // Background rendering pipeline.
    // Every 8 dots the PPU fetches the next tile's data into these latches...
    uint8_t  bg_next_tile_id = 0x00;     // nametable byte: which tile
    uint8_t  bg_next_tile_attrib = 0x00; // 2-bit palette number from the attribute table
    uint8_t  bg_next_tile_lsb = 0x00;    // pattern low bitplane row
    uint8_t  bg_next_tile_msb = 0x00;    // pattern high bitplane row
    // ...then loads them into the low byte of 16-bit shifters. The high byte holds the
    // tile being drawn right now; one bit shifts out per dot, fine_x picks which bit.
    uint16_t bg_shifter_pattern_lo = 0x0000;
    uint16_t bg_shifter_pattern_hi = 0x0000;
    uint16_t bg_shifter_attrib_lo  = 0x0000;
    uint16_t bg_shifter_attrib_hi  = 0x0000;

    bool renderingEnabled() const { return mask.render_background || mask.render_sprites; }
    void incrementScrollX();       // coarse X++, wrap into the horizontal nametable
    void incrementScrollY();       // fine Y++, carry into coarse Y, wrap into the vertical nametable
    void transferAddressX();       // v.horizontal bits = t.horizontal bits
    void transferAddressY();       // v.vertical bits = t.vertical bits
    void loadBackgroundShifters(); // next tile latches -> low byte of shifters
    void updateShifters();         // shift everything left by one pixel
    void fetchBackground();        // the 8-dot nametable/attribute/pattern fetch cycle
    void renderPixel();            // compose and write screen_pixels for the current dot

    // Internal "loopy" registers (named after the person who documented them).
    // 15-bit layout: yyy NN YYYYY XXXXX
    //                |   |  |     +---- coarse X scroll (tile column, 0-31)
    //                |   |  +---------- coarse Y scroll (tile row, 0-29)
    //                |   +------------- nametable select (X bit, Y bit)
    //                +----------------- fine Y scroll (pixel row inside tile, 0-7)
    union LoopyRegister {
        struct {
            uint16_t coarse_x : 5;
            uint16_t coarse_y : 5;
            uint16_t nametable_x : 1;
            uint16_t nametable_y : 1;
            uint16_t fine_y : 3;
            uint16_t unused : 1;
        };
        uint16_t reg = 0x0000;
    };

    LoopyRegister vram_addr;       // v: current VRAM address (used by 0x2007 and by rendering)
    LoopyRegister tram_addr;       // t: temporary VRAM address (top-left of the screen to draw)
    uint8_t fine_x = 0x00;         // x: fine X scroll (pixel column inside tile, 0-7)
    uint8_t address_latch = 0;     // w: shared first/second write toggle for 0x2005 and 0x2006
    uint8_t ppu_data_buffer = 0x00;// Essential 1-byte read delay buffer for 0x2007

    // Maps 0x2000 - 0x2FFF into the 2KB nametable array according to the cartridge mirroring
    uint16_t mirrorNametable(uint16_t addr);

    // Sub-Bus VRAM Access Helpers
    // Used inside cpuRead/cpuWrite to read/write from PPU space (Pattern tables, Nametables, Palettes)
    uint8_t ppuRead(uint16_t addr);
    void ppuWrite(uint16_t addr, uint8_t data);
};
