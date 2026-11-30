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

`Reset()` sets `A = X = Y = 0`, `SP = $FD`, `P = $24` (I and U set), clears pending interrupts, and
loads `PC` from the **reset vector** at `$FFFC/$FFFD` (little-endian). `Bus::Reset()` then sets
`cycles = 7` to account for the reset sequence. This is why nestest starts at `CYC:7`.

## Execution model

```cpp
void CPU6502::Clock() {
    if (cycles == 0) {                 // previous instruction finished
        if (nmi_pending)               { nmi_pending = false; NMI(); }   // cycles = 8
        else if (irq_line && !I)       { IRQ(); }                         // cycles = 7
        else                           { cycles = Execute(bus->cpuRead(PC++)); }
    }
    cycles--;
    total_cycles++;
}
```

Each instruction runs completely on the first cycle. The CPU then waits out its remaining cycles.
This keeps the timing correct for the PPU and frame pacing. Its limit is that individual
memory accesses inside an instruction don't happen on their exact cycles. Very few games depend
on that.

`Execute()` is one large `switch` over the opcode. Each case works out its operand address
with a lambda for the addressing mode, does the work, and returns the cycle count, including
any **page-cross** or **branch-taken** penalties.

## Addressing modes

| Lambda | Syntax | Effective address |
|--------|--------|-------------------|
| `ADDR_IMM` | `#$nn` | The operand byte itself (`PC++`) |
| `ADDR_ZP` | `$nn` | `$00nn` |
| `ADDR_ZPX/ZPY` | `$nn,X` | `($nn + X) & $FF`. Wraps inside the zero page |
| `ADDR_ABS` | `$nnnn` | `$nnnn` |
| `ADDR_ABSX/ABSY` | `$nnnn,X` | `$nnnn + X`. +1 cycle on a page cross for reads |
| `ADDR_INDX` | `($nn,X)` | 16-bit pointer at zero-page `($nn + X)` |
| `ADDR_INDY` | `($nn),Y` | 16-bit pointer at zero-page `$nn`, plus `Y`. +1 cycle on a page cross |
| (JMP only) | `($nnnn)` | Indirect. Reproduces the 6502 bug where `$xxFF` wraps within its page |
| (branches) | `$rr` | Signed 8-bit offset from `PC`. +1 if taken, +1 more on a page cross |

## Instruction set

All **151 official opcodes**:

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

The 105 unofficial opcodes (`LAX`, `SAX`, `DCP`, `ISB`, ...) are not implemented. A few
commercial games use them.

## Interrupts

| | NMI | IRQ | BRK |
|-|-----|-----|-----|
| Trigger | `nmi_pending` (set by the bus when the PPU raises it) | `irq_line` held high while `I == 0` | Opcode `$00` |
| Vector | `$FFFA` | `$FFFE` | `$FFFE` |
| Pushed `P` | `B = 0`, `U = 1` | `B = 0`, `U = 1` | `B = 1`, `U = 1` |
| Sets `I` | Yes | Yes | Yes |
| Cycles | 8 | 7 | 7 |

The sequence: push `PC` high byte, push `PC` low byte, push `P`, set `I`, then load `PC` from the vector.
`RTI` pulls `P` (clearing B and setting U), then `PC`.

**Why the pending flag?** Real hardware samples the interrupt lines once per instruction. If the
PPU called `NMI()` directly in the middle of a (pre-executed) instruction, it would overwrite
`cycles` and lose the rest of that instruction's timing. With the latch, the NMI waits for the
next instruction boundary. `NMI()` and `IRQ()` stay public so tests can trigger them directly.

## Debugging helpers

- `GetDebugString()` returns `"C000  A:00 X:00 Y:00 P:24 SP:FD"`, which matches the start of nestest.log.
- Uncomment the logging line in `Clock()` to trace every instruction.
- `Run()` executes until it reaches a `BRK`. Only small unit tests use it.
