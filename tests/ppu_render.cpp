// Background rendering tests: builds a known scene in VRAM, renders full frames,
// and checks individual pixels in ppu.screen_pixels.
//
// Scene (vertical mirroring, so $2000 and $2400 are side by side):
//   nametable 0: every tile is tile 1 (solid colour 1)
//                attribute: top-left 16x16 area (2x2 tiles) uses palette 1, rest palette 0
//   nametable 1: every tile is tile 2 (solid colour 2), palette 0
//   tile 3: left 4 pixels colour 3, right 4 pixels colour 0 (for fine X checks)
#include "../src/bus.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

static void create_chr_ram_rom(const std::string& filename) {
    std::ofstream ofs(filename, std::ios::binary);
    ofs.write("NES\x1A", 4);
    ofs.put(1);    // 16KB PRG
    ofs.put(0);    // CHR-RAM
    ofs.put(0x01); // vertical mirroring
    ofs.put(0x00);
    for (int i = 0; i < 8; ++i) ofs.put(0x00);
    for (int i = 0; i < 16 * 1024; ++i) ofs.put(0xEA);
}

static void setAddr(Bus& bus, uint16_t addr) {
    bus.cpuRead(0x2002);
    bus.cpuWrite(0x2006, addr >> 8);
    bus.cpuWrite(0x2006, addr & 0xFF);
}

static void writeTile(Bus& bus, uint8_t tile, uint8_t lo, uint8_t hi) {
    setAddr(bus, tile * 16);
    for (int row = 0; row < 8; ++row) bus.cpuWrite(0x2007, lo);
    for (int row = 0; row < 8; ++row) bus.cpuWrite(0x2007, hi);
}

static void fillNametable(Bus& bus, uint16_t base, uint8_t tile, uint8_t attrib_first) {
    setAddr(bus, base);
    for (int i = 0; i < 960; ++i) bus.cpuWrite(0x2007, tile);
    for (int i = 0; i < 64; ++i) bus.cpuWrite(0x2007, i == 0 ? attrib_first : 0x00);
}

// Render two full frames: the first one picks up the new scroll on its pre-render line
static void renderFrames(Bus& bus, int frames = 2) {
    for (int f = 0; f < frames; ++f) {
        while (!bus.ppu.frame_complete) bus.ppu.Clock();
        bus.ppu.frame_complete = false;
    }
}

static void setScroll(Bus& bus, uint8_t x, uint8_t y, uint8_t ctrl = 0x00) {
    bus.cpuRead(0x2002);
    bus.cpuWrite(0x2000, ctrl);
    bus.cpuWrite(0x2005, x);
    bus.cpuWrite(0x2005, y);
}

static uint32_t colour(uint8_t index) { return PPU::NES_SYSTEM_PALETTE[index]; }

static void expectPixel(Bus& bus, int x, int y, uint8_t palette_index, const char* what) {
    uint32_t got = bus.ppu.screen_pixels[y * 256 + x];
    if (got != colour(palette_index)) {
        std::cerr << "FAILED: " << what << " at (" << x << "," << y << ")\n";
        std::fprintf(stderr, "  expected colour $%02X (0x%08X), got 0x%08X\n",
                     palette_index, colour(palette_index), got);
        std::exit(1);
    }
}

