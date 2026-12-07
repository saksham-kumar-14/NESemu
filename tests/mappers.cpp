#include "../src/bus.h"
#include "../src/mapper_001.h"
#include "../src/mapper_004.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

// Writes a ROM whose every PRG byte is its own 16KB bank number (or 8KB bank number when
// prg8k), and every CHR byte its 1KB bank number, so reads show which bank is mapped.
static void create_rom(const std::string& name, uint8_t mapper, uint8_t prg16k, uint8_t chr8k,
                       uint8_t flag6_extra = 0, bool prg8k = false, const uint8_t* header_tail = nullptr) {
    std::ofstream ofs(name, std::ios::binary);
    ofs.write("NES\x1A", 4);
    ofs.put(prg16k);
    ofs.put(chr8k);
    ofs.put((char)(((mapper & 0x0F) << 4) | flag6_extra));
    ofs.put((char)(mapper & 0xF0));
    for (int i = 0; i < 8; ++i) ofs.put(header_tail ? header_tail[i] : 0x00);
    for (int i = 0; i < prg16k * 16 * 1024; ++i) ofs.put((char)(prg8k ? i / 0x2000 : i / 0x4000));
    for (int i = 0; i < chr8k * 8 * 1024; ++i) ofs.put((char)(i / 0x400));
}

static uint8_t chrAt(Bus& bus, uint16_t addr) {
    bus.cpuRead(0x2002);
    bus.cpuWrite(0x2006, addr >> 8);
    bus.cpuWrite(0x2006, addr & 0xFF);
    bus.cpuRead(0x2007);
    return bus.cpuRead(0x2007);
}

static void vramWrite(Bus& bus, uint16_t addr, uint8_t value) {
    bus.cpuRead(0x2002);
    bus.cpuWrite(0x2006, addr >> 8);
    bus.cpuWrite(0x2006, addr & 0xFF);
    bus.cpuWrite(0x2007, value);
}

// ---------------------------------------------------------------- UxROM
void test_uxrom() {
    create_rom("uxrom.nes", 2, 8, 0);   // 128KB PRG, CHR-RAM
    Cartridge cart("uxrom.nes");
    assert(cart.romLoad && cart.mapperID == 2);
    Bus bus;
    bus.ConnectCartridge(&cart);

    assert(bus.cpuRead(0x8000) == 0);   // bank 0 at power on
    assert(bus.cpuRead(0xC000) == 7);   // last bank fixed
    bus.cpuWrite(0x8000, 5);
    assert(bus.cpuRead(0x8000) == 5 && bus.cpuRead(0xBFFF) == 5);
    assert(bus.cpuRead(0xFFFF) == 7);
    bus.cpuWrite(0xFFFF, 9);            // any address works, bank wraps to 9 % 8
    assert(bus.cpuRead(0x8000) == 1);

    vramWrite(bus, 0x1234, 0xAB);       // CHR-RAM is writable
    assert(chrAt(bus, 0x1234) == 0xAB);
    std::cout << ">> UxROM: switchable 16KB bank, fixed last bank, CHR-RAM\n";
    std::remove("uxrom.nes");
}

// ---------------------------------------------------------------- AxROM
void test_axrom() {
    create_rom("axrom.nes", 7, 8, 0);   // 128KB PRG = four 32KB banks
    Cartridge cart("axrom.nes");
    assert(cart.romLoad && cart.mapperID == 7);
    Bus bus;
    bus.ConnectCartridge(&cart);

    bus.cpuWrite(0x8000, 0x02);         // 32KB bank 2 = 16KB banks 4 and 5
    assert(bus.cpuRead(0x8000) == 4 && bus.cpuRead(0xC000) == 5);

    // Single screen: all four nametables show the same 1KB
    bus.cpuWrite(0x8000, 0x00);         // lower screen
    vramWrite(bus, 0x2000, 0x11);
    assert(chrAt(bus, 0x2C00) == 0x11 && chrAt(bus, 0x2400) == 0x11);
    bus.cpuWrite(0x8000, 0x10);         // upper screen: different memory
    assert(chrAt(bus, 0x2000) != 0x11);
    vramWrite(bus, 0x2800, 0x22);
    assert(chrAt(bus, 0x2400) == 0x22);
    bus.cpuWrite(0x8000, 0x00);
    assert(chrAt(bus, 0x2400) == 0x11);
    std::cout << ">> AxROM: 32KB banks and single-screen mirroring select\n";
    std::remove("axrom.nes");
}

