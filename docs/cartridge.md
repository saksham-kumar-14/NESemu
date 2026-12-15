# Cartridge & Mappers

Source: `src/cartridge.h`, `src/cartridge.cpp`, `src/mapper.h`, `src/mapper_00N.h`

The cartridge is the only part of the NES that changes from game to game. It plugs into **both**
buses:

- **CPU bus**: PRG-ROM (game code) at `$8000-$FFFF` and PRG-RAM (work/save RAM) at `$6000-$7FFF`.
- **PPU bus**: CHR (tile graphics) at `$0000-$1FFF`. It also decides how the nametables are mirrored.

Most games are bigger than the 32KB of PRG and 8KB of CHR the CPU and PPU can see at once. The
**mapper** chip on the board swaps banks of ROM in and out when the game writes to certain addresses.

| Mapper | Board | Games | Notes |
|--------|-------|-------|-------|
| 0 | NROM | Super Mario Bros., Donkey Kong, Excitebike | no banking |
| 1 | MMC1 (SxROM) | Zelda, Metroid, Mega Man 2, Final Fantasy | serial registers, mirroring control |
| 2 | UxROM | Mega Man, Castlevania, Contra, Duck Tales | 16KB PRG switching, CHR-RAM |
| 3 | CNROM | Donkey Kong Classics, Arkanoid, Gradius | 8KB CHR switching |
| 4 | MMC3 (TxROM) | **SMB3**, SMB2, Kirby's Adventure, Mega Man 3-6 | fine banking, **scanline IRQ** |
| 7 | AxROM | Battletoads, Marble Madness, Wizards & Warriors | 32KB PRG, single-screen |

Together these cover roughly 80% of the licensed NES library.

## File format: iNES and NES 2.0

```text
offset  size        contents
0       4           "NES" 0x1A          magic number
4       1           PRG-ROM size in 16KB units (low byte)
5       1           CHR-ROM size in 8KB units (low byte, 0 = board uses 8KB CHR-RAM)
6       1           Flags 6:  bit 0 mirroring (0 horizontal, 1 vertical)
                              bit 1 battery-backed PRG-RAM
                              bit 2 512-byte trainer present
                              bit 3 four-screen VRAM
                              bits 4-7 mapper number, bits 0-3
7       1           Flags 7:  bits 2-3 = 0b10 means NES 2.0
                              bits 4-7 mapper number, bits 4-7
8       1           NES 2.0: bits 0-3 mapper number, bits 8-11
9       1           NES 2.0: bits 0-3 PRG size high bits, bits 4-7 CHR size high bits
10-15               (other NES 2.0 fields, not used yet)
16      512         trainer (only if flag 6 bit 2)
...     16KB × n    PRG-ROM
...     8KB × m     CHR-ROM
```

**"DiskDude!" headers:** some old dumping tools wrote text into bytes 7-15. If an iNES (not NES 2.0)
header has non-zero bytes 12-15, flag 7 is treated as junk and its mapper nibble is ignored.
Otherwise `"DiskDude!"` would turn mapper 2 into mapper 66.

## Loading (`Cartridge::Cartridge`)

There are two constructors, and both use the same parser (`Cartridge::load(data, size)`):
- `Cartridge(filename)` reads the file, parses it, then looks for a `.sav` next to it.
- `Cartridge(data, size)` parses a ROM image already in memory. The browser build uses it, since a
  web page has no filesystem.

Parsing steps:

1. Read the 16-byte header and check the magic.
2. Detect NES 2.0 or a junk header (see above).
3. Work out `prgBanks`, `chrBanks` and `mapperID`, including the extra NES 2.0 bits. The NES 2.0
   exponent size form (`$F` nibble) is rejected.
4. Mirroring: `FOUR_SCREEN` if flag 6 bit 3 is set, else `VERTICAL` or `HORIZONTAL` from bit 0.
5. `battery = flag6 bit 1`.
6. Skip 512 bytes if a trainer is present.
7. Read PRG-ROM. Then read CHR-ROM, or allocate **8KB of CHR-RAM** if `chrBanks == 0`.
8. Fail if the file ran out of data.
9. Allocate 8KB of `PRGRam`.
10. Create the mapper for `mapperID`. An unknown mapper fails the load.
11. If `battery` is set, load `<rom name>.sav` into `PRGRam` if that file exists.

`romLoad` is only `true` once everything succeeds. The `Bus` ignores a cartridge that didn't load.

### Battery saves

Games like Zelda and Final Fantasy keep save data in battery-backed PRG-RAM. For those games:
- `Cartridge::savePath` is the ROM path with `.sav` in place of `.nes`.
- The save is loaded when the ROM loads.
- `Cartridge::SaveBattery()` writes `PRGRam` back to the file. The frontend calls it when you quit.

## Address translation through the mapper

The cartridge never decides on its own where an address goes. It asks the mapper:

```cpp
bool Cartridge::cpuRead(uint16_t addr, uint8_t& data) {
    if (0x6000 <= addr <= 0x7FFF) { data = PRGRam[addr & 0x1FFF]; return true; }
    uint32_t mapped;
    if (pMapper->cpuMapRead(addr, mapped)) { data = PRGMemory[mapped]; return true; }
    return false;   // not ours: the Bus routes it elsewhere
}
```

