# PPU (Ricoh 2C02)

Source: `src/ppu.h`, `src/ppu.cpp`

The Picture Processing Unit builds the 256×240 image. It has its own 14-bit address bus,
separate from the CPU's, and the CPU can only reach it through 8 memory-mapped registers.

## PPU memory map

```text
$0000-$0FFF   pattern table 0 (256 tiles)  ┐ cartridge CHR-ROM/RAM
$1000-$1FFF   pattern table 1 (256 tiles)  ┘ (through the mapper)
$2000-$23FF   nametable 0  ┐
$2400-$27FF   nametable 1  │ 2KB internal VRAM, 4 logical screens
$2800-$2BFF   nametable 2  │ folded onto it by mirroring
$2C00-$2FFF   nametable 3  ┘
$3000-$3EFF   mirror of $2000-$2EFF
$3F00-$3F1F   palette RAM (32 bytes)
$3F20-$3FFF   mirrors of palette RAM
```

Handled in `ppuRead()` and `ppuWrite()`.

### Pattern tables

Each tile is 8×8 pixels at 2 bits per pixel, stored as two 8-byte **bitplanes**:

```text
tile N at base + N*16:
  bytes 0-7   low bitplane  (bit 0 of each pixel)
  bytes 8-15  high bitplane (bit 1 of each pixel)
pixel(x,y) = ((hi[y] >> (7-x)) & 1) << 1 | ((lo[y] >> (7-x)) & 1)    // 0..3
```

`drawDebugPatterntable(0|1)` decodes a table into `screen_pixels` using fixed grey shades.

### Nametables and attribute tables

Each 1KB nametable has 960 bytes of tile indices (32×30), followed by a 64-byte **attribute table**.
Each attribute byte picks a palette (0-3) for four 16×16-pixel quadrants.

### Nametable mirroring

`mirrorNametable(addr)` folds the 4 logical screens onto 2 physical 1KB banks, using
`cart->GetMirror()`:

| Mode | Logical screen → bank | Used by |
|------|-----------------------|---------|
| `VERTICAL` | 0,1,0,1 | Horizontal scrollers (SMB) |
| `HORIZONTAL` | 0,0,1,1 | Vertical scrollers (Ice Climber) |
| `ONESCREEN_LO` / `ONESCREEN_HI` | all → 0 / all → 1 | Some MMC1 and AxROM games |

With no cartridge attached (unit tests), vertical mirroring is used.

### Palettes

```text
$3F00         universal background colour
$3F01-$3F03   background palette 0   $3F11-$3F13 sprite palette 0
$3F05-$3F07   background palette 1   $3F15-$3F17 sprite palette 1
$3F09-$3F0B   background palette 2   $3F19-$3F1B sprite palette 2
$3F0D-$3F0F   background palette 3   $3F1D-$3F1F sprite palette 3
```

Each entry is an index (0-63) into `NES_SYSTEM_PALETTE` (ARGB). `$3F10/$3F14/$3F18/$3F1C` are mirrors
of `$3F00/$3F04/$3F08/$3F0C`.

## CPU-facing registers (`$2000-$2007`)

The bus passes `addr & 7` to `PPU::cpuRead` and `PPU::cpuWrite`.

| Addr | Name | R/W | Behaviour |
|------|------|-----|-----------|
| `$2000` | PPUCTRL | W | NMI enable (bit 7), sprite size, pattern table selects, VRAM increment (+1/+32), base nametable → `t`. Turning NMI on during VBLANK raises an NMI immediately |
| `$2001` | PPUMASK | W | Show background and sprites, left-column clipping, greyscale, colour emphasis |
| `$2002` | PPUSTATUS | R | Bit 7 VBLANK, bit 6 sprite-0 hit, bit 5 overflow. **Reading clears VBLANK and resets `w`** |
| `$2003` | OAMADDR | W | OAM address for `$2004` |
| `$2004` | OAMDATA | R/W | Read or write OAM. Writes increment OAMADDR |
| `$2005` | PPUSCROLL | W×2 | 1st write: X scroll → `t.coarse_x`, `x`. 2nd write: Y scroll → `t.coarse_y`, `t.fine_y` |
| `$2006` | PPUADDR | W×2 | 1st write: high 6 bits of `t`. 2nd write: low 8 bits of `t`, then `v = t` |
| `$2007` | PPUDATA | R/W | Access VRAM at `v`, then `v += 1 or 32` |

