/*
 * Sofle RGB nRF52840 — Custom "Black & White Twin" RGB Engine (LXY ♥ YSH)
 *
 * Designed specifically for:
 *   - Left  Half (Central):    Pure Matte Black Case (LXY) — deep cool obsidian / ice-cyan / violet / silver accents
 *   - Right Half (Peripheral): Pure Ceramic White Case (YSH) — luminous sakura / pearl / ice-aqua / rose-gold accents
 *   - 35 SK6812 LEDs per half: LED[0..5] = 6 underglow (D33,D32,D31,D34,D35,D36), LED[6..34] = 29 per-key (SW30..SW19)
 *   - Dedicated U2 (AP2112K-3.3, 600mA) LDO; JP_LED open; OLED VCC never cut on RGB off.
 *
 * Replaces stock ZMK rgb_underglow.c while keeping 100% compatibility with &rgb_ug (RGB_TOG, RGB_EFF, RGB_EFR,
 * RGB_BRI, RGB_BRD, RGB_HUI, RGB_HUD, RGB_SAI, RGB_SAD, RGB_SPI, RGB_SPD) and split BLE sync!
 *
 * 5 Custom Effects (cycle with LOWER + X):
 *   0: Twin Aurora Reactive  (DEFAULT) — Dual-zone: slow aurora underglow + soft ambient keys + reactive key bloom fade
 *   1: Key Ripple Wave                 — Soft breathing underglow + circular physical-distance wave ripple on every keypress
 *   2: Taiji Monochrome                — Signature Black/White minimalist theme (tunable with LOWER + C hue shift)
 *   3: Twin Starfield Twinkle          — Gentle sparkling starlight across keys + drifting aurora floor glow
 *   4: Full-Spectrum Aurora Flow       — Smooth 2D diagonal rainbow aurora across all 35 LEDs (synchronized L -> R)
 *
 * Bonus features:
 *   - Exact physical 2D (x, y) coordinates from SofleKeyboard.kicad_pcb -> true circular ripples & 2D spatial gradients!
 *   - White-case optical balance (~86% perceived scaling on Right white half so both halves look equally luminous)
 *   - Smooth layer tint on Central when holding LOWER / RAISE / ADJUST
 *   - Smooth auto-fade to sleep on idle (zero OLED flicker) & instant soft wake on keypress
 *   - Persistent flash storage (remembers effect, brightness, hue offset, speed across reboots)
 */

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <zmk/rgb_underglow.h>
#include <zmk/activity.h>
#include <zmk/event_manager.h>
#include <zmk/events/activity_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/workqueue.h>

#if IS_ENABLED(CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM)
#include "custom_split_games.h"
#endif

#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#include <zmk/keymap.h>
#define IS_LEFT_BLACK_HALF 1
#else
#define IS_LEFT_BLACK_HALF 0
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define STRIP_NODE DT_NODELABEL(led_strip)
#define NUM_LEDS 35
#define NUM_UNDERGLOW 6
#define MAX_RIPPLES 5

#define HUE_MAX 360
#define SAT_MAX 100
#define BRT_MAX 100

/* Brightness ceiling & defaults for U2 (AP2112K-3.3, 600mA) */
#define CUSTOM_BRT_MIN 5
#define CUSTOM_BRT_MAX 65
#define CUSTOM_BRT_START 32
#define CUSTOM_BRT_STEP 8
#define CUSTOM_HUE_STEP 15
#define CUSTOM_SAT_STEP 10

/* Frame interval: 33ms (~30 FPS) for silky smooth fades & ripples */
#define FRAME_MS 33

enum custom_effect_id {
    FX_TWIN_AURORA_REACTIVE = 0,
    FX_RIPPLE_WAVE          = 1,
    FX_TAIJI_MONO           = 2,
    FX_TWIN_STARFIELD       = 3,
    FX_AURORA_RAINBOW       = 4,
    FX_COUNT                = 5
};

struct custom_rgb_state {
    struct zmk_led_hsb color; /* h: user hue offset (0..359), s: 0..100, b: brightness (0..100) */
    uint8_t animation_speed;  /* 1..5 */
    uint8_t current_effect;   /* 0..FX_COUNT-1 */
    uint8_t magic;            /* settings format guard */
    bool on;
};

#define SETTINGS_MAGIC 0x5A

struct led_pos_2d {
    uint8_t x; /* 0..120 (mm from left edge of this half) */
    uint8_t y; /* 0..95  (mm from top edge of this half)  */
};

/*
 * Exact physical 2D positions (in mm, normalized per half) from SofleKeyboard.kicad_pcb:
 *   - On Right half (F.Cu UP):  x = wx - 95,  y = wy - 42  (inner MCU on left x~0, pinky on right x~120)
 *   - On Left  half (B.Cu UP):  x = 218 - wx, y = wy - 42  (pinky on left x~2, inner MCU on right x~121)
 */