The bus asks the cartridge **first**, so a mapper can claim any address. Writes to `$8000-$FFFF`
are always claimed by the mapper and change its registers. PRG-ROM itself is never written.

PRG-RAM at `$6000-$7FFF` is always enabled. The MMC1 and MMC3 "RAM disable/protect" bits are
ignored, which is what most emulators do for compatibility.

### Mapper interface (`mapper.h`)

```cpp
class Mapper {
protected:
    uint16_t prgBanks, chrBanks;                // 16KB / 8KB units
    uint32_t prgSize(), chrSize();              // in bytes (chrSize = 8KB for CHR-RAM)
    bool chrIsRam();
public:
    // Address translation (required)
    virtual bool cpuMapRead (uint16_t addr, uint32_t& mapped) = 0;
    virtual bool cpuMapWrite(uint16_t addr, uint32_t& mapped, uint8_t data) = 0;
    virtual bool ppuMapRead (uint16_t addr, uint32_t& mapped) = 0;
    virtual bool ppuMapWrite(uint16_t addr, uint32_t& mapped) = 0;

    // Optional hooks
    virtual Mirror mirror();                            // mapper-controlled mirroring
    virtual bool irqState();                            // /IRQ output (level)
    virtual void cpuClock();                            // called every CPU cycle
    virtual void ppuAddress(uint16_t addr, uint64_t dot);  // every address the PPU puts on its bus
};
```

| Hook | Who calls it | Used by |
|------|--------------|---------|
| `mirror()` | the PPU on every nametable access (through `Cartridge::GetMirror()`) | MMC1, MMC3, AxROM |
| `irqState()` | `Bus::tick()` every CPU cycle → `cpu.irq_line` | MMC3 |
| `cpuClock()` | `Bus::tick()` every CPU cycle | MMC1 (ignores back-to-back writes) |
| `ppuAddress()` | the PPU on every real bus access: rendering fetches, `$2006`, `$2007` | MMC3 (A12 scanline counter) |

Debug reads (`ppu.peek()`, the pattern-table viewer) don't call `ppuAddress()`, so opening the
debug view can't disturb a game's IRQ timing.

## The mappers

### Mapper 0: NROM (`mapper_000.h`)

| Range | Behaviour |
|-------|-----------|
| CPU `$8000-$FFFF` | 32KB: `addr & 0x7FFF`. 16KB: `addr & 0x3FFF` (the bank is mirrored twice) |
| PPU `$0000-$1FFF` | Direct. Writable only when it's CHR-RAM |

### Mapper 1: MMC1 (`mapper_001.h`)

The CPU writes MMC1's registers **one bit at a time**. Each write to `$8000-$FFFF` shifts bit 0 into a
5-bit shift register. On the 5th write, the value goes into the register chosen by that write's
address:

| Address | Register | Bits |
|---------|----------|------|
| `$8000-$9FFF` | control | 0-1 mirroring (one-screen low, one-screen high, vertical, horizontal), 2-3 PRG mode, 4 CHR mode |
| `$A000-$BFFF` | CHR bank 0 | (on 512KB boards, bit 4 selects the 256KB PRG half) |
| `$C000-$DFFF` | CHR bank 1 | |
| `$E000-$FFFF` | PRG bank | bits 0-3 |

| PRG mode | `$8000-$BFFF` | `$C000-$FFFF` |
|----------|---------------|---------------|
| 0, 1 | 32KB: bank & ~1 | (second half of it) |
| 2 | first bank, fixed | switchable |
| 3 (power on) | switchable | last bank, fixed |

| CHR mode | `$0000-$0FFF` | `$1000-$1FFF` |
|----------|---------------|---------------|
| 0 | 8KB: CHR bank 0 & ~1 | (second half of it) |
| 1 | CHR bank 0 (4KB) | CHR bank 1 (4KB) |

Details that games rely on:
- A write with **bit 7 set** resets the shift register and forces PRG mode 3.
- **Back-to-back writes are ignored.** The second of two writes on consecutive CPU cycles is
  dropped. A read-modify-write instruction (`INC $8000`) writes twice in a row, and games like
  *Bill & Ted* use that. `cpuClock()` counts cycles to detect it.

### Mapper 2: UxROM (`mapper_002.h`)

| Range | Behaviour |
|-------|-----------|
| CPU `$8000-$BFFF` | switchable 16KB bank: `data % prgBanks` from the last write to `$8000-$FFFF` |
| CPU `$C000-$FFFF` | last 16KB bank, fixed |
| PPU `$0000-$1FFF` | 8KB CHR (usually RAM) |

### Mapper 3: CNROM (`mapper_003.h`)

| Range | Behaviour |
|-------|-----------|
| CPU `$8000-$FFFF` | Same as NROM (16KB mirrored or 32KB) |
| CPU writes `$8000-$FFFF` | `chrBankSelect = data % chrBanks` |
| PPU `$0000-$1FFF` | `chrBankSelect * $2000 + addr` |

