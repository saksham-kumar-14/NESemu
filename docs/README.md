# NESemu Documentation

How the emulator works, from loading a `.nes` file to putting pixels on screen.

| Page | What it covers |
|------|----------------|
| [Architecture](#architecture) (this page) | The components, how they connect, and what happens during one frame |
| [cartridge.md](cartridge.md) | iNES parsing, PRG/CHR memory, CHR-RAM, PRG-RAM, mappers, mirroring |
| [cpu.md](cpu.md) | The 6502 core: registers, flags, addressing modes, cycles, interrupts |
| [bus.md](bus.md) | CPU memory map, master clock, OAM DMA, controllers |
| [ppu.md](ppu.md) | PPU registers, the loopy `v/t/x/w` registers, VRAM map, mirroring, frame timing |
| [testing.md](testing.md) | Test suite, nestest validation, how to build and run |
| [overview.md](overview.md) | Original learning notes (cartridge/CPU walkthrough) |

---

## Architecture

The NES is a handful of chips sharing two buses. The emulator follows the hardware closely:
each chip is a class, and the `Bus` wires them together and owns the clock.

```text
                         +-----------------------------+
                         |            Bus              |  owns CPU, PPU, RAM, controllers
                         |  Clock(): master tick       |  runs the master clock
                         +--+--------+---------+-------+
           CPU bus          |        |         |
  (16-bit address space)    |        |         |
          +-----------------+   +----+----+  +-+-----------------+
          |                     |         |  |                   |
   +------v------+       +------v---+  +--v--v-------+    +------v-------+
   |   CPU6502   |       | 2KB RAM  |  |    PPU      |    |  Controllers |
   |  (src/cpu)  |       | $0000-   |  | regs $2000- |    |  $4016/$4017 |
   +-------------+       |  $1FFF   |  |   $3FFF     |    +--------------+
                         +----------+  +------+------+
                                              |  PPU bus (14-bit, separate)
                                              |
                         +--------------------v-----------------------+
                         |                Cartridge                   |
                         |  PRG-ROM $8000-$FFFF   CHR $0000-$1FFF (PPU)|
                         |  PRG-RAM $6000-$7FFF   mirroring mode       |
                         |            Mapper (bank switching)          |
                         +--------------------------------------------+
```

There are **two separate address spaces**:

- **CPU bus** (`$0000-$FFFF`): what the 6502 sees. RAM, PPU registers, controllers, cartridge PRG.
- **PPU bus** (`$0000-$3FFF`): what the PPU sees. Pattern tables (cartridge CHR), nametables, palettes.

The CPU can't touch PPU memory directly. It goes through the PPU's registers at `$2006`
(set address) and `$2007` (read or write data).

### Source files

| File | Class | Role |
|------|-------|------|
| `src/bus.h/.cpp` | `Bus` | Address decoding, master clock, OAM DMA, controller ports, NMI handoff |
| `src/cpu.h/.cpp` | `CPU6502` | All 151 official opcodes, cycle counts, NMI/IRQ |
| `src/ppu.h/.cpp` | `PPU` | Registers, VRAM, palettes, OAM, scanline/dot timing, VBLANK NMI |
| `src/cartridge.h/.cpp` | `Cartridge` | Parses iNES files, owns PRG/CHR/PRG-RAM, asks the mapper to translate addresses |
| `src/mapper.h` | `Mapper` | Abstract mapper interface plus the `Mirror` enum |
| `src/mapper_000.h` | `Mapper_000` | NROM (mapper 0), with no bank switching |
| `src/render.cpp` | `main()` | SDL2 frontend: window, keyboard, frame loop |

### Ownership and wiring

```cpp
Cartridge cart("game.nes");    // load ROM, choose mapper
Bus bus;                       // constructs CPU + PPU, gives CPU a pointer back to the bus
bus.ConnectCartridge(&cart);   // plugs cart into both the CPU bus and the PPU bus
bus.Reset();                   // PPU reset, CPU reads reset vector at $FFFC
```

- `CPU6502` holds a `Bus*` and does all memory access through `bus->cpuRead/cpuWrite`.
- `PPU` holds a `Cartridge*` for pattern table reads and the mirroring mode.
- The PPU has **no pointer to the CPU**. When it wants an NMI it sets `ppu.nmi`, and the bus
  forwards that to the CPU (see [Interrupts](#interrupts)).

---

## One master clock tick

`Bus::Clock()` is the core of the emulator. One call is one PPU dot (about 5.37 MHz on NTSC).

```text
Bus::Clock()
 |-- ppu.Clock()                      every tick           (PPU = 3x CPU speed)
 |-- if system_clock % 3 == 0:        every 3rd tick
 |     |-- if OAM DMA active: do one DMA get/put cycle  (CPU halted)
 |     '-- else:              cpu.Clock()
 |-- if ppu.nmi: cpu.nmi_pending = true, ppu.nmi = false
 '-- system_clock++
```

### Inside `cpu.Clock()`

The CPU runs **instruction-stepped with cycle bookkeeping**. When `cycles` reaches 0, it runs
the whole next instruction at once and loads `cycles` with its cost. Each later call just
counts down. The CPU's timing is correct on average, and the counts match `nestest.log` exactly.

```text
cpu.Clock()
 |-- if cycles == 0:                  (instruction boundary)
 |     |-- nmi_pending?        -> push PC,P; jump via $FFFA; cycles = 8
 |     |-- irq_line && !I?     -> push PC,P; jump via $FFFE; cycles = 7
 |     '-- else                -> fetch opcode, Execute(), cycles = cost
 '-- cycles--
```

---

## Life of a frame

An NTSC frame is **262 scanlines × 341 dots = 89,342 PPU ticks**, which is about **29,781 CPU cycles**.

```text
scanline   0 ─┐
   ...        │ visible scanlines: the PPU would draw pixels here (not implemented yet)
scanline 239 ─┘
scanline 240    post-render: idle
scanline 241    dot 1: VBLANK flag set; if PPUCTRL bit 7 is on, raise NMI
   ...          VBLANK: CPU's NMI handler safely updates VRAM, OAM (via DMA), scroll
scanline 260
scanline 261    pre-render: dot 1 clears VBLANK, sprite-0 hit, sprite overflow
                → wrap to scanline 0, frame_complete = true
```

The frontend (`src/render.cpp`) drives this:

```cpp
while (running) {
    poll SDL events;
    bus.controller[0] = ReadKeyboard();
    while (!bus.ppu.frame_complete) bus.Clock();   // emulate one frame
    bus.ppu.frame_complete = false;
    upload bus.ppu.screen_pixels to an SDL texture and present
}
```

A typical game frame from the CPU's point of view:

1. The game's main loop runs game logic during the visible scanlines.
2. At scanline 241 the PPU sets VBLANK and raises NMI.
3. The CPU finishes its current instruction, then jumps to the NMI handler.
4. The NMI handler writes `$4014` (OAM DMA, which copies sprite data from RAM into the PPU),
   updates nametables through `$2006/$2007`, sets scroll through `$2005`, and reads
   controllers through `$4016`.
5. It returns with `RTI`, and the next frame begins.

---

## Interrupts

| Source | Line | How it reaches the CPU |
|--------|------|------------------------|
| PPU VBLANK | NMI (edge) | `PPU` sets `nmi`. `Bus::Clock()` moves it to `cpu.nmi_pending` |
| PPUCTRL bit 7 set during VBLANK | NMI (edge) | Same path, raised by the `$2000` write |
| Mappers or APU (future) | IRQ (level) | Set or clear `cpu.irq_line`. The CPU takes it while the `I` flag is clear |

Interrupts are only serviced **between instructions**. Hardware interrupts push the status byte with
`B = 0` and `U = 1`. `BRK` and `PHP` push `B = 1`.

---

## What's implemented vs. not yet

| Area | Status |
|------|--------|
| iNES loading, trainer skip, mapper 0, CHR-RAM, PRG-RAM | Done |
| 6502 official opcodes, cycle-exact counts | Done (nestest registers and CYC verified) |
| Unofficial opcodes | Not yet |
| CPU memory map, PPU register routing, OAM DMA, controllers | Done |
| PPU registers, loopy `v/t/x/w`, VRAM/palette/OAM, mirroring, VBLANK/NMI timing | Done |
| Background rendering (tile fetch, shifters, scroll increments) | **Next step** |
| Sprite rendering, sprite-0 hit, overflow | Not yet |
| APU (sound) | Not yet: `$4000-$4017` writes are ignored |
| Mappers 1/2/3/4 | Not yet |

Until background rendering lands, the frontend shows the pattern table (`TAB` switches between
the left and right table) while the full system runs underneath.
