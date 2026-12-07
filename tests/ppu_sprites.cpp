// Tiles:  0 = transparent, 1 = solid colour 1, 2 = solid colour 2,
//         3 = only the leftmost column (colour 1), 4 = only the top row (colour 1),
//         6/7 = an 8x16 pair: top solid colour 1, bottom solid colour 2
// Background: transparent everywhere except a strip of tile 1 on tile row 10 (y 80-87)
// Palettes: backdrop $0F | bg 0: $01 $02 $03 | sprite 0: $21 $22 $23 | sprite 1: $25 $26 $27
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

static void writeTileRows(Bus& bus, uint8_t tile, const uint8_t lo[8], const uint8_t hi[8]) {
    setAddr(bus, tile * 16);
    for (int row = 0; row < 8; ++row) bus.cpuWrite(0x2007, lo[row]);
    for (int row = 0; row < 8; ++row) bus.cpuWrite(0x2007, hi[row]);
}

static void writeSolidTile(Bus& bus, uint8_t tile, uint8_t colour) {
    uint8_t lo[8], hi[8];
    for (int i = 0; i < 8; ++i) {
        lo[i] = (colour & 1) ? 0xFF : 0x00;
        hi[i] = (colour & 2) ? 0xFF : 0x00;
    }
    writeTileRows(bus, tile, lo, hi);
}

static void hideAllSprites(Bus& bus) {
    bus.cpuWrite(0x2003, 0x00);
    for (int i = 0; i < 256; ++i) bus.cpuWrite(0x2004, (i % 4 == 0) ? 0xFF : 0x00);
}

static void setSprite(Bus& bus, uint8_t index, uint8_t y, uint8_t tile, uint8_t attr, uint8_t x) {
    bus.cpuWrite(0x2003, index * 4);
    bus.cpuWrite(0x2004, y);
    bus.cpuWrite(0x2004, tile);
    bus.cpuWrite(0x2004, attr);
    bus.cpuWrite(0x2004, x);
}

// Turns rendering off so OAM can be rewritten, resets sprites and control registers
static void beginScene(Bus& bus, uint8_t ctrl = 0x80) {
    bus.cpuWrite(0x2001, 0x00);
    bus.cpuRead(0x2002);
    bus.cpuWrite(0x2000, ctrl);   // NMI on, so ppu.nmi marks the start of VBLANK
    bus.cpuWrite(0x2005, 0x00);
    bus.cpuWrite(0x2005, 0x00);
    hideAllSprites(bus);
}

// Show background + sprites (mask_bits defaults to everything visible incl. left column)
static void renderFrames(Bus& bus, uint8_t mask_bits = 0x1E, int frames = 2) {
    bus.cpuWrite(0x2001, mask_bits);
    for (int f = 0; f < frames; ++f) {
        while (!bus.ppu.frame_complete) bus.ppu.Clock();
        bus.ppu.frame_complete = false;
    }
}

// Runs to the start of the next VBLANK and returns PPUSTATUS (sprite flags are still valid there)
static uint8_t statusAtVblank(Bus& bus) {
    bus.ppu.nmi = false;
    while (!bus.ppu.nmi) bus.ppu.Clock();
    bus.ppu.nmi = false;
    return bus.cpuRead(0x2002);
}

static void expectPixel(Bus& bus, int x, int y, uint8_t palette_index, const char* what) {
    uint32_t got = bus.ppu.screen_pixels[y * 256 + x];
    uint32_t want = PPU::NES_SYSTEM_PALETTE[palette_index];
    if (got != want) {
        std::cerr << "FAILED: " << what << " at (" << x << "," << y << ")\n";
        std::fprintf(stderr, "  expected colour $%02X (0x%08X), got 0x%08X\n", palette_index, want, got);
        std::exit(1);
    }
}

static void expect(bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAILED: " << what << "\n";
        std::exit(1);
    }
}

