# CPU (Ricoh 2A03 / MOS 6502)

Source: `src/cpu.h`, `src/cpu.cpp`

The NES CPU is a 6502 core without decimal mode, running at about 1.79 MHz (NTSC). All memory
access goes through `bus->cpuRead()` and `bus->cpuWrite()`. The CPU has no idea what lives at any
address.

## Registers

| Register | Size | Purpose |
|----------|------|---------|
| `A` | 8 | Accumulator. Arithmetic and logic results |
| `X`, `Y` | 8 | Index registers |
| `SP` | 8 | Stack pointer. The stack lives at `$0100-$01FF` and grows downward |
| `PC` | 16 | Program counter |
| `P` | 8 | Status flags |

### Status flags (`P`)

```text
bit  7 6 5 4 3 2 1 0
     N V U B D I Z C
```

| Flag | Meaning |
|------|---------|
| `C` | Carry, or "no borrow" for subtraction and compare |
| `Z` | Result was zero |
| `I` | IRQs are masked |
| `D` | Decimal mode. It can be set, but the NES CPU ignores it |
| `B` | Not a real flag. It only exists in the pushed copy: 1 from `BRK`/`PHP`, 0 from NMI/IRQ |
| `U` | Always 1 |
| `V` | Signed overflow |
| `N` | Bit 7 of the result |

## Reset

| | `Reset()` (power on) | `SoftReset()` (reset button) |
|-|----------------------|------------------------------|
| `A`, `X`, `Y` | 0 | unchanged |
| `SP` | `$FD` | `SP - 3` (the interrupt sequence runs with writes disabled) |
| `P` | `$24` (I and U set) | `I` set, the rest unchanged |
| `PC` | from the reset vector `$FFFC/$FFFD` | same |

Pending interrupts and the jammed state are cleared in both cases. `Bus::Reset()` and
`Bus::SoftReset()` then tick 7 cycles for the reset sequence. That's why nestest starts at `CYC:7`.

## Execution model: one bus access = one cycle

A real 6502 does a bus read or write on **every** cycle, even when an instruction has nothing
useful to read. The emulator does the same. All memory access goes through four helpers, and each
one is exactly one cycle:

```cpp
uint8_t read(addr)        { Tick(); return bus->cpuRead(addr); }
void    write(addr, data) { Tick(); bus->cpuWrite(addr, data); }
uint8_t fetch()           { return read(PC++); }
void    push(v) / pull()  // stack, through write()/read()
```