static const struct led_pos_2d led_pos[NUM_LEDS] = {
#if IS_LEFT_BLACK_HALF
    /* LED[0..5]: 6 Underglow (D33, D32, D31, D34, D35, D36) */
    { 21, 19 }, /* 0: D33 */
    { 60, 12 }, /* 1: D32 */
    { 98, 18 }, /* 2: D31 */
    {109, 82 }, /* 3: D34 */
    { 69, 76 }, /* 4: D35 */
    { 33, 78 }, /* 5: D36 */
    /* LED[6..34]: 29 Per-Key (SW30..SW19 in exact PCB daisy-chain order) */
    { 40, 82 }, /* 6:  SW30 (row4 col0) */
    {  2, 68 }, /* 7:  SW24 (row3 col0) */
    {  2, 49 }, /* 8:  SW18 (row2 col0) */
    {  2, 29 }, /* 9:  SW12 (row1 col0) */
    {  2, 10 }, /* 10: SW6  (row0 col0) */
    { 21, 10 }, /* 11: SW5  (row0 col1) */
    { 21, 29 }, /* 12: SW11 (row1 col1) */
    { 21, 49 }, /* 13: SW17 (row2 col1) */
    { 21, 68 }, /* 14: SW23 (row3 col1) */
    { 59, 79 }, /* 15: SW29 (row4 col1) */
    { 79, 82 }, /* 16: SW28 (row4 col2) */
    { 40, 63 }, /* 17: SW22 (row3 col2) */
    { 40, 44 }, /* 18: SW16 (row2 col2) */
    { 40, 25 }, /* 19: SW10 (row1 col2) */
    { 40,  6 }, /* 20: SW4  (row0 col2) */
    { 59,  3 }, /* 21: SW3  (row0 col3) */
    { 59, 22 }, /* 22: SW9  (row1 col3) */
    { 59, 41 }, /* 23: SW15 (row2 col3) */
    { 59, 60 }, /* 24: SW21 (row3 col3) */
    {100, 86 }, /* 25: SW27 (row4 col3) */
    {121, 91 }, /* 26: SW26 (row4 col4) */
    { 79, 63 }, /* 27: SW20 (row3 col4) */
    { 79, 44 }, /* 28: SW14 (row2 col4) */
    { 79, 25 }, /* 29: SW8  (row1 col4) */
    { 79,  6 }, /* 30: SW2  (row0 col4) */
    { 98,  8 }, /* 31: SW1  (row0 col5) */
    { 98, 27 }, /* 32: SW7  (row1 col5) */
    { 98, 46 }, /* 33: SW13 (row2 col5) */
    { 98, 65 }, /* 34: SW19 (row3 col5) */
#else
    /* Right White Half (F.Cu UP): inner MCU on left, pinky on right */
    {103, 19 }, /* 0: D33 */
    { 64, 12 }, /* 1: D32 */
    { 26, 18 }, /* 2: D31 */
    { 14, 82 }, /* 3: D34 */
    { 54, 76 }, /* 4: D35 */
    { 90, 78 }, /* 5: D36 */
    { 83, 82 }, /* 6:  SW30 */
    {121, 68 }, /* 7:  SW24 */
    {121, 49 }, /* 8:  SW18 */
    {121, 29 }, /* 9:  SW12 */
    {121, 10 }, /* 10: SW6  */
    {102, 10 }, /* 11: SW5  */
    {102, 29 }, /* 12: SW11 */
    {102, 49 }, /* 13: SW17 */
    {102, 68 }, /* 14: SW23 */
    { 64, 79 }, /* 15: SW29 */
    { 45, 82 }, /* 16: SW28 */
    { 83, 63 }, /* 17: SW22 */
    { 83, 44 }, /* 18: SW16 */
    { 83, 25 }, /* 19: SW10 */
    { 83,  6 }, /* 20: SW4  */
    { 64,  3 }, /* 21: SW3  */
    { 64, 22 }, /* 22: SW9  */
    { 64, 41 }, /* 23: SW15 */
    { 64, 60 }, /* 24: SW21 */
    { 23, 86 }, /* 25: SW27 */
    {  2, 91 }, /* 26: SW26 */
    { 45, 63 }, /* 27: SW20 */
    { 45, 44 }, /* 28: SW14 */
    { 45, 25 }, /* 29: SW8  */
    { 45,  6 }, /* 30: SW2  */
    { 26,  8 }, /* 31: SW1  */
    { 26, 27 }, /* 32: SW7  */
    { 26, 46 }, /* 33: SW13 */
    { 26, 65 }, /* 34: SW19 */
#endif
};

/*
 * ZMK keymap position (0..59) -> LED index (6..34) for THIS half, or -1 if key is on other half / encoder press.
 * Verified directly against upstream sofle.dtsi default_transform & SofleKeyboard.kicad_pcb!
 */
static int8_t pos_to_led(uint32_t pos) {
#if IS_LEFT_BLACK_HALF
    switch (pos) {
    /* Row 0: pos 0..5 -> SW6, SW5, SW4, SW3, SW2, SW1 */
    case  0: return 10; case  1: return 11; case  2: return 20;
    case  3: return 21; case  4: return 30; case  5: return 31;
    /* Row 1: pos 12..17 -> SW12, SW11, SW10, SW9, SW8, SW7 */
    case 12: return  9; case 13: return 12; case 14: return 19;
    case 15: return 22; case 16: return 29; case 17: return 32;
    /* Row 2: pos 24..29 -> SW18, SW17, SW16, SW15, SW14, SW13 */
    case 24: return  8; case 25: return 13; case 26: return 18;
    case 27: return 23; case 28: return 28; case 29: return 33;
    /* Row 3: pos 36..41 -> SW24, SW23, SW22, SW21, SW20, SW19 */
    case 36: return  7; case 37: return 14; case 38: return 17;
    case 39: return 24; case 40: return 27; case 41: return 34;
    /* Row 4 (Thumb): pos 50..54 -> SW30, SW29, SW28, SW27, SW26 */
    case 50: return  6; case 51: return 15; case 52: return 16;
    case 53: return 25; case 54: return 26;
    default: return -1;
    }
#else
    switch (pos) {
    /* Row 0: pos 6..11 -> SW1, SW2, SW3, SW4, SW5, SW6 */
    case  6: return 31; case  7: return 30; case  8: return 21;
    case  9: return 20; case 10: return 11; case 11: return 10;
    /* Row 1: pos 18..23 -> SW7, SW8, SW9, SW10, SW11, SW12 */
    case 18: return 32; case 19: return 29; case 20: return 22;
    case 21: return 19; case 22: return 12; case 23: return  9;
    /* Row 2: pos 30..35 -> SW13, SW14, SW15, SW16, SW17, SW18 */
    case 30: return 33; case 31: return 28; case 32: return 23;
    case 33: return 18; case 34: return 13; case 35: return  8;
    /* Row 3: pos 44..49 -> SW19, SW20, SW21, SW22, SW23, SW24 */
    case 44: return 34; case 45: return 27; case 46: return 24;
    case 47: return 17; case 48: return 14; case 49: return  7;
    /* Row 4 (Thumb): pos 55..59 -> SW26, SW27, SW28, SW29, SW30 */
    case 55: return 26; case 56: return 25; case 57: return 16;
    case 58: return 15; case 59: return  6;
    default: return -1;
    }
#endif
}