Bus conflicts (on some boards the written value is ANDed with the ROM byte at that address) are
not emulated. That's the case for every CNROM, UxROM and AxROM board here.

### Mapper 4: MMC3 (`mapper_004.h`)

Registers come in even/odd pairs within each 8KB range:

| Address | Even | Odd |
|---------|------|-----|
| `$8000-$9FFF` | bank select: bits 0-2 = target R0-R7, bit 6 = PRG layout, bit 7 = CHR layout | bank data → R[target] |
| `$A000-$BFFF` | mirroring: 0 vertical, 1 horizontal | PRG-RAM protect (ignored) |
| `$C000-$DFFF` | IRQ latch | IRQ reload |
| `$E000-$FFFF` | IRQ disable + acknowledge | IRQ enable |

**PRG (8KB banks):**

| Layout (bit 6) | `$8000` | `$A000` | `$C000` | `$E000` |
|----------------|---------|---------|---------|---------|
| 0 | R6 | R7 | second-last | last |
| 1 | second-last | R7 | R6 | last |

**CHR (1KB units):** R0 and R1 are 2KB banks (low bit ignored), and R2-R5 are 1KB banks.

| Layout (bit 7) | `$0000-$0FFF` | `$1000-$1FFF` |
|----------------|---------------|---------------|
| 0 | R0, R1 (2KB each) | R2, R3, R4, R5 (1KB each) |
| 1 | R2, R3, R4, R5 | R0, R1 |

#### The scanline IRQ

The MMC3 can't see scanlines directly. It watches **PPU address line A12**, which is bit 12 of every
address the PPU reads. With the common setup (background tiles at `$0000`, sprites at `$1000`), A12
goes high once per line, when the PPU fetches sprite patterns around dot 260.

```text
ppuAddress(addr, dot):
    rising edge of A12, after it was low for >= A12_FILTER_DOTS (10)  ->  clockCounter()

clockCounter():
    if counter == 0 or reload flag:  counter = latch, clear reload flag
    else:                            counter--
    if counter == 0 and IRQ enabled: irqPending = true      (stays until $E000 is written)
```

The filter is what turns the 8 sprite fetches of one line (A12 high, then low for only about
4 dots, then high again...) into a **single** clock. Games set the latch to "N lines from here".
The IRQ handler then changes scroll or CHR banks partway down the screen. SMB3's status bar
works this way.

This needs the PPU to put realistic addresses on its bus at the right times. The PPU therefore
performs all 8 sprite slot fetches every line, including dummy fetches of tile `$FF` for empty
slots (see [ppu.md](ppu.md#sprite-pattern-fetches-dots-257-320)). It also reports `$2006` writes
and the incremented `v` after `$2007` accesses.

The emulated behaviour is **MMC3B/C**: it fires when the counter is 0 after any clock, even when
reloading a latch of 0. Some MMC3A-era chips behave differently, and two test ROMs check that
behaviour (see [testing.md](testing.md)).

### Mapper 7: AxROM (`mapper_007.h`)

| Write to `$8000-$FFFF` | Effect |
|------------------------|--------|
| bits 0-2 | 32KB PRG bank at `$8000-$FFFF` |
| bit 4 | which 1KB of VRAM all four nametables show (`ONESCREEN_LO` / `ONESCREEN_HI`) |

## Nametable mirroring

The console has only 2KB of nametable RAM but addresses 4KB (four 1KB screens). The cartridge's
wiring, or its mapper, decides which logical screens share physical memory:

```text
Logical screens:   Vertical       Horizontal     One-screen      Four-screen
 +------+------+   +---+---+      +---+---+      +---+---+       +---+---+
 | $2000| $2400|   | A | B |      | A | A |      | A | A |       | A | B |
 +------+------+   +---+---+      +---+---+      +---+---+       +---+---+
 | $2800| $2C00|   | A | B |      | B | B |      | A | A |       | C | D |
 +------+------+   +---+---+      +---+---+      +---+---+       +---+---+
```

`Cartridge::GetMirror()` decides:
1. `FOUR_SCREEN` if the header says so. The board carries 2KB of extra VRAM, and that overrides the mapper.
2. Otherwise the mapper's mode, if it has one (MMC1, MMC3, AxROM).
3. Otherwise the header's horizontal or vertical setting.

The PPU calls it on every nametable access (see [ppu.md](ppu.md#nametable-mirroring)).

## Adding a new mapper

1. Create `src/mapper_0NN.h` with a class that derives from `Mapper`. Use `prgSize()`,
   `chrSize()` and `chrIsRam()` for bounds.
2. Keep the bank registers as members. In `cpuMapWrite` for `$8000-$FFFF`, update them and return
   `true`.
3. Use those registers in `cpuMapRead` and `ppuMapRead` to compute `mapped_addr`. Allow
   `ppuMapWrite` only when `chrIsRam()`.
4. Override `mirror()`, `irqState()`, `cpuClock()` or `ppuAddress()` if the hardware needs them.
5. Add a `case NN:` to the `switch (mapperID)` in `cartridge.cpp`.
6. Add tests to `tests/mappers.cpp`, and test ROMs to `tests/test_roms.sh` if there are any.
