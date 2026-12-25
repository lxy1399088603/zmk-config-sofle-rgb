/*
 * Sofle V2 Extensible Split-Screen & Per-Key RGB Game Engine (BLE Global Bus Sync)
 *
 * 7 Built-in 2-Player Split Games (Key '1'..'7', LOWER+G enter, ESC exit):
 *   - Game 1 ('1'): Split Dice (5D Liar's Dice w/ Cup Hide+Open, 2D Battle, 1D Duel)
 *   - Game 2 ('2'): Western Quick-Draw Duel (hardware ms reaction timer + RGB white flash)
 *   - Game 3 ('3'): Pass the Bomb (random key defuse + escalating red RGB strobe)
 *   - Game 4 ('4'): Full-Key RGB Minefield (23 lit keys/side, 1..3 hidden mines/side)
 *   - Game 5 ('5'): Full-Key RGB Whack-a-Mole (30s 23-key frantic battle)
 *   - Game 6 ('6'): RGB Simon Says Memory Master (mirror 3x3 colorful sequence duel)
 *   - Game 7 ('7'): Blind Stopwatch Duel (5.00s/7.77s/10.00s blind count, 0.01s accuracy)
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/drivers/led_strip.h>

#define GAME_BUS_CMD_BASE 0x4000u

enum split_game_id {
    GAME_DICE  = 0,
    GAME_DUEL  = 1,
    GAME_BOMB  = 2,
    GAME_MINE  = 3,
    GAME_MOLE  = 4,
    GAME_SIMON = 5,
    GAME_TIME  = 6,
    GAME_COUNT = 7
};

typedef void (*game_set_px_fn)(int x, int y, bool on);

/* Called by Central when entering/exiting the GAME keymap layer */
void custom_games_set_active(bool active);

/* True on BOTH halves while Game Mode is active */
bool custom_games_is_active(void);

/* True when current game wants full per-key RGB LED control (keeps LEDs active even if RGB was OFF) */
bool custom_games_needs_rgb(void);

/* Optional 30 FPS per-key + underglow RGB override for lighting-driven games; returns true if handled */
bool custom_games_override_rgb(struct led_rgb *pixels, uint8_t max_val, uint32_t anim_tick);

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
int8_t custom_rgb_pos_to_led(uint32_t pos);
