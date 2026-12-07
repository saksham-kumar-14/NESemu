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
        "NESemu",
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
    SDL_Texture* pattern_texture = SDL_CreateTexture(
        renderer,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        128, 128
    );

    Bus bus;
    bus.ConnectCartridge(&cart);
    bus.Reset();

    // TAB cycles: game screen -> pattern table 0 -> pattern table 1 -> game screen
    // P cycles the palette used to colour the pattern table view
    enum View { GAME, PATTERN_0, PATTERN_1 } view = GAME;
    uint8_t debug_palette = 0;
    bool running = true;
    SDL_Event event;

    while (running) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                if (event.key.keysym.sym == SDLK_ESCAPE) running = false;
                if (event.key.keysym.sym == SDLK_TAB)    view = View((view + 1) % 3);
                if (event.key.keysym.sym == SDLK_p)      debug_palette = (debug_palette + 1) % 4;
                if (event.key.keysym.sym == SDLK_r)      bus.SoftReset();
            }
        }

        bus.controller[0] = ReadKeyboard();

        // Run the whole console until the PPU finishes a frame (~29780 CPU cycles)
        while (!bus.ppu.frame_complete) {
            bus.Step();
        }
        bus.ppu.frame_complete = false;

        SDL_RenderClear(renderer);
        if (view == GAME) {
            SDL_UpdateTexture(texture, nullptr, bus.ppu.screen_pixels.data(), 256 * sizeof(uint32_t));
            SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        } else {
            bus.ppu.drawDebugPatterntable(view == PATTERN_0 ? 0 : 1, debug_palette);
            SDL_UpdateTexture(pattern_texture, nullptr, bus.ppu.pattern_pixels.data(), 128 * sizeof(uint32_t));
            SDL_RenderCopy(renderer, pattern_texture, nullptr, nullptr);
        }
        SDL_RenderPresent(renderer);
    }

    // Battery-backed games (Zelda, Final Fantasy...) keep their save in PRG-RAM
    if (cart.battery && cart.SaveBattery()) {
        std::cout << "Saved " << cart.savePath << "\n";
    }

    SDL_DestroyTexture(pattern_texture);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    return 0;
}
