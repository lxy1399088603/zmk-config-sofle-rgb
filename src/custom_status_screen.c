/*
 * Sofle V2 Custom Vertical Dual-OLED Status Screen (32x128) — 2026 -> 2027 New Year Fireworks Edition!
 * Left  (Central / Black Case / LXY):
 *   Compact Status Bar + Full-Sky Animated Fireworks + [2026 -> 2027 / HAPPY 2027!] + Rooftop Skyline + [LXY]
 * Right (Peripheral / White Case / YSH):
 *   Compact Status Bar + Full-Sky Animated Fireworks + [NEW YEAR! / 2027 ♥♥♥] + Rooftop Skyline + [YSH]
 * Press ANY key to launch an extra celebratory firework + RGB celebration burst!
 * Mode 3 (LOWER + G) 7 split-screen RGB games remain 100% intact.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <lvgl.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

#include <zmk/battery.h>
#include <zmk/display.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include "custom_split_games.h"

#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#include <zmk/ble.h>
#include <zmk/endpoints.h>
#include <zmk/keymap.h>
#define IS_LEFT_CENTRAL 1
#else
#include <zmk/split/bluetooth/peripheral.h>
#define IS_LEFT_CENTRAL 0
#endif

#define OLED_W 128
#define OLED_H 32
#define OLED_STRIDE (OLED_W / 8)
#define PALETTE_SIZE 8
#define PIXEL_DATA_SIZE (OLED_STRIDE * OLED_H)

/* Native 1-bit monochrome LVGL v9 image buffer (I1): 8-byte palette + 512-byte bitmap */
static uint8_t img_buf[PALETTE_SIZE + PIXEL_DATA_SIZE];
static const lv_image_dsc_t screen_img_dsc = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_I1,
        .w = OLED_W,
        .h = OLED_H,
        .stride = OLED_STRIDE,
    },
    .data_size = sizeof(img_buf),
    .data = img_buf,
};

static lv_obj_t *img_obj = NULL;
static atomic_t launch_trigger = ATOMIC_INIT(0);
static bool was_in_game = false;
static uint32_t ny_frame = 0;
static uint8_t tick_div = 0;

