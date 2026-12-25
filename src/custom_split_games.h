/*
 * Sofle V2 Extensible Split-Screen Game Engine (BLE Global Bus Sync)
 *
 * Modular architecture for Left (Black / Central) <-> Right (White / Peripheral)
 * interactive 32x128 vertical OLED games:
 *   - Game 1 (Key '1'): Split Dice (5D Liar's Dice w/ Cup Hide+Open, 2D Battle, 1D Battle)
 *   - Game 2 (Key '2'): Cross-Screen Badminton (full 64x114 virtual court across both halves)
 *   - Future games: simply add an enum entry + tick/key/render handlers!
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define GAME_BUS_CMD_BASE 0x4000u

enum split_game_id {
    GAME_DICE      = 0,
    GAME_BADMINTON = 1,
    GAME_COUNT     = 2
};

typedef void (*game_set_px_fn)(int x, int y, bool on);

/* Called by Central when entering/exiting the GAME keymap layer */
void custom_games_set_active(bool active);

/* True on BOTH halves while Game Mode is active */
bool custom_games_is_active(void);

/* Forward key press/release (global Sofle position 0..59) */
void custom_games_on_key(uint32_t position, bool pressed);

/* Called by global behavior bus (src/custom_rgb_behavior.c) on BOTH halves */
void custom_games_on_bus_packet(uint8_t cmd, uint32_t payload);

/* Called at 20 FPS (50ms) while active; returns true if screen needs redraw */
bool custom_games_tick(void);

/* Render current active game directly onto 32x128 1-bit framebuffer */
void custom_games_render(game_set_px_fn set_px);

/* Provided by src/custom_rgb_behavior.c & src/custom_rgb_effects.c */
const char *custom_global_bus_dev_name(void);
void custom_rgb_trigger_celebration(uint16_t hue);
