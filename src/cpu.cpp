#include "cpu.h"
#include <cstdint>
#include <iostream>
#include <cstdio>
#include "bus.h"

enum FLAGS {
    C = 1 << 0, // Carry
    Z = 1 << 1, // Zero
    I = 1 << 2, // Interrupt Disable
    D = 1 << 3, // Decimal (Not used on NES)
    B = 1 << 4, // Break
    U = 1 << 5, // Unused (Always 1)
    V = 1 << 6, // Overflow
    N = 1 << 7  // Negative
};

CPU6502::CPU6502(){

}

void CPU6502::Reset(){
    A = 0;
    X = 0;
    Y = 0;
    SP = 0xFD;      // The stack lives in memory page 1 (`0x0100` - `0x01FF`).
    P = 0x24;
    nmi_pending = false;
    irq_line = false;
    nmi_poll = false;
    irq_poll = false;
    jammed = false;
    cycles = 0;

    // Vector read without ticking: Bus::Reset() runs the 7 reset cycles itself
    uint16_t lo = bus->cpuRead(0xFFFC);
    uint16_t hi = bus->cpuRead(0xFFFD);
    PC = (hi << 8) | lo;    // Little endian
}

void CPU6502::SoftReset(){
    // The reset sequence runs the interrupt logic with writes disabled:
    // the stack pointer still moves down 3 bytes, but nothing is pushed.
    SP -= 3;
    SetFlag(I, true);
    nmi_pending = false;
    irq_line = false;
    nmi_poll = false;
    irq_poll = false;
    jammed = false;
    cycles = 0;

    uint16_t lo = bus->cpuRead(0xFFFC);
    uint16_t hi = bus->cpuRead(0xFFFD);
    PC = (hi << 8) | lo;
}

// ---------------------------------------------------------------------------
// Cycles and bus access
// ---------------------------------------------------------------------------

void CPU6502::Tick() {
    bus->tick();
    total_cycles++;
}

void CPU6502::PollInterrupts() {
    nmi_poll = nmi_pending;
    irq_poll = irq_line && !GetFlag(I);
}

uint8_t CPU6502::read(uint16_t addr) {
    Tick();
    return bus->cpuRead(addr);
}

void CPU6502::write(uint16_t addr, uint8_t data) {
    Tick();
    bus->cpuWrite(addr, data);
}

uint8_t CPU6502::fetch() {
    return read(PC++);
}

uint16_t CPU6502::fetch16() {
    uint16_t lo = fetch();
    uint16_t hi = fetch();
    return (hi << 8) | lo;
}

void CPU6502::push(uint8_t data) {
    write(0x0100 + SP, data);
    SP--;
}

uint8_t CPU6502::pull() {
    SP++;
    return read(0x0100 + SP);
}

uint16_t CPU6502::addrRead(Mode mode) {
    switch (mode) {
        case IMM: return PC++;
        case ZP0: return fetch();
        case ZPX: { uint8_t base = fetch(); read(base); return (uint8_t)(base + X); } // dummy read, wraps in zero page
        case ZPY: { uint8_t base = fetch(); read(base); return (uint8_t)(base + Y); }
        case ABS: return fetch16();
        case ABX:
        case ABY: {
            uint16_t base = fetch16();
            uint16_t target = base + (mode == ABX ? X : Y);
            if ((base ^ target) & 0xFF00) {
                // Page crossed: the CPU first reads with the old high byte, then fixes it (+1 cycle)
                read((base & 0xFF00) | (target & 0x00FF));
            }
            return target;
        }
        case IZX: {
            uint8_t ptr = fetch();
            read(ptr);                                  // dummy read while adding X
            ptr += X;
            uint16_t lo = read(ptr);
            uint16_t hi = read((uint8_t)(ptr + 1));     // pointer wraps in zero page
            return (hi << 8) | lo;
        }
        case IZY: {
            uint8_t ptr = fetch();
            uint16_t lo = read(ptr);
            uint16_t hi = read((uint8_t)(ptr + 1));
            uint16_t base = (hi << 8) | lo;
            uint16_t target = base + Y;
            if ((base ^ target) & 0xFF00) {
                read((base & 0xFF00) | (target & 0x00FF));
            }
            return target;
        }
        default: return 0;
    }
}