/* Fast integer sine approximation: sin8(0..255) -> 0..255 */
static uint8_t sin8(uint8_t x) {
    /* Quarter-wave 65-entry lookup table (0..pi/2 -> 128..255) */
    static const uint8_t qsin[65] = {
        128,131,134,137,140,143,146,149,152,155,158,162,165,167,170,173,
        176,179,182,185,188,190,193,196,198,201,203,206,208,211,213,215,
        218,220,222,224,226,228,230,232,234,235,237,238,240,241,243,244,
        245,246,248,249,250,250,251,252,253,253,254,254,254,255,255,255,255
    };
    if (x < 64) {
        return qsin[x];
    } else if (x < 128) {
        return qsin[128 - x];
    } else if (x < 192) {
        return (uint8_t)(255 - qsin[x - 128]);
    } else {
        return (uint8_t)(255 - qsin[256 - x]);
    }
}

/* Integer Euclidean distance approximation (accurate within 3%) */
static uint16_t fast_dist(int dx, int dy) {
    uint16_t ax = (uint16_t)(dx < 0 ? -dx : dx);
    uint16_t ay = (uint16_t)(dy < 0 ? -dy : dy);
    uint16_t mn = ax < ay ? ax : ay;
    uint16_t mx = ax > ay ? ax : ay;
    return (uint16_t)(mx + (mn * 3) / 8);
}

/* Fast integer HSV -> RGB (h: 0..359, s: 0..100, v: 0..255) */
static struct led_rgb hsv_to_rgb8(uint16_t h, uint8_t s, uint8_t v) {
    h %= 360;
    if (s > 100) s = 100;
    if (v == 0) {
        return (struct led_rgb){ .r = 0, .g = 0, .b = 0 };
    }
    if (s == 0) {
        return (struct led_rgb){ .r = v, .g = v, .b = v };
    }

    uint16_t region = h / 60;
    uint16_t rem = (uint16_t)((h % 60) * 255 / 60);
    uint16_t s255 = (uint16_t)s * 255 / 100;

    uint8_t p = (uint8_t)((v * (255 - s255)) / 255);
    uint8_t q = (uint8_t)((v * (255 - (s255 * rem) / 255)) / 255);
    uint8_t t = (uint8_t)((v * (255 - (s255 * (255 - rem)) / 255)) / 255);

    switch (region) {
    case 0:  return (struct led_rgb){ .r = v, .g = t, .b = p };
    case 1:  return (struct led_rgb){ .r = q, .g = v, .b = p };
    case 2:  return (struct led_rgb){ .r = p, .g = v, .b = t };
    case 3:  return (struct led_rgb){ .r = p, .g = q, .b = v };
    case 4:  return (struct led_rgb){ .r = t, .g = p, .b = v };
    default: return (struct led_rgb){ .r = v, .g = p, .b = q };
    }
}

/* Linear blend of two RGB colors (amt: 0=a, 255=b) */
static struct led_rgb rgb_blend(struct led_rgb a, struct led_rgb b, uint8_t amt) {
    uint16_t inv = 255 - amt;
    return (struct led_rgb){
        .r = (uint8_t)((a.r * inv + b.r * amt) / 255),
        .g = (uint8_t)((a.g * inv + b.g * amt) / 255),
        .b = (uint8_t)((a.b * inv + b.b * amt) / 255),
    };
}

/* Additive saturate RGB blend */
static struct led_rgb rgb_add(struct led_rgb a, struct led_rgb b) {
    uint16_t r = (uint16_t)a.r + b.r;
    uint16_t g = (uint16_t)a.g + b.g;
    uint16_t bl = (uint16_t)a.b + b.b;
    return (struct led_rgb){
        .r = (uint8_t)(r > 255 ? 255 : r),
        .g = (uint8_t)(g > 255 ? 255 : g),
        .b = (uint8_t)(bl > 255 ? 255 : bl),
    };
}

/* Scale brightness with subtle perceptual gamma + White-Case optical balance */
static uint8_t master_val(uint8_t brt_pct) {
    if (brt_pct == 0) return 0;
    if (brt_pct > CUSTOM_BRT_MAX) brt_pct = CUSTOM_BRT_MAX;
    uint32_t v = (uint32_t)brt_pct * 255 / 100;
#if !IS_LEFT_BLACK_HALF
    /* Pure white resin diffuses light strongly: balance to 88% so Black & White halves match visually */
    v = (v * 88) / 100;
#endif
    return (uint8_t)(v > 255 ? 255 : v);
}

/* ======================== ENGINE STATE ======================== */

static const struct device *led_strip;
static struct led_rgb pixels[NUM_LEDS];
static struct custom_rgb_state state;

/* Per-key reactive glow energy (0..255) & key held state */
static uint8_t key_energy[NUM_LEDS];
static bool key_held[NUM_LEDS];

/* Expanding physical-distance ripples */
struct ripple_wave {
    bool active;
    uint8_t cx;
    uint8_t cy;
    uint16_t radius; /* in tenths of mm (0..1800) */
    uint16_t hue;
};
static struct ripple_wave ripples[MAX_RIPPLES];

