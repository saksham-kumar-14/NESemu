#include <emscripten/emscripten.h>
#include <array>
#include <cstdint>
#include <memory>
#include "bus.h"
#include "cartridge.h"

namespace {
std::unique_ptr<Cartridge> cart;
std::unique_ptr<Bus> bus;
std::array<uint8_t, 256 * 240 * 4> rgba{};
}

extern "C" {

EMSCRIPTEN_KEEPALIVE int nes_load(const uint8_t* data, int size) {
    auto newCart = std::make_unique<Cartridge>(data, (size_t)size);
    if (!newCart->romLoad) return 0;

    cart = std::move(newCart);
    bus = std::make_unique<Bus>();
    bus->ConnectCartridge(cart.get());
    bus->Reset();
    rgba.fill(0);
    return 1;
}

EMSCRIPTEN_KEEPALIVE void nes_reset() {
    if (bus) bus->SoftReset();
}

EMSCRIPTEN_KEEPALIVE void nes_frame() {
    if (!bus) return;
    while (!bus->ppu.frame_complete) bus->Step();
    bus->ppu.frame_complete = false;

    const auto& px = bus->ppu.screen_pixels;
    for (size_t i = 0; i < px.size(); ++i) {
        rgba[i * 4 + 0] = (px[i] >> 16) & 0xFF;
        rgba[i * 4 + 1] = (px[i] >> 8) & 0xFF;
        rgba[i * 4 + 2] = px[i] & 0xFF;
        rgba[i * 4 + 3] = 0xFF;
    }
}

EMSCRIPTEN_KEEPALIVE uint8_t* nes_framebuffer() {
    return rgba.data();
}

EMSCRIPTEN_KEEPALIVE void nes_set_buttons(int pad, int buttons) {
    if (bus && (pad == 0 || pad == 1)) bus->controller[pad] = (uint8_t)buttons;
}

EMSCRIPTEN_KEEPALIVE int nes_mapper() {
    return cart ? cart->mapperID : -1;
}

EMSCRIPTEN_KEEPALIVE int nes_has_battery() {
    return cart && cart->battery ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE uint8_t* nes_save_ptr() {
    return cart ? cart->PRGRam.data() : nullptr;
}

EMSCRIPTEN_KEEPALIVE int nes_save_size() {
    return cart ? (int)cart->PRGRam.size() : 0;
}

}