/* Keypress listener on BOTH halves: launch extra firework + feed Split Game Engine */
static int ny_pos_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev != NULL) {
        if (ev->state) {
            atomic_set(&launch_trigger, 1);
        }
        custom_games_on_key(ev->position, ev->state);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(lxy_ysh_ny2027, ny_pos_listener);
ZMK_SUBSCRIPTION(lxy_ysh_ny2027, zmk_position_state_changed);

/* Map vertical (vx: 0..31, vy: 0..127) -> physical SSD1306 landscape (128x32) 1-bit I1 buffer */
static inline void set_vpx(int vx, int vy, bool on) {
    if (vx < 0 || vx >= 32 || vy < 0 || vy >= 128) {
        return;
    }
    int nx = 127 - vy;
    int ny = vx;
    int idx = PALETTE_SIZE + ny * OLED_STRIDE + (nx >> 3);
    uint8_t mask = (uint8_t)(0x80u >> (nx & 7));
    if (on) {
        img_buf[idx] |= mask;
    } else {
        img_buf[idx] &= (uint8_t)~mask;
    }
}

static void draw_rect(int x, int y, int w, int h, bool fill, bool on) {
    for (int iy = y; iy < y + h; iy++) {
        for (int ix = x; ix < x + w; ix++) {
            if (fill || ix == x || ix == x + w - 1 || iy == y || iy == y + h - 1) {
                set_vpx(ix, iy, on);
            }
        }
    }
}

static void draw_rows(int ox, int oy, const char *const *rows, int h, bool on) {
    for (int y = 0; y < h; y++) {
        const char *r = rows[y];
        for (int x = 0; r[x] != '\0'; x++) {
            if (r[x] == '#') {
                set_vpx(ox + x, oy + y, on);
            }
        }
    }
}

/* Crisp 4x5 bitmap font */
static const char *const *get_glyph4(char c, int *width_out) {
    static const char *const g_A[5] = {".##.","#..#","####","#..#","#..#"};
    static const char *const g_B[5] = {"###.","#..#","###.","#..#","###."};
    static const char *const g_C[5] = {".###","#...","#...","#...",".###"};
    static const char *const g_D[5] = {"###.","#..#","#..#","#..#","###."};
    static const char *const g_E[5] = {"####","#...","###.","#...","####"};
    static const char *const g_F[5] = {"####","#...","###.","#...","#..."};
    static const char *const g_G[5] = {".###","#...","#.##","#..#",".###"};
    static const char *const g_H[5] = {"#..#","#..#","####","#..#","#..#"};
    static const char *const g_I[5] = {"###.",".#..",".#..",".#..","###."};
    static const char *const g_J[5] = {"..##","...#","...#","#..#",".##."};
    static const char *const g_K[5] = {"#..#","#.#.","##..","#.#.","#..#"};
    static const char *const g_L[5] = {"#...","#...","#...","#...","####"};
    static const char *const g_M[5] = {"#..#","####","#..#","#..#","#..#"};
    static const char *const g_N[5] = {"#..#","##.#","#.##","#..#","#..#"};
    static const char *const g_O[5] = {".##.","#..#","#..#","#..#",".##."};
    static const char *const g_P[5] = {"###.","#..#","###.","#...","#..."};
    static const char *const g_R[5] = {"###.","#..#","###.","#.#.","#..#"};
    static const char *const g_S[5] = {".###","#...",".##.","...#","###."};
    static const char *const g_T[5] = {"###.",".#..",".#..",".#..",".#.."};
    static const char *const g_U[5] = {"#..#","#..#","#..#","#..#",".##."};
    static const char *const g_V[5] = {"#..#","#..#","#..#",".##.",".##."};
    static const char *const g_W[5] = {"#..#","#..#","#..#","####","#..#"};
    static const char *const g_X[5] = {"#..#",".##.",".##.","#..#","#..#"};
    static const char *const g_Y[5] = {"#..#","#..#",".##.",".#..",".#.."};
    static const char *const g_0[5] = {".##.","#.##","##.#","#..#",".##."};
    static const char *const g_1[5] = {".#.","##.",".#.",".#.","###"};
    static const char *const g_2[5] = {"###.","...#",".##.","#...","####"};
    static const char *const g_3[5] = {"###.","...#",".##.","...#","###."};
    static const char *const g_4[5] = {"#..#","#..#","####","...#","...#"};
    static const char *const g_5[5] = {"####","#...","###.","...#","###."};
    static const char *const g_6[5] = {".###","#...","###.","#..#",".##."};
    static const char *const g_7[5] = {"####","...#","..#.",".#..",".#.."};
    static const char *const g_8[5] = {".##.","#..#",".##.","#..#",".##."};
    static const char *const g_9[5] = {".##.","#..#",".###","...#","###."};
    static const char *const g_dash[5] = {"....","....","###.","....","...."};
    static const char *const g_star[5] = {"....",".#..","###.",".#..","...."};
    static const char *const g_excl[5] = {"#","#","#",".","#"};
    static const char *const g_pct[5]  = {"##..#","##.#.","..#..",".#.##","#..##"};

    *width_out = 4;
    switch (toupper((unsigned char)c)) {
    case 'A': return g_A; case 'B': return g_B; case 'C': return g_C; case 'D': return g_D;
    case 'E': return g_E; case 'F': return g_F; case 'G': return g_G; case 'H': return g_H;
    case 'I': return g_I; case 'J': return g_J; case 'K': return g_K; case 'L': return g_L;
    case 'M': return g_M; case 'N': return g_N; case 'O': return g_O; case 'P': return g_P;
    case 'R': return g_R; case 'S': return g_S; case 'T': return g_T; case 'U': return g_U;
    case 'V': return g_V; case 'W': return g_W; case 'X': return g_X; case 'Y': return g_Y;
    case '0': return g_0;
    case '1': *width_out = 3; return g_1;
    case '2': return g_2; case '3': return g_3; case '4': return g_4; case '5': return g_5;
    case '6': return g_6; case '7': return g_7; case '8': return g_8; case '9': return g_9;
    case '-': return g_dash; case '*': return g_star;
    case '!': *width_out = 1; return g_excl;
    case '%': *width_out = 5; return g_pct;
    default: return NULL;
    }
}

static int text4_width(const char *txt) {
    int total = 0;
    for (int i = 0; txt[i] != '\0'; i++) {
        int cw = 4;
        (void)get_glyph4(txt[i], &cw);
        total += cw;
        if (txt[i + 1] != '\0') {
            total += 1;
        }
    }
    return total;
}

static void draw_text4(int x, int y, const char *txt, bool on) {
    int cx = x;
    for (int i = 0; txt[i] != '\0'; i++) {
        int cw = 4;
        const char *const *g = get_glyph4(txt[i], &cw);
        if (g != NULL) {
            for (int gy = 0; gy < 5; gy++) {
                for (int gx = 0; gx < cw; gx++) {
                    if (g[gy][gx] == '#') {
                        set_vpx(cx + gx, y + gy, on);
                    }
                }
            }
        }
        cx += cw + 1;
    }
}

static void draw_text4_center(int y, const char *txt, bool on) {
    int w = text4_width(txt);
    draw_text4((32 - w) / 2, y, txt, on);
}

#if IS_LEFT_CENTRAL
static const char *const icon_check[4] = {
    "....#",
    "...#.",
    "#.#..",
    ".#..."
};

static const char *const icon_cross[5] = {
    "#...#",
    ".#.#.",
    "..#..",
    ".#.#.",
    "#...#"
};

static const char *const icon_arrow_down[4] = {
    "..#..",
    "..#..",
    ".###.",
    "..#.."
};
#endif

static const char *const icon_heart[4] = {
    ".#.#.",
    "#####",
    ".###.",
    "..#.."
};

/* ======================== 2026->2027 FIREWORKS ENGINE ======================== */

#define FW_SLOTS 3
#define FW_RAYS  12

enum fw_phase {
    FW_WAIT   = 0,
    FW_LAUNCH = 1,
    FW_BURST  = 2,
};

struct fw_shell {
    uint8_t phase;
    uint8_t wait_ticks;
    uint8_t style;    /* 0: Chrysanthemum, 1: Double-Ring, 2: Willow Droop */
    int16_t x;        /* current rocket x (px) */
    int16_t y;        /* current rocket y (px) */
    int16_t target_y; /* explosion altitude (px) */
    uint8_t age;      /* burst age in frames (0..18) */
};

static struct fw_shell shells[FW_SLOTS];
static uint32_t fw_rng = IS_LEFT_CENTRAL ? 0x20262027u : 0x20270101u;

/* 12 radial directions (fixed-point 1/16 px per frame) */
static const int8_t ray_dx[FW_RAYS] = { 16,  14,   8,   0,  -8, -14, -16, -14,  -8,   0,   8,  14 };
static const int8_t ray_dy[FW_RAYS] = {  0,   8,  14,  16,  14,   8,   0,  -8, -14, -16, -14,  -8 };

static uint32_t fw_rand(void) {
    uint32_t x = fw_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    fw_rng = x;
    return x;
}

static void fw_spawn_shell(int idx, bool immediate) {
    struct fw_shell *s = &shells[idx];
    s->x = (int16_t)(5 + (fw_rand() % 22)); /* 5..26 */
    s->y = 104;
    /* Burst either in upper sky (24..46) or lower sky (84..94) around the floating 2027 banner */
    if ((fw_rand() & 3u) != 0u) {
        s->target_y = (int16_t)(23 + (fw_rand() % 24)); /* Grand upper sky */
    } else {
        s->target_y = (int16_t)(82 + (fw_rand() % 12)); /* Lower sky */
    }
    s->style = (uint8_t)(fw_rand() % 3u);
    s->age = 0;
    if (immediate) {
        s->phase = FW_LAUNCH;
        s->wait_ticks = 0;
    } else {
        s->phase = FW_WAIT;
        s->wait_ticks = (uint8_t)(2 + (fw_rand() % 10));
    }
}

static void fw_init(void) {
    for (int i = 0; i < FW_SLOTS; i++) {
        fw_spawn_shell(i, i == 0);
        if (i > 0) {
            shells[i].wait_ticks = (uint8_t)(i * 6 + (IS_LEFT_CENTRAL ? 0 : 3));
        }
    }
}

static void fw_step(bool trigger_extra) {
    if (trigger_extra) {
        /* Force one waiting or oldest shell to launch immediately */
        int pick = 0;
        for (int i = 0; i < FW_SLOTS; i++) {
            if (shells[i].phase == FW_WAIT) {
                pick = i;
                break;
            }
            if (shells[i].phase == FW_BURST && shells[i].age >= shells[pick].age) {
                pick = i;
            }
        }
        fw_spawn_shell(pick, true);
#if IS_ENABLED(CONFIG_LED_STRIP) && !IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
        /* Trigger festive Gold (42) / Crimson (355) / Sakura (330) RGB burst! */
        static const uint16_t ny_hues[4] = { 42, 355, 35, 330 };
        custom_rgb_trigger_celebration(ny_hues[fw_rand() & 3u]);
#endif
    }

    for (int i = 0; i < FW_SLOTS; i++) {
        struct fw_shell *s = &shells[i];
        if (s->phase == FW_WAIT) {
            if (s->wait_ticks > 0) {
                s->wait_ticks--;
            } else {
                s->phase = FW_LAUNCH;
            }
        } else if (s->phase == FW_LAUNCH) {
            s->y -= 5;
            if (s->y <= s->target_y) {
                s->y = s->target_y;
                s->phase = FW_BURST;
                s->age = 0;
            }
        } else if (s->phase == FW_BURST) {
            s->age++;
            if (s->age >= 17) {
                fw_spawn_shell(i, false);
            }
        }
    }
}

static void fw_draw_sky(void) {
    /* 1. Gentle twinkling background stars across the sky */
    static const uint8_t star_xy[10][2] = {
        {4, 22}, {27, 25}, {14, 21}, {7, 37}, {25, 42},
        {3, 49}, {28, 84}, {6, 91}, {23, 95}, {16, 87}
    };
    for (int i = 0; i < 10; i++) {
        if (((ny_frame + (uint32_t)i * 3u) % 7u) < 4u) {
            set_vpx(star_xy[i][0], star_xy[i][1], true);
        }
    }

    /* 2. Draw active fireworks rockets & explosions */
    for (int i = 0; i < FW_SLOTS; i++) {
        const struct fw_shell *s = &shells[i];
        if (s->phase == FW_LAUNCH) {
            /* Bright rising shell head + shimmering spark tail */
            set_vpx(s->x, s->y, true);
            set_vpx(s->x, s->y + 1, true);
            set_vpx(s->x, s->y + 2, true);
            set_vpx(s->x + (((ny_frame + (uint32_t)i) & 1u) ? 1 : -1), s->y + 4, true);
            set_vpx(s->x, s->y + 6, ((ny_frame & 1u) == 0u));
        } else if (s->phase == FW_BURST) {
            int t = (int)s->age;
            /* Flash core at very start of explosion */
            if (t <= 2) {
                set_vpx(s->x, s->y, true);
                set_vpx(s->x - 1, s->y, true);
                set_vpx(s->x + 1, s->y, true);
                set_vpx(s->x, s->y - 1, true);
                set_vpx(s->x, s->y + 1, true);
            }

            /* Gravity droop increases quadratically with burst age */
            int grav = (t * t) / 14;
            /* Expand radius smoothly with slight deceleration */
            int rad = (t * (22 - t / 2)) / 12;
            if (rad < 1) {
                rad = 1;
            }

            for (int r = 0; r < FW_RAYS; r++) {
                /* Twinkle out late-stage embers */
                if (t >= 11 && (((ny_frame + (uint32_t)r + (uint32_t)i) & 1u) == 0u)) {
                    continue;
                }
                if (t >= 14 && (((ny_frame + (uint32_t)r) % 3u) != 0u)) {
                    continue;
                }

                int px = s->x + (ray_dx[r] * rad) / 16;
                int py = s->y + (ray_dy[r] * rad) / 16 + grav;
                if (py >= 18 && py <= 104) {
                    set_vpx(px, py, true);
                }

                /* Style 0 (Chrysanthemum): trailing inner streak on even rays */
                if (s->style == 0 && t >= 2 && t <= 11 && ((r & 1) == 0)) {
                    int rad2 = (rad * 2) / 3;
                    int px2 = s->x + (ray_dx[r] * rad2) / 16;
                    int py2 = s->y + (ray_dy[r] * rad2) / 16 + (grav / 2);
                    if (py2 >= 18 && py2 <= 104) {
                        set_vpx(px2, py2, true);
                    }
                }
                /* Style 1 (Double-Ring): bright inner ring */
                else if (s->style == 1 && t >= 2 && t <= 10) {
                    int rad2 = rad / 2;
                    int px2 = s->x + (ray_dx[r] * rad2) / 16;
                    int py2 = s->y + (ray_dy[r] * rad2) / 16 + (grav / 2);
                    if (py2 >= 18 && py2 <= 104) {
                        set_vpx(px2, py2, true);
                    }
                }
                /* Style 2 (Willow Droop): cascading falling sparks */
                else if (s->style == 2 && t >= 3 && t <= 14) {
                    int py3 = py + 2;
                    if (py3 >= 18 && py3 <= 104) {
                        set_vpx(px, py3, true);
                    }
                }
            }
        }
    }
}

/* Cute 32x9 pixel rooftop skyline along y = 100..108 */
static const char *const art_skyline[9] = {
    "....##..............###.........",
    "...####....###.....#####........",
    "...####...#####....#####...##...",
    ".#######..#####...######..####..",
    ".##.#.##..#.#.#...##.#.#..####..",
    "#########.#####..#######.#######",
    "##.#.##.#.#####..#.##.##.#.##.##",
    "################################",
    "################################"
};

static void render_ny2027_screen(void) {
    if (img_obj == NULL) {
        return;
    }

    memset(img_buf + PALETTE_SIZE, 0x00, PIXEL_DATA_SIZE);

    /* Top & bottom sleek frame bars */
    draw_rect(0, 0, 32, 1, true, true);
    draw_rect(0, 127, 32, 1, true, true);

    /* 1. Compact Top Status Strip (y = 2..15) so Battery & BT stay readable */
    uint8_t soc = zmk_battery_state_of_charge();
    if (soc > 100u) {
        soc = 100u;
    }
    char pct_str[6];
    snprintf(pct_str, sizeof(pct_str), "%u%%", (unsigned int)soc);

#if IS_LEFT_CENTRAL
    draw_text4(2, 3, pct_str, true);
    int bt_prof = zmk_ble_active_profile_index();
    char pstr[2] = {(char)('1' + (bt_prof % 5)), '\0'};
    draw_text4(2, 10, pstr, true);
    if (zmk_ble_active_profile_is_connected()) {
        draw_rows(8, 11, icon_check, 4, true);
    } else if (zmk_ble_active_profile_is_open()) {
        draw_text4(8, 10, "*", true);
    } else {
        draw_rows(8, 10, icon_cross, 5, true);
    }
    bool is_usb = (zmk_endpoint_get_selected().transport == ZMK_TRANSPORT_USB);
    draw_text4(16, 10, is_usb ? "USB" : "BLE", true);
#else
    draw_rect(1, 2, 30, 14, true, true);
    set_vpx(1, 2, false);
    set_vpx(30, 2, false);
    set_vpx(1, 15, false);
    set_vpx(30, 15, false);
    draw_text4_center(3, pct_str, false);
    bool link_ok = zmk_split_bt_peripheral_is_connected();
    draw_text4_center(10, link_ok ? "LINK" : "LOST", false);
#endif
    /* Thin separator */
    for (int x = 1; x < 31; x += 2) {
        set_vpx(x, 17, true);
    }

    /* 2. Full-Sky Animated Fireworks behind banner */
    fw_draw_sky();

    /* 3. Floating 2026 -> 2027 Celebration Banner (y = 51..78) */
    bool alt_banner = ((ny_frame / 28u) & 1u) != 0u;
    bool sparkle_on = ((ny_frame / 4u) & 1u) != 0u;

    /* Clear interior behind banner so text stays razor sharp over fireworks */
    draw_rect(1, 51, 30, 27, true, false);
    draw_rect(1, 51, 30, 27, false, true);
    /* Chamfered festive corners with blinking sparkle dots */
    set_vpx(1, 51, false);  set_vpx(30, 51, false);
    set_vpx(1, 77, false);  set_vpx(30, 77, false);
    set_vpx(2, 52, sparkle_on);   set_vpx(29, 52, !sparkle_on);
    set_vpx(2, 76, !sparkle_on);  set_vpx(29, 76, sparkle_on);

#if IS_LEFT_CENTRAL
    if (!alt_banner) {
        /* 2026 ↓ 2027 */
        draw_text4_center(54, "2026", true);
        draw_rows(13, 62, icon_arrow_down, 4, true);
        /* Highlight 2027 in bright inverted pill! */
        draw_rect(3, 68, 26, 7, true, true);
        draw_text4_center(69, "2027", false);
    } else {
        /* HAPPY 2027! */
        draw_text4_center(55, "HAPPY", true);
        for (int x = 5; x < 27; x += 2) {
            set_vpx(x, 63, sparkle_on);
        }
        draw_rect(3, 66, 26, 8, true, true);
        draw_text4_center(68, "2027!", false);
    }
#else
    if (!alt_banner) {
        /* NEW YEAR! */
        draw_text4_center(55, "NEW", true);
        for (int x = 5; x < 27; x += 2) {
            set_vpx(x, 63, !sparkle_on);
        }
        draw_rect(3, 66, 26, 8, true, true);
        draw_text4_center(68, "YEAR!", false);
    } else {
        /* 2027 + 3 twinkling pixel hearts */
        draw_rect(3, 54, 26, 8, true, true);
        draw_text4_center(56, "2027", false);
        draw_rows(5, 67, icon_heart, 4, true);
        draw_rows(13, 66 + (sparkle_on ? 0 : 1), icon_heart, 4, true);
        draw_rows(21, 67, icon_heart, 4, true);
    }
#endif

    /* 4. Bottom Celebration Rooftop Skyline (y = 100..108) */
    draw_rows(0, 100, art_skyline, 9, true);

    /* 5. Bottom Twin Signature Badge (y = 112..123) */
#if IS_LEFT_CENTRAL
    draw_rect(2, 112, 28, 11, false, true);
    draw_text4(5, 115, "LXY", true);
    draw_rows(22, 116, icon_heart, 4, true);
#else
    draw_rect(2, 112, 28, 11, true, true);
    set_vpx(2, 112, false);  set_vpx(29, 112, false);
    set_vpx(2, 122, false);  set_vpx(29, 122, false);
    draw_rows(5, 116, icon_heart, 4, false);
    draw_text4(12, 115, "YSH", false);
#endif

    lv_obj_invalidate(img_obj);
}

static void ui_tick_cb(lv_timer_t *timer) {
    ARG_UNUSED(timer);

#if IS_LEFT_CENTRAL
    bool want_game = (zmk_keymap_highest_layer_active() == 4);
    custom_games_set_active(want_game);
#endif

    if (custom_games_is_active()) {
        if (custom_games_tick() || !was_in_game) {
            was_in_game = true;
            memset(img_buf + PALETTE_SIZE, 0x00, PIXEL_DATA_SIZE);
            custom_games_render(set_vpx);
            lv_obj_invalidate(img_obj);
        }
        return;
    }

    if (was_in_game) {
        was_in_game = false;
    }

    /* Update fireworks at 10 FPS (100ms) -> ultra smooth AND 100% safe on 100kHz I2C! */
    tick_div++;
    if (tick_div < 2) {
        return;
    }
    tick_div = 0;

    bool extra = atomic_cas(&launch_trigger, 1, 0);
    fw_step(extra);
    ny_frame++;
    render_ny2027_screen();
}

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    /* I1 palette: index 0 = black (OFF), index 1 = white (ON) in BGRA32 */
    img_buf[0] = 0x00; img_buf[1] = 0x00; img_buf[2] = 0x00; img_buf[3] = 0xFF;
    img_buf[4] = 0xFF; img_buf[5] = 0xFF; img_buf[6] = 0xFF; img_buf[7] = 0xFF;
    memset(img_buf + PALETTE_SIZE, 0x00, PIXEL_DATA_SIZE);

    img_obj = lv_image_create(screen);
    lv_image_set_src(img_obj, &screen_img_dsc);
    lv_obj_align(img_obj, LV_ALIGN_TOP_LEFT, 0, 0);

    was_in_game = false;
    ny_frame = 0;
    tick_div = 1;
    fw_init();
    lv_timer_create(ui_tick_cb, 50, NULL);
    ui_tick_cb(NULL);

    return screen;
}