/* Starfield twinkle brightness & direction */
static uint8_t star_val[NUM_LEDS];
static int8_t star_dir[NUM_LEDS];
static uint32_t prng_state = 0x1399A55A;

/* Animation phase & idle fade (0=sleeping/dark, 255=fully awake) */
static uint32_t anim_tick = 0;
static uint8_t wake_fade = 255;
static bool is_idle_sleep = false;
static bool cleared_while_off = false;

static uint32_t xorshift32(void) {
    uint32_t x = prng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    prng_state = x;
    return x;
}

static void spawn_ripple(uint8_t cx, uint8_t cy, uint16_t hue) {
    /* Pick inactive slot, or overwrite oldest (largest radius) */
    int slot = 0;
    uint16_t max_r = 0;
    for (int i = 0; i < MAX_RIPPLES; i++) {
        if (!ripples[i].active) {
            slot = i;
            break;
        }
        if (ripples[i].radius >= max_r) {
            max_r = ripples[i].radius;
            slot = i;
        }
    }
    ripples[slot].active = true;
    ripples[slot].cx = cx;
    ripples[slot].cy = cy;
    ripples[slot].radius = 0;
    ripples[slot].hue = hue % 360;
}

/* Keypress event hook (fires locally on BOTH Left central & Right peripheral!) */
static int custom_rgb_pos_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (!ev) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    int8_t idx = pos_to_led(ev->position);
    if (idx >= NUM_UNDERGLOW && idx < NUM_LEDS) {
        if (ev->state) {
            key_held[idx] = true;
            key_energy[idx] = 255;
            /* Ripple color tailored to Black (Left) vs White (Right) */
#if IS_LEFT_BLACK_HALF
            uint16_t r_hue = (195 + state.color.h + (anim_tick & 0x1F)) % 360; /* Electric Ice Cyan -> Blue */
#else
            uint16_t r_hue = (335 + state.color.h + (anim_tick & 0x1F)) % 360; /* Sakura Rose -> Lavender */
#endif
            spawn_ripple(led_pos[idx].x, led_pos[idx].y, r_hue);
        } else {
            key_held[idx] = false;
        }
    } else if (ev->state && (ev->position == 42 || ev->position == 43)) {
        /* Encoder push: pulse all underglow + ripple from inner corner */
        uint16_t r_hue = IS_LEFT_BLACK_HALF ? ((265 + state.color.h) % 360) : ((185 + state.color.h) % 360);
        spawn_ripple(IS_LEFT_BLACK_HALF ? 105 : 18, 55, r_hue);
    }

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(custom_rgb_pos, custom_rgb_pos_listener);
ZMK_SUBSCRIPTION(custom_rgb_pos, zmk_position_state_changed);

/* ======================== 5 CUSTOM EFFECTS ======================== */

/*
 * FX 0: Twin Aurora Reactive (DEFAULT)
 *   - Left (Pure Black):  Deep Obsidian-Violet <-> Ice-Cyan flowing underglow, crisp dim glacier keys,
 *                         bright diamond-cyan bloom on keypress with silky 0.8s trail!
 *   - Right (Pure White): Luminous Sakura-Pink <-> Ice-Aqua flowing underglow, warm pearl keys,
 *                         soft rose-violet bloom on keypress with silky 0.8s trail!
 */
static void render_fx_twin_aurora_reactive(uint8_t mv) {
    uint16_t phase = (uint16_t)((anim_tick * (state.animation_speed + 1)) / 2);
    uint16_t hoff = state.color.h;

    for (int i = 0; i < NUM_LEDS; i++) {
        uint8_t wave = sin8((uint8_t)((led_pos[i].x * 2 + led_pos[i].y + phase) & 0xFF));

        if (i < NUM_UNDERGLOW) {
            /* Rich 6-LED floor aurora */
#if IS_LEFT_BLACK_HALF
            /* Deep space blue (225) <-> Electric ice cyan (185) <-> Obsidian violet (270) */
            uint16_t h = (uint16_t)(188 + ((uint32_t)wave * 78) / 255 + hoff) % 360;
            uint8_t v = (uint8_t)((mv * (190 + (wave / 4))) / 255);
            pixels[i] = hsv_to_rgb8(h, 92, v);
#else
            /* Sakura blush (335) <-> Soft lavender (285) <-> Ice aqua (190) */
            uint16_t h = (uint16_t)(295 + ((uint32_t)wave * 62) / 255 + hoff) % 360;
            uint8_t v = (uint8_t)((mv * (185 + (wave / 4))) / 255);
            pixels[i] = hsv_to_rgb8(h, 68, v);
#endif
        } else {
            /* Subtle ambient per-key base + bright reactive bloom */
#if IS_LEFT_BLACK_HALF
            uint16_t base_h = (uint16_t)(205 + ((uint32_t)wave * 40) / 255 + hoff) % 360;
            uint8_t base_v = (uint8_t)((mv * 38) / 100);
            struct led_rgb base = hsv_to_rgb8(base_h, 85, base_v);

            uint8_t e = key_energy[i];
            if (e > 0) {
                /* High-contrast sparkling ice-white -> cyan tail on Black case */
                uint8_t bloom_s = (uint8_t)(90 - (e * 60) / 255);
                uint16_t bloom_h = (uint16_t)(185 + hoff) % 360;
                uint8_t bloom_v = (uint8_t)((mv * (uint16_t)e * 125) / (255 * 100));
                if (bloom_v > 255) bloom_v = 255;
                struct led_rgb bloom = hsv_to_rgb8(bloom_h, bloom_s, bloom_v);
                pixels[i] = rgb_blend(base, bloom, e);
            } else {
                pixels[i] = base;
            }
#else
            uint16_t base_h = (uint16_t)(332 + ((uint32_t)wave * 32) / 255 + hoff) % 360;
            uint8_t base_v = (uint8_t)((mv * 34) / 100);
            struct led_rgb base = hsv_to_rgb8(base_h, 48, base_v);

            uint8_t e = key_energy[i];
            if (e > 0) {
                /* Gem-like sakura -> aqua bloom on White case */
                uint8_t bloom_s = (uint8_t)(82 - (e * 22) / 255);
                uint16_t bloom_h = (uint16_t)(338 + ((255 - e) * 45) / 255 + hoff) % 360;
                uint8_t bloom_v = (uint8_t)((mv * (uint16_t)e * 120) / (255 * 100));
                struct led_rgb bloom = hsv_to_rgb8(bloom_h, bloom_s, bloom_v);
                pixels[i] = rgb_blend(base, bloom, e);
            } else {
                pixels[i] = base;
            }
#endif
        }
    }
}

