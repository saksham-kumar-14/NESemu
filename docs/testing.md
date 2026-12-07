# Building, Running & Testing

## Build

The project uses CMake, with SDL2 for the frontend. The Nix flake provides every dependency:

```sh
nix develop          # enter the dev shell (cmake, clang, SDL2, pkg-config)
./build.sh           # mkdir build && cmake .. && make
```

If you see `CMAKE_CXX_COMPILER ... is not a full path to an existing compiler`, the `build/`
cache was created in an older Nix shell. Delete `build/` and run the build again.

The default build type is **RelWithDebInfo** (`-O2 -g`), so the emulator runs several times
faster than real time. Test targets are built with `-UNDEBUG`, so their `assert()`s stay active
even in optimised builds. Pass `-DCMAKE_BUILD_TYPE=Debug` for an unoptimised build.

Build targets:

| Target | What |
|--------|------|
| `nes_core` | Static library with the cartridge, bus, CPU and PPU (no SDL) |
| `nes_emulator` | SDL2 frontend (`src/render.cpp`) |
| `test_*` | Unit and integration tests. Each one **runs automatically after it builds** (POST_BUILD) |
| `run_nestest` | CPU golden-log check, also run automatically after building |
| `nes_testrom` | Headless runner for accuracy test ROMs (`tools/testrom.cpp`) |

## Run

```sh
./build/nes_emulator path/to/game.nes     # defaults to nestest.nes
```

Keys: arrows = D-pad, `X` = A, `Z` = B, `Enter` = Start, `Right Shift` = Select,
`R` = reset button, `Tab` = cycle game / pattern table 0 / pattern table 1, `P` = change the pattern
table palette, `Esc` = quit.

Backgrounds and sprites render. Mappers 0, 1, 2, 3, 4 and 7 load, so `DonkeyKong.nes` and
`mario3.nes` (SMB3) are playable. There's no sound yet. For battery-backed games, the save is
written to `<rom>.sav` when you quit.

## Tests

Run them all with `cd build && ctest --output-on-failure`. CI (`.github/workflows/ci.yml`) does the
same on every push and PR to `main`.

| Test | File | Covers |
|------|------|--------|
| `test_cartridge` | `tests/cartridge.cpp` | Header parsing, PRG reads, ROM is write-protected, out-of-range reads |
| `test_mapper_000` | `tests/mapper_000.cpp` | 16KB and 32KB PRG mapping, debug string, `LDA #imm` |
| `test_ram_mirroring` | `tests/ram_mirroring.cpp` | `$0000-$07FF` mirrored to `$1FFF` |
| `test_bus_integration` | `tests/bus_integration.cpp` | CPU running a program from RAM |
| `test_cpu` | `tests/cpu.cpp` | Basic program, NMI and IRQ entry/exit with `RTI` (7 cycles each) |
| `test_ppu_pallete` | `tests/pallete.cpp` | Palette write/read through `$2006/$2007` |
| `test_ppu` | `tests/ppu.cpp` | VBLANK set at 241,1, cleared on `$2002` read, PPUCTRL NMI during VBLANK |
| `test_system` | `tests/system.cpp` | Everything wired together: PPU register mirrors through the bus, horizontal and vertical mirroring, CHR-RAM, PRG-RAM, controller shifting, OAM DMA (copy, 513/514-cycle halt, attribute bits), 3 PPU dots per CPU cycle with VBLANK NMI, interrupt polling before the last cycle, CPU open bus, shared `$2005/$2006` latch |
| `test_ppu_render` | `tests/ppu_render.cpp` | Builds a scene in CHR-RAM and VRAM, renders frames and checks pixels: attribute palettes, fine X scroll, coarse X crossing into the next nametable, PPUCTRL nametable select, Y scroll, left-column clipping, rendering off, greyscale |
| `test_ppu_sprites` | `tests/ppu_sprites.cpp` | Sprite position (Y+1), palettes, priority against the background and against other sprites, horizontal and vertical flip, 8×16 (including flip), left-column clipping, 8-per-line limit and overflow, sprite-0 hit (set, not set, priority, clipping, cleared each frame) |
| `test_mapper_003` | `tests/mapper_003.cpp` | CNROM bank select, wrap, read-only CHR, bank switching seen by the PPU through the bus |
| `test_mappers` | `tests/mappers.cpp` | UxROM banking and CHR-RAM. AxROM banks and single-screen select. MMC1 serial port, PRG modes 0/2/3, CHR 8KB/4KB, mirroring, reset bit, ignored back-to-back writes, 512KB outer bank, through the bus. MMC3 PRG/CHR layouts, mirroring, IRQ counter, A12 filter, and the IRQ firing on the right scanline with real rendering. NES 2.0 and DiskDude! headers, four-screen VRAM, battery save round trip |
| `run_nestest` | `tests/nestest.cpp` | See below |