// ---------------------------------------------------------------- MMC1
static void mmc1Write(Mapper_001& m, uint16_t addr, uint8_t value) {
    uint32_t unused;
    for (int i = 0; i < 5; ++i) {
        m.cpuClock(); m.cpuClock();     // not on consecutive cycles
        m.cpuMapWrite(addr, unused, (value >> i) & 0x01);
    }
}

static uint32_t prgBankAt(Mapper_001& m, uint16_t addr) {
    uint32_t mapped;
    m.cpuMapRead(addr, mapped);
    return mapped / 0x4000;
}

void test_mmc1() {
    Mapper_001 m(16, 4);                // 256KB PRG, 32KB CHR
    uint32_t mapped;

    // Power on: PRG mode 3 = switchable at $8000, last bank fixed at $C000
    assert(prgBankAt(m, 0xC000) == 15);
    mmc1Write(m, 0xE000, 3);
    assert(prgBankAt(m, 0x8000) == 3 && prgBankAt(m, 0xC000) == 15);

    // PRG mode 2: first bank fixed at $8000, switchable at $C000
    mmc1Write(m, 0x8000, 0x08);
    assert(prgBankAt(m, 0x8000) == 0 && prgBankAt(m, 0xC000) == 3);

    // PRG mode 0: 32KB, low bit of the bank ignored
    mmc1Write(m, 0x8000, 0x00);
    mmc1Write(m, 0xE000, 5);
    assert(prgBankAt(m, 0x8000) == 4 && prgBankAt(m, 0xC000) == 5);

    // Mirroring from control bits 0-1
    mmc1Write(m, 0x8000, 0x00); assert(m.mirror() == Mirror::ONESCREEN_LO);
    mmc1Write(m, 0x8000, 0x01); assert(m.mirror() == Mirror::ONESCREEN_HI);
    mmc1Write(m, 0x8000, 0x02); assert(m.mirror() == Mirror::VERTICAL);
    mmc1Write(m, 0x8000, 0x03); assert(m.mirror() == Mirror::HORIZONTAL);

    // CHR 8KB mode: bank 0 (low bit ignored) covers both halves
    mmc1Write(m, 0xA000, 3);
    m.ppuMapRead(0x0000, mapped); assert(mapped == 0x2000);
    m.ppuMapRead(0x1000, mapped); assert(mapped == 0x3000);
    // CHR 4KB mode: two independent banks
    mmc1Write(m, 0x8000, 0x13);
    mmc1Write(m, 0xA000, 5);
    mmc1Write(m, 0xC000, 2);
    m.ppuMapRead(0x0010, mapped); assert(mapped == 5 * 0x1000 + 0x10);
    m.ppuMapRead(0x1010, mapped); assert(mapped == 2 * 0x1000 + 0x10);

    // Bit 7 resets the shift register mid-sequence and forces PRG mode 3
    m.cpuClock(); m.cpuClock(); m.cpuMapWrite(0xE000, mapped, 1);
    m.cpuClock(); m.cpuClock(); m.cpuMapWrite(0xE000, mapped, 0x80);
    assert(((m.control >> 2) & 3) == 3);
    mmc1Write(m, 0xE000, 6);            // a full 5-write sequence works again
    assert(prgBankAt(m, 0x8000) == 6);

    // Writes on consecutive CPU cycles (like INC $8000) are ignored after the first
    Mapper_001 r(16, 0);
    for (int i = 0; i < 5; ++i) {
        r.cpuClock(); r.cpuClock();
        r.cpuMapWrite(0xE000, mapped, 1);
        r.cpuClock();                   // next cycle: ignored
        r.cpuMapWrite(0xE000, mapped, 0);
    }
    assert(r.prgBank == 0x1F);
    std::cout << ">> MMC1: serial port, PRG modes 0/2/3, CHR 8KB/4KB, mirroring, reset, consecutive writes\n";

    // 512KB (SUROM): CHR bank 0 bit 4 selects the 256KB half, last bank is per half
    Mapper_001 su(32, 0);
    assert(prgBankAt(su, 0xC000) == 15);
    mmc1Write(su, 0xA000, 0x10);
    assert(prgBankAt(su, 0xC000) == 31 && prgBankAt(su, 0x8000) == 16);
    std::cout << ">> MMC1: 512KB SUROM outer bank\n";
}

void test_mmc1_through_bus() {
    create_rom("mmc1.nes", 1, 16, 0);
    Cartridge cart("mmc1.nes");
    assert(cart.romLoad && cart.mapperID == 1);
    Bus bus;
    bus.ConnectCartridge(&cart);
    // Bus writes don't clock the mapper, so they're never "consecutive"
    for (int i = 0; i < 5; ++i) bus.cpuWrite(0xE000, (9 >> i) & 1);
    assert(bus.cpuRead(0x8000) == 9 && bus.cpuRead(0xC000) == 15);
    // Mirroring control reaches the PPU: vertical (2)
    for (int i = 0; i < 5; ++i) bus.cpuWrite(0x8000, (0x0E >> i) & 1);
    vramWrite(bus, 0x2000, 0x5A);
    assert(chrAt(bus, 0x2800) == 0x5A);
    std::cout << ">> MMC1 through the Bus: PRG banks and mirroring\n";
    std::remove("mmc1.nes");
}