`Tick()` calls `bus->tick()`, which advances the PPU 3 dots (see [bus.md](bus.md#cpu-cycles-tick)).
`Step()` runs one instruction and returns how many cycles passed:

```cpp
uint16_t CPU6502::Step() {
    if (jammed)          Tick();                 // KIL opcode: stuck until reset
    else if (nmi_poll)   NMI();                  // 7 cycles
    else if (irq_poll)   IRQ();                  // 7 cycles
    else                 Execute(fetch());       // opcode fetch = cycle 1
    bus->RunPendingDMA();                        // $4014 was written: 513/514 cycles
    return cycles elapsed;
}
```

So **cycle counts are never written down per opcode**. They come from the accesses each
instruction makes. Since every access lands on the cycle it would on hardware, a `LDA $2002` reads
the PPU status on its 4th cycle, exactly like the real chip.

`Clock()` wraps `Step()` for code that wants one call per cycle. The first call runs the
instruction, and later calls count `cycles` down to 0.

## Addressing modes and dummy accesses

`addrRead(mode)` is used by read instructions and `addrWrite(mode)` by write and read-modify-write
instructions. They return the effective address and perform the hardware's extra cycles:

| Mode | Syntax | Cycles (read) | Dummy access |
|------|--------|---------------|--------------|
| `IMM` | `#$nn` | 2 | — |
| `ZP0` | `$nn` | 3 | — |
| `ZPX/ZPY` | `$nn,X` | 4 | reads `$nn` while adding the index. The result wraps in zero page |
| `ABS` | `$nnnn` | 4 | — |
| `ABX/ABY` (read) | `$nnnn,X` | 4, +1 on page cross | on a page cross, reads `(base high byte, target low byte)` before fixing the high byte |
| `ABX/ABY` (write/RMW) | `$nnnn,X` | 5 | **always** does that dummy read |
| `IZX` | `($nn,X)` | 6 | reads `$nn` while adding X. The pointer wraps in zero page |
| `IZY` (read) | `($nn),Y` | 5, +1 on page cross | same as `ABY` |
| `IZY` (write/RMW) | `($nn),Y` | 6 | always |

Instruction shapes inside `Execute()`:

| Shape | Bus cycles after the opcode fetch |
|-------|-----------------------------------|
| `R(mode, op)` read | address cycles, read the operand, then `op(value)` |
| `W(mode, value)` write | address cycles, write |
| `RMW(mode, op)` | address cycles, read, **write the old value back**, write the new value |
| `RMW(ACC, op)` | dummy read of `PC`, then `A = op(A)` |
| `IMP(op)` implied | dummy read of `PC`, then `op()` |
| `BRANCH(cond)` | fetch offset. If taken, dummy read (+1). If the page changes, another dummy read (+1) |

Dummy accesses matter because some addresses have **side effects when read or written**:
reading `$2002` clears VBLANK, reading `$2007` advances the VRAM address, and writing a mapper
register twice can confuse it. Test ROMs (`cpu_dummy_reads`, `cpu_dummy_writes_*`,
`cpu_exec_space_*`) check them.

Stack and jump instructions spell out their cycles directly. For example:
- `JSR`: fetch low byte, dummy stack read, push PCH, push PCL, fetch high byte
- `RTS`: dummy read, dummy stack read, pull PCL, pull PCH, dummy read, `PC++`
- `JMP ($nnnn)`: reproduces the 6502 bug where a pointer at `$xxFF` takes its high byte from `$xx00`

## Instruction set

All **256 opcodes**.

**151 official:**

| Group | Instructions |
|-------|--------------|
| Load/store | `LDA LDX LDY STA STX STY` |
| Transfer | `TAX TAY TXA TYA TSX TXS` |
| Arithmetic | `ADC SBC` (binary only) |
| Logic | `AND ORA EOR BIT` |
| Inc/dec | `INC DEC INX INY DEX DEY` |
| Shift/rotate | `ASL LSR ROL ROR` (accumulator and memory) |
| Compare | `CMP CPX CPY` |
| Branch | `BCC BCS BEQ BNE BMI BPL BVC BVS` |
| Stack | `PHA PHP PLA PLP` |
| Jump/call | `JMP JSR RTS RTI BRK` |
| Flags | `CLC SEC CLI SEI CLV CLD SED` |
| Other | `NOP` |

**105 unofficial:** these are side effects of the 6502's instruction decoder. They aren't
documented, but they behave consistently. Some games and most test ROMs use them.

| Instruction | Opcodes | Does |
|-------------|---------|------|
| `NOP` variants | `1A 3A 5A 7A DA FA` (1 byte), `80 82 89 C2 E2` (#imm), `04 44 64` (zp), `14 34 54 74 D4 F4` (zp,X), `0C` (abs), `1C 3C 5C 7C DC FC` (abs,X) | Nothing, but still performs its reads |
| `LAX` | `A7 B7 AF BF A3 B3 AB` | `A = X = M` |
| `SAX` | `87 97 8F 83` | `M = A & X` |
| `SLO` | `07 17 0F 1F 1B 03 13` | `ASL M`, then `ORA` |
| `RLA` | `27 37 2F 3F 3B 23 33` | `ROL M`, then `AND` |
| `SRE` | `47 57 4F 5F 5B 43 53` | `LSR M`, then `EOR` |
| `RRA` | `67 77 6F 7F 7B 63 73` | `ROR M`, then `ADC` |
| `DCP` | `C7 D7 CF DF DB C3 D3` | `DEC M`, then `CMP` |
| `ISB` | `E7 F7 EF FF FB E3 F3` | `INC M`, then `SBC` |
| `ANC` | `0B 2B` | `AND #imm`, `C = N` |
| `ALR` | `4B` | `AND #imm`, then `LSR A` |
| `ARR` | `6B` | `AND #imm`, then `ROR A`. `C` = bit 6, `V` = bit 6 XOR bit 5 |
| `AXS` | `CB` | `X = (A & X) - imm`, sets C like `CMP` |
| `SBC` | `EB` | same as `E9` |
| `SHY SHX` | `9C 9E` | `M = Y (or X) & (high byte of address + 1)`. On a page cross, that value also replaces the address high byte |
| `SHA TAS LAS XAA` | `93 9F 9B BB 8B` | Unstable on real chips, so the common models are used. Test ROMs don't check them |
| `KIL` | `02 12 22 32 42 52 62 72 92 B2 D2 F2` | Locks the CPU (`jammed`) until reset |

## Interrupts

| | NMI | IRQ | BRK |
|-|-----|-----|-----|
| Trigger | `nmi_pending` (rising edge of the PPU's NMI output) | `irq_line` held high while `I == 0` | Opcode `$00` |
| Vector | `$FFFA` | `$FFFE` | `$FFFE` |
| Pushed `P` | `B = 0`, `U = 1` | `B = 0`, `U = 1` | `B = 1`, `U = 1` |
| Sets `I` | Yes | Yes | Yes |
| Cycles | 7 | 7 | 7 |

Sequence (`interrupt()`): NMI and IRQ do 2 dummy reads of `PC`, while BRK fetches its padding byte. Then
push PCH, push PCL, push P, set `I`, and read the vector.

### When interrupts are taken

`PollInterrupts()` runs at the start of **every** cycle (called from `Bus::tick()`) and records
`nmi_poll = nmi_pending` and `irq_poll = irq_line && !I`. When an instruction finishes, the values
from its **last** cycle decide what `Step()` does next. That's the hardware rule: "interrupts are
polled before the final cycle". It has these effects:

- **NMI during the last cycle** waits for one more instruction.
- **`CLI` / `SEI` / `PLP`** change `I` after their last bus access, which is after the poll. So an IRQ
  is taken one instruction after `CLI` (and still taken once right after `SEI`). `RTI` restores
  `I` before its last cycle, so it takes effect immediately.
- **No poll at the end of an interrupt sequence**: the handler's first instruction always runs.
- **Hijacking**: if an NMI arrives during `BRK` or an IRQ, up to the status push, the CPU uses the
  NMI vector instead. The pushed status still has `B = 1` for BRK, which lets the handler tell
  what happened.

`NMI()` and `IRQ()` are public so tests can trigger them directly. They also set `cycles = 7`
for callers that use the `Clock()` countdown.

## Debugging helpers

- `GetDebugString()` returns `"C000  A:00 X:00 Y:00 P:24 SP:FD"`, which matches the start of nestest.log.
- Uncomment the logging line in `Step()` to trace every instruction.
- `Run()` executes until it reaches a `BRK`. Only small unit tests use it.
- `total_cycles` counts every CPU cycle since power on.