uint16_t CPU6502::addrWrite(Mode mode) {
    switch (mode) {
        case ABX:
        case ABY: {
            uint16_t base = fetch16();
            uint16_t target = base + (mode == ABX ? X : Y);
            read((base & 0xFF00) | (target & 0x00FF));  // always, page crossed or not
            return target;
        }
        case IZY: {
            uint8_t ptr = fetch();
            uint16_t lo = read(ptr);
            uint16_t hi = read((uint8_t)(ptr + 1));
            uint16_t base = (hi << 8) | lo;
            uint16_t target = base + Y;
            read((base & 0xFF00) | (target & 0x00FF));
            return target;
        }
        default:
            return addrRead(mode);
    }
}

// ---------------------------------------------------------------------------
// Interrupts
// ---------------------------------------------------------------------------

void CPU6502::interrupt(uint16_t vector, bool brk) {
    if (brk) {
        fetch();            // BRK skips a padding byte (opcode fetch was the first cycle)
    } else {
        read(PC);           // NMI/IRQ replace the opcode fetch with two dummy reads
        read(PC);
    }
    push((PC >> 8) & 0xFF);
    push(PC & 0xFF);
    // B is only set in the pushed copy, and only for BRK
    push(brk ? (P | B | U) : ((P | U) & ~B));

    // An NMI that arrives before the vector is fetched "hijacks" a BRK or IRQ:
    // same pushes (B flag included), but the CPU jumps through the NMI vector
    if (vector != 0xFFFA && nmi_pending) {
        nmi_pending = false;
        vector = 0xFFFA;
    }
    SetFlag(I, true);

    uint16_t lo = read(vector);
    uint16_t hi = read(vector + 1);
    PC = (hi << 8) | lo;

    // The interrupt sequence doesn't poll for interrupts, so the first instruction of
    // the handler always runs before another interrupt can be taken
    nmi_poll = false;
    irq_poll = false;
}

void CPU6502::NMI() {
    nmi_pending = false;
    interrupt(0xFFFA, false);
    cycles = 7;     // for callers using the Clock() countdown
}

void CPU6502::IRQ() {
    if (!GetFlag(I)) {
        interrupt(0xFFFE, false);
        cycles = 7;
    }
}

// ---------------------------------------------------------------------------
// Running
// ---------------------------------------------------------------------------

uint16_t CPU6502::Step() {
    uint64_t start = total_cycles;

    if (jammed) {
        Tick();             // the CPU is stuck; time still passes for the rest of the system
    } else if (nmi_poll) {
        NMI();
    } else if (irq_poll) {
        IRQ();
    } else {
        // DIAGNOSTIC LOGGING
        // std::cout << GetDebugString() << "\n";
        Execute(fetch());
    }

    // A write to $4014 halts the CPU before its next instruction while OAM DMA runs
    bus->RunPendingDMA();

    return (uint16_t)(total_cycles - start);
}

void CPU6502::Clock(){
    if (cycles == 0) {
        // if cycle is 0 => previous instruction is finished
        cycles = Step();
    }
    --cycles;
}

void CPU6502::Run(){
    while(1){
        uint8_t opcode = bus->cpuRead(PC);
        if (opcode == 0x00){
            Clock();
            break;
        }
        Clock();
    }
}

void CPU6502::LoadProgram(const std::vector<uint8_t>& program, uint16_t startAddr){
    for(size_t i = 0; i < program.size(); ++i){
        bus->cpuWrite(startAddr + i, program[i]);
    }
    PC = startAddr;
}