// ---------------------------------------------------------------- MMC3
static void mmc3Reg(Mapper_004& m, uint8_t reg, uint8_t value, uint8_t select_bits = 0) {
    uint32_t unused;
    m.cpuMapWrite(0x8000, unused, reg | select_bits);
    m.cpuMapWrite(0x8001, unused, value);
}

void test_mmc3_banks() {
    Mapper_004 m(16, 32);               // 256KB PRG (32 x 8KB), 256KB CHR (256 x 1KB)
    uint32_t mapped;
    auto prg8 = [&](uint16_t a) { m.cpuMapRead(a, mapped); return mapped / 0x2000; };
    auto chr1 = [&](uint16_t a) { m.ppuMapRead(a, mapped); return mapped / 0x400; };

    mmc3Reg(m, 6, 4);
    mmc3Reg(m, 7, 9);
    assert(prg8(0x8000) == 4 && prg8(0xA000) == 9 && prg8(0xC000) == 30 && prg8(0xE000) == 31);
    mmc3Reg(m, 6, 4, 0x40);             // PRG layout 1: R6 and second-last swap
    assert(prg8(0x8000) == 30 && prg8(0xC000) == 4 && prg8(0xE000) == 31);

    mmc3Reg(m, 0, 11);                  // 2KB banks ignore the low bit
    mmc3Reg(m, 1, 20);
    for (int r = 2; r <= 5; ++r) mmc3Reg(m, r, 100 + r);
    assert(chr1(0x0000) == 10 && chr1(0x0400) == 11 && chr1(0x0800) == 20 && chr1(0x0C00) == 21);
    assert(chr1(0x1000) == 102 && chr1(0x1C00) == 105);
    m.cpuMapWrite(0x8000, mapped, 0x80); // CHR layout 1: the halves swap
    assert(chr1(0x1000) == 10 && chr1(0x0000) == 102 && chr1(0x0C00) == 105);

    m.cpuMapWrite(0xA000, mapped, 1); assert(m.mirror() == Mirror::HORIZONTAL);
    m.cpuMapWrite(0xA000, mapped, 0); assert(m.mirror() == Mirror::VERTICAL);
    std::cout << ">> MMC3: PRG layouts, CHR 2KB/1KB banks and inversion, mirroring\n";
}

void test_mmc3_irq_counter() {
    Mapper_004 m(2, 1);
    uint32_t unused;
    m.cpuMapWrite(0xC000, unused, 3);   // latch = 3
    m.cpuMapWrite(0xC001, unused, 0);   // reload on next clock
    m.cpuMapWrite(0xE001, unused, 0);   // enable

    m.clockCounter(); assert(m.irqCounter == 3 && !m.irqState());   // reload
    m.clockCounter(); m.clockCounter(); assert(!m.irqState());
    m.clockCounter(); assert(m.irqCounter == 0 && m.irqState());    // 3 -> 0: IRQ
    m.cpuMapWrite(0xE000, unused, 0);   // acknowledge + disable
    assert(!m.irqState());
    m.clockCounter(); assert(m.irqCounter == 3);                    // 0 reloads from latch

    // A12 filter: short pulses don't count, a rise after a long low does
    Mapper_004 f(2, 1);
    f.cpuMapWrite(0xC000, unused, 5);
    f.ppuAddress(0x0000, 100);
    f.ppuAddress(0x1000, 200); assert(f.irqCounter == 5);           // long low: clocked (reload)
    f.ppuAddress(0x0000, 202);
    f.ppuAddress(0x1000, 206); assert(f.irqCounter == 5);           // 4-dot low: filtered
    f.ppuAddress(0x0000, 210);
    f.ppuAddress(0x1000, 300); assert(f.irqCounter == 4);           // long low again: clocked
    std::cout << ">> MMC3: IRQ counter reload/decrement/acknowledge and A12 filter\n";
}

