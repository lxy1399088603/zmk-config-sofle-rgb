/*
 * Sofle RGB Custom Vertical Dual-OLED Status Screen (32x128)
 * Left  (Central):    Battery icon + BT status + [USB/BLE] + [BASE/LOWR] + Cool Boy (LXY) + blink on keypress
 * Right (Peripheral): R-L BLE Link status + Cat-Ear Girl (YSH) + blink on keypress
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <lvgl.h>
#include <string.h>
#include <ctype.h>

#include <zmk/display.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>

#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#include <zmk/battery.h>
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
static atomic_t blink_trigger = ATOMIC_INIT(0);
static int blink_ticks = 0;

/* Track last rendered state to avoid unnecessary redraws */
struct ui_snapshot {
    bool initialized;
    bool blinking;
#if IS_LEFT_CENTRAL
    uint8_t batt_bars;
    bool is_usb;
    int bt_prof;
    bool bt_conn;
    bool bt_open;
    uint8_t layer_idx;
#else
    bool link_ok;
#endif
};

static struct ui_snapshot prev_state = {0};

/* Keypress listener on BOTH halves: trigger blink whenever a key is pressed */
static int blink_pos_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev != NULL && ev->state) {
        atomic_set(&blink_trigger, 1);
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

static void draw_rows(int ox, int oy, const char *const *rows, int h) {
    for (int y = 0; y < h; y++) {
        const char *r = rows[y];
        for (int x = 0; r[x] != '\0'; x++) {
            if (r[x] == '#') {
                set_vpx(ox + x, oy + y, true);
            }
        }
    }
}

/* Compact 4x6 bitmap font */
static const char *const *get_glyph4(char c) {
    static const char *const g_A[6] = {".##.","#..#","####","#..#","#..#","...."};
    static const char *const g_B[6] = {"###.","#..#","###.","#..#","###.","...."};
    static const char *const g_C[6] = {".###","#...","#...","#...",".###","...."};
    static const char *const g_D[6] = {"###.","#..#","#..#","#..#","###.","...."};
    static const char *const g_E[6] = {"####","#...","###.","#...","####","...."};
    static const char *const g_F[6] = {"####","#...","###.","#...","#...","...."};
    static const char *const g_G[6] = {".###","#...","#.##","#..#",".###","...."};
    static const char *const g_H[6] = {"#..#","#..#","####","#..#","#..#","...."};
    static const char *const g_I[6] = {"###.",".#..",".#..",".#..","###.","...."};
    static const char *const g_J[6] = {"..##","...#","...#","#..#",".##.","...."};
    static const char *const g_K[6] = {"#..#","#.#.","##..","#.#.","#..#","...."};
    static const char *const g_L[6] = {"#...","#...","#...","#...","####","...."};
    static const char *const g_M[6] = {"#..#","####","#..#","#..#","#..#","...."};
    static const char *const g_N[6] = {"#..#","##.#","#.##","#..#","#..#","...."};
    static const char *const g_O[6] = {".##.","#..#","#..#","#..#",".##.","...."};
    static const char *const g_P[6] = {"###.","#..#","###.","#...","#...","...."};
    static const char *const g_R[6] = {"###.","#..#","###.","#.#.","#..#","...."};
    static const char *const g_S[6] = {".###","#...",".##.","...#","###.","...."};
    static const char *const g_T[6] = {"###.",".#..",".#..",".#..",".#..","...."};
    static const char *const g_U[6] = {"#..#","#..#","#..#","#..#",".##.","...."};
    static const char *const g_V[6] = {"#..#","#..#","#..#",".##.",".##.","...."};
    static const char *const g_W[6] = {"#..#","#..#","#..#","####","#..#","...."};
    static const char *const g_X[6] = {"#..#",".##.",".##.","#..#","#..#","...."};
    static const char *const g_Y[6] = {"#..#","#..#",".##.",".#..",".#..","...."};
    static const char *const g_0[6] = {".##.","#.##","##.#","#..#",".##.","...."};
    static const char *const g_1[6] = {".#..","##..",".#..",".#..","###.","...."};
    static const char *const g_2[6] = {"###.","...#",".##.","#...","####","...."};
    static const char *const g_3[6] = {"###.","...#",".##.","...#","###.","...."};
    static const char *const g_4[6] = {"#..#","#..#","####","...#","...#","...."};
    static const char *const g_5[6] = {"####","#...","###.","...#","###.","...."};
    static const char *const g_dash[6] = {"....","....","###.","....","....","...."};
    static const char *const g_star[6] = {"....",".#..","###.",".#..","....","...."};

    switch (toupper((unsigned char)c)) {
    case 'A': return g_A; case 'B': return g_B; case 'C': return g_C; case 'D': return g_D;
    case 'E': return g_E; case 'F': return g_F; case 'G': return g_G; case 'H': return g_H;
    case 'I': return g_I; case 'J': return g_J; case 'K': return g_K; case 'L': return g_L;
    case 'M': return g_M; case 'N': return g_N; case 'O': return g_O; case 'P': return g_P;
    case 'R': return g_R; case 'S': return g_S; case 'T': return g_T; case 'U': return g_U;
    case 'V': return g_V; case 'W': return g_W; case 'X': return g_X; case 'Y': return g_Y;
    case '0': return g_0; case '1': return g_1; case '2': return g_2; case '3': return g_3;
    case '4': return g_4; case '5': return g_5; case '-': return g_dash; case '*': return g_star;
    default: return NULL;
    }
}

static void draw_text4(int x, int y, const char *txt, bool on) {
    int cx = x;
    for (int i = 0; txt[i] != '\0'; i++) {
        const char *const *g = get_glyph4(txt[i]);
        if (g != NULL) {
            for (int gy = 0; gy < 6; gy++) {
                for (int gx = 0; gx < 4; gx++) {
                    if (g[gy][gx] == '#') {
                        set_vpx(cx + gx, y + gy, on);
                    }
                }
            }
        }
        cx += 5;
    }
}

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

static const char *const icon_wave[5] = {
    "..#####..",
    ".#.....#.",
    "...###...",
    "..#...#..",
    "....#...."
};

static const char *const icon_heart[4] = {
    ".#.#.",
    "#####",
    ".###.",
    "..#.."
};

static const char *const icon_sparkle[3] = {
    "..#..",
    ".###.",
    "..#.."
};

#if IS_LEFT_CENTRAL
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

#if IS_LEFT_CENTRAL
    /* 1. Battery icon ONLY (4 bars, no percentage) */
    draw_rect(3, 4, 23, 10, false, true);
    draw_rect(26, 7, 3, 4, true, true);
    for (int b = 0; b < st->batt_bars && b < 4; b++) {
        draw_rect(5 + b * 5, 6, 4, 6, true, true);
    }

    /* 2. Left BT connection status directly below battery */
    draw_rows(4, 17, icon_bt, 9);
    char prof_str[2] = {(char)('1' + (st->bt_prof % 5)), '\0'};
    draw_text4(12, 19, prof_str, true);
    if (st->bt_conn) {
        draw_rows(21, 20, icon_check, 4);
    } else if (st->bt_open) {
        draw_text4(21, 19, "*", true);
    } else {
        draw_rows(21, 19, icon_cross, 5);
    }

    /* 3. Combined Output Mode + Layer Mode (no titles) */
    draw_rect(3, 29, 26, 9, true, true);
    draw_text4(9, 31, st->is_usb ? "USB" : "BLE", false);

    draw_rect(3, 40, 26, 9, false, true);
    const char *lname = "BASE";
    if (st->layer_idx == 1) {
        lname = "LOWR";
    } else if (st->layer_idx == 2) {
        lname = "RAIS";
    } else if (st->layer_idx >= 3) {
        lname = "ADJT";
    }
    draw_text4(6, 42, lname, true);

    /* 4. Sparkle divider aligned with right screen (y=52) */
    draw_rows(3, 52, icon_sparkle, 3);
    for (int x = 11; x < 21; x += 2) {
        set_vpx(x, 53, true);
    }
    draw_rows(24, 52, icon_sparkle, 3);

    /* Floating heart on right facing girl */
    draw_rows(24, 59, icon_heart, 4);

    /* 5. Cool Boy (American Front-Spike) with blink on keypress */
    draw_rows(1, 64, st->blinking ? art_boy_blink : art_boy_open, 43);

    /* 6. Bottom name: ♥ LXY ♥ */
    draw_rows(1, 114, icon_heart, 4);
    draw_text4(9, 114, "LXY", true);
    draw_rows(26, 114, icon_heart, 4);
#else
    /* 1. Right-to-Left BLE Link Status */
    draw_rows(11, 5, icon_wave, 5);
    draw_rows(4, 14, icon_bt, 9);
    draw_text4(11, 16, "R-L", true);

    draw_rect(3, 27, 26, 11, true, true);
    draw_text4(6, 30, st->link_ok ? "LINK" : "LOST", false);

    if (st->link_ok) {
        draw_text4(7, 41, "OK", true);
        draw_rows(20, 42, icon_check, 4);
    } else {
        draw_text4(7, 41, "NO", true);
        draw_rows(20, 41, icon_cross, 5);
    }

    /* 2. Sparkle divider aligned with left screen (y=52) */
    draw_rows(3, 52, icon_sparkle, 3);
    for (int x = 11; x < 21; x += 2) {
        set_vpx(x, 53, true);
    }
    draw_rows(24, 52, icon_sparkle, 3);

    /* Floating heart on left facing boy */
    draw_rows(3, 59, icon_heart, 4);

    /* 3. Cat-Ear Anime Girl with blink on keypress */
    draw_rows(0, 64, st->blinking ? art_girl_blink : art_girl_open, 43);

    /* 4. Bottom name: ♥ YSH ♥ */
    draw_rows(1, 114, icon_heart, 4);
    draw_text4(9, 114, "YSH", true);
    draw_rows(26, 114, icon_heart, 4);
#endif

    lv_obj_invalidate(img_obj);
}

