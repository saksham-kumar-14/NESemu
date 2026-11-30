# Building, Running & Testing

## Build

The project uses CMake, with SDL2 for the frontend. The Nix flake provides every dependency:

```sh
nix develop          # enter the dev shell (cmake, clang, SDL2, pkg-config)
./build.sh           # mkdir build && cmake .. && make
```

If you see `CMAKE_CXX_COMPILER ... is not a full path to an existing compiler`, the `build/`
cache was created in an older Nix shell. Delete `build/` and run the build again.

Build targets:

| Target | What |
|--------|------|
| `nes_core` | Static library with the cartridge, bus, CPU and PPU (no SDL) |
| `nes_emulator` | SDL2 frontend (`src/render.cpp`) |
| `test_*` | Unit and integration tests. Each one **runs automatically after it builds** (POST_BUILD) |
| `run_nestest` | CPU golden-log check, also run automatically after building |

## Run

```sh
./build/nes_emulator path/to/game.nes     # defaults to nestest.nes
```

Keys: arrows = D-pad, `X` = A, `Z` = B, `Enter` = Start, `Right Shift` = Select,
`R` = reset, `Tab` = cycle game / pattern table 0 / pattern table 1, `P` = change the pattern
table palette, `Esc` = quit.

Backgrounds render, but sprites don't yet. Only mapper 0 ROMs load.

## Tests

Run them all with `cd build && ctest --output-on-failure`. CI (`.github/workflows/ci.yml`) does the
same on every push and PR to `main`.

| Test | File | Covers |
|------|------|--------|
| `test_cartridge` | `tests/cartridge.cpp` | Header parsing, PRG reads, ROM is write-protected, out-of-range reads |
| `test_mapper_000` | `tests/mapper_000.cpp` | 16KB and 32KB PRG mapping, debug string, `LDA #imm` |
| `test_ram_mirroring` | `tests/ram_mirroring.cpp` | `$0000-$07FF` mirrored to `$1FFF` |
| `test_bus_integration` | `tests/bus_integration.cpp` | CPU running a program from RAM |
| `test_cpu` | `tests/cpu.cpp` | Basic program, NMI and IRQ entry/exit with `RTI` |
| `test_ppu_pallete` | `tests/pallete.cpp` | Palette write/read through `$2006/$2007` |
| `test_ppu` | `tests/ppu.cpp` | VBLANK set at 241,1, cleared on `$2002` read, PPUCTRL NMI during VBLANK |
| `test_system` | `tests/system.cpp` | Everything wired together: PPU register mirrors through the bus, horizontal and vertical mirroring, CHR-RAM, PRG-RAM, controller shifting, OAM DMA (copy and CPU halt), CPU:PPU 1:3 clock with VBLANK NMI, NMI deferred to an instruction boundary, shared `$2005/$2006` latch |
| `test_ppu_render` | `tests/ppu_render.cpp` | Builds a scene in CHR-RAM and VRAM, renders frames and checks pixels: attribute palettes, fine X scroll, coarse X crossing into the next nametable, PPUCTRL nametable select, Y scroll, left-column clipping, rendering off, greyscale |
| `run_nestest` | `tests/nestest.cpp` | See below |

### nestest

`nestest.nes` is a standard CPU test ROM. Starting it at `$C000` runs it in "automation" mode, and
`nestest.log` is a reference trace from a known-good emulator. `run_nestest` steps one instruction
at a time and compares, for each of the first **5003 lines** (all official opcodes):

- `PC`, `A`, `X`, `Y`, `P`, `SP`
- the **cycle count** (`CYC:` column, starting at 7)

It stops at the first mismatch and prints the line number with the expected and actual state.
Our own trace goes to `my_nestest.log`, which is git-ignored. The remaining lines of `nestest.log`
test unofficial opcodes, which aren't implemented yet.

### Writing a new test

1. Create `tests/foo.cpp` with a `main()` that returns non-zero (or fails an `assert`) on failure.
2. Add `add_nes_test(test_foo tests/foo.cpp)` to `CMakeLists.txt`.
3. To test anything involving a cartridge, write a small ROM to disk first (see `create_rom` in
   `tests/system.cpp`). The `.nes` pattern is git-ignored.

### Recommended next test ROMs

Once rendering exists, these community test ROMs are the standard way to check accuracy:

- `instr_test-v5`: every opcode, including unofficial ones
- `cpu_timing_test6`: instruction timing
- `ppu_vbl_nmi`: exact VBLANK/NMI timing
- `sprite_hit_tests_2005.10.05`: sprite-0 hit
- `oam_read`, `oam_stress`, `ppu_open_bus`
