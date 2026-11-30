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
| 0-239 | 1-256 | Visible pixels: one pixel per dot (background) |
| 0-239, 261 | 2-257, 321-337 | Background fetch pipeline (see below) |
| 0-239, 261 | 256 / 257 | Increment Y / copy horizontal scroll `t → v` |
| 261 | 280-304 | Copy vertical scroll `t → v` |
| 240 | | Post-render, idle |
| 241 | 1 | Set VBLANK. If `ctrl.generate_nmi`, set `nmi = true` |
| 242-260 | | VBLANK, when the CPU may safely touch VRAM |
| 261 | 1 | Clear VBLANK, sprite-0 hit and overflow (pre-render line) |
| 261 | 339 | On odd frames with rendering on, skip dot 340 (frame is 1 dot shorter) |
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

## Background rendering

All the fetch and scroll logic runs only while rendering is enabled (PPUMASK bit 3 or 4).
Pixels are written to `screen_pixels` on every visible dot either way. With rendering off,
they show the backdrop colour at `$3F00`.

### The 8-dot fetch cycle (`fetchBackground`)

Each tile takes 8 dots, with 2 dots for each memory read:

```text
(cycle-1) % 8   action
      0         load the previous tile into the shifters; read nametable byte at $2000 | (v & $0FFF)
      2         read attribute byte at $23C0 | NN<<10 | (coarseY>>2)<<3 | (coarseX>>2),
                then pick the 2 bits for this tile's 16x16 quadrant
      4         read pattern low  byte: (PPUCTRL bit 4)*$1000 + tile*16 + fineY
      6         read pattern high byte: same address + 8
      7         increment coarse X in v (wrapping into the next horizontal nametable)
```

This runs on dots 2-257 (tiles 3-34 of this line) and 321-337 (the first two tiles of the
**next** line). That's why the pre-render line 261 also fetches: it prepares line 0.

### Shift registers

```text
               bit 15 ...... bit 8 | bit 7 ...... bit 0
pattern_lo:    [ tile being drawn  |  next tile         ]    << 1 each dot
pattern_hi:    [        "          |       "            ]
attrib_lo/hi:  [ palette bit x8    |  palette bit x8    ]    (2-bit palette expanded to 8 bits)
```

`loadBackgroundShifters()` puts the freshly fetched tile into the low byte every 8 dots.
`updateShifters()` shifts everything left by one each dot. The current pixel is always the bit
picked by `0x8000 >> fine_x`. This is how fine X scroll works without any per-pixel arithmetic.

### Scroll updates on `v`

| When | Function | What it does |
|------|----------|--------------|
| Every 8 dots | `incrementScrollX` | `coarse_x++`. At 31, wrap to 0 and flip `nametable_x` |
| Dot 256 | `incrementScrollY` | `fine_y++`. At 7, wrap and carry to `coarse_y`. At row 29, wrap and flip `nametable_y`. At row 31 (attribute area), wrap without flipping |
| Dot 257 | `transferAddressX` | Copy `coarse_x` and `nametable_x` from `t` (back to the left edge) |
| Line 261, dots 280-304 | `transferAddressY` | Copy `fine_y`, `coarse_y` and `nametable_y` from `t` (back to the top) |

So a scroll written through `$2005` during VBLANK takes effect at the next pre-render line, and
mid-frame `$2006` writes (split-screen effects) change `v` directly.

### Pixel output (`renderPixel`)

```text
bg_pixel   = bits from pattern shifters at fine_x       (0-3, 0 = transparent)
bg_palette = bits from attribute shifters at fine_x     (0-3)
hidden if PPUMASK bit 3 is off, or x < 8 and PPUMASK bit 1 is off
colour     = ppuRead(bg_pixel ? $3F00 + bg_palette*4 + bg_pixel : $3F00)
colour    &= greyscale ? $30 : $3F
screen_pixels[y*256 + x] = NES_SYSTEM_PALETTE[colour]
```

Not handled yet: colour emphasis bits, and showing the palette entry `v` points at when
rendering is off (the "background palette hack").

### Debug view

`drawDebugPatterntable(table, palette)` decodes 256 tiles into the separate 128×128
`pattern_pixels` buffer, coloured with one of the game's background palettes.

## Roadmap: sprites

1. **Sprite evaluation** at dot 257: find up to 8 sprites on the next line and copy them to
   secondary OAM. Set the overflow flag.
2. **Sprite fetches** on dots 257-320: pattern rows with horizontal and vertical flip, for both 8×8
   and 8×16 sprites.
3. **Pixel mux**: combine sprite and background pixels using the priority bit. Colour 0 is transparent.
   The sprite palettes are at `$3F10`.
4. **Sprite-0 hit**: an opaque sprite-0 pixel over an opaque background pixel, never at x=255,
   and respecting left-column clipping.