static void ui_tick_cb(lv_timer_t *timer) {
    ARG_UNUSED(timer);

    if (atomic_cas(&blink_trigger, 1, 0)) {
        blink_ticks = 2; /* ~160ms blink */
    }

    struct ui_snapshot cur = {0};
    cur.initialized = true;
    cur.blinking = (blink_ticks > 0);
    if (blink_ticks > 0) {
        blink_ticks--;
    }

#if IS_LEFT_CENTRAL
    uint8_t soc = zmk_battery_state_of_charge();
    if (soc >= 80) {
        cur.batt_bars = 4;
    } else if (soc >= 55) {
        cur.batt_bars = 3;
    } else if (soc >= 30) {
        cur.batt_bars = 2;
    } else if (soc >= 10) {
        cur.batt_bars = 1;
    } else {
        cur.batt_bars = 0;
    }
    cur.is_usb = (zmk_endpoint_get_selected().transport == ZMK_TRANSPORT_USB);
    cur.bt_prof = zmk_ble_active_profile_index();
    cur.bt_conn = zmk_ble_active_profile_is_connected();
    cur.bt_open = zmk_ble_active_profile_is_open();
    cur.layer_idx = zmk_keymap_highest_layer_active();
#else
    cur.link_ok = zmk_split_bt_peripheral_is_connected();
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
    lv_timer_create(ui_tick_cb, 80, NULL);
    ui_tick_cb(NULL);

    return screen;
}