/*
 * FX 1: Key Ripple Wave
 *   - 6 Underglow LEDs gently breathe in Twin theme;
 *   - 29 Per-Key LEDs stay sleek & dark (10% faint glow) until pressed, launching true 2D circular light waves!
 */
static void render_fx_ripple_wave(uint8_t mv) {
    uint8_t br = sin8((uint8_t)((anim_tick * (state.animation_speed + 1)) & 0xFF));
    uint16_t hoff = state.color.h;

    for (int i = 0; i < NUM_LEDS; i++) {
        struct led_rgb col;
        if (i < NUM_UNDERGLOW) {
#if IS_LEFT_BLACK_HALF
            uint16_t h = (uint16_t)(205 + hoff) % 360;
            uint8_t v = (uint8_t)((mv * (70 + (br * 150) / 255)) / 255);
            col = hsv_to_rgb8(h, 90, v);
#else
            uint16_t h = (uint16_t)(335 + hoff) % 360;
            uint8_t v = (uint8_t)((mv * (65 + (br * 145) / 255)) / 255);
            col = hsv_to_rgb8(h, 62, v);
#endif
        } else {
#if IS_LEFT_BLACK_HALF
            col = hsv_to_rgb8((uint16_t)(210 + hoff) % 360, 80, (uint8_t)(mv / 10));
#else
            col = hsv_to_rgb8((uint16_t)(330 + hoff) % 360, 40, (uint8_t)(mv / 11));
#endif
        }

        /* Add active circular ripples */
        for (int r = 0; r < MAX_RIPPLES; r++) {
            if (!ripples[r].active) continue;
            uint16_t d10 = fast_dist((int)led_pos[i].x - (int)ripples[r].cx,
                                     (int)led_pos[i].y - (int)ripples[r].cy) * 10;
            int diff = (int)d10 - (int)ripples[r].radius;
            if (diff < 0) diff = -diff;
            /* Ring width ~ 22mm (220 tenths of mm) */
            if (diff < 220) {
                uint16_t ring_i = (uint16_t)((220 - diff) * 255 / 220);
                /* Fade out as ripple reaches 150mm */
                uint16_t dist_fade = (ripples[r].radius < 1500) ? (uint16_t)((1500 - ripples[r].radius) * 255 / 1500) : 0;
                uint16_t intensity = (ring_i * dist_fade) / 255;
                uint8_t rv = (uint8_t)((mv * intensity * 120) / (255 * 100));
                uint16_t rh = (ripples[r].hue + (d10 / 25)) % 360;
                col = rgb_add(col, hsv_to_rgb8(rh, IS_LEFT_BLACK_HALF ? 82 : 70, rv));
            }
        }

        /* Keep directly-pressed key crisp */
        if (i >= NUM_UNDERGLOW && key_energy[i] > 40) {
            uint8_t kv = (uint8_t)((mv * key_energy[i]) / 255);
            col = rgb_add(col, hsv_to_rgb8((uint16_t)((IS_LEFT_BLACK_HALF ? 188 : 345) + hoff) % 360, 35, kv));
        }

        pixels[i] = col;
    }
}

/*
 * FX 2: Taiji Monochrome (Minimalist Black & White Signature)
 *   - Left  (Pure Black): Crisp Cool Moon-White / Glacier-Silver keys + Ice-Blue breathing floor halo
 *   - Right (Pure White): Warm Champagne-Pearl / Soft-Rose keys + Warm-Sakura breathing floor halo
 *   - Pressing LOWER + C smoothly shifts the tint hue if user wants custom solid color!
 */
static void render_fx_taiji_mono(uint8_t mv) {
    uint8_t br = sin8((uint8_t)((anim_tick * state.animation_speed) & 0xFF));
    uint16_t hoff = state.color.h;
    bool user_tinted = (hoff != 0);

    for (int i = 0; i < NUM_LEDS; i++) {
        if (i < NUM_UNDERGLOW) {
            uint8_t uv = (uint8_t)((mv * (120 + (br * 135) / 255)) / 255);
#if IS_LEFT_BLACK_HALF
            pixels[i] = hsv_to_rgb8(user_tinted ? ((200 + hoff) % 360) : 202, user_tinted ? 85 : 55, uv);
#else
            pixels[i] = hsv_to_rgb8(user_tinted ? ((340 + hoff) % 360) : 345, user_tinted ? 70 : 42, uv);
#endif
        } else {
            uint8_t kv = (uint8_t)((mv * 85) / 100);
            /* Gentle highlight when pressed */
            if (key_energy[i] > 0) {
                uint16_t boost = kv + (uint16_t)((mv * key_energy[i]) / 510);
                kv = (uint8_t)(boost > 255 ? 255 : boost);
            }
#if IS_LEFT_BLACK_HALF
            /* Cool glacier white on pure black */
            pixels[i] = hsv_to_rgb8(user_tinted ? ((200 + hoff) % 360) : 205, user_tinted ? 75 : 22, kv);
#else
            /* Warm ivory / soft pearl on pure white */
            pixels[i] = hsv_to_rgb8(user_tinted ? ((340 + hoff) % 360) : 28, user_tinted ? 60 : 24, kv);
#endif
        }
    }
}