### nestest

`nestest.nes` is a standard CPU test ROM. Starting it at `$C000` runs it in "automation" mode, and
`nestest.log` is a reference trace from a known-good emulator. `run_nestest` steps one instruction
at a time and compares **all 8991 lines** (official opcodes, then the unofficial ones):

- `PC`, `A`, `X`, `Y`, `P`, `SP`
- the **cycle count** (`CYC:` column, starting at 7)

It stops at the first mismatch and prints the line number with the expected and actual state.
Our own trace goes to `my_nestest.log`, which is git-ignored.

### Writing a new test

1. Create `tests/foo.cpp` with a `main()` that returns non-zero (or fails an `assert`) on failure.
2. Add `add_nes_test(test_foo tests/foo.cpp)` to `CMakeLists.txt`.
3. To test anything involving a cartridge, write a small ROM to disk first (see `create_rom` in
   `tests/system.cpp`). The `.nes` pattern is git-ignored.

## Accuracy test ROMs

The NES community has hundreds of small test ROMs, mostly by blargg, that each check one
hardware behaviour against real consoles. They aren't stored in this repo.
`tests/test_roms.sh` downloads a pinned snapshot of
[christopherpow/nes-test-roms](https://github.com/christopherpow/nes-test-roms) (checked against a
SHA-256 hash) and runs every ROM that is expected to pass:

```sh
bash tests/test_roms.sh build/nes_testrom build/test-roms    # ~20 s, downloads ~6.5 MB once
```

CI runs it after the unit tests, and caches the download.

### The runner (`nes_testrom`)

```sh
./build/nes_testrom path/to/test.nes [max_seconds]            # $6000 protocol
./build/nes_testrom --screen path/to/test.nes [seconds]       # read the result off the screen
```

- **`$6000` protocol** (most blargg ROMs): `$6001-$6003` = `DE B0 61` once a test is running.
  `$6000` = `$80` means running, `$81` means "press reset" (the runner calls `Bus::SoftReset()` after
  ~10 frames), and `< $80` is the result (0 = pass). The text output is at `$6004`.
- **`--screen`** (older ROMs): runs for the given time, then reads nametable 0 as ASCII text. It
  passes if the text says "passed" and doesn't say "fail".

Exit code: 0 pass, 1 fail, 2 timeout / no result, 3 the ROM didn't load.

### Current results: all 57 CI ROMs pass

| Suite | Result |
|-------|--------|
| `instr_test-v5` (16 ROMs: every opcode incl. unofficial) | all pass |
| `instr_misc` 01-03 (abs,X wrap, branch wrap, dummy reads) | all pass |
| `cpu_dummy_reads`, `cpu_dummy_writes_oam`, `cpu_dummy_writes_ppumem` | all pass |
| `cpu_exec_space_ppuio`, `cpu_exec_space_apu` | all pass |
| `cpu_interrupts_v2/2-nmi_and_brk` | pass |
| `ppu_vbl_nmi` 01-10 (VBLANK/NMI timing, suppression, odd frames) | all pass |
| `ppu_open_bus`, `ppu_read_buffer` | all pass |
| `oam_read`, `oam_stress` | all pass |
| `sprite_overflow_tests` 1-5 (incl. timing and the hardware bug) | all pass |
| MMC1: `instr_test-v5/all_instrs`, `official_only`, `ppu_vbl_nmi/ppu_vbl_nmi` (bank-switched multi-tests) | all pass |
| MMC3: `mmc3_test_2` 1-5 (clocking, details, A12 clocking, scanline timing, MMC3) | all pass |
| MMC3: `mmc3_irq_tests` 1-4, 6 (on-screen results) | all pass |

**Known failures:**
- Need the APU (Phase 5): `instr_timing` 1-2 (they use the APU length counter as a timer),
  `instr_misc/04-dummy_reads_apu` (and the combined `instr_misc.nes`), and `cpu_interrupts_v2` 1, 3, 4, 5
  (APU frame IRQ).
- MMC3A behaviour: `mmc3_test_2/6-MMC3_alt` and `mmc3_irq_tests/5.MMC3_rev_A` check how some
  older MMC3 chips handle a reload to 0. That conflicts with the MMC3B/C behaviour that
  `5-MMC3` / `6.MMC3_rev_B` check and nearly all games shipped with, so only one revision can
  pass at a time.

Visual-only ROMs checked by screenshot: `240pee` (UxROM) and `other/oam3.nes` (AxROM) boot and render.
`MMC1_A12/mmc1_a12.nes` is interactive. `blargg_nes_cpu_test5` (MMC1) prints "All tests complete"
with no failures.

To try other ROMs from the snapshot, run `nes_testrom` on them directly. Most are mapper 0. To make
one part of CI, add it to the list in `tests/test_roms.sh`.