void CPU6502::SetFlag(uint8_t bit, bool value){
    if (value){
        P |= bit;
    } else {
        P &= ~bit;
    }
}

bool CPU6502::GetFlag(uint8_t bit){
    return (P & bit)  != 0;
}

std::string CPU6502::GetDebugString() {
    char buffer[128];
    //  log formatting: A:00 X:00 Y:00 P:24 SP:FD
    snprintf(buffer, sizeof(buffer), "%04X  A:%02X X:%02X Y:%02X P:%02X SP:%02X",
        PC, A, X, Y, P, SP);
    return std::string(buffer);
}

// ---------------------------------------------------------------------------
// Instructions
//
// Every helper performs the real bus cycles of the instruction, so cycle counts
// come out of the accesses themselves (opcode fetch already happened in Step).
// Register and flag updates go after the last access: interrupts are polled at
// the start of the last cycle, which is why CLI/SEI/PLP take effect one
// instruction late for IRQs, like on hardware.
// ---------------------------------------------------------------------------

void CPU6502::Execute(uint8_t opcode){

    // ---------- flag / ALU helpers ----------
    auto ZN = [&](uint8_t v) {
        SetFlag(Z, v == 0);
        SetFlag(N, v & 0x80);
    };
    auto adc = [&](uint8_t v) {
        uint16_t sum = A + v + GetFlag(C);
        SetFlag(C, sum > 0xFF);
        SetFlag(V, (~(A ^ v) & (A ^ sum)) & 0x80);
        A = sum & 0xFF;
        ZN(A);
    };
    auto sbc = [&](uint8_t v) { adc(v ^ 0xFF); };   // A - v - !C  ==  A + ~v + C
    auto cmp = [&](uint8_t reg, uint8_t v) {
        SetFlag(C, reg >= v);
        ZN((uint8_t)(reg - v));
    };
    auto asl = [&](uint8_t v) { SetFlag(C, v & 0x80); v <<= 1; ZN(v); return v; };
    auto lsr = [&](uint8_t v) { SetFlag(C, v & 0x01); v >>= 1; ZN(v); return v; };
    auto rol = [&](uint8_t v) {
        uint8_t carry_in = GetFlag(C);
        SetFlag(C, v & 0x80);
        v = (v << 1) | carry_in;
        ZN(v);
        return v;
    };
    auto ror = [&](uint8_t v) {
        uint8_t carry_in = GetFlag(C) ? 0x80 : 0x00;
        SetFlag(C, v & 0x01);
        v = (v >> 1) | carry_in;
        ZN(v);
        return v;
    };

    // ---------- instruction shapes ----------
    // Read: operand byte goes to `op`
    auto R = [&](Mode mode, auto op) { op(read(addrRead(mode))); };
    // Write: stores `value`
    auto W = [&](Mode mode, uint8_t value) { write(addrWrite(mode), value); };
    // Read-modify-write: read, write the old value back (dummy), write the new value
    auto RMW = [&](Mode mode, auto op) {
        if (mode == ACC) {
            read(PC);       // dummy read of the next byte
            A = op(A);
            return;
        }
        uint16_t addr = addrWrite(mode);
        uint8_t value = read(addr);
        write(addr, value);
        write(addr, op(value));
    };
    // Implied: 2 cycles, the second is a dummy read of the next byte
    auto IMP = [&](auto op) { read(PC); op(); };
    // Branch: 2 cycles, +1 if taken, +1 more if the target is on another page
    auto BRANCH = [&](bool condition) {
        int8_t offset = (int8_t)fetch();
        if (!condition) return;
        read(PC);
        uint16_t target = PC + offset;
        if ((target ^ PC) & 0xFF00) {
            read((PC & 0xFF00) | (target & 0x00FF));
        }
        PC = target;
    };
    // Unofficial SHX/SHY/SHA/TAS stores: value is ANDed with (high byte of address + 1),
    // and when the index crosses a page that value also replaces the high byte.
    auto SH = [&](Mode mode, uint8_t reg) {
        uint16_t base;
        uint8_t index;
        if (mode == IZY) {
            uint8_t ptr = fetch();
            uint16_t lo = read(ptr);
            uint16_t hi = read((uint8_t)(ptr + 1));
            base = (hi << 8) | lo;
            index = Y;
        } else {
            base = fetch16();
            index = (mode == ABX) ? X : Y;
        }
        uint16_t target = base + index;
        read((base & 0xFF00) | (target & 0x00FF));
        uint8_t value = reg & ((base >> 8) + 1);
        if ((base ^ target) & 0xFF00) {
            target = (value << 8) | (target & 0x00FF);
        }
        write(target, value);
    };

    // ---------- operations used by several opcodes ----------
    auto LDA = [&](uint8_t v) { A = v; ZN(A); };
    auto LDX = [&](uint8_t v) { X = v; ZN(X); };
    auto LDY = [&](uint8_t v) { Y = v; ZN(Y); };
    auto LAX = [&](uint8_t v) { A = X = v; ZN(A); };
    auto ORA = [&](uint8_t v) { A |= v; ZN(A); };
    auto AND = [&](uint8_t v) { A &= v; ZN(A); };
    auto EOR = [&](uint8_t v) { A ^= v; ZN(A); };
    auto ADC = [&](uint8_t v) { adc(v); };
    auto SBC = [&](uint8_t v) { sbc(v); };
    auto CMP = [&](uint8_t v) { cmp(A, v); };
    auto CPX = [&](uint8_t v) { cmp(X, v); };
    auto CPY = [&](uint8_t v) { cmp(Y, v); };
    auto BIT = [&](uint8_t v) { SetFlag(Z, (A & v) == 0); SetFlag(N, v & 0x80); SetFlag(V, v & 0x40); };
    auto NOP = [&](uint8_t)   {};
    auto INC = [&](uint8_t v) { v++; ZN(v); return v; };
    auto DEC = [&](uint8_t v) { v--; ZN(v); return v; };
    // Unofficial read-modify-write combos: shift/inc/dec memory, then an ALU op with A
    auto SLO = [&](uint8_t v) { v = asl(v); A |= v; ZN(A); return v; };
    auto RLA = [&](uint8_t v) { v = rol(v); A &= v; ZN(A); return v; };
    auto SRE = [&](uint8_t v) { v = lsr(v); A ^= v; ZN(A); return v; };
    auto RRA = [&](uint8_t v) { v = ror(v); adc(v); return v; };
    auto DCP = [&](uint8_t v) { v--; cmp(A, v); return v; };
    auto ISB = [&](uint8_t v) { v++; sbc(v); return v; };

    switch(opcode) {

        // ================= LOAD / STORE =================
        case 0xA9: R(IMM, LDA); break;
        case 0xA5: R(ZP0, LDA); break;
        case 0xB5: R(ZPX, LDA); break;
        case 0xAD: R(ABS, LDA); break;
        case 0xBD: R(ABX, LDA); break;
        case 0xB9: R(ABY, LDA); break;
        case 0xA1: R(IZX, LDA); break;
        case 0xB1: R(IZY, LDA); break;

        case 0xA2: R(IMM, LDX); break;
        case 0xA6: R(ZP0, LDX); break;
        case 0xB6: R(ZPY, LDX); break;
        case 0xAE: R(ABS, LDX); break;
        case 0xBE: R(ABY, LDX); break;

        case 0xA0: R(IMM, LDY); break;
        case 0xA4: R(ZP0, LDY); break;
        case 0xB4: R(ZPX, LDY); break;
        case 0xAC: R(ABS, LDY); break;
        case 0xBC: R(ABX, LDY); break;

        case 0x85: W(ZP0, A); break;
        case 0x95: W(ZPX, A); break;
        case 0x8D: W(ABS, A); break;
        case 0x9D: W(ABX, A); break;
        case 0x99: W(ABY, A); break;
        case 0x81: W(IZX, A); break;
        case 0x91: W(IZY, A); break;

        case 0x86: W(ZP0, X); break;
        case 0x96: W(ZPY, X); break;
        case 0x8E: W(ABS, X); break;

        case 0x84: W(ZP0, Y); break;
        case 0x94: W(ZPX, Y); break;
        case 0x8C: W(ABS, Y); break;

        // ================= TRANSFERS =================
        case 0xAA: IMP([&]{ X = A; ZN(X); }); break;   // TAX
        case 0xA8: IMP([&]{ Y = A; ZN(Y); }); break;   // TAY
        case 0x8A: IMP([&]{ A = X; ZN(A); }); break;   // TXA
        case 0x98: IMP([&]{ A = Y; ZN(A); }); break;   // TYA
        case 0x9A: IMP([&]{ SP = X; });       break;   // TXS
        case 0xBA: IMP([&]{ X = SP; ZN(X); }); break;  // TSX

        // ================= ARITHMETIC / LOGIC =================
        case 0x69: R(IMM, ADC); break;
        case 0x65: R(ZP0, ADC); break;
        case 0x75: R(ZPX, ADC); break;
        case 0x6D: R(ABS, ADC); break;
        case 0x7D: R(ABX, ADC); break;
        case 0x79: R(ABY, ADC); break;
        case 0x61: R(IZX, ADC); break;
        case 0x71: R(IZY, ADC); break;

        case 0xE9: R(IMM, SBC); break;
        case 0xE5: R(ZP0, SBC); break;
        case 0xF5: R(ZPX, SBC); break;
        case 0xED: R(ABS, SBC); break;
        case 0xFD: R(ABX, SBC); break;
        case 0xF9: R(ABY, SBC); break;
        case 0xE1: R(IZX, SBC); break;
        case 0xF1: R(IZY, SBC); break;

        case 0x29: R(IMM, AND); break;
        case 0x25: R(ZP0, AND); break;
        case 0x35: R(ZPX, AND); break;
        case 0x2D: R(ABS, AND); break;
        case 0x3D: R(ABX, AND); break;
        case 0x39: R(ABY, AND); break;
        case 0x21: R(IZX, AND); break;
        case 0x31: R(IZY, AND); break;

        case 0x09: R(IMM, ORA); break;
        case 0x05: R(ZP0, ORA); break;
        case 0x15: R(ZPX, ORA); break;
        case 0x0D: R(ABS, ORA); break;
        case 0x1D: R(ABX, ORA); break;
        case 0x19: R(ABY, ORA); break;
        case 0x01: R(IZX, ORA); break;
        case 0x11: R(IZY, ORA); break;

        case 0x49: R(IMM, EOR); break;
        case 0x45: R(ZP0, EOR); break;
        case 0x55: R(ZPX, EOR); break;
        case 0x4D: R(ABS, EOR); break;
        case 0x5D: R(ABX, EOR); break;
        case 0x59: R(ABY, EOR); break;
        case 0x41: R(IZX, EOR); break;
        case 0x51: R(IZY, EOR); break;

        case 0x24: R(ZP0, BIT); break;
        case 0x2C: R(ABS, BIT); break;

        // ================= COMPARE =================
        case 0xC9: R(IMM, CMP); break;
        case 0xC5: R(ZP0, CMP); break;
        case 0xD5: R(ZPX, CMP); break;
        case 0xCD: R(ABS, CMP); break;
        case 0xDD: R(ABX, CMP); break;
        case 0xD9: R(ABY, CMP); break;
        case 0xC1: R(IZX, CMP); break;
        case 0xD1: R(IZY, CMP); break;

        case 0xE0: R(IMM, CPX); break;
        case 0xE4: R(ZP0, CPX); break;
        case 0xEC: R(ABS, CPX); break;

        case 0xC0: R(IMM, CPY); break;
        case 0xC4: R(ZP0, CPY); break;
        case 0xCC: R(ABS, CPY); break;

        // ================= INC / DEC =================
        case 0xE6: RMW(ZP0, INC); break;
        case 0xF6: RMW(ZPX, INC); break;
        case 0xEE: RMW(ABS, INC); break;
        case 0xFE: RMW(ABX, INC); break;
        case 0xC6: RMW(ZP0, DEC); break;
        case 0xD6: RMW(ZPX, DEC); break;
        case 0xCE: RMW(ABS, DEC); break;
        case 0xDE: RMW(ABX, DEC); break;

        case 0xE8: IMP([&]{ X++; ZN(X); }); break;     // INX
        case 0xC8: IMP([&]{ Y++; ZN(Y); }); break;     // INY
        case 0xCA: IMP([&]{ X--; ZN(X); }); break;     // DEX
        case 0x88: IMP([&]{ Y--; ZN(Y); }); break;     // DEY

        // ================= SHIFTS =================
        case 0x0A: RMW(ACC, asl); break;
        case 0x06: RMW(ZP0, asl); break;
        case 0x16: RMW(ZPX, asl); break;
        case 0x0E: RMW(ABS, asl); break;
        case 0x1E: RMW(ABX, asl); break;

        case 0x4A: RMW(ACC, lsr); break;
        case 0x46: RMW(ZP0, lsr); break;
        case 0x56: RMW(ZPX, lsr); break;
        case 0x4E: RMW(ABS, lsr); break;
        case 0x5E: RMW(ABX, lsr); break;

        case 0x2A: RMW(ACC, rol); break;
        case 0x26: RMW(ZP0, rol); break;
        case 0x36: RMW(ZPX, rol); break;
        case 0x2E: RMW(ABS, rol); break;
        case 0x3E: RMW(ABX, rol); break;

        case 0x6A: RMW(ACC, ror); break;
        case 0x66: RMW(ZP0, ror); break;
        case 0x76: RMW(ZPX, ror); break;
        case 0x6E: RMW(ABS, ror); break;
        case 0x7E: RMW(ABX, ror); break;

        // ================= BRANCHES =================
        case 0x90: BRANCH(!GetFlag(C)); break;  // BCC
        case 0xB0: BRANCH( GetFlag(C)); break;  // BCS
        case 0xF0: BRANCH( GetFlag(Z)); break;  // BEQ
        case 0xD0: BRANCH(!GetFlag(Z)); break;  // BNE
        case 0x30: BRANCH( GetFlag(N)); break;  // BMI
        case 0x10: BRANCH(!GetFlag(N)); break;  // BPL
        case 0x50: BRANCH(!GetFlag(V)); break;  // BVC
        case 0x70: BRANCH( GetFlag(V)); break;  // BVS

        // ================= STACK =================
        case 0x48: read(PC); push(A); break;                      // PHA
        case 0x08: read(PC); push(P | B | U); break;              // PHP pushes B = 1
        case 0x68: {                                              // PLA
            read(PC);
            read(0x0100 + SP);  // dummy read while incrementing SP
            A = pull();
            ZN(A);
            break;
        }
        case 0x28: {                                              // PLP
            read(PC);
            read(0x0100 + SP);
            uint8_t value = pull();
            P = (value & ~B) | U;
            break;
        }

        // ================= JUMPS / SUBROUTINES =================
        case 0x4C: PC = fetch16(); break;                         // JMP abs
        case 0x6C: {                                              // JMP (ind)
            uint16_t ptr = fetch16();
            uint16_t lo = read(ptr);
            // 6502 bug: the high byte comes from the same page ($xxFF wraps to $xx00)
            uint16_t hi = read((ptr & 0xFF00) | ((ptr + 1) & 0x00FF));
            PC = (hi << 8) | lo;
            break;
        }
        case 0x20: {                                              // JSR
            uint16_t lo = fetch();
            read(0x0100 + SP);                  // internal cycle
            push((PC >> 8) & 0xFF);             // PC now points at the high byte = return - 1
            push(PC & 0xFF);
            uint16_t hi = read(PC);
            PC = (hi << 8) | lo;
            break;
        }
        case 0x60: {                                              // RTS
            read(PC);
            read(0x0100 + SP);
            uint16_t lo = pull();
            uint16_t hi = pull();
            PC = (hi << 8) | lo;
            read(PC);                           // increment cycle
            PC++;
            break;
        }
        case 0x40: {                                              // RTI
            read(PC);
            read(0x0100 + SP);
            P = (pull() & ~B) | U;
            uint16_t lo = pull();
            uint16_t hi = pull();
            PC = (hi << 8) | lo;
            break;
        }
        case 0x00: interrupt(0xFFFE, true); break;                // BRK

        // ================= FLAGS =================
        case 0x18: IMP([&]{ SetFlag(C, false); }); break;   // CLC
        case 0x38: IMP([&]{ SetFlag(C, true);  }); break;   // SEC
        case 0x58: IMP([&]{ SetFlag(I, false); }); break;   // CLI
        case 0x78: IMP([&]{ SetFlag(I, true);  }); break;   // SEI
        case 0xB8: IMP([&]{ SetFlag(V, false); }); break;   // CLV
        case 0xD8: IMP([&]{ SetFlag(D, false); }); break;   // CLD
        case 0xF8: IMP([&]{ SetFlag(D, true);  }); break;   // SED

        case 0xEA: IMP([&]{}); break;                       // NOP

        // =====================================================================
        // UNOFFICIAL OPCODES
        // Not documented by MOS, but they are a side effect of how the 6502 decodes
        // instructions and behave consistently. A few games and many test ROMs use them.
        // =====================================================================

        // NOPs of every size (multi-byte ones still perform their reads)
        case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA:
            IMP([&]{}); break;
        case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2:
            R(IMM, NOP); break;
        case 0x04: case 0x44: case 0x64:
            R(ZP0, NOP); break;
        case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4:
            R(ZPX, NOP); break;
        case 0x0C:
            R(ABS, NOP); break;
        case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:
            R(ABX, NOP); break;

        // LAX: LDA + LDX
        case 0xA7: R(ZP0, LAX); break;
        case 0xB7: R(ZPY, LAX); break;
        case 0xAF: R(ABS, LAX); break;
        case 0xBF: R(ABY, LAX); break;
        case 0xA3: R(IZX, LAX); break;
        case 0xB3: R(IZY, LAX); break;
        case 0xAB: R(IMM, LAX); break;  // "unstable" on some chips, behaves as LAX #imm on most NESes

        // SAX: store A & X
        case 0x87: W(ZP0, A & X); break;
        case 0x97: W(ZPY, A & X); break;
        case 0x8F: W(ABS, A & X); break;
        case 0x83: W(IZX, A & X); break;

        // SLO: ASL memory, then ORA
        case 0x07: RMW(ZP0, SLO); break;
        case 0x17: RMW(ZPX, SLO); break;
        case 0x0F: RMW(ABS, SLO); break;
        case 0x1F: RMW(ABX, SLO); break;
        case 0x1B: RMW(ABY, SLO); break;
        case 0x03: RMW(IZX, SLO); break;
        case 0x13: RMW(IZY, SLO); break;

        // RLA: ROL memory, then AND
        case 0x27: RMW(ZP0, RLA); break;
        case 0x37: RMW(ZPX, RLA); break;
        case 0x2F: RMW(ABS, RLA); break;
        case 0x3F: RMW(ABX, RLA); break;
        case 0x3B: RMW(ABY, RLA); break;
        case 0x23: RMW(IZX, RLA); break;
        case 0x33: RMW(IZY, RLA); break;

        // SRE: LSR memory, then EOR
        case 0x47: RMW(ZP0, SRE); break;
        case 0x57: RMW(ZPX, SRE); break;
        case 0x4F: RMW(ABS, SRE); break;
        case 0x5F: RMW(ABX, SRE); break;
        case 0x5B: RMW(ABY, SRE); break;
        case 0x43: RMW(IZX, SRE); break;
        case 0x53: RMW(IZY, SRE); break;

        // RRA: ROR memory, then ADC
        case 0x67: RMW(ZP0, RRA); break;
        case 0x77: RMW(ZPX, RRA); break;
        case 0x6F: RMW(ABS, RRA); break;
        case 0x7F: RMW(ABX, RRA); break;
        case 0x7B: RMW(ABY, RRA); break;
        case 0x63: RMW(IZX, RRA); break;
        case 0x73: RMW(IZY, RRA); break;

        // DCP: DEC memory, then CMP
        case 0xC7: RMW(ZP0, DCP); break;
        case 0xD7: RMW(ZPX, DCP); break;
        case 0xCF: RMW(ABS, DCP); break;
        case 0xDF: RMW(ABX, DCP); break;
        case 0xDB: RMW(ABY, DCP); break;
        case 0xC3: RMW(IZX, DCP); break;
        case 0xD3: RMW(IZY, DCP); break;

        // ISB (ISC): INC memory, then SBC
        case 0xE7: RMW(ZP0, ISB); break;
        case 0xF7: RMW(ZPX, ISB); break;
        case 0xEF: RMW(ABS, ISB); break;
        case 0xFF: RMW(ABX, ISB); break;
        case 0xFB: RMW(ABY, ISB); break;
        case 0xE3: RMW(IZX, ISB); break;
        case 0xF3: RMW(IZY, ISB); break;

        // Immediate combos
        case 0xEB: R(IMM, SBC); break;                                          // SBC #imm (same as $E9)
        case 0x0B: case 0x2B:                                                   // ANC: AND, C = bit 7
            R(IMM, [&](uint8_t v){ A &= v; ZN(A); SetFlag(C, A & 0x80); }); break;
        case 0x4B:                                                              // ALR: AND, then LSR A
            R(IMM, [&](uint8_t v){ A = lsr(A & v); }); break;
        case 0x6B:                                                              // ARR: AND, then ROR A with odd flags
            R(IMM, [&](uint8_t v){
                A = ((A & v) >> 1) | (GetFlag(C) ? 0x80 : 0x00);
                ZN(A);
                SetFlag(C, A & 0x40);
                SetFlag(V, ((A >> 6) ^ (A >> 5)) & 0x01);
            }); break;
        case 0xCB:                                                              // AXS: X = (A & X) - imm
            R(IMM, [&](uint8_t v){
                uint8_t ax = A & X;
                SetFlag(C, ax >= v);
                X = ax - v;
                ZN(X);
            }); break;
        case 0x8B:                                                              // XAA: unstable, common model
            R(IMM, [&](uint8_t v){ A = (A | 0xEE) & X & v; ZN(A); }); break;

        // Stores that AND with the address high byte + 1
        case 0x9C: SH(ABX, Y); break;                                           // SHY
        case 0x9E: SH(ABY, X); break;                                           // SHX
        case 0x9F: SH(ABY, A & X); break;                                       // SHA abs,Y
        case 0x93: SH(IZY, A & X); break;                                       // SHA (ind),Y
        case 0x9B: SP = A & X; SH(ABY, SP); break;                              // TAS
        case 0xBB:                                                              // LAS
            R(ABY, [&](uint8_t v){ A = X = SP = v & SP; ZN(A); }); break;

        // KIL / JAM: the CPU locks up until reset
        case 0x02: case 0x12: case 0x22: case 0x32: case 0x42: case 0x52:
        case 0x62: case 0x72: case 0x92: case 0xB2: case 0xD2: case 0xF2:
            jammed = true;
            break;
    }
}