### The loopy registers

The PPU's scroll state lives in four internal registers. They're called the "loopy" registers
after the person who documented them.

```text
v, t (15 bits):  yyy NN YYYYY XXXXX
                 |   |  |     '---- coarse X (tile column 0-31)
                 |   |  '---------- coarse Y (tile row 0-29)
                 |   '------------- nametable select (bit 10 = X, bit 11 = Y)
                 '----------------- fine Y (pixel row in tile 0-7)
x (3 bits):      fine X (pixel column in tile 0-7)
w (1 bit):       first/second write toggle, SHARED by $2005 and $2006
```

- `v` (`vram_addr`) is the current address. `$2007` uses it, and the renderer walks it.
- `t` (`tram_addr`) is the "top-left of the next frame". `$2000`, `$2005` and `$2006` write into it.
- `w` (`address_latch`) is reset by reading `$2002`.

Because `$2005` and `$2006` share `w`, a game that writes `$2005` once and then `$2006` gets the
second-write behaviour. `tests/system.cpp` covers this.

### PPUDATA read buffer

Reads from `$0000-$3EFF` are **delayed by one read**. `$2007` returns the internal buffer, then refills
the buffer from `v`. Palette reads (`$3F00+`) return immediately, and the buffer is filled with the
nametable byte underneath (`addr - $1000`).

```text
set v = $2400
read $2007 -> stale value (buffer now = VRAM[$2400]), v = $2401
read $2007 -> VRAM[$2400]
```

## Frame timing (`PPU::Clock`)

One call is one dot. There are 341 dots per scanline and 262 scanlines per frame.

| Scanline | Dot | Event |
|----------|-----|-------|
| 0-239 | 1-256 | Visible pixels (**rendering not implemented yet**) |
| 240 | | Post-render, idle |
| 241 | 1 | Set VBLANK. If `ctrl.generate_nmi`, set `nmi = true` |
| 242-260 | | VBLANK, when the CPU may safely touch VRAM |
| 261 | 1 | Clear VBLANK, sprite-0 hit and overflow (pre-render line) |
| 261→0 | | Wrap and set `frame_complete = true` |

The PPU raises an NMI by setting its `nmi` flag. `Bus::Clock()` moves that to `cpu.nmi_pending`.

## OAM (sprite memory)

256 bytes = 64 sprites × 4 bytes:

```text
byte 0  Y position (top - 1)
byte 1  tile index
byte 2  attributes: palette (0-1), priority (5), flip H (6), flip V (7)
byte 3  X position
```

It is filled with `$2003/$2004` or, much more often, with OAM DMA through `$4014` (see [bus.md](bus.md#oam-dma-4014)).

## Roadmap: rendering

The registers and timing are in place. Drawing the picture needs:

1. **Background fetch pipeline** (dots 1-256 and 321-336 of the visible and pre-render lines). Every 8 dots, fetch
   the nametable byte at `$2000 | (v & $0FFF)`, then the attribute byte, then the pattern low and high bytes.
2. **Shift registers**: 16-bit pattern and attribute shifters. Each dot, pick the pixel bit selected by `fine_x`.
3. **Scroll updates on `v`**: increment coarse X every 8 dots, increment Y at dot 256, copy the horizontal bits
   `t → v` at dot 257, and copy the vertical bits `t → v` on dots 280-304 of the pre-render line.
4. **Sprites**: evaluate up to 8 sprites per line into secondary OAM at dot 257, fetch their
   patterns, then handle priority, the sprite-0 hit and the overflow flag.
5. **Pixel output**: resolve the background/sprite colour and write
   `NES_SYSTEM_PALETTE[ppuRead($3F00 + palette*4 + pixel)]` into `screen_pixels`.
6. **Odd-frame skip**: with rendering on, the pre-render line is one dot shorter on odd frames.