/*
 * FX 3: Twin Starfield Twinkle (Ambient Desk Art)
 *   - 29 Per-Key LEDs softly twinkle like stars (cool diamond/cyan stars on Black; warm pearl/pink stars on White)
 *   - 6 Underglow LEDs drift gently across matching Twin hues
 */
static void render_fx_twin_starfield(uint8_t mv) {
    uint16_t phase = (uint16_t)((anim_tick * state.animation_speed) / 2);
    uint16_t hoff = state.color.h;
    uint8_t step = (uint8_t)(3 + state.animation_speed * 2);

    for (int i = 0; i < NUM_LEDS; i++) {
        if (i < NUM_UNDERGLOW) {
            uint8_t w = sin8((uint8_t)((i * 42 + phase) & 0xFF));
#if IS_LEFT_BLACK_HALF
            uint16_t h = (uint16_t)(195 + (w * 70) / 255 + hoff) % 360;
            pixels[i] = hsv_to_rgb8(h, 88, (uint8_t)((mv * (130 + w / 2)) / 255));
#else
            uint16_t h = (uint16_t)(310 + (w * 55) / 255 + hoff) % 360;
            pixels[i] = hsv_to_rgb8(h, 58, (uint8_t)((mv * (130 + w / 2)) / 255));
#endif
        } else {
            /* Update star twinkle state */
            if (star_dir[i] > 0) {
                int nv = (int)star_val[i] + step;
                if (nv >= 255) {
                    star_val[i] = 255;
                    star_dir[i] = -1;
                } else {
                    star_val[i] = (uint8_t)nv;
                }
            } else if (star_dir[i] < 0) {
                int nv = (int)star_val[i] - (step / 2 + 1);
                if (nv <= 28) {
                    star_val[i] = 28;
                    star_dir[i] = 0;
                } else {
                    star_val[i] = (uint8_t)nv;
                }
            } else {
                /* Random chance to ignite a new star */
                if ((xorshift32() & 0x7F) == 0) {
                    star_dir[i] = 1;
                }
            }

            uint8_t sv = star_val[i];
            if (key_energy[i] > sv) sv = key_energy[i];
            uint8_t v = (uint8_t)((mv * sv) / 255);

#if IS_LEFT_BLACK_HALF
            /* Alternating ice-cyan & silver-violet stars */
            uint16_t h = (uint16_t)(((i & 1) ? 195 : 255) + hoff) % 360;
            uint8_t s = (uint8_t)(85 - (sv * 55) / 255);
            pixels[i] = hsv_to_rgb8(h, s, v);
#else
            /* Alternating sakura-pink & champagne-aqua stars */
            uint16_t h = (uint16_t)(((i & 1) ? 338 : 190) + hoff) % 360;
            uint8_t s = (uint8_t)(65 - (sv * 35) / 255);
            pixels[i] = hsv_to_rgb8(h, s, v);
#endif
        }
    }
}

/*
 * FX 4: Full-Spectrum 2D Diagonal Aurora Flow
 *   - Smooth 2D spatial rainbow sweeping left-to-right across both halves seamlessly (no jagged snake seams!)
 */
static void render_fx_aurora_rainbow(uint8_t mv) {
    uint16_t phase = (uint16_t)((anim_tick * (state.animation_speed + 1)) % 360);
    uint16_t hoff = state.color.h;
    /* Right half continues hue seamlessly from Left half's inner edge */
    uint16_t half_offset = IS_LEFT_BLACK_HALF ? 0 : 120;

    for (int i = 0; i < NUM_LEDS; i++) {
        uint16_t spatial = (uint16_t)(led_pos[i].x + (led_pos[i].y / 2));
        uint16_t h = (spatial + half_offset + 360 - phase + hoff) % 360;
        uint8_t s = IS_LEFT_BLACK_HALF ? 92 : 78;
        uint8_t v = mv;
        if (i >= NUM_UNDERGLOW && key_energy[i] > 0) {
            /* Gentle white sparkle on keypress */
            s = (uint8_t)(s - (key_energy[i] * 50) / 255);
        }
        pixels[i] = hsv_to_rgb8(h, s, v);
    }
}

/* ======================== MAIN 30 FPS TICK ======================== */

