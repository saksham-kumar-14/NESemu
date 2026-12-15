# NESemu Documentation

How the emulator works, from loading a `.nes` file to putting pixels on screen.

| Page | What it covers |
|------|----------------|
| [Architecture](#architecture) (this page) | The components, how they connect, and what happens during one frame |
| [cartridge.md](cartridge.md) | iNES parsing, PRG/CHR memory, CHR-RAM, PRG-RAM, mappers, mirroring |
| [cpu.md](cpu.md) | The 6502 core: registers, flags, addressing modes, cycles, interrupts |
| [bus.md](bus.md) | CPU memory map, master clock, OAM DMA, controllers |
| [ppu.md](ppu.md) | PPU registers, the loopy `v/t/x/w` registers, VRAM map, mirroring, frame timing |
| [testing.md](testing.md) | Test suite, nestest validation, accuracy test ROMs, how to build and run |
| [overview.md](overview.md) | Original learning notes (cartridge/CPU walkthrough) |
| [../web/README.md](../web/README.md) | The browser version: WebAssembly build, JavaScript frontend, deploying to GitHub Pages |

Per-phase change logs live at the repo root: [`../phase3.md`](../phase3.md), [`../phase4.md`](../phase4.md).

---

## Architecture

The NES is a handful of chips sharing two buses. The emulator follows the hardware closely:
each chip is a class, and the `Bus` wires them together and owns the clock.

```text
                         +-----------------------------+
                         |            Bus              |  owns CPU, PPU, RAM, controllers
                         |  tick(): one CPU cycle      |  3 PPU dots + NMI sampling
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
| `src/bus.h/.cpp` | `Bus` | Address decoding, per-cycle `tick()`, OAM DMA, controller ports, open bus, NMI sampling |
| `src/cpu.h/.cpp` | `CPU6502` | All 256 opcodes (official + unofficial) with cycle-exact bus accesses, NMI/IRQ |
| `src/ppu.h/.cpp` | `PPU` | Registers, open bus, VRAM, palettes, OAM, rendering, scanline/dot timing, VBLANK/NMI output |
| `src/cartridge.h/.cpp` | `Cartridge` | Parses iNES files, owns PRG/CHR/PRG-RAM, asks the mapper to translate addresses |
| `src/mapper.h` | `Mapper` | Abstract mapper interface (+ IRQ, CPU-clock and PPU-address hooks) and the `Mirror` enum |
| `src/mapper_000.h` | `Mapper_000` | NROM (mapper 0), with no bank switching |
| `src/mapper_001.h` | `Mapper_001` | MMC1 (mapper 1): serial registers, PRG/CHR modes, mirroring |
| `src/mapper_002.h` | `Mapper_002` | UxROM (mapper 2): switchable 16KB PRG bank |
| `src/mapper_003.h` | `Mapper_003` | CNROM (mapper 3): switchable 8KB CHR bank |
| `src/mapper_004.h` | `Mapper_004` | MMC3 (mapper 4): 8KB/1KB banking, A12 scanline IRQ |
| `src/mapper_007.h` | `Mapper_007` | AxROM (mapper 7): 32KB PRG bank, single-screen mirroring |
| `src/render.cpp` | `main()` | SDL2 frontend: window, keyboard, frame loop |
| `tools/testrom.cpp` | `main()` | Headless runner for accuracy test ROMs (`nes_testrom`) |
| `web/nes_web.cpp` | C API | WebAssembly entry points for the browser frontend in `web/public/` |

### Ownership and wiring

```cpp
Cartridge cart("game.nes");    // load ROM, choose mapper
Bus bus;                       // constructs CPU + PPU, gives CPU a pointer back to the bus
bus.ConnectCartridge(&cart);   // plugs cart into both the CPU bus and the PPU bus
bus.Reset();                   // PPU reset, CPU reads reset vector at $FFFC
```

- `CPU6502` holds a `Bus*`. Every memory access goes through its own `read()`/`write()`, which
  first call `bus->tick()` to advance the rest of the console by one CPU cycle.
- `PPU` holds a `Cartridge*` for pattern table reads and the mirroring mode.
- The PPU has **no pointer to the CPU**. It exposes its NMI output as a level (`nmiOutput()`), and
  the bus samples it once per CPU cycle (see [Interrupts](#interrupts)).

---

## How time moves: the CPU drives the clock

The **CPU drives time**. On real hardware, the 6502 reads or writes the bus on every single
cycle. The emulator copies that: every `read()` or `write()` the CPU makes first advances the rest of the
console by one CPU cycle. So when an instruction reads `$2002` on its 4th cycle, the PPU is
exactly 4 × 3 dots further along. Timing-sensitive test ROMs depend on this.

```text
bus.Step()                         run one instruction (or interrupt, or OAM DMA)
 '-- cpu.Step()
      |-- jammed?          -> tick once (a KIL opcode stopped the CPU)
      |-- NMI polled?      -> 7-cycle NMI sequence (2 dummy reads, 3 pushes, vector)
      |-- IRQ polled?      -> 7-cycle IRQ sequence
      |-- else             -> opcode = read(PC++); Execute(opcode)
      '-- DMA requested?   -> 513/514 cycles of OAM DMA

cpu.read(addr) / cpu.write(addr, data)       every access = one cycle
 |-- Tick() -> bus.tick()
 |              |-- ppu.Clock()                 dot 1
 |              |-- sample ppu.nmiOutput()      rising edge -> cpu.nmi_pending
 |              |-- cpu.PollInterrupts()        remember NMI / IRQ state for this instruction
 |              |-- ppu.Clock(); ppu.Clock()    dots 2 and 3
 |              '-- cpu_cycles++
 '-- bus.cpuRead / bus.cpuWrite
```

Every instruction makes exactly as many bus accesses as it takes cycles, including the
hardware's **dummy reads and writes** (for example, `STA $2000,X` always reads before writing, and
`INC abs` writes the old value back before writing the new one). The cycle count therefore
comes from the accesses themselves, and it matches all 8991 lines of `nestest.log`.

`cpu.Clock()` still exists for code that wants one call per cycle. Its first call runs a whole `Step()`,
and the following calls count that instruction's cycles down.

---

## Life of a frame

An NTSC frame is **262 scanlines × 341 dots = 89,342 PPU ticks**, which is about **29,781 CPU cycles**.

```text
scanline   0 ─┐
   ...        │ visible scanlines: fetch tiles, draw one pixel per dot (bg + sprites),
scanline 239 ─┘              dots 65-256 find the sprites for the next line
scanline 240    post-render: idle
scanline 241    dot 1: VBLANK flag set; NMI output goes high if PPUCTRL bit 7 is on
   ...          VBLANK: CPU's NMI handler safely updates VRAM, OAM (via DMA), scroll
scanline 260
scanline 261    pre-render: dot 1 clears VBLANK, sprite-0 hit, sprite overflow
                (odd frames with rendering on skip dot 340)
                → wrap to scanline 0, frame_complete = true
```

The frontend (`src/render.cpp`) drives this:

```cpp
while (running) {
    poll SDL events;
    bus.controller[0] = ReadKeyboard();
    while (!bus.ppu.frame_complete) bus.Step();    // emulate one frame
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
| PPU | NMI (edge) | `ppu.nmiOutput()` = VBLANK flag AND PPUCTRL bit 7. `Bus::tick()` samples it one dot into every CPU cycle, and a rising edge sets `cpu.nmi_pending` |
| Mapper (MMC3 scanline counter) | IRQ (level) | `Bus::tick()` copies `cart->irqState()` into `cpu.irq_line` every cycle. The CPU takes it while the `I` flag is clear. The game acknowledges it by writing the mapper |
| APU (Phase 5) | IRQ (level) | will be OR-ed into the same line |

Because NMI is a sampled **level**, the hardware's races come out naturally. Turning NMI off,
or reading `$2002` (which clears VBLANK), within a couple of dots of VBLANK starting means the
edge is never seen, so there is no NMI.

The CPU decides whether to take an interrupt from what it had latched **before an instruction's
last cycle** (`PollInterrupts()` runs in every tick, so the last tick's sample wins). That's why:
- an NMI that arrives during the last cycle waits for one more instruction
- `CLI`, `SEI` and `PLP` change `I` after the poll, so their effect on IRQs is one instruction late
- the interrupt sequence itself doesn't poll, so a handler's first instruction always runs
- an NMI that arrives during `BRK` or IRQ, up to the status push, *hijacks* it (it uses the NMI vector)

Hardware interrupts push the status byte with `B = 0` and `U = 1`. `BRK` and `PHP` push `B = 1`.

---

## What's implemented vs. not yet

| Area | Status |
|------|--------|
| iNES + NES 2.0 loading, trainer skip, CHR-RAM, PRG-RAM, battery saves, four-screen VRAM | Done |
| 6502: all 256 opcodes, cycle-exact bus accesses incl. dummy reads/writes | Done (all 8991 nestest lines) |
| CPU memory map, PPU register routing, OAM DMA, controllers, CPU open bus | Done |
| PPU registers, PPU open bus (decay), loopy `v/t/x/w`, VRAM/palette/OAM, mirroring | Done |
| VBLANK/NMI timing including suppression races, odd-frame skip | Done (all 10 `ppu_vbl_nmi` tests) |
| Background rendering (tile fetch, shifters, scrolling, attributes, clipping, odd-frame skip) | Done |
| Sprite rendering (8×8/8×16, flips, priority), sprite-0 hit, overflow (timed, with hardware bug) | Done |
| Accuracy test ROMs | 57 run in CI, all pass. The known failures need the APU or are MMC3A-only ([testing.md](testing.md#accuracy-test-roms)) |
| Mappers 0, 1, 2, 3, 4, 7 (NROM, MMC1, UxROM, CNROM, MMC3, AxROM) | Done. Donkey Kong and **SMB3** are playable |
| APU (sound) (Phase 5) | **Next step** |

The frontend shows the game screen. `TAB` cycles to the pattern-table debug views, and `P` changes
the palette used for them.s
