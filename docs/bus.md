# Bus

Source: `src/bus.h`, `src/bus.cpp`

The `Bus` is the motherboard. It:

1. Owns the `CPU6502`, the `PPU`, the 2KB of work RAM and the controller ports.
2. Decodes every CPU address to the right device.
3. Runs the **master clock** that keeps the CPU and PPU in step.
4. Performs **OAM DMA**.
5. Forwards the PPU's NMI to the CPU.

## CPU memory map

```text
$0000-$07FF   2KB internal RAM
$0800-$1FFF   mirrors of RAM (address & $07FF)
$2000-$2007   PPU registers
$2008-$3FFF   mirrors of the PPU registers (address & $0007)
$4000-$4013   APU (sound) registers        - not emulated, writes ignored
$4014         OAMDMA                        - starts a 256-byte copy into PPU OAM
$4015         APU status                    - not emulated
$4016         read: controller 1  | write: controller strobe
$4017         read: controller 2  | write: APU frame counter (ignored)
$4020-$5FFF   cartridge expansion (unused by mapper 0)
$6000-$7FFF   cartridge PRG-RAM
$8000-$FFFF   cartridge PRG-ROM (through the mapper)
              $FFFA NMI vector, $FFFC reset vector, $FFFE IRQ/BRK vector
```

## Address decoding order

```cpp
uint8_t Bus::cpuRead(uint16_t addr) {
    if (cart loaded && cart->cpuRead(addr, data)) return data;  // 1. cartridge gets first pick
    else if (addr <= 0x1FFF) return RAM[addr & 0x07FF];        // 2. RAM + mirrors
    else if (addr <= 0x3FFF) return ppu.cpuRead(addr & 0x7);   // 3. PPU regs + mirrors
    else if (addr == 0x4016 || 0x4017) ... controllers          // 4. I/O
    return 0x00;                                                // unmapped
}
```

The cartridge goes first because some mappers watch addresses outside `$6000-$FFFF`. `cpuWrite`
follows the same order and also handles `$4014` (DMA) and `$4016` (strobe).

**Note:** reading `$2002` or `$2007` has side effects (it clears VBLANK, resets the latch, and
advances the VRAM address). Debugging tools should not read through `cpuRead` on those addresses.

## Master clock

```cpp
void Bus::Clock() {
    ppu.Clock();                         // 1 PPU dot every tick
    if (system_clock % 3 == 0) {         // 1 CPU cycle every 3 ticks
        if (dma_transfer) { ...one DMA cycle... }
        else              cpu.Clock();
        cpu_cycle++;
    }
    if (ppu.nmi) { ppu.nmi = false; cpu.nmi_pending = true; }
    system_clock++;
}
```

NTSC ratio: PPU 5.369 MHz : CPU 1.790 MHz = 3 : 1. One frame is 89,342 ticks, or about 29,781 CPU cycles.
`tests/system.cpp` checks this number.

`Bus::Reset()` resets the PPU and the CPU, sets `cpu.cycles = 7` for the reset sequence, and clears
the DMA and controller state.

## OAM DMA (`$4014`)

Games keep their sprite table (64 sprites × 4 bytes) in a RAM page, usually `$0200-$02FF`.
Writing the page number to `$4014` copies it into the PPU's OAM much faster than 256 writes to `$2004`.

```text
write $4014 = $02
  -> dma_page = $02, dma_addr = 0, dma_transfer = true, dma_dummy = true
CPU is now halted. On every CPU cycle:
  dma_dummy:            wait until an odd cycle (1 or 2 idle cycles)
  even cycle ("get"):   dma_data = cpuRead($0200 + dma_addr)
  odd cycle  ("put"):   ppu.cpuWrite(OAMDATA, dma_data); dma_addr++
  dma_addr wraps to 0:  done, CPU resumes
Total: 513 or 514 CPU cycles
```

The write goes through `$2004`, so it starts at the current `OAMADDR` and wraps, just like hardware.

## Controllers (`$4016` / `$4017`)

Each standard controller is an 8-bit parallel-in, serial-out shift register.

```text
bit:     0     1     2       3      4    5      6     7
button:  A     B     Select  Start  Up   Down   Left  Right     (enum Button in bus.h)
```

1. The frontend writes the live button state to `bus.controller[0]` and `bus.controller[1]` every frame.
2. The game writes `1` then `0` to `$4016`. While the strobe is high, the shift registers keep reloading
   from `controller[]`. On the falling edge they are frozen.
3. Each read of `$4016` (pad 1) or `$4017` (pad 2) returns the next bit in bit 0, starting with A.
   After 8 reads the register returns 1s, like an official pad.
4. The upper bits of the result are `0x40` (open bus), which some games check for.

Default keyboard mapping in `render.cpp`: arrows = D-pad, `X` = A, `Z` = B, `Enter` = Start,
`Right Shift` = Select, `R` = reset, `Tab` = cycle game / pattern table 0 / pattern table 1,
`P` = change the pattern table palette, `Esc` = quit.

## What's still missing here

- **APU** at `$4000-$4017`: needs to be added as `Bus::apu`, clocked once per CPU cycle, with its
  frame-counter IRQ wired to `cpu.irq_line`.
- **Open bus**: unmapped reads return 0 instead of the last value on the bus.
- **DMC DMA** cycle stealing (part of the APU).