void test_mmc3_irq_scanline() {
    // Real PPU rendering: background at $0000, sprites at $1000 -> one clock per line
    create_rom("mmc3.nes", 4, 2, 1);
    Cartridge cart("mmc3.nes");
    assert(cart.romLoad && cart.mapperID == 4);
    Bus bus;
    bus.ConnectCartridge(&cart);

    bus.cpuWrite(0x2000, 0x08);         // sprites use $1000
    bus.cpuWrite(0x2001, 0x18);         // rendering on
    // Run to the start of a frame so the pre-render line's clock reloads the counter
    while (!bus.ppu.frame_complete) bus.ppu.Clock();
    bus.ppu.frame_complete = false;
    // Wait for the pre-render line of the next frame, then arm the IRQ
    while (bus.ppu.currentScanline() != 261) bus.ppu.Clock();
    bus.cpuWrite(0xC000, 10);           // latch
    bus.cpuWrite(0xC001, 0);            // reload
    bus.cpuWrite(0xE001, 0);            // enable

    while (!cart.irqState()) bus.ppu.Clock();
    // Pre-render clock reloads to 10, lines 0-9 count it down: IRQ at the end of line 9,
    // right when sprite pattern fetches start (dot ~261)
    assert(bus.ppu.currentScanline() == 9);
    assert(bus.ppu.currentDot() >= 257 && bus.ppu.currentDot() <= 265);
    std::cout << ">> MMC3: scanline IRQ fires on the right line while rendering\n";

    // And the Bus feeds it to the CPU's IRQ line
    bus.tick();
    assert(bus.cpu.irq_line);
    std::remove("mmc3.nes");
}

// ---------------------------------------------------------------- Cartridge features
void test_nes2_header() {
    // NES 2.0: flag 7 bits 2-3 = 10, mapper bits 8-11 in byte 8, size MSBs in byte 9
    uint8_t tail[8] = {0x00, 0x00, 0, 0, 0, 0, 0, 0};
    create_rom("nes2.nes", 4, 2, 1, 0, false, tail);
    {   // patch flag 7 to say NES 2.0
        std::fstream f("nes2.nes", std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(7); f.put(0x08);
    }
    Cartridge cart("nes2.nes");
    assert(cart.romLoad && cart.nes2 && cart.mapperID == 4);
    std::remove("nes2.nes");

    // iNES with "DiskDude!" junk in bytes 7-15: flag 7's mapper nibble is ignored
    uint8_t junk[8] = {'i', 's', 'k', 'D', 'u', 'd', 'e', '!'};
    create_rom("junk.nes", 2, 2, 0, 0, false, junk);
    {
        std::fstream f("junk.nes", std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(7); f.put('D');         // 'D' = 0x44 would make mapper 0x42 without the fix
    }
    Cartridge junkCart("junk.nes");
    assert(junkCart.romLoad && junkCart.mapperID == 2);
    std::remove("junk.nes");
    std::cout << ">> NES 2.0 headers and DiskDude! headers parse correctly\n";
}

void test_four_screen() {
    create_rom("four.nes", 4, 2, 1, 0x08);
    Cartridge cart("four.nes");
    assert(cart.mirror == Mirror::FOUR_SCREEN);
    Bus bus;
    bus.ConnectCartridge(&cart);
    uint32_t unused;
    cart.pMapper->cpuMapWrite(0xA000, unused, 1);   // mapper mirroring is ignored
    for (int i = 0; i < 4; ++i) vramWrite(bus, 0x2000 + i * 0x400, 0x10 + i);
    for (int i = 0; i < 4; ++i) assert(chrAt(bus, 0x2000 + i * 0x400) == 0x10 + i);
    std::cout << ">> Four-screen VRAM: four independent nametables\n";
    std::remove("four.nes");
}

void test_battery_save() {
    create_rom("battery.nes", 1, 2, 0, 0x02);
    std::remove("battery.sav");
    {
        Cartridge cart("battery.nes");
        assert(cart.battery && cart.savePath == "battery.sav");
        Bus bus;
        bus.ConnectCartridge(&cart);
        bus.cpuWrite(0x6000, 0x42);
        bus.cpuWrite(0x7FFF, 0x99);
        assert(cart.SaveBattery());
    }
    {
        Cartridge cart("battery.nes");  // loads battery.sav automatically
        Bus bus;
        bus.ConnectCartridge(&cart);
        assert(bus.cpuRead(0x6000) == 0x42 && bus.cpuRead(0x7FFF) == 0x99);
    }
    std::cout << ">> Battery-backed PRG-RAM saved to and restored from .sav\n";
    std::remove("battery.nes");
    std::remove("battery.sav");
}

int main() {
    test_uxrom();
    test_axrom();
    test_mmc1();
    test_mmc1_through_bus();
    test_mmc3_banks();
    test_mmc3_irq_counter();
    test_mmc3_irq_scanline();
    test_nes2_header();
    test_four_screen();
    test_battery_save();
    std::cout << "All mapper tests passed!\n";
    return 0;
}
