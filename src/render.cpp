#include <iostream>
#include <string>
#include <SDL2/SDL.h>
#include "bus.h"
#include "cartridge.h"

// Keyboard -> NES controller 1
static uint8_t ReadKeyboard() {
    const Uint8* keys = SDL_GetKeyboardState(nullptr);
    uint8_t state = 0x00;
    if (keys[SDL_SCANCODE_X])      state |= BTN_A;
    if (keys[SDL_SCANCODE_Z])      state |= BTN_B;
    if (keys[SDL_SCANCODE_RSHIFT]) state |= BTN_SELECT;
    if (keys[SDL_SCANCODE_RETURN]) state |= BTN_START;
    if (keys[SDL_SCANCODE_UP])     state |= BTN_UP;
    if (keys[SDL_SCANCODE_DOWN])   state |= BTN_DOWN;
    if (keys[SDL_SCANCODE_LEFT])   state |= BTN_LEFT;
    if (keys[SDL_SCANCODE_RIGHT])  state |= BTN_RIGHT;
    return state;
}

int main(int argc, char* argv[]) {
    std::string rom_path = (argc > 1) ? argv[1] : "nestest.nes";

    Cartridge cart(rom_path);
    if (!cart.romLoad) {
        std::cerr << "Failed to load " << rom_path << "\n";
        std::cerr << "Usage: " << argv[0] << " <rom.nes>\n";
        return 1;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::cerr << "SDL_Init Error: " << SDL_GetError() << "\n";
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow(
        "NES Emulator - Pattern Table Debug",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        256 * 3, 240 * 3, SDL_WINDOW_SHOWN
    );
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_Texture* texture = SDL_CreateTexture(
        renderer,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        256, 240
    );

    Bus bus;
    bus.ConnectCartridge(&cart);
    bus.Reset();

    uint8_t pattern_table = 0; // TAB toggles between the left and right table
    bool running = true;
    SDL_Event event;

    while (running) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                if (event.key.keysym.sym == SDLK_ESCAPE) running = false;
                if (event.key.keysym.sym == SDLK_TAB)    pattern_table ^= 1;
                if (event.key.keysym.sym == SDLK_r)      bus.Reset();
            }
        }

        bus.controller[0] = ReadKeyboard();

        // Run the whole console until the PPU finishes a frame (~29780 CPU cycles)
        while (!bus.ppu.frame_complete) {
            bus.Clock();
        }
        bus.ppu.frame_complete = false;

        // Background/sprite rendering isn't implemented yet, so show the pattern table
        bus.ppu.drawDebugPatterntable(pattern_table);

        SDL_UpdateTexture(texture, nullptr, bus.ppu.screen_pixels.data(), 256 * sizeof(uint32_t));
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
    }

    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    return 0;
}
