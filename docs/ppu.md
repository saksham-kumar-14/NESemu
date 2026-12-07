# PPU (Ricoh 2C02)

Source: `src/ppu.h`, `src/ppu.cpp`

The Picture Processing Unit builds the 256×240 image. It has its own 14-bit address bus,
separate from the CPU's, and the CPU can only reach it through 8 memory-mapped registers.

## PPU memory map

```text
$0000-$0FFF   pattern table 0 (256 tiles)  ┐ cartridge CHR-ROM/RAM
$1000-$1FFF   pattern table 1 (256 tiles)  ┘ (through the mapper)
$2000-$23FF   nametable 0  ┐
$2400-$27FF   nametable 1  │ 2KB internal VRAM, 4 logical screens folded
$2800-$2BFF   nametable 2  │ onto it by mirroring (4KB on four-screen carts)
$2C00-$2FFF   nametable 3  ┘
$3000-$3EFF   mirror of $2000-$2EFF
$3F00-$3F1F   palette RAM (32 bytes)
$3F20-$3FFF   mirrors of palette RAM
```

`ppuRead()` and `ppuWrite()` decode this map. Real accesses go through `busRead()` and `busWrite()`,
which also report the address to the cartridge (`addressOnBus()`, see
[Mapper visibility](#mapper-visibility-of-the-ppu-bus)). Debug tools use `peek()`, which doesn't report it.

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
| `ONESCREEN_LO` / `ONESCREEN_HI` | all → 0 / all → 1 | MMC1 and AxROM games |
| `FOUR_SCREEN` | 0,1,2,3 | Boards with 2KB of extra VRAM (Gauntlet, Rad Racer II) |

`nametable` is a 4KB array. Only the first 2KB exists on the console, and banks 2 and 3 stand
in for the cartridge's extra VRAM in four-screen mode. With no cartridge attached (unit tests),
vertical mirroring is used.

### Mapper visibility of the PPU bus

Some mappers react to what the PPU reads. The MMC3 counts scanlines by watching address line
A12. So every **real** PPU bus access calls `cart->ppuAddress(addr, dot_count)`:

| Access | Address reported |
|--------|------------------|
| Background fetches (nametable, attribute, pattern low/high) | the fetch address |
| Sprite slot fetches (2 garbage nametable reads, pattern low/high) × 8 slots | the fetch address |
| Garbage nametable fetches at dots 338 and 340 | `$2000 | v` |
| `$2006` second write | the new `v` (outside rendering, `v` drives the bus) |
| `$2007` read/write | the access address, then the **incremented** `v` |

`dot_count` is a running count of PPU dots, so the mapper can measure how long A12 stayed low.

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
| `$2000` | PPUCTRL | W | NMI enable (bit 7), sprite size, pattern table selects, VRAM increment (+1/+32), base nametable → `t`. Turning NMI on during VBLANK raises the NMI output immediately |
| `$2001` | PPUMASK | W | Show background and sprites, left-column clipping, greyscale, colour emphasis |
| `$2002` | PPUSTATUS | R | Bit 7 VBLANK, bit 6 sprite-0 hit, bit 5 overflow, bits 0-4 open bus. **Reading clears VBLANK and resets `w`**. A read on the dot just before VBLANK suppresses it for that frame |
| `$2003` | OAMADDR | W | OAM address for `$2004` |
| `$2004` | OAMDATA | R/W | Read or write OAM. Writes increment OAMADDR. Bits 2-4 of attribute bytes read as 0 |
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

### PPU open bus (decay register)

The PPU has its own data bus to the CPU, separate from the CPU's open bus. It keeps the last value
written to, or read from, any PPU register in `io_latch`:

- **Writes** to any register `$2000-$2007` put the written value in the latch (all 8 bits refreshed).
- **Reads** return the bits the PPU actually drives. The other bits come from the latch:

| Read | PPU drives | From the latch |
|------|------------|----------------|
| `$2000 $2001 $2003 $2005 $2006` (write-only) | nothing | all 8 bits |
| `$2002` | bits 7-5 | bits 4-0 |
| `$2004` | all | — |
| `$2007` (VRAM) | all | — |
| `$2007` (palette) | bits 5-0 | bits 7-6 |

- Driven bits refresh the latch. A bit that isn't refreshed for about 600 ms
  (`IO_DECAY_FRAMES` = 36 frames) **decays to 0**, just like the capacitance on the real bus.

The `ppu_open_bus` test ROM checks all of this. Palette reads also apply greyscale (`& $30`).

## Frame timing (`PPU::Clock`)

One call is one dot. There are 341 dots per scanline and 262 scanlines per frame.

| Scanline | Dot | Event |
|----------|-----|-------|
| 0-239 | 1-256 | Visible pixels: one pixel per dot (background + sprites) |
| 0-239 | 65-256 | Evaluate sprites for the next line (sprite overflow is set on its exact dot) |
| 0-239, 261 | 257 | Swap in the evaluated sprites (none on the pre-render line) |
| 0-239, 261 | 257-320 | 8 sprite slots × 8 dots of fetches (empty slots fetch tile `$FF`) |
| 0-239, 261 | 2-257, 321-337 | Background fetch pipeline (see below) |
| 0-239, 261 | 256 / 257 | Increment Y / copy horizontal scroll `t → v` |
| 261 | 280-304 | Copy vertical scroll `t → v` |
| 240 | | Post-render, idle |
| 241 | 1 | Set VBLANK (unless `$2002` was read on the dot before) |
| 242-260 | | VBLANK, when the CPU may safely touch VRAM |
| 261 | 1 | Clear VBLANK, sprite-0 hit and overflow (pre-render line) |
| 261 | 338 | Latch "rendering on" for the odd-frame skip |
| 261 | 339 | On odd frames, if latched: skip dot 340 (frame is 1 dot shorter) |
| 261→0 | | Wrap and set `frame_complete = true` |

### NMI output

`nmiOutput()` = `VBLANK flag && PPUCTRL bit 7`. It is a **level**, like the real /NMI pin.
The bus samples it once per CPU cycle and the CPU latches a rising edge (see
[bus.md](bus.md#cpu-cycles-tick)). As a result, these hardware behaviours come out naturally:

| What the game does | Result |
|--------------------|--------|
| Enables NMI while VBLANK is already set | NMI right away (the level rises) |
| Toggles NMI off and on during VBLANK | another NMI each time |
| Disables NMI 1-2 dots after VBLANK starts | no NMI (the edge wasn't sampled yet) |
| Reads `$2002` 1-2 dots after VBLANK starts | reads VBLANK = 1, but no NMI (the flag is cleared before the sample) |
| Reads `$2002` 1 dot before VBLANK starts | reads 0, and the flag and the NMI are skipped for this frame |

`ppu.nmi` is also set on every rising edge. Only tests use it, to find the start of VBLANK.

The exact dots (sample one dot into each CPU cycle, odd-frame latch at dot 338) were set by
running the `ppu_vbl_nmi` test ROMs. All 10 pass.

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

## Sprite rendering

Sprites are handled one scanline ahead: on line N the PPU works out which sprites will be on line N+1.

### Evaluation (`evaluateSprites`, dots 65-256)

Hardware scans OAM during dots 65-256 of line N, picking the sprites for line N+1.
`evaluateSprites()` runs the whole scan at dot 65 into `next_sprites`, but it tracks the dot each
step would happen on. The result is swapped into `sprite_scanline` at dot 257.

```text
height = PPUCTRL bit 5 ? 16 : 8,   dot = 65
for n in 0..63 while found < 8:
    row = scanline - OAM[n].y               // Y byte is top - 1, so this is the row on line N+1
    if 0 <= row < height: copy to next_sprites[found++] (OAM order kept);  dot += 8
    else:                                                                  dot += 2
if found == 8:                              // look for a 9th sprite -- with the hardware bug
    m = 0
    for remaining n while dot <= 256:
        if OAM[n*4 + m] is "in range": overflow_dot = dot; stop
        m = (m + 1) & 3                     // BUG: also steps to the next byte of the next sprite
        dot += 2
```

The overflow flag is set when `cycle == overflow_dot`, so `$2002` polling sees it on the right dot.

**The overflow bug:** after finding 8 sprites, the real PPU increments the byte index `m` along with the
sprite index `n` on every miss. It ends up comparing tile numbers, attributes and X positions as if
they were Y coordinates. That produces both false positives and missed overflows, and the emulator
reproduces both. All 5 `sprite_overflow_tests` pass.

The pre-render line finds no sprites, so nothing is ever drawn on scanline 0, just like on hardware.
OAMADDR is forced to 0 on dots 257-320 of rendering lines.

### Sprite pattern fetches (dots 257-320)

Like hardware, the PPU spends 8 dots on each of the 8 sprite slots, **even empty ones**
(`fetchSprite(dot)`):

```text
slot = (dot - 257) / 8
phase 0, 2   garbage nametable reads ($2000 | v)          A12 = 0
phase 4      pattern low byte  -> sprite_pattern_lo[slot]  A12 = sprite table
phase 6      pattern high byte -> sprite_pattern_hi[slot]
empty slot:  tile $FF (8x8: from PPUCTRL bit 3; 8x16: $1FF0)
```

The empty-slot fetches aren't drawn, but they are what makes A12 toggle every line. Without them,
a line with no sprites wouldn't clock the MMC3 scanline counter. The pre-render line also does
the 8 fetches, which is why MMC3 counts 241 lines per frame.

Which pattern row each sprite fetches (`spritePatternAddress`):

| Size | Pattern table | Tile | Row |
|------|---------------|------|-----|
| 8×8 | PPUCTRL bit 3 | `tile` | `row`, or `7 - row` if flipped vertically |
| 8×16 | `tile & 1` | `(tile & $FE)` for the top half, `+1` for the bottom | `row` (0-15), or `15 - row` if flipped vertically, so the halves swap too |

Horizontal flip reverses the bits of both bytes (`flipByte`). After that, bit 7 is always the
leftmost pixel.

### Pixel priority (`renderPixel`)

```text
sprite pixel:  first sprite (in OAM order) where 0 <= x - sprite.x < 8 AND its pixel != 0
               hidden if PPUMASK bit 4 is off, or x < 8 and PPUMASK bit 2 is off

bg == 0 && fg == 0  -> backdrop ($3F00)
bg == 0             -> sprite      ($3F10 + palette*4 + pixel)
fg == 0             -> background
both opaque         -> attribute bit 5 ? background : sprite
```

Priority between sprites is decided before the background is considered. So a "behind" sprite
with a lower OAM index still hides a "front" sprite under it. This is the real hardware quirk
some games use for masking.

### Sprite-0 hit

PPUSTATUS bit 6 is set the first time **OAM sprite 0** draws an opaque pixel on top of an opaque
background pixel, while background and sprite rendering are both on. Exceptions:

- never at x = 255
- not in x = 0-7 if either left-column clip bit is set
- the sprite's priority bit doesn't matter

The flag stays set until dot 1 of the pre-render line. Games like Super Mario Bros. poll it to
find the bottom of the status bar, and then change the scroll mid-frame.

### Limitations

- Sprite pixels are worked out by comparing X directly, not with per-sprite down-counters and
  shifters. The result is the same, but it doesn't reproduce mid-scanline OAM or CHR changes.
- Evaluation is computed in one go at dot 65, so OAM writes during dots 65-256 (which are
  glitchy on hardware anyway) aren't reflected.
- `$2004` reads during rendering return OAM, not the secondary-OAM values hardware exposes.
