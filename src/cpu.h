#pragma once
#include <cstdint>
#include <vector>
#include <iostream>

class Bus;

class CPU6502 {
public:
    uint8_t A = 0x00;
    uint8_t X = 0x00;
    uint8_t Y = 0x00;
    uint8_t SP = 0xFD;
    uint16_t PC = 0x0000;
    uint8_t P = 0x24;

    CPU6502();

    void Reset();       // Power on: clear registers, load PC from $FFFC
    void SoftReset();   // Reset button: SP -= 3, I set, A/X/Y kept, load PC from $FFFC
    void NMI();         // Runs the 7-cycle NMI sequence now (hardware uses nmi_pending instead)
    void IRQ();         // Runs the 7-cycle IRQ sequence now if I is clear (hardware uses irq_line)
    void LoadProgram(const std::vector<uint8_t>& program, uint16_t startAddr);

    // Runs one whole instruction (or interrupt, or OAM DMA). Every bus access inside it
    // first advances the rest of the system by one CPU cycle, so reads and writes happen
    // on the same cycle as on real hardware. Returns the number of cycles taken.
    uint16_t Step();

    // Cycle-countdown wrapper around Step() for code that wants one call per cycle:
    // the first call runs the instruction, the following calls just count its cycles down.
    void Clock();
    void Run();         // Clock() until a BRK has executed (small unit tests only)

    // Advances the system by one CPU cycle without a bus access (also used by OAM DMA)
    void Tick();

    void integrateBus(Bus* b){
        bus = b;
    }

    bool GetFlag(uint8_t bit);

    // Interrupt lines driven by other hardware (PPU, mappers, APU).
    bool nmi_pending = false;   // Edge triggered: set once per NMI, cleared when serviced
    bool irq_line = false;      // Level triggered: stays asserted until the source acknowledges it

    // Called by the Bus at the start of every cycle. The 6502 decides whether to take an
    // interrupt from what it saw before the last cycle of an instruction, so the latest
    // sample when an instruction ends is the one that counts.
    void PollInterrupts();

    bool jammed = false;        // A KIL/JAM opcode stopped the CPU (only reset recovers)

    // clock cycles
    uint16_t cycles = 0;        // Cycles of the current instruction still to count down in Clock()
    uint64_t total_cycles = 0;  // Every CPU cycle since power on

    std::string GetDebugString();   // for diagnostic logging

private:
    // Addressing modes
    enum Mode : uint8_t {
        IMM,    // #$nn
        ZP0,    // $nn
        ZPX,    // $nn,X
        ZPY,    // $nn,Y
        ABS,    // $nnnn
        ABX,    // $nnnn,X
        ABY,    // $nnnn,Y
        IZX,    // ($nn,X)
        IZY,    // ($nn),Y
        ACC,    // A (accumulator, read-modify-write only)
    };

    void Execute(uint8_t opcode);

    // One bus cycle each
    uint8_t read(uint16_t addr);
    void write(uint16_t addr, uint8_t data);
    uint8_t fetch();                // read(PC++)
    uint16_t fetch16();
    void push(uint8_t data);
    uint8_t pull();

    // Effective address for read instructions: indexed modes add a dummy read and a
    // cycle only when the index crosses a page.
    uint16_t addrRead(Mode mode);
    // Effective address for write / read-modify-write instructions: indexed modes always
    // spend the extra cycle on a dummy read from the not-yet-fixed address.
    uint16_t addrWrite(Mode mode);

    // BRK / NMI / IRQ: push PC and P, set I, jump through `vector`
    void interrupt(uint16_t vector, bool brk);

    void SetFlag(uint8_t bit, bool value);

    bool nmi_poll = false;      // nmi_pending as sampled at the start of the latest cycle
    bool irq_poll = false;      // irq_line && !I as sampled at the start of the latest cycle

    Bus* bus = nullptr;
};