int main() {
    create_chr_ram_rom("render.nes");
    Cartridge cart("render.nes");
    assert(cart.romLoad);
    Bus bus;
    bus.ConnectCartridge(&cart);

    // Rendering is off while we fill VRAM
    bus.cpuWrite(0x2001, 0x00);

    writeTile(bus, 1, 0xFF, 0x00); // colour 1
    writeTile(bus, 2, 0x00, 0xFF); // colour 2
    writeTile(bus, 3, 0xF0, 0xF0); // left half colour 3

    fillNametable(bus, 0x2000, 1, 0x01); // top-left quadrant -> palette 1
    fillNametable(bus, 0x2400, 2, 0x00);

    // Palettes: backdrop $0F, palette 0 = $01 $02 $03, palette 1 = $11 $12 $13
    setAddr(bus, 0x3F00);
    const uint8_t pal[8] = {0x0F, 0x01, 0x02, 0x03, 0x0F, 0x11, 0x12, 0x13};
    for (uint8_t c : pal) bus.cpuWrite(0x2007, c);

    // --- No scroll, background on including the left 8 pixels ---
    setScroll(bus, 0, 0);
    bus.cpuWrite(0x2001, 0x0A);
    renderFrames(bus);
    expectPixel(bus, 0,   0,   0x11, "attribute quadrant uses palette 1");
    expectPixel(bus, 15,  15,  0x11, "attribute quadrant uses palette 1 (bottom-right of quadrant)");
    expectPixel(bus, 16,  0,   0x01, "next quadrant to the right uses palette 0");
    expectPixel(bus, 0,   16,  0x01, "next quadrant below uses palette 0");
    expectPixel(bus, 255, 239, 0x01, "bottom-right corner of nametable 0");
    std::cout << ">> Tiles, attribute palettes and universal layout render correctly\n";

    // --- Fine X scroll: put tile 3 (half colour 3, half transparent) at column 2 ---
    setAddr(bus, 0x2002);
    bus.cpuWrite(0x2007, 3);
    setScroll(bus, 3, 0);
    renderFrames(bus);
    // Column 2 starts at pixel 16 in the nametable; scrolled by 3 -> screen x 13
    expectPixel(bus, 13, 0, 0x03, "fine X: first pixel of tile 3 at x=13");
    expectPixel(bus, 16, 0, 0x03, "fine X: last opaque pixel of tile 3 at x=16");
    expectPixel(bus, 17, 0, 0x0F, "fine X: transparent half of tile 3 shows backdrop");
    std::cout << ">> Fine X scroll shifts pixels inside a tile\n";
    setAddr(bus, 0x2002);
    bus.cpuWrite(0x2007, 1);

    // --- Coarse X scroll across the nametable boundary ---
    setScroll(bus, 248, 0); // last column of nametable 0 is at screen x 0
    renderFrames(bus);
    expectPixel(bus, 0,   0, 0x01, "column 31 of nametable 0");
    expectPixel(bus, 8,   0, 0x02, "scrolling continues into nametable 1");
    expectPixel(bus, 255, 0, 0x02, "rest of the line comes from nametable 1");
    std::cout << ">> Coarse X scroll wraps into the next nametable\n";

    // --- Base nametable select through PPUCTRL ---
    setScroll(bus, 0, 0, 0x01); // start at $2400
    renderFrames(bus);
    expectPixel(bus, 0,   0, 0x02, "PPUCTRL selects nametable 1");
    expectPixel(bus, 255, 0, 0x02, "nametable 1 across the line");
    std::cout << ">> PPUCTRL base nametable select works\n";

    // --- Y scroll: 16 pixels down moves out of the palette-1 quadrant ---
    setScroll(bus, 0, 8);
    renderFrames(bus);
    expectPixel(bus, 0, 0,  0x11, "y scroll 8: still in the palette-1 quadrant");
    expectPixel(bus, 0, 8,  0x01, "y scroll 8: below the quadrant at screen y 8");
    setScroll(bus, 0, 16);
    renderFrames(bus);
    expectPixel(bus, 0, 0, 0x01, "y scroll 16: top row is outside the quadrant");
    std::cout << ">> Y scroll moves the picture vertically\n";

    // --- Left-column clipping ---
    setScroll(bus, 0, 0);
    bus.cpuWrite(0x2001, 0x08); // background on, but hidden in the left 8 pixels
    renderFrames(bus);
    expectPixel(bus, 0, 0, 0x0F, "left 8 pixels clipped to backdrop");
    expectPixel(bus, 7, 0, 0x0F, "left 8 pixels clipped to backdrop");
    expectPixel(bus, 8, 0, 0x11, "pixel 8 is drawn");
    std::cout << ">> Left-column background clipping works\n";

    // --- Rendering off: whole screen is the backdrop colour ---
    bus.cpuWrite(0x2001, 0x00);
    renderFrames(bus);
    expectPixel(bus, 128, 120, 0x0F, "rendering disabled shows backdrop");
    std::cout << ">> Rendering disabled shows the backdrop colour\n";

    // --- Greyscale ---
    bus.cpuWrite(0x2001, 0x0B);
    renderFrames(bus);
    expectPixel(bus, 16, 0, 0x01 & 0x30, "greyscale masks colour to the grey column");
    std::cout << ">> Greyscale mode works\n";

    std::remove("render.nes");
    std::cout << "All PPU background rendering tests passed!\n";
    return 0;
}