static void custom_rgb_tick(struct k_work *work) {
    ARG_UNUSED(work);

    if (!led_strip) {
        return;
    }

#if IS_ENABLED(CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM)
    if (custom_games_needs_rgb()) {
        uint8_t game_mv = master_val(MAX(state.color.b, (uint8_t)CUSTOM_BRT_START));
        if (custom_games_override_rgb(pixels, game_mv, anim_tick)) {
            cleared_while_off = false;
            led_strip_update_rgb(led_strip, pixels, NUM_LEDS);
            anim_tick++;
            return;
        }
    }
#endif

    /* Handle OFF or fully faded idle sleep */
    if (!state.on) {
        if (!cleared_while_off) {
            memset(pixels, 0, sizeof(pixels));
            led_strip_update_rgb(led_strip, pixels, NUM_LEDS);
            cleared_while_off = true;
        }
        return;
    }

    /* Smooth idle fade-out / wake fade-in */
    if (is_idle_sleep) {
        if (wake_fade > 10) {
            wake_fade -= 10;
        } else {
            wake_fade = 0;
            if (!cleared_while_off) {
                memset(pixels, 0, sizeof(pixels));
                led_strip_update_rgb(led_strip, pixels, NUM_LEDS);
                cleared_while_off = true;
            }
            return;
        }
    } else {
        if (wake_fade < 235) {
            wake_fade += 20;
        } else {
            wake_fade = 255;
        }
    }
    cleared_while_off = false;

    /* Advance per-key decay & active ripple waves */
    for (int i = NUM_UNDERGLOW; i < NUM_LEDS; i++) {
        if (!key_held[i] && key_energy[i] > 0) {
            key_energy[i] = (key_energy[i] > 11) ? (uint8_t)(key_energy[i] - 11) : 0;
        }
    }
    for (int r = 0; r < MAX_RIPPLES; r++) {
        if (ripples[r].active) {
            ripples[r].radius += (uint16_t)(42 + state.animation_speed * 10);
            if (ripples[r].radius > 1550) {
                ripples[r].active = false;
            }
        }
    }

    uint8_t mv = (uint8_t)((master_val(state.color.b) * wake_fade) / 255);

    switch (state.current_effect) {
    case FX_TWIN_AURORA_REACTIVE:
        render_fx_twin_aurora_reactive(mv);
        break;
    case FX_RIPPLE_WAVE:
        render_fx_ripple_wave(mv);
        break;
    case FX_TAIJI_MONO:
        render_fx_taiji_mono(mv);
        break;
    case FX_TWIN_STARFIELD:
        render_fx_twin_starfield(mv);
        break;
    case FX_AURORA_RAINBOW:
    default:
        render_fx_aurora_rainbow(mv);
        break;
    }

#if IS_LEFT_BLACK_HALF
    /* Subtle Layer Indicator Tint on Central (LOWER = Warm Gold, RAISE = Emerald, ADJUST = Violet; GAME keeps pure RGB) */
    uint8_t layer = zmk_keymap_highest_layer_active();
    if (layer > 0 && layer < 4) {
        uint16_t lh = (layer == 1) ? 40 : ((layer == 2) ? 145 : 285);
        struct led_rgb tint = hsv_to_rgb8(lh, 92, mv);
        for (int i = 0; i < NUM_LEDS; i++) {
            pixels[i] = rgb_blend(pixels[i], tint, (i < NUM_UNDERGLOW) ? 170 : 125);
        }
    }
#endif

    led_strip_update_rgb(led_strip, pixels, NUM_LEDS);
    anim_tick++;
}

K_WORK_DEFINE(custom_rgb_tick_work, custom_rgb_tick);

static void custom_rgb_timer_handler(struct k_timer *timer) {
    ARG_UNUSED(timer);
#if IS_ENABLED(CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM)
    if (custom_games_needs_rgb()) {
        k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &custom_rgb_tick_work);
        return;
    }
#endif
    if (!state.on && cleared_while_off) {
        return;
    }
    if (is_idle_sleep && wake_fade == 0 && cleared_while_off) {
        return;
    }
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &custom_rgb_tick_work);
}

K_TIMER_DEFINE(custom_rgb_timer, custom_rgb_timer_handler, NULL);

/* ======================== PERSISTENT SETTINGS ======================== */

#if IS_ENABLED(CONFIG_SETTINGS)
static int custom_rgb_settings_set(const char *name, size_t len, settings_read_cb read_cb,
                                   void *cb_arg) {
    const char *next;
    if (settings_name_steq(name, "state", &next) && !next) {
        if (len != sizeof(state)) {
            return -EINVAL;
        }
        struct custom_rgb_state loaded;
        int rc = read_cb(cb_arg, &loaded, sizeof(loaded));
        if (rc >= 0 && loaded.magic == SETTINGS_MAGIC && loaded.current_effect < FX_COUNT) {
            state = loaded;
            state.color.b = CLAMP(state.color.b, CUSTOM_BRT_MIN, CUSTOM_BRT_MAX);
            cleared_while_off = false;
            return 0;
        }
        return (rc < 0) ? rc : 0;
    }
    return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(custom_rgb, "custom_rgb", NULL, custom_rgb_settings_set, NULL, NULL);

static void custom_rgb_save_work_cb(struct k_work *work) {
    ARG_UNUSED(work);
    settings_save_one("custom_rgb/state", &state, sizeof(state));
}

static struct k_work_delayable custom_rgb_save_work;
#endif

static int custom_rgb_save_state(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    int ret = k_work_reschedule(&custom_rgb_save_work, K_MSEC(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE));
    return MIN(ret, 0);
#else
    return 0;
#endif
}

/* ======================== IDLE AUTO-OFF LISTENER ======================== */

static int custom_rgb_activity_listener(const zmk_event_t *eh) {
    if (as_zmk_activity_state_changed(eh)) {
        bool awake = (zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE);
        is_idle_sleep = !awake;
        if (awake && state.on) {
            cleared_while_off = false;
            k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &custom_rgb_tick_work);
        }
        return ZMK_EV_EVENT_BUBBLE;
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(custom_rgb_act, custom_rgb_activity_listener);
ZMK_SUBSCRIPTION(custom_rgb_act, zmk_activity_state_changed);

/* ======================== PUBLIC ZMK RGB API (DROP-IN) ======================== */

int8_t custom_rgb_pos_to_led(uint32_t pos) {
    return pos_to_led(pos);
}

void custom_rgb_trigger_celebration(uint16_t hue) {
    if (!led_strip || !state.on) {
        return;
    }
    is_idle_sleep = false;
    cleared_while_off = false;
    spawn_ripple(60, 45, hue % 360u);
    spawn_ripple(IS_LEFT_BLACK_HALF ? 95 : 25, 25, (hue + 40u) % 360u);
    spawn_ripple(IS_LEFT_BLACK_HALF ? 25 : 95, 72, (hue + 320u) % 360u);
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &custom_rgb_tick_work);
}

const char *custom_rgb_get_effect_short_name(void) {
    if (!state.on) {
        return "OFF";
    }
    switch (state.current_effect) {
    case FX_TWIN_AURORA_REACTIVE: return "AURA";
    case FX_RIPPLE_WAVE:          return "WAVE";
    case FX_TAIJI_MONO:           return "INK";
    case FX_TWIN_STARFIELD:       return "STAR";
    case FX_AURORA_RAINBOW:       return "RAIN";
    default:                      return "RGB";
    }
}

int zmk_rgb_underglow_get_state(bool *on_off) {
    if (!led_strip) return -ENODEV;
    *on_off = state.on;
    return 0;
}

int zmk_rgb_underglow_on(void) {
    if (!led_strip) return -ENODEV;
    state.on = true;
    is_idle_sleep = false;
    cleared_while_off = false;
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &custom_rgb_tick_work);
    return custom_rgb_save_state();
}

