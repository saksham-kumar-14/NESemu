# Cartridge & Mappers

Source: `src/cartridge.h`, `src/cartridge.cpp`, `src/mapper.h`, `src/mapper_000.h`

The cartridge is the only part of the NES that changes from game to game. It plugs into **both**
buses:

- **CPU bus**: PRG-ROM (game code) at `$8000-$FFFF` and PRG-RAM (work/save RAM) at `$6000-$7FFF`.
- **PPU bus**: CHR (tile graphics) at `$0000-$1FFF`. It also decides how the nametables are mirrored.

## iNES file format

```text
offset  size        contents
0       4           "NES" 0x1A          magic number
4       1           PRG-ROM size in 16KB units
5       1           CHR-ROM size in 8KB units (0 = board uses 8KB CHR-RAM)
6       1           Flags 6:  bit 0 mirroring (0 horizontal, 1 vertical)
                              bit 1 battery-backed PRG-RAM
                              bit 2 512-byte trainer present
                              bit 3 four-screen VRAM
                              bits 4-7 mapper number, low nibble
7       1           Flags 7:  bits 4-7 mapper number, high nibble
8       8           (unused here)
16      512         trainer (only if flag 6 bit 2)
...     16KB × n    PRG-ROM
...     8KB × m     CHR-ROM
```

## Loading (`Cartridge::Cartridge`)

1. Open the file and read the 16-byte header. Reject the file if it is too short or the magic is wrong.
2. `prgBanks = header[4]`, `chrBanks = header[5]`.
3. `mapperID = (flag7 & 0xF0) | (flag6 >> 4)`.
4. `mirror = flag6 bit 0 ? Mirror::VERTICAL : Mirror::HORIZONTAL`.
5. Skip 512 bytes if a trainer is present.
6. Read `16KB × prgBanks` into `PRGMemory`.
7. CHR:
   - `chrBanks > 0`: read `8KB × chrBanks` of CHR-ROM into `CHRMemory`.
   - `chrBanks == 0`: the board has **CHR-RAM**. Allocate 8KB of zeros, and the game uploads
     its own tiles through `$2007`.
8. Fail the load if the file ran out of data.
9. Allocate 8KB of `PRGRam`.
10. Create the mapper object for `mapperID`. An unknown mapper fails the load.

`romLoad` is only `true` once all of these steps succeed. The `Bus` ignores a cartridge that didn't load.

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

The `bool` return value matters. The bus asks the cartridge **first**, and only falls back to RAM,
PPU or I/O if the cartridge says "not mine". Later mappers use this to capture writes to
`$8000-$FFFF` as bank-switch commands.

### Mapper interface (`mapper.h`)

```cpp
class Mapper {
    virtual bool cpuMapRead (uint16_t addr, uint32_t& mapped) = 0;
    virtual bool cpuMapWrite(uint16_t addr, uint32_t& mapped, uint8_t data) = 0;
    virtual bool ppuMapRead (uint16_t addr, uint32_t& mapped) = 0;
    virtual bool ppuMapWrite(uint16_t addr, uint32_t& mapped) = 0;
    virtual Mirror mirror() { return Mirror::HARDWARE; }   // override for MMC1 etc.
};
```

The cartridge stores a `std::shared_ptr<Mapper>`, so switching mapper behaviour is just a matter of
creating a different subclass.

### Mapper 0: NROM (`mapper_000.h`)

| Range | Behaviour |
|-------|-----------|
| CPU `$8000-$FFFF` | 32KB: `addr & 0x7FFF`. 16KB: `addr & 0x3FFF` (the bank is mirrored twice) |
| CPU writes `$8000-$FFFF` | Claimed but ignored (ROM) |
| PPU `$0000-$1FFF` | Direct: `addr` |
| PPU writes `$0000-$1FFF` | Allowed only when `chrBanks == 0` (CHR-RAM) |

Games: Super Mario Bros., Donkey Kong, Balloon Fight, Excitebike, Ice Climber.

## Nametable mirroring

The PPU has only 2KB of nametable RAM but addresses 4KB (four 1KB screens). The cartridge's wiring
decides which logical screens share physical memory:

```text
Logical screens:     Vertical (side scrollers)   Horizontal (vertical scrollers)
 +------+------+      +------+------+             +------+------+
 | $2000| $2400|      |  A   |  B   |             |  A   |  A   |
 +------+------+      +------+------+             +------+------+
 | $2800| $2C00|      |  A   |  B   |             |  B   |  B   |
 +------+------+      +------+------+             +------+------+
```

`Cartridge::GetMirror()` returns the mapper's mode if it has one, and otherwise the header's mode.
The PPU calls it on every nametable access (see [ppu.md](ppu.md#nametable-mirroring)).

The `Mirror` enum also has `ONESCREEN_LO` and `ONESCREEN_HI` for mappers like MMC1 and AxROM.
Four-screen VRAM (flag 6 bit 3) is not supported yet.

## Adding a new mapper

1. Create `src/mapper_00N.h` with a class that derives from `Mapper`.
2. Keep the bank registers as members. In `cpuMapWrite` for `$8000-$FFFF`, update them and return
   `true` without writing to ROM.
3. Use those registers in `cpuMapRead` and `ppuMapRead` to compute `mapped_addr`.
4. If the mapper controls mirroring, override `mirror()`.
5. Add a `case N:` to the `switch (mapperID)` in `cartridge.cpp`.
6. Mappers with IRQs (MMC3) will need to set `cpu.irq_line` through the bus.
