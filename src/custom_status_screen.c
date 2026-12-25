/*
 * Sofle V2 Custom Vertical Dual-OLED Status Screen (32x128) — Proposal B (Black & White Twin)
 * Left  (Central / Black Case / LXY):
 *   Dark Night Moon battery card (pct + bar) + BT profile + [BLE/USB] + [BASE/LOWR] + Cool Boy (LXY) + Dark [LXY] badge
 * Right (Peripheral / White Case / YSH):
 *   Inverted Daylight Sun battery card (pct + bar) + R-L link + Inverted [LINK] + RGB Effect [AURA/WAVE/INK/STAR/RAIN/OFF] + Cat-Ear Girl (YSH) + Inverted [YSH] badge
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

#if IS_ENABLED(CONFIG_LED_STRIP) && !IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
extern const char *custom_rgb_get_effect_short_name(void);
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
static atomic_t blink_trigger = ATOMIC_INIT(0);
static int blink_ticks = 0;
static bool was_in_game = false;

/* Track last rendered state to avoid unnecessary redraws */
struct ui_snapshot {
    bool initialized;
    bool blinking;
    uint8_t batt_pct;
#if IS_LEFT_CENTRAL
    bool is_usb;
    int bt_prof;
    bool bt_conn;
    bool bt_open;
    uint8_t layer_idx;
#else
    bool link_ok;
    const char *rgb_name;
#endif
};

static struct ui_snapshot prev_state = {0};