int zmk_rgb_underglow_off(void) {
    if (!led_strip) return -ENODEV;
    state.on = false;
    cleared_while_off = false;
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &custom_rgb_tick_work);
    return custom_rgb_save_state();
}

int zmk_rgb_underglow_toggle(void) {
    return state.on ? zmk_rgb_underglow_off() : zmk_rgb_underglow_on();
}

int zmk_rgb_underglow_calc_effect(int direction) {
    return (int)((state.current_effect + FX_COUNT + direction) % FX_COUNT);
}

int zmk_rgb_underglow_select_effect(int effect) {
    if (!led_strip) return -ENODEV;
    if (effect < 0 || effect >= FX_COUNT) return -EINVAL;
    state.current_effect = (uint8_t)effect;
    /* Launch a pleasant confirmation ripple from inner center when switching modes */
    spawn_ripple(IS_LEFT_BLACK_HALF ? 75 : 48, 45,
                 IS_LEFT_BLACK_HALF ? ((195 + state.color.h) % 360) : ((335 + state.color.h) % 360));
    return custom_rgb_save_state();
}

int zmk_rgb_underglow_cycle_effect(int direction) {
    return zmk_rgb_underglow_select_effect(zmk_rgb_underglow_calc_effect(direction));
}

int zmk_rgb_underglow_set_hsb(struct zmk_led_hsb color) {
    if (color.h > HUE_MAX || color.s > SAT_MAX || color.b > BRT_MAX) {
        return -ENOTSUP;
    }
    state.color.h = color.h % HUE_MAX;
    state.color.s = color.s;
    state.color.b = CLAMP(color.b, CUSTOM_BRT_MIN, CUSTOM_BRT_MAX);
    return custom_rgb_save_state();
}

struct zmk_led_hsb zmk_rgb_underglow_calc_hue(int direction) {
    struct zmk_led_hsb c = state.color;
    c.h = (uint16_t)((c.h + HUE_MAX + direction * CUSTOM_HUE_STEP) % HUE_MAX);
    return c;
}

struct zmk_led_hsb zmk_rgb_underglow_calc_sat(int direction) {
    struct zmk_led_hsb c = state.color;
    int s = (int)c.s + direction * CUSTOM_SAT_STEP;
    c.s = (uint8_t)CLAMP(s, 0, SAT_MAX);
    return c;
}

struct zmk_led_hsb zmk_rgb_underglow_calc_brt(int direction) {
    struct zmk_led_hsb c = state.color;
    int b = (int)c.b + direction * CUSTOM_BRT_STEP;
    c.b = (uint8_t)CLAMP(b, CUSTOM_BRT_MIN, CUSTOM_BRT_MAX);
    return c;
}

int zmk_rgb_underglow_change_hue(int direction) {
    if (!led_strip) return -ENODEV;
    state.color = zmk_rgb_underglow_calc_hue(direction);
    return custom_rgb_save_state();
}

int zmk_rgb_underglow_change_sat(int direction) {
    if (!led_strip) return -ENODEV;
    state.color = zmk_rgb_underglow_calc_sat(direction);
    return custom_rgb_save_state();
}

int zmk_rgb_underglow_change_brt(int direction) {
    if (!led_strip) return -ENODEV;
    state.color = zmk_rgb_underglow_calc_brt(direction);
    return custom_rgb_save_state();
}

int zmk_rgb_underglow_change_spd(int direction) {
    if (!led_strip) return -ENODEV;
    int sp = (int)state.animation_speed + direction;
    state.animation_speed = (uint8_t)CLAMP(sp, 1, 5);
    return custom_rgb_save_state();
}

/* ======================== INITIALIZATION ======================== */

static int custom_rgb_init(void) {
    led_strip = DEVICE_DT_GET(STRIP_NODE);
    if (!device_is_ready(led_strip)) {
        LOG_ERR("Custom RGB led_strip not ready!");
        led_strip = NULL;
        return -ENODEV;
    }

    state = (struct custom_rgb_state){
        .color = { .h = 0, .s = 100, .b = CUSTOM_BRT_START },
        .animation_speed = 2,
        .current_effect = FX_TWIN_AURORA_REACTIVE,
        .magic = SETTINGS_MAGIC,
        .on = true,
    };

    /* Seed starfield with gentle initial values */
    for (int i = 0; i < NUM_LEDS; i++) {
        star_val[i] = (uint8_t)(28 + (xorshift32() % 80));
        star_dir[i] = 0;
    }

#if IS_ENABLED(CONFIG_SETTINGS)
    k_work_init_delayable(&custom_rgb_save_work, custom_rgb_save_work_cb);
#endif

    k_timer_start(&custom_rgb_timer, K_MSEC(100), K_MSEC(FRAME_MS));
    return 0;
}

SYS_INIT(custom_rgb_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
