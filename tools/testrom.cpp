// Headless runner for test ROMs.
//
// Most modern NES test ROMs report through cartridge RAM:
//   $6001-$6003  signature DE B0 61 once the protocol is active
//   $6000        status: $80 = still running, $81 = press reset (after >= 100ms),
//                anything below $80 = finished, 0 means passed, otherwise the error code
//   $6004...     zero-terminated text output (what the ROM would print on screen)
//
// Older test ROMs only print their result on screen. With --screen the ROM runs for
// max_seconds, then the visible nametable is read as text (these ROMs use ASCII tile
// numbers); it passes if the text says "passed" and doesn't say "fail".
//
// usage: nes_testrom [--screen] <rom.nes> [max_seconds]
// exit code: 0 passed, 1 failed, 2 timed out / no protocol, 3 could not load
#include "bus.h"
#include "cartridge.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>

static constexpr int FRAMES_PER_SECOND = 60;

static void runFrame(Bus& bus) {
    while (!bus.ppu.frame_complete) bus.Step();
    bus.ppu.frame_complete = false;
}

static bool hasSignature(Bus& bus) {
    return bus.cpuRead(0x6001) == 0xDE && bus.cpuRead(0x6002) == 0xB0 && bus.cpuRead(0x6003) == 0x61;
}

static std::string readText(Bus& bus) {
    std::string text;
    for (uint16_t addr = 0x6004; addr < 0x7FFF; ++addr) {
        uint8_t c = bus.cpuRead(addr);
        if (c == 0) break;
        text += (char)c;
    }
    return text;
}

// Nametable 0 as text: one line per tile row, trailing blanks removed
static std::string screenText(Bus& bus) {
    std::string text;
    for (int row = 0; row < 30; ++row) {
        std::string line;
        for (int col = 0; col < 32; ++col) {
            uint8_t tile = bus.ppu.peek(0x2000 + row * 32 + col);
            line += (tile >= 0x20 && tile < 0x7F) ? (char)tile : ' ';
        }
        line.erase(line.find_last_not_of(' ') + 1);
        if (!line.empty()) text += line + "\n";
    }
    return text;
}

static int screenMode(Bus& bus, int max_seconds) {
    for (int frame = 0; frame < max_seconds * FRAMES_PER_SECOND; ++frame) runFrame(bus);
    std::string text = screenText(bus);
    std::cout << text;
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    if (lower.find("fail") != std::string::npos) {
        std::cout << "FAILED\n";
        return 1;
    }
    if (lower.find("passed") != std::string::npos) {
        std::cout << "PASSED\n";
        return 0;
    }
    std::cout << "TIMED OUT after " << max_seconds << "s (no result on screen)\n";
    return 2;
}

int main(int argc, char* argv[]) {
    bool screen = false;
    if (argc > 1 && std::strcmp(argv[1], "--screen") == 0) {
        screen = true;
        argv++;
        argc--;
    }
    if (argc < 2) {
        std::cerr << "usage: nes_testrom [--screen] <rom.nes> [max_seconds]\n";
        return 3;
    }
    int max_seconds = (argc > 2) ? std::atoi(argv[2]) : 30;

    Cartridge cart(argv[1]);
    if (!cart.romLoad) return 3;

    Bus bus;
    bus.ConnectCartridge(&cart);
    bus.Reset();

    if (screen) return screenMode(bus, max_seconds);

    int reset_countdown = -1; // frames left before pressing reset

    for (int frame = 0; frame < max_seconds * FRAMES_PER_SECOND; ++frame) {
        runFrame(bus);
        if (!hasSignature(bus)) continue;

        uint8_t status = bus.cpuRead(0x6000);
        if (status == 0x80) continue;           // still running

        if (status == 0x81) {                   // test asks for the reset button
            if (reset_countdown < 0) reset_countdown = 10;
            if (--reset_countdown == 0) {
                bus.SoftReset();
                reset_countdown = -1;
            }
            continue;
        }

        std::string text = readText(bus);
        std::cout << text;
        if (!text.empty() && text.back() != '\n') std::cout << "\n";
        if (status == 0x00) {
            std::cout << "PASSED\n";
            return 0;
        }
        std::cout << "FAILED (code " << (int)status << ")\n";
        return 1;
    }

    if (hasSignature(bus)) std::cout << readText(bus) << "\n";
    std::cout << "TIMED OUT after " << max_seconds << "s"
              << (hasSignature(bus) ? "" : " (no $6000 result protocol)") << "\n";
    return 2;
}
