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
    uint8_t data = open_bus;                                        // nothing answers -> last bus value
    if (cart loaded && cart->cpuRead(addr, data)) ...               // 1. cartridge gets first pick
    else if (addr <= 0x1FFF) data = RAM[addr & 0x07FF];            // 2. RAM + mirrors
    else if (addr <= 0x3FFF) data = ppu.cpuRead(addr & 0x7);       // 3. PPU regs + mirrors
    else if (addr == 0x4016 || 0x4017) data = (open_bus & 0xE0) | bit;  // 4. controllers
    open_bus = data;
    return data;
}
```

The cartridge goes first because some mappers watch addresses outside `$6000-$FFFF`. `cpuWrite`
follows the same order and also handles `$4014` (DMA) and `$4016` (strobe).

### CPU open bus

The data bus keeps the last value that was on it. `open_bus` is updated by every read and write,
and an address nothing responds to returns it. Controller reads only drive bit 0, so the top bits
come from open bus. That's why games usually see `$40` or `$41`: the `$40` is left over from the
high byte of the address `$4016`.

**Note:** reading `$2002` or `$2007` has side effects (it clears VBLANK, resets the latch, and
advances the VRAM address). Debugging tools should use `ppu.peek(addr)` for PPU memory instead
of going through `cpuRead`.

## CPU cycles: `tick()`

The CPU drives time (see [README](README.md#how-time-moves-the-cpu-drives-the-clock)). Before every bus access it
calls `Bus::tick()`, which runs one CPU cycle of everything else:

```cpp
void Bus::tick() {
    ppu.Clock();                                   // dot 1
    bool nmi_line = ppu.nmiOutput();               // VBLANK && PPUCTRL.7
    if (nmi_line && !nmi_line_prev) cpu.nmi_pending = true;   // rising edge
    nmi_line_prev = nmi_line;
    cart->cpuClock();                              // mappers that count CPU cycles (MMC1)
    cpu.irq_line = cart->irqState();               // mapper IRQ is a level (MMC3)
    cpu.PollInterrupts();                          // what the CPU will act on after this instruction
    ppu.Clock();                                   // dot 2
    ppu.Clock();                                   // dot 3
    cpu_cycles++;
}
```

NTSC ratio: PPU 5.369 MHz : CPU 1.790 MHz = 3 : 1. One frame is 89,342 dots, about 29,781 CPU cycles.

**Why sample NMI one dot in?** The exact dot is what the `ppu_vbl_nmi` test ROMs measure. With
the sample after dot 1, all ten pass. Those tests cover NMI timing, suppression by `$2002`
reads, and turning NMI on and off around the moment VBLANK starts and ends.

`Bus::Step()` runs one `cpu.Step()`. The frontend loops `while (!ppu.frame_complete) bus.Step();`.

| | `Bus::Reset()` (power on) | `Bus::SoftReset()` (reset button) |
|-|---------------------------|-----------------------------------|
| PPU | everything cleared | registers cleared, VRAM/OAM/palettes kept |
| CPU | `Reset()` | `SoftReset()` (SP − 3, I set) |
| RAM | kept (the constructor zeroes it) | kept |
| Both | then tick 7 cycles (reset sequence) | |

## OAM DMA (`$4014`)

Games keep their sprite table (64 sprites × 4 bytes) in a RAM page, usually `$0200-$02FF`.
Writing the page number to `$4014` copies it into the PPU's OAM much faster than 256 writes to `$2004`.

The write only sets `dma_request`. The CPU halts before its next instruction, and
`RunPendingDMA()` (called at the end of `cpu.Step()`) does the whole copy, ticking through the CPU
so the PPU keeps running:

```text
1 cycle          halt
+1 cycle         if needed, so the reads ("get") land on even cycles
256 x 2 cycles   get: read $XX00+i   put: write it to $2004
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
4. Bits 5-7 of the result come from CPU open bus, usually `$40` (see [CPU open bus](#cpu-open-bus)). Some games check for this.

Default keyboard mapping in `render.cpp`: arrows = D-pad, `X` = A, `Z` = B, `Enter` = Start,
`Right Shift` = Select, `R` = reset button (soft reset), `Tab` = cycle game / pattern table 0 / pattern table 1,
`P` = change the pattern table palette, `Esc` = quit.

## What's still missing here

- **APU** at `$4000-$4017`: needs to be added as `Bus::apu`, clocked once per CPU cycle. Its
  frame-counter IRQ gets OR-ed with the mapper's IRQ into `cpu.irq_line`.
- **DMC DMA** cycle stealing (part of the APU).