int main() {
    create_chr_ram_rom("sprites.nes");
    Cartridge cart("sprites.nes");
    assert(cart.romLoad);
    Bus bus;
    bus.ConnectCartridge(&cart);
    bus.cpuWrite(0x2001, 0x00);

    // ---------- Build the scene ----------
    writeSolidTile(bus, 1, 1);
    writeSolidTile(bus, 2, 2);
    {
        uint8_t lo[8] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80}, hi[8] = {};
        writeTileRows(bus, 3, lo, hi);
    }
    {
        uint8_t lo[8] = {0xFF, 0, 0, 0, 0, 0, 0, 0}, hi[8] = {};
        writeTileRows(bus, 4, lo, hi);
    }
    writeSolidTile(bus, 6, 1);
    writeSolidTile(bus, 7, 2);

    setAddr(bus, 0x2000);
    for (int i = 0; i < 960; ++i) bus.cpuWrite(0x2007, (i / 32 == 10) ? 1 : 0);
    for (int i = 0; i < 64; ++i) bus.cpuWrite(0x2007, 0x00);

    setAddr(bus, 0x3F00);
    const uint8_t pal[32] = {
        0x0F, 0x01, 0x02, 0x03,  0x0F, 0x01, 0x02, 0x03,  0x0F, 0x01, 0x02, 0x03,  0x0F, 0x01, 0x02, 0x03,
        0x0F, 0x21, 0x22, 0x23,  0x0F, 0x25, 0x26, 0x27,  0x0F, 0x21, 0x22, 0x23,  0x0F, 0x21, 0x22, 0x23,
    };
    for (uint8_t c : pal) bus.cpuWrite(0x2007, c);

    // ---------- Position ----------
    beginScene(bus);
    setSprite(bus, 0, 19, 2, 0x00, 40);   // Y byte 19 -> top row is scanline 20
    renderFrames(bus);
    expectPixel(bus, 40, 20, 0x22, "sprite top-left");
    expectPixel(bus, 47, 27, 0x22, "sprite bottom-right");
    expectPixel(bus, 48, 20, 0x0F, "right of sprite is backdrop");
    expectPixel(bus, 40, 19, 0x0F, "above sprite is backdrop (Y is top - 1)");
    expectPixel(bus, 40, 28, 0x0F, "below sprite is backdrop");
    std::cout << ">> Sprites appear at (X, Y+1) and are 8x8\n";

    // ---------- Palette ----------
    beginScene(bus);
    setSprite(bus, 0, 19, 2, 0x01, 40);
    renderFrames(bus);
    expectPixel(bus, 40, 20, 0x26, "attribute palette 1 uses $3F15-$3F17");
    std::cout << ">> Sprite palettes come from $3F10-$3F1F\n";

    // ---------- Priority against the background ----------
    beginScene(bus);
    setSprite(bus, 0, 79, 2, 0x00, 100);  // in front, over the strip
    setSprite(bus, 1, 79, 2, 0x20, 120);  // behind, over the strip
    setSprite(bus, 2, 39, 2, 0x20, 120);  // behind, over transparent background
    renderFrames(bus);
    expectPixel(bus, 100, 80, 0x22, "front-priority sprite covers the background");
    expectPixel(bus, 120, 80, 0x01, "behind-priority sprite is hidden by opaque background");
    expectPixel(bus, 120, 40, 0x22, "behind-priority sprite shows through transparent background");
    std::cout << ">> Sprite/background priority bit works\n";

    // ---------- Priority between sprites ----------
    beginScene(bus);
    setSprite(bus, 0, 19, 4, 0x00, 60);   // top row only, palette 0
    setSprite(bus, 1, 19, 2, 0x01, 60);   // solid, palette 1, lower priority
    renderFrames(bus);
    expectPixel(bus, 60, 20, 0x21, "lower OAM index wins where it is opaque");
    expectPixel(bus, 60, 21, 0x26, "transparent pixels let the next sprite show");
    std::cout << ">> Lower OAM index has priority, transparent pixels fall through\n";

    // ---------- Flipping ----------
    beginScene(bus);
    setSprite(bus, 0, 19, 3, 0x40, 40);   // left column tile, flipped horizontally
    setSprite(bus, 1, 19, 4, 0x80, 80);   // top row tile, flipped vertically
    renderFrames(bus);
    expectPixel(bus, 47, 20, 0x21, "horizontal flip moves the left column to the right");
    expectPixel(bus, 40, 20, 0x0F, "horizontal flip leaves the left column empty");
    expectPixel(bus, 80, 27, 0x21, "vertical flip moves the top row to the bottom");
    expectPixel(bus, 80, 20, 0x0F, "vertical flip leaves the top row empty");
    std::cout << ">> Horizontal and vertical flip work\n";

    // ---------- 8x16 sprites ----------
    beginScene(bus, 0xA0);                // NMI + 8x16 sprites
    setSprite(bus, 0, 19, 6, 0x00, 40);   // tiles 6 (top) and 7 (bottom) from table 0
    setSprite(bus, 1, 19, 6, 0x80, 80);   // same, flipped vertically: halves swap
    renderFrames(bus);
    expectPixel(bus, 40, 20, 0x21, "8x16 top half uses the even tile");
    expectPixel(bus, 40, 35, 0x22, "8x16 bottom half uses the next tile");
    expectPixel(bus, 40, 36, 0x0F, "8x16 sprite is 16 pixels tall");
    expectPixel(bus, 80, 20, 0x22, "8x16 vertical flip puts the bottom tile on top");
    expectPixel(bus, 80, 35, 0x21, "8x16 vertical flip puts the top tile at the bottom");
    std::cout << ">> 8x16 sprites, including vertical flip\n";

    // ---------- Left-column clipping ----------
    beginScene(bus);
    setSprite(bus, 0, 19, 2, 0x00, 0);
    renderFrames(bus, 0x1A);              // everything except sprites in the left 8 pixels
    expectPixel(bus, 0, 20, 0x0F, "sprite clipped in the left 8 pixels");
    expectPixel(bus, 7, 20, 0x0F, "sprite clipped in the left 8 pixels");
    renderFrames(bus, 0x1E);
    expectPixel(bus, 0, 20, 0x22, "sprite visible in the left 8 pixels when allowed");
    std::cout << ">> Left-column sprite clipping works\n";

    // ---------- 8 sprites per line ----------
    beginScene(bus);
    for (int i = 0; i < 9; ++i) setSprite(bus, i, 19, 2, 0x00, 16 * i);
    renderFrames(bus);
    expectPixel(bus, 16 * 7, 20, 0x22, "8th sprite on the line is drawn");
    expectPixel(bus, 16 * 8, 20, 0x0F, "9th sprite on the line is dropped");
    expect(statusAtVblank(bus) & 0x20, "sprite overflow set with 9 sprites on a line");
    beginScene(bus);
    for (int i = 0; i < 8; ++i) setSprite(bus, i, 19, 2, 0x00, 16 * i);
    renderFrames(bus);
    expect(!(statusAtVblank(bus) & 0x20), "no sprite overflow with 8 sprites on a line");
    std::cout << ">> 8 sprites per scanline limit and overflow flag\n";

    // ---------- Sprite-0 hit ----------
    beginScene(bus);
    setSprite(bus, 0, 79, 2, 0x00, 100);  // over the opaque strip
    renderFrames(bus);
    expect(statusAtVblank(bus) & 0x40, "sprite-0 hit when sprite 0 overlaps opaque background");

    beginScene(bus);
    setSprite(bus, 0, 39, 2, 0x00, 100);  // over transparent background
    renderFrames(bus);
    expect(!(statusAtVblank(bus) & 0x40), "no sprite-0 hit over transparent background");

    beginScene(bus);
    setSprite(bus, 0, 39, 2, 0x00, 100);
    setSprite(bus, 1, 79, 2, 0x00, 100);  // a different sprite over the strip
    renderFrames(bus);
    expect(!(statusAtVblank(bus) & 0x40), "no sprite-0 hit from other sprites");

    beginScene(bus);
    setSprite(bus, 0, 79, 2, 0x20, 100);  // behind the background still counts
    renderFrames(bus);
    expect(statusAtVblank(bus) & 0x40, "sprite-0 hit even with behind-background priority");

    beginScene(bus);
    setSprite(bus, 0, 79, 2, 0x00, 0);    // only overlaps in the left 8 pixels
    renderFrames(bus, 0x1A);              // sprites clipped there
    expect(!(statusAtVblank(bus) & 0x40), "no sprite-0 hit inside clipped left column");

    beginScene(bus);
    setSprite(bus, 0, 79, 2, 0x00, 100);
    renderFrames(bus);
    statusAtVblank(bus);
    // Flag is cleared on the pre-render line, so run past it and check before the sprite's line
    while (!(bus.ppu.frame_complete)) bus.ppu.Clock();
    bus.ppu.frame_complete = false;
    for (int i = 0; i < 341 * 10; ++i) bus.ppu.Clock(); // line 10, sprite is on line 80
    expect(!(bus.cpuRead(0x2002) & 0x40), "sprite-0 hit cleared on the pre-render line");
    std::cout << ">> Sprite-0 hit: set, not set, priority, clipping, cleared each frame\n";

    std::remove("sprites.nes");
    std::cout << "All PPU sprite tests passed!\n";
    return 0;
}