/* Keypress listener on BOTH halves: trigger blink + feed Split Game Engine */
static int blink_pos_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev != NULL) {
        if (ev->state) {
            atomic_set(&blink_trigger, 1);
        }
        custom_games_on_key(ev->position, ev->state);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(lxy_ysh_blink, blink_pos_listener);
ZMK_SUBSCRIPTION(lxy_ysh_blink, zmk_position_state_changed);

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

/* Crisp 4x5 (and 5x5 '%') bitmap font */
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

#if !IS_LEFT_CENTRAL
/* Compact 3x5 font for "R-L" */
static const char *const *get_glyph3(char c) {
    static const char *const g3_L[5] = {"#..","#..","#..","#..","###"};
    static const char *const g3_R[5] = {"##.","#.#","##.","#.#","#.#"};
    static const char *const g3_d[5] = {"...","...","###","...","..."};

    switch (toupper((unsigned char)c)) {
    case 'L': return g3_L;
    case 'R': return g3_R;
    case '-': return g3_d;
    default: return NULL;
    }
}

static void draw_text3(int x, int y, const char *txt, bool on) {
    int cx = x;
    for (int i = 0; txt[i] != '\0'; i++) {
        const char *const *g = get_glyph3(txt[i]);
        if (g != NULL) {
            for (int gy = 0; gy < 5; gy++) {
                for (int gx = 0; gx < 3; gx++) {
                    if (g[gy][gx] == '#') {
                        set_vpx(cx + gx, y + gy, on);
                    }
                }
            }
        }
        cx += 4;
    }
}
#endif

static const char *const icon_bt[9] = {
    "..#..",
    "..##.",
    "#.#.#",
    ".###.",
    "..##.",
    ".###.",
    "#.#.#",
    "..##.",
    "..#.."
};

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

static const char *const icon_heart[4] = {
    ".#.#.",
    "#####",
    ".###.",
    "..#.."
};

#if IS_LEFT_CENTRAL
static const char *const icon_moon[6] = {
    "..###",
    ".##..",
    "##...",
    "##...",
    ".##..",
    "..###"
};

/* 32x43 Cool Boy with American Front-Spike Hair (美式前刺) - Eyes Open */
static const char *const art_boy_open[43] = {
    "................................",
    "...........#....#...............",
    "..........##...###...#..........",
    "........####..#####.##..........",
    ".......###############..........",
    "......#################.........",
    ".....####...#####...####........",
    ".....###.............###........",
    "....###..#...###...#..###.......",
    "....##..#.#.##.##.#.#..##.......",
    "....##.#..#.......#..#.##.......",
    "....#..#.............#..#.......",
    "...##..#..###...###..#..##......",
    "...#...#.............#...#......",
    "...#...#..####.####..#...#......",
    "...#...#..#.##.#.##..#...#......",
    "...#...#..####.####..#...#......",
    "...##..#.............#..##......",
    "....#..#.............#..#.......",
    "....#...#...........#...#.......",
    ".....#..#....###....#..#........",
    ".....#...#.....#...#...#........",
    "......#...##.....##...#.........",
    ".......##...#####...##..........",
    ".........###.###.###............",
    "......###...#####...###.........",
    ".....#...#..#...#..#...#........",
    "....#...#...#.#.#...#...#.......",
    "...#...#....#####....#...#......",
    "...#...#....#.#.#....#...#......",
    "..#...#.....#...#.....#...#.....",
    "..#...#.....#####.....#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#########################.....",
    "................................",
    "................................",
    "................................"
};

/* 32x43 Cool Boy - Blink Frame (- -) */
static const char *const art_boy_blink[43] = {
    "................................",
    "...........#....#...............",
    "..........##...###...#..........",
    "........####..#####.##..........",
    ".......###############..........",
    "......#################.........",
    ".....####...#####...####........",
    ".....###.............###........",
    "....###..#...###...#..###.......",
    "....##..#.#.##.##.#.#..##.......",
    "....##.#..#.......#..#.##.......",
    "....#..#.............#..#.......",
    "...##..#..###...###..#..##......",
    "...#...#.............#...#......",
    "...#...#.............#...#......",
    "...#...#..####.####..#...#......",
    "...#...#.............#...#......",
    "...##..#.............#..##......",
    "....#..#.............#..#.......",
    "....#...#...........#...#.......",
    ".....#..#....###....#..#........",
    ".....#...#.....#...#...#........",
    "......#...##.....##...#.........",
    ".......##...#####...##..........",
    ".........###.###.###............",
    "......###...#####...###.........",
    ".....#...#..#...#..#...#........",
    "....#...#...#.#.#...#...#.......",
    "...#...#....#####....#...#......",
    "...#...#....#.#.#....#...#......",
    "..#...#.....#...#.....#...#.....",
    "..#...#.....#####.....#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#...#...............#...#.....",
    "..#########################.....",
    "................................",
    "................................",
    "................................"
};
#else
static const char *const icon_sun[7] = {
    "..#..",
    "#.#.#",
    ".###.",
    "#####",
    ".###.",
    "#.#.#",
    "..#.."
};

/* 32x43 Cat-Ear Anime Girl - Eyes Open */
static const char *const art_girl_open[43] = {
    "................................",
    ".....##..................##.....",
    "....#..#................#..#....",
    "....#...#..##########..#...#....",
    "....#....##..........##....#....",
    "....#..##..............##..#....",
    "....###..................###....",
    "...##.....####....####.....##...",
    "..#.....##....####....##.....#..",
    "..#....#................#....#..",
    ".#....#....#..####..#....#....#.",
    ".#...#....#.#..##..#.#....#...#.",
    ".#..#....#..#..##..#..#....#..#.",
    ".#..#...#..............#...#..#.",
    ".#..#..#..####....####..#..#..#.",
    ".#..#..#..#..#....#..#..#..#..#.",
    ".#..#..#..####....####..#..#..#.",
    ".#..#..#..####....####..#..#..#.",
    ".#..#..#..#..#....#..#..#..#..#.",
    ".#..#..#................#..#..#.",
    ".#..#..#.##..........##.#..#..#.",
    ".#..#...#..............#...#..#.",
    ".#..#...#.....####.....#...#..#.",
    ".#..##...#............#...##..#.",
    ".#..#.#...##........##...#.#..#.",
    "..#.#..#....########....#..#.#..",
    "..#.#...##.....##.....##...#.#..",
    "..#.#....##...####...##....#.#..",
    "..#..#....###..##..###....#..#..",
    "..#..#....#..######..#....#..#..",
    "...#..#..#...#.##.#...#..#..#...",
    "...#..#.#....######....#.#..#...",
    "...#...##...#..##..#...##...#...",
    "....#..#...#...##...#...#..#....",
    "....#..#..#....##....#..#..#....",
    "....#..#..#...####...#..#..#....",
    "....#.#..#...#....#...#..#.#....",
    ".....#...#..#......#..#...#.....",
    "........#...########...#........",
    ".......#................#.......",
    "......#..................#......",
    ".....######################.....",
    "................................"
};

/* 32x43 Cat-Ear Anime Girl - Happy Blink Frame (^ ^) */
static const char *const art_girl_blink[43] = {
    "................................",
    ".....##..................##.....",
    "....#..#................#..#....",
    "....#...#..##########..#...#....",
    "....#....##..........##....#....",
    "....#..##..............##..#....",
    "....###..................###....",
    "...##.....####....####.....##...",
    "..#.....##....####....##.....#..",
    "..#....#................#....#..",
    ".#....#....#..####..#....#....#.",
    ".#...#....#.#..##..#.#....#...#.",
    ".#..#....#..#..##..#..#....#..#.",
    ".#..#...#..............#...#..#.",
    ".#..#..#................#..#..#.",
    ".#..#..#...##......##...#..#..#.",
    ".#..#..#..#..#....#..#..#..#..#.",
    ".#..#..#................#..#..#.",
    ".#..#..#................#..#..#.",
    ".#..#..#................#..#..#.",
    ".#..#..#.##..........##.#..#..#.",
    ".#..#...#..............#...#..#.",
    ".#..#...#.....####.....#...#..#.",
    ".#..##...#............#...##..#.",
    ".#..#.#...##........##...#.#..#.",
    "..#.#..#....########....#..#.#..",
    "..#.#...##.....##.....##...#.#..",
    "..#.#....##...####...##....#.#..",
    "..#..#....###..##..###....#..#..",
    "..#..#....#..######..#....#..#..",
    "...#..#..#...#.##.#...#..#..#...",
    "...#..#.#....######....#.#..#...",
    "...#...##...#..##..#...##...#...",
    "....#..#...#...##...#...#..#....",
    "....#..#..#....##....#..#..#....",
    "....#..#..#...####...#..#..#....",
    "....#.#..#...#....#...#..#.#....",
    ".....#...#..#......#..#...#.....",
    "........#...########...#........",
    ".......#................#.......",
    "......#..................#......",
    ".....######################.....",
    "................................"
};
#endif

static void render_screen(const struct ui_snapshot *st) {
    if (img_obj == NULL) {
        return;
    }

    memset(img_buf + PALETTE_SIZE, 0x00, PIXEL_DATA_SIZE);

    /* Top & bottom sleek frame bars */
    draw_rect(0, 0, 32, 1, true, true);
    draw_rect(0, 127, 32, 1, true, true);

    char pct_str[6];
    snprintf(pct_str, sizeof(pct_str), "%u%%", (unsigned int)st->batt_pct);
    int pct_w = text4_width(pct_str);
    int pct_x = 9 + ((20 - pct_w) / 2);
    if (pct_x < 9) {
        pct_x = 9;
    }
    int bar_fill = (int)((22u * st->batt_pct + 50u) / 100u);
    if (bar_fill > 22) {
        bar_fill = 22;
    }

#if IS_LEFT_CENTRAL
    /* 1. Dark Night Moon Battery Card (Black Case Theme) */
    draw_rect(1, 3, 30, 17, false, true);
    draw_rows(3, 6, icon_moon, 6, true);
    draw_text4(pct_x, 6, pct_str, true);
    draw_rect(4, 15, 24, 3, false, true);
    if (bar_fill > 0) {
        draw_rect(5, 16, bar_fill, 1, true, true);
    }

    /* 2. BT Profile + Connection Status */
    draw_rows(3, 23, icon_bt, 9, true);
    char prof_str[2] = {(char)('1' + (st->bt_prof % 5)), '\0'};
    draw_text4(11, 25, prof_str, true);
    if (st->bt_conn) {
        draw_rows(20, 26, icon_check, 4, true);
    } else if (st->bt_open) {
        draw_text4(20, 25, "*", true);
    } else {
        draw_rows(20, 25, icon_cross, 5, true);
    }

    /* 3. Dark Outlined Output Mode + Layer Pills */
    draw_rect(2, 33, 28, 9, false, true);
    draw_text4_center(35, st->is_usb ? "USB" : "BLE", true);

    draw_rect(2, 44, 28, 9, false, true);
    const char *lname = "BASE";
    if (st->layer_idx == 1) {
        lname = "LOWR";
    } else if (st->layer_idx == 2) {
        lname = "RAIS";
    } else if (st->layer_idx >= 3) {
        lname = "ADJT";
    }
    draw_text4_center(46, lname, true);

    /* 4. Minimal Dotted Divider (y=56) */
    for (int x = 2; x < 30; x += 3) {
        set_vpx(x, 56, true);
    }

    /* Floating heart on right facing girl */
    draw_rows(24, 60, icon_heart, 4, true);

    /* 5. Cool Boy (LXY) with blink on keypress */
    draw_rows(1, 64, st->blinking ? art_boy_blink : art_boy_open, 43, true);

    /* 6. Bottom Dark Framed Name Badge: [ LXY ] */
    draw_rect(2, 112, 28, 11, false, true);
    draw_text4_center(115, "LXY", true);
#else
    /* 1. Bright Inverted Daylight Sun Battery Card (White Case Theme) */
    draw_rect(1, 3, 30, 17, true, true);
    set_vpx(1, 3, false);
    set_vpx(30, 3, false);
    set_vpx(1, 19, false);
    set_vpx(30, 19, false);
    draw_rows(3, 5, icon_sun, 7, false);
    draw_text4(pct_x, 6, pct_str, false);
    draw_rect(4, 15, 24, 3, false, false);
    if (bar_fill > 0) {
        draw_rect(5, 16, bar_fill, 1, true, false);
    }

    /* 2. Right-to-Left BLE Link Status */
    draw_rows(3, 23, icon_bt, 9, true);
    draw_text3(10, 25, "R-L", true);
    if (st->link_ok) {
        draw_rows(24, 26, icon_check, 4, true);
    } else {
        draw_rows(24, 25, icon_cross, 5, true);
    }

    /* 3. Inverted LINK Pill (Outlined LOST when disconnected) + Current RGB Effect Pill */
    if (st->link_ok) {
        draw_rect(2, 33, 28, 9, true, true);
        draw_text4_center(35, "LINK", false);
    } else {
        draw_rect(2, 33, 28, 9, false, true);
        draw_text4_center(35, "LOST", true);
    }

    draw_rect(2, 44, 28, 9, false, true);
    draw_text4_center(46, st->rgb_name != NULL ? st->rgb_name : "RGB", true);

    /* 4. Minimal Dotted Divider (y=56) aligned with Left */
    for (int x = 2; x < 30; x += 3) {
        set_vpx(x, 56, true);
    }

    /* Floating heart on left facing boy */
    draw_rows(3, 60, icon_heart, 4, true);

    /* 5. Cat-Ear Anime Girl (YSH) with blink on keypress */
    draw_rows(0, 64, st->blinking ? art_girl_blink : art_girl_open, 43, true);

    /* 6. Bottom Bright Inverted Name Badge: [ YSH ] */
    draw_rect(2, 112, 28, 11, true, true);
    set_vpx(2, 112, false);
    set_vpx(29, 112, false);
    set_vpx(2, 122, false);
    set_vpx(29, 122, false);
    draw_text4_center(115, "YSH", false);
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
        memset(&prev_state, 0, sizeof(prev_state));
    }

    if (atomic_cas(&blink_trigger, 1, 0)) {
        blink_ticks = 3; /* ~150ms blink at 50ms tick */
    }

    struct ui_snapshot cur = {0};
    cur.initialized = true;
    cur.blinking = (blink_ticks > 0);
    if (blink_ticks > 0) {
        blink_ticks--;
    }

    uint8_t soc = zmk_battery_state_of_charge();
    cur.batt_pct = (soc > 100u) ? 100u : soc;

#if IS_LEFT_CENTRAL
    cur.is_usb = (zmk_endpoint_get_selected().transport == ZMK_TRANSPORT_USB);
    cur.bt_prof = zmk_ble_active_profile_index();
    cur.bt_conn = zmk_ble_active_profile_is_connected();
    cur.bt_open = zmk_ble_active_profile_is_open();
    cur.layer_idx = zmk_keymap_highest_layer_active();
#else
    cur.link_ok = zmk_split_bt_peripheral_is_connected();
#if IS_ENABLED(CONFIG_LED_STRIP) && !IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    cur.rgb_name = custom_rgb_get_effect_short_name();
#else
    cur.rgb_name = "RGB";
#endif
#endif

    if (memcmp(&cur, &prev_state, sizeof(cur)) != 0) {
        prev_state = cur;
        render_screen(&cur);
    }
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

    memset(&prev_state, 0, sizeof(prev_state));
    was_in_game = false;
    lv_timer_create(ui_tick_cb, 50, NULL);
    ui_tick_cb(NULL);

    return screen;
}
