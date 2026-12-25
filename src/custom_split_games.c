/*
 * Sofle V2 Extensible Split-Screen & Per-Key RGB Game Engine (32x128 Dual-OLED + 35-LED RGB + BLE Sync)
 *
 * Full-screen pure-game UI (zero LXY/YSH clutter) with 7 zero-lag 2-player split games:
 *   1) Split Dice ('1'):          5D Liar's Dice w/ Cup Hide+Open, 2D Sum Battle, 1D Quick Duel
 *   2) Quick-Draw Duel ('2'):     Hardware ms reaction timer + 35-LED white-gold FIRE! flash
 *   3) Pass the Bomb ('3'):       Hidden-fuse hot potato + random key defuse + red RGB strobe
 *   4) RGB Minefield ('4'):       23 lit keys/side, 1..3 hidden mines/side — extinguish on safe press!
 *   5) RGB Whack-a-Mole ('5'):    30s 23-key frantic whack duel with glowing mole LEDs!
 *   6) RGB Simon Says ('6'):      3x3 colorful memory sequence duel on both halves!
 *   7) Blind Stopwatch ('7'):     5.00s / 7.77s / 10.00s blind timer battle (0.01s precision)!
 */

#include "custom_split_games.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#include <zmk/behavior.h>
#define IS_GAME_CENTRAL 1
#else
#define IS_GAME_CENTRAL 0
#endif

/* ======================== SOFLE GLOBAL KEY POSITIONS (0..59) ======================== */
#define POS_1     1
#define POS_2     2
#define POS_3     3
#define POS_4     4
#define POS_5     5
#define POS_6     6
#define POS_7     7
#define POS_8     8
#define POS_9     9
#define POS_0     10
#define POS_Q     13
#define POS_W     14
#define POS_E     15
#define POS_R     16
#define POS_T     17
#define POS_U     19
#define POS_I     20
#define POS_O     21
#define POS_A     25
#define POS_S     26
#define POS_D     27
#define POS_F     28
#define POS_G     29
#define POS_H     30
#define POS_J     31
#define POS_K     32
#define POS_L     33
#define POS_X     38
#define POS_C     39
#define POS_V     40
#define POS_M     45
#define POS_COMMA 46
#define POS_DOT   47
#define POS_SPACE 54
#define POS_ENTER 55

#define NUM_LEDS      35
#define NUM_UNDERGLOW 6

/* ======================== SPLIT BLE BUS COMMANDS ======================== */
enum game_bus_cmd {
    BUS_CMD_MODE        = 0x01,
    BUS_CMD_DICE_L      = 0x02,
    BUS_CMD_DICE_R      = 0x03,
    BUS_CMD_DUEL_STATE  = 0x04,
    BUS_CMD_DUEL_TIMES  = 0x05,
    BUS_CMD_BOMB_STATE  = 0x06,
    BUS_CMD_MINE_LIT_L  = 0x07,
    BUS_CMD_MINE_LIT_R  = 0x08,
    BUS_CMD_MINE_REVEAL = 0x09,
    BUS_CMD_MOLE_STATE  = 0x0A,
    BUS_CMD_SIMON_STATE = 0x0B,
    BUS_CMD_TIME_STATE  = 0x0C,
    BUS_CMD_TIME_VALS   = 0x0D,
    BUS_CMD_CELEBRATE   = 0x0E,
};

/* ======================== CENTRAL -> PERIPHERAL ASYNC BUS QUEUE ======================== */
#if IS_GAME_CENTRAL
#define BUS_Q_SIZE 20
struct bus_msg {
    uint8_t cmd;
    uint32_t payload;
};

static struct bus_msg bus_q[BUS_Q_SIZE];
static volatile uint8_t bus_q_head = 0;
static volatile uint8_t bus_q_tail = 0;

static void bus_tx_work_handler(struct k_work *work) {
    ARG_UNUSED(work);
    const char *dev_name = custom_global_bus_dev_name();
    if (dev_name == NULL) {
        return;
    }

    for (int budget = 0; budget < BUS_Q_SIZE; budget++) {
        struct bus_msg m;
        bool has_msg = false;
        unsigned int key = irq_lock();
        if (bus_q_tail != bus_q_head) {
            m = bus_q[bus_q_tail];
            bus_q_tail = (uint8_t)((bus_q_tail + 1u) % BUS_Q_SIZE);
            has_msg = true;
        }
        irq_unlock(key);

        if (!has_msg) {
            break;
        }

        struct zmk_behavior_binding binding = {
            .behavior_dev = dev_name,
            .param1 = GAME_BUS_CMD_BASE | (uint32_t)m.cmd,
            .param2 = m.payload,
        };
        struct zmk_behavior_binding_event ev = {
            .layer = 0,
            .position = 0,
            .timestamp = k_uptime_get(),
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
            .source = 0,
#endif
        };
        zmk_behavior_invoke_binding(&binding, ev, true);
    }
}

K_WORK_DEFINE(game_bus_tx_work, bus_tx_work_handler);

static void bus_broadcast(uint8_t cmd, uint32_t payload) {
    unsigned int key = irq_lock();
    uint8_t next = (uint8_t)((bus_q_head + 1u) % BUS_Q_SIZE);
    if (next == bus_q_tail) {
        bus_q_tail = (uint8_t)((bus_q_tail + 1u) % BUS_Q_SIZE);
    }
    bus_q[bus_q_head].cmd = cmd;
    bus_q[bus_q_head].payload = payload;
    bus_q_head = next;
    irq_unlock(key);
    k_work_submit(&game_bus_tx_work);
}
#endif

/* ======================== FAST RNG & HELPERS ======================== */
static uint32_t g_rng = 0x9E3779B9u;
static uint32_t game_rand(void) {
    uint32_t x = g_rng ^ (uint32_t)k_uptime_get_32() ^ (uint32_t)k_cycle_get_32();
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    if (x == 0) {
        x = 0xA5A55A5Au;
    }
    g_rng = x;
    return x;
}

static uint8_t rand_die(void) {
    return (uint8_t)(1u + (game_rand() % 6u));
}

static uint8_t popcount23(uint32_t mask) {
    uint8_t c = 0;
    mask &= 0x7FFFFFu;
    while (mask) {
        c += (uint8_t)(mask & 1u);
        mask >>= 1;
    }
    return c;
}

/* ======================== PIXEL DRAWING HELPERS ======================== */
static void g_rect(game_set_px_fn spx, int x, int y, int w, int h, bool fill, bool on) {
    for (int iy = y; iy < y + h; iy++) {
        for (int ix = x; ix < x + w; ix++) {
            if (fill || ix == x || ix == x + w - 1 || iy == y || iy == y + h - 1) {
                spx(ix, iy, on);
            }
        }
    }
}

static void g_rows(game_set_px_fn spx, int ox, int oy, const char *const *rows, int h, bool on) {
    for (int y = 0; y < h; y++) {
        const char *r = rows[y];
        for (int x = 0; r[x] != '\0'; x++) {
            if (r[x] == '#') {
                spx(ox + x, oy + y, on);
            }
        }
    }
}

static const char *const *g_glyph4(char c, int *w_out) {
    static const char *const gA[5] = {".##.","#..#","####","#..#","#..#"};
    static const char *const gB[5] = {"###.","#..#","###.","#..#","###."};
    static const char *const gC[5] = {".###","#...","#...","#...",".###"};
    static const char *const gD[5] = {"###.","#..#","#..#","#..#","###."};
    static const char *const gE[5] = {"####","#...","###.","#...","####"};
    static const char *const gF[5] = {"####","#...","###.","#...","#..."};
    static const char *const gG[5] = {".###","#...","#.##","#..#",".###"};
    static const char *const gH[5] = {"#..#","#..#","####","#..#","#..#"};
    static const char *const gI[5] = {"###.",".#..",".#..",".#..","###."};
    static const char *const gJ[5] = {"..##","...#","...#","#..#",".##."};
    static const char *const gK[5] = {"#..#","#.#.","##..","#.#.","#..#"};
    static const char *const gL[5] = {"#...","#...","#...","#...","####"};
    static const char *const gM[5] = {"#..#","####","#..#","#..#","#..#"};
    static const char *const gN[5] = {"#..#","##.#","#.##","#..#","#..#"};
    static const char *const gO[5] = {".##.","#..#","#..#","#..#",".##."};
    static const char *const gP[5] = {"###.","#..#","###.","#...","#..."};
    static const char *const gQ[5] = {".##.","#..#","#..#","#.##",".###"};
    static const char *const gR[5] = {"###.","#..#","###.","#.#.","#..#"};
    static const char *const gS[5] = {".###","#...",".##.","...#","###."};
    static const char *const gT[5] = {"###.",".#..",".#..",".#..",".#.."};
    static const char *const gU[5] = {"#..#","#..#","#..#","#..#",".##."};
    static const char *const gV[5] = {"#..#","#..#","#..#",".##.",".##."};
    static const char *const gW[5] = {"#..#","#..#","#..#","####","#..#"};
    static const char *const gX[5] = {"#..#",".##.",".##.","#..#","#..#"};
    static const char *const gY[5] = {"#..#","#..#",".##.",".#..",".#.."};
    static const char *const g0[5] = {".##.","#.##","##.#","#..#",".##."};
    static const char *const g1[5] = {".#.","##.",".#.",".#.","###"};
    static const char *const g2[5] = {"###.","...#",".##.","#...","####"};
    static const char *const g3[5] = {"###.","...#",".##.","...#","###."};
    static const char *const g4[5] = {"#..#","#..#","####","...#","...#"};
    static const char *const g5[5] = {"####","#...","###.","...#","###."};
    static const char *const g6[5] = {".###","#...","###.","#..#",".##."};
    static const char *const g7[5] = {"####","...#","..#.",".#..",".#.."};
    static const char *const g8[5] = {".##.","#..#",".##.","#..#",".##."};
    static const char *const g9[5] = {".##.","#..#",".###","...#","###."};
    static const char *const gEx[5] = {".#.",".#.",".#.","...",".#."};
    static const char *const gCl[5] = {"...",".#.","...",".#.","..."};
    static const char *const gQs[5] = {".##.","#..#","..#.","....","..#."};
    static const char *const gPl[5] = {"....",".#..","###.",".#..","...."};
    static const char *const gDs[5] = {"....","....","###.","....","...."};
    static const char *const gGt[5] = {"#...",".#..","..#.",".#..","#..."};
    static const char *const gLt[5] = {"..#.",".#..","#...",".#..","..#."};
    static const char *const gDt[5] = {"..","..","..","..",".#"};
    static const char *const gSl[5] = {"...#","..#.",".#..","#...","...."};
    static const char *const gSp[5] = {"..","..","..","..",".."};

    *w_out = 4;
    switch (toupper((unsigned char)c)) {
    case 'A': return gA; case 'B': return gB; case 'C': return gC; case 'D': return gD;
    case 'E': return gE; case 'F': return gF; case 'G': return gG; case 'H': return gH;
    case 'I': return gI; case 'J': return gJ; case 'K': return gK; case 'L': return gL;
    case 'M': return gM; case 'N': return gN; case 'O': return gO; case 'P': return gP;
    case 'Q': return gQ; case 'R': return gR; case 'S': return gS; case 'T': return gT;
    case 'U': return gU; case 'V': return gV; case 'W': return gW; case 'X': return gX;
    case 'Y': return gY; case '0': return g0;
    case '1': *w_out = 3; return g1;
    case '2': return g2; case '3': return g3; case '4': return g4; case '5': return g5;
    case '6': return g6; case '7': return g7; case '8': return g8; case '9': return g9;
    case '!': *w_out = 3; return gEx;
    case ':': *w_out = 3; return gCl;
    case '?': return gQs;
    case '+': return gPl;
    case '-': return gDs;
    case '>': return gGt;
    case '<': return gLt;
    case '.': *w_out = 2; return gDt;
    case '/': return gSl;
    case ' ': *w_out = 2; return gSp;
    default: return NULL;
    }
}

static int g_text_w(const char *txt) {
    int total = 0;
    for (int i = 0; txt[i] != '\0'; i++) {
        int cw = 4;
        (void)g_glyph4(txt[i], &cw);
        total += cw + (txt[i + 1] != '\0' ? 1 : 0);
    }
    return total;
}

static void g_text(game_set_px_fn spx, int x, int y, const char *txt, bool on) {
    int cx = x;
    for (int i = 0; txt[i] != '\0'; i++) {
        int cw = 4;
        const char *const *g = g_glyph4(txt[i], &cw);
        if (g != NULL) {
            for (int gy = 0; gy < 5; gy++) {
                for (int gx = 0; gx < cw; gx++) {
                    if (g[gy][gx] == '#') {
                        spx(cx + gx, y + gy, on);
                    }
                }
            }
        }
        cx += cw + 1;
    }
}

static void g_text_center(game_set_px_fn spx, int y, const char *txt, bool on) {
    g_text(spx, (32 - g_text_w(txt)) / 2, y, txt, on);
}

static void g_big_char(game_set_px_fn spx, int ox, int oy, char ch, int scale, bool on) {
    int cw = 4;
    const char *const *g = g_glyph4(ch, &cw);
    if (g == NULL) return;
    for (int gy = 0; gy < 5; gy++) {
        for (int gx = 0; gx < cw; gx++) {
            if (g[gy][gx] == '#') {
                g_rect(spx, ox + gx * scale, oy + gy * scale, scale, scale, true, on);
            }
        }
    }
}

static void g_big_num2(game_set_px_fn spx, int y, uint16_t val, int scale, bool on) {
    char buf[6];
    snprintf(buf, sizeof(buf), "%u", (unsigned)val);
    int len = (int)strlen(buf);
    int total_w = 0;
    for (int i = 0; i < len; i++) {
        int cw = 4;
        (void)g_glyph4(buf[i], &cw);
        total_w += cw * scale + (i < len - 1 ? 2 : 0);
    }
    int cx = (32 - total_w) / 2;
    for (int i = 0; i < len; i++) {
        int cw = 4;
        (void)g_glyph4(buf[i], &cw);
        g_big_char(spx, cx, y, buf[i], scale, on);
        cx += cw * scale + 2;
    }
}

/* ======================== SHARED PIXEL ART ======================== */
static const char *const g_icon_crown[4] = {
    "#...#...#",
    "##.###.##",
    "#########",
    ".#######."
};

static const char *const g_art_gun[15] = {
    ".................#..#...",
    "..................##....",
    "................#..#..#.",
    "........................",
    ".....##############.....",
    "....################....",
    "...####...##............",
    "..######.####...........",
    "..#####...##............",
    "..######................",
    ".######.................",
    ".#####..................",
    ".####...................",
    "####....................",
    "####...................."
};

static const char *const g_art_skull[16] = {
    "......##########......",
    "....##############....",
    "...################...",
    "..##################..",
    "..##################..",
    "..###...######...###..",
    "..##.....####.....##..",
    "..##.....####.....##..",
    "..###...######...###..",
    "...#######..#######...",
    "....#####....#####....",
    ".....############.....",
    "......##########......",
    "......##.#..#.##......",
    "......##.#..#.##......",
    ".......########......."
};

static const char *const g_art_bolt[14] = {
    "...........#####........",
    "..........#####.........",
    ".........#####..........",
    "........#####...........",
    ".......######...........",
    "......#############.....",
    ".....#############......",
    "...........######.......",
    "..........#####.........",
    ".........#####..........",
    "........#####...........",
    ".......####.............",
    "......###...............",
    ".....##................."
};

static const char *const g_art_crosshair[16] = {
    ".......##.......",
    ".......##.......",
    "....########....",
    "..###..##..###..",
    ".##....##....##.",
    ".##..........##.",
    "##............##",
    "#####..##..#####",
    "#####..##..#####",
    "##............##",
    ".##..........##.",
    ".##....##....##.",
    "..###..##..###..",
    "....########....",
    ".......##.......",
    ".......##......."
};

static const char *const g_art_bomb[24] = {
    "..................#.#.....",
    "...................#......",
    "................#.#.#.....",
    "................##........",
    "..............##..........",
    ".............#............",
    "..........######..........",
    ".........########.........",
    ".......############.......",
    ".....################.....",
    "....##################....",
    "...#####...############...",
    "..#####..###############..",
    "..####..################..",
    "..####.#################..",
    "..######################..",
    "..######################..",
    "..######################..",
    "..######################..",
    "...####################...",
    "....##################....",
    ".....################.....",
    ".......############.......",
    ".........########........."
};

static const char *const g_art_shield[18] = {
    "....############....",
    "..################..",
    ".##################.",
    ".###............###.",
    ".###............###.",
    ".###.........#..###.",
    ".###........##..###.",
    ".###.......###..###.",
    "..###..#..###..###..",
    "..###.###.###..###..",
    "...###.#####..###...",
    "...###..###...###...",
    "....###..#...###....",
    ".....###....###.....",
    "......###..###......",
    ".......######.......",
    "........####........",
    ".........##........."
};

static const char *const g_art_boom[20] = {
    "............#..#............",
    "...#........####........#...",
    "....##.....######.....##....",
    ".....###..########..###.....",
    "..#...################...#..",
    "...####..##########..####...",
    "....####################....",
    ".##########################.",
    "...######################...",
    "....####################....",
    "..########################..",
    "....####################....",
    "...######################...",
    ".##########################.",
    "....####################....",
    "...####..##########..####...",
    "..#...################...#..",
    ".....###..########..###.....",
    "....##.....######.....##....",
    "...#........####........#..."
};

static const char *const g_art_clock[18] = {
    ".....########.....",
    ".......####.......",
    "....##########....",
    "..###........###..",
    ".##.....##.....##.",
    ".##.....##.....##.",
    "##......##......##",
    "##......##......##",
    "##......#####...##",
    "##..............##",
    "##..............##",
    ".##............##.",
    ".##............##.",
    "..###........###..",
    "....##########....",
    "......######......",
    ".................. ",
    ".................."
};

/* ======================== SHARED 23-KEY PLAYFIELD (ROWS 1..4) ======================== */
#define FIELD_KEY_COUNT 23
#define FIELD_ALL_LIT   0x7FFFFFu

static const uint8_t field_pos_l[FIELD_KEY_COUNT] = {
    12, 13, 14, 15, 16, 17,
    24, 25, 26, 27, 28, 29,
    36, 37, 38, 39, 40, 41,
    50, 51, 52, 53, 54
};
static const uint8_t field_pos_r[FIELD_KEY_COUNT] = {
    18, 19, 20, 21, 22, 23,
    30, 31, 32, 33, 34, 35,
    44, 45, 46, 47, 48, 49,
    55, 56, 57, 58, 59
};

static int field_find_idx(const uint8_t arr[FIELD_KEY_COUNT], uint32_t pos) {
    for (int i = 0; i < FIELD_KEY_COUNT; i++) {
        if (arr[i] == pos) return i;
    }
    return -1;
}

/* ======================== ENGINE GLOBAL STATE ======================== */
static bool g_active = false;
static uint8_t g_game_id = GAME_DICE;
static bool g_dirty = true;
static uint32_t g_frame = 0;

/* ============================================================================
 * GAME 1: SPLIT DICE (5D LIAR'S DICE + 2D BATTLE + 1D DUEL)
 * ============================================================================ */
enum dice_submode { DICE_5D = 0, DICE_2D = 1, DICE_1D = 2, DICE_SUB_COUNT = 3 };
enum dice_result  { DICE_RES_NONE = 0, DICE_RES_WIN = 1, DICE_RES_LOSE = 2, DICE_RES_DRAW = 3 };

struct dice_side_state {
    uint8_t vals[5];
    uint8_t anim_vals[5];
    uint8_t roll_ticks;
    bool hidden;
    bool rolled_round;
    uint8_t result;
};

static uint8_t dice_submode = DICE_5D;
static uint8_t dice_score_l = 0, dice_score_r = 0;
static struct dice_side_state dice_l, dice_r;

static void dice_sort5(uint8_t v[5]) {
    for (int i = 0; i < 4; i++) {
        for (int j = i + 1; j < 5; j++) {
            if (v[j] < v[i]) { uint8_t t = v[i]; v[i] = v[j]; v[j] = t; }
        }
    }
}

static uint32_t dice_pack(const struct dice_side_state *s, bool trigger_roll) {
    uint32_t p = 0;
    for (int i = 0; i < 5; i++) p |= ((uint32_t)(s->vals[i] & 0x7u)) << (i * 3);
    p |= ((uint32_t)(dice_submode & 0x3u)) << 15;
    p |= ((uint32_t)(s->hidden ? 1u : 0u)) << 17;
    p |= ((uint32_t)(trigger_roll ? 1u : 0u)) << 18;
    p |= ((uint32_t)(s->result & 0x3u)) << 19;
    p |= ((uint32_t)(dice_score_l & 0x1Fu)) << 21;
    p |= ((uint32_t)(dice_score_r & 0x1Fu)) << 26;
    return p;
}

static void dice_unpack(struct dice_side_state *s, uint32_t p) {
    for (int i = 0; i < 5; i++) {
        uint8_t v = (uint8_t)((p >> (i * 3)) & 0x7u);
        s->vals[i] = (v >= 1 && v <= 6) ? v : 1;
    }
    dice_submode = (uint8_t)((p >> 15) & 0x3u);
    if (dice_submode >= DICE_SUB_COUNT) dice_submode = DICE_5D;
    s->hidden = ((p >> 17) & 0x1u) != 0;
    bool trigger_roll = ((p >> 18) & 0x1u) != 0;
    s->result = (uint8_t)((p >> 19) & 0x3u);
    dice_score_l = (uint8_t)((p >> 21) & 0x1Fu);
    dice_score_r = (uint8_t)((p >> 26) & 0x1Fu);
    if (trigger_roll) s->roll_ticks = 12;
    g_dirty = true;
}

static void dice_reset_defaults(void) {
    for (int i = 0; i < 5; i++) {
        dice_l.vals[i] = (uint8_t)(i + 1);
        dice_r.vals[i] = (uint8_t)(6 - i);
        dice_l.anim_vals[i] = dice_l.vals[i];
        dice_r.anim_vals[i] = dice_r.vals[i];
    }
    dice_sort5(dice_r.vals);
    dice_l.roll_ticks = dice_r.roll_ticks = 0;
    dice_l.hidden = dice_r.hidden = false;
    dice_l.rolled_round = dice_r.rolled_round = false;
    dice_l.result = dice_r.result = DICE_RES_NONE;
    dice_score_l = dice_score_r = 0;
}

#if IS_GAME_CENTRAL
static void dice_central_sync(bool send_l, bool roll_l, bool send_r, bool roll_r) {
    if (send_l) bus_broadcast(BUS_CMD_DICE_L, dice_pack(&dice_l, roll_l));
    if (send_r) bus_broadcast(BUS_CMD_DICE_R, dice_pack(&dice_r, roll_r));
}

static void dice_central_roll(bool do_l, bool do_r) {
    if (dice_submode != DICE_5D && dice_l.result != DICE_RES_NONE) {
        dice_l.rolled_round = dice_r.rolled_round = false;
        dice_l.result = dice_r.result = DICE_RES_NONE;
    }
    if (do_l) {
        for (int i = 0; i < 5; i++) dice_l.vals[i] = rand_die();
        if (dice_submode == DICE_5D) dice_sort5(dice_l.vals);
        dice_l.rolled_round = true;
        dice_l.result = DICE_RES_NONE;
        if (dice_submode != DICE_5D) dice_l.hidden = false;
    }
    if (do_r) {
        for (int i = 0; i < 5; i++) dice_r.vals[i] = rand_die();
        if (dice_submode == DICE_5D) dice_sort5(dice_r.vals);
        dice_r.rolled_round = true;
        dice_r.result = DICE_RES_NONE;
        if (dice_submode != DICE_5D) dice_r.hidden = false;
    }
    if (dice_submode != DICE_5D && dice_l.rolled_round && dice_r.rolled_round) {
        int sum_l = (dice_submode == DICE_1D) ? dice_l.vals[0] : (dice_l.vals[0] + dice_l.vals[1]);
        int sum_r = (dice_submode == DICE_1D) ? dice_r.vals[0] : (dice_r.vals[0] + dice_r.vals[1]);
        if (sum_l > sum_r) {
            dice_l.result = DICE_RES_WIN; dice_r.result = DICE_RES_LOSE;
            if (dice_score_l < 31) dice_score_l++;
            bus_broadcast(BUS_CMD_CELEBRATE, 0u | (195u << 8));
        } else if (sum_r > sum_l) {
            dice_l.result = DICE_RES_LOSE; dice_r.result = DICE_RES_WIN;
            if (dice_score_r < 31) dice_score_r++;
            bus_broadcast(BUS_CMD_CELEBRATE, 1u | (335u << 8));
        } else {
            dice_l.result = dice_r.result = DICE_RES_DRAW;
            bus_broadcast(BUS_CMD_CELEBRATE, 2u | (45u << 8));
        }
        dice_central_sync(true, do_l, true, do_r);
    } else {
        dice_central_sync(do_l, do_l, do_r, do_r);
    }
}
#endif

static void dice_draw_single(game_set_px_fn spx, int ox, int oy, int sz, uint8_t val, bool inverted) {
    if (inverted) {
        g_rect(spx, ox, oy, sz, sz, true, true);
        spx(ox, oy, false); spx(ox + sz - 1, oy, false);
        spx(ox, oy + sz - 1, false); spx(ox + sz - 1, oy + sz - 1, false);
        if (sz >= 22) {
            spx(ox + 1, oy, false); spx(ox, oy + 1, false);
            spx(ox + sz - 2, oy, false); spx(ox + sz - 1, oy + 1, false);
            spx(ox, oy + sz - 2, false); spx(ox + 1, oy + sz - 1, false);
            spx(ox + sz - 1, oy + sz - 2, false); spx(ox + sz - 2, oy + sz - 1, false);
        }
    } else {
        g_rect(spx, ox, oy, sz, sz, false, true);
        if (sz >= 22) g_rect(spx, ox + 1, oy + 1, sz - 2, sz - 2, false, true);
        spx(ox, oy, false); spx(ox + sz - 1, oy, false);
        spx(ox, oy + sz - 1, false); spx(ox + sz - 1, oy + sz - 1, false);
    }
    bool pip_on = !inverted;
    int pip_sz = (sz >= 26) ? 5 : ((sz >= 22) ? 4 : 3);
    int pad = (sz >= 26) ? 4 : 3;
    int coords[3] = { pad, (sz - pip_sz) / 2, sz - pad - pip_sz };
    uint16_t mask = 0;
    switch (val) {
    case 1: mask = (1u << 4); break;
    case 2: mask = (1u << 0) | (1u << 8); break;
    case 3: mask = (1u << 0) | (1u << 4) | (1u << 8); break;
    case 4: mask = (1u << 0) | (1u << 2) | (1u << 6) | (1u << 8); break;
    case 5: mask = (1u << 0) | (1u << 2) | (1u << 4) | (1u << 6) | (1u << 8); break;
    case 6: mask = (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 6) | (1u << 8); break;
    default: mask = (1u << 4); break;
    }
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            if (mask & (1u << (r * 3 + c))) {
                int px = ox + coords[c], py = oy + coords[r];
                g_rect(spx, px, py, pip_sz, pip_sz, true, pip_on);
                if (pip_sz >= 4) {
                    spx(px, py, !pip_on); spx(px + pip_sz - 1, py, !pip_on);
                    spx(px, py + pip_sz - 1, !pip_on); spx(px + pip_sz - 1, py + pip_sz - 1, !pip_on);
                }
            }
        }
    }
}

static void dice_draw_cup(game_set_px_fn spx, bool inverted) {
    for (int row = 0; row < 54; row++) {
        int inset = (row * 4) / 54;
        int x0 = 6 - (inset / 2), w = 20 + inset, y = 38 + row;
        if (inverted) g_rect(spx, x0, y, w, 1, true, true);
        else {
            spx(x0, y, true); spx(x0 + w - 1, y, true);
            if (row <= 1 || row >= 52) g_rect(spx, x0, y, w, 1, true, true);
        }
    }
    g_rect(spx, 2, 92, 28, 4, true, true);
    g_text_center(spx, 60, "???", !inverted);
    g_text_center(spx, 104, "OPEN", true);
    g_text_center(spx, 113, "KEY O", true);
}

static bool dice_tick(void) {
    struct dice_side_state *me = IS_GAME_CENTRAL ? &dice_l : &dice_r;
    if (me->roll_ticks > 0) {
        me->roll_ticks--;
        bool flip = (me->roll_ticks > 5) || ((me->roll_ticks & 1u) == 0);
        if (flip && me->roll_ticks > 0) {
            for (int i = 0; i < 5; i++) me->anim_vals[i] = rand_die();
        } else if (me->roll_ticks == 0) {
            memcpy(me->anim_vals, me->vals, 5);
        }
        return true;
    }
    return false;
}

static void dice_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;
    const struct dice_side_state *me = IS_GAME_CENTRAL ? &dice_l : &dice_r;
    const uint8_t *show = (me->roll_ticks > 0) ? me->anim_vals : me->vals;

    g_rect(spx, 0, 0, 32, 1, true, true);
    g_rect(spx, 0, 127, 32, 1, true, true);

    if (dice_submode == DICE_5D) {
        g_rect(spx, 1, 2, 30, 9, is_right, true);
        const char *hdr = (me->roll_ticks > 0) ? "ROLL" : (me->hidden ? "5D CUP" : "5D");
        g_text_center(spx, 4, hdr, !is_right);
        if (me->hidden && me->roll_ticks == 0) {
            dice_draw_cup(spx, is_right);
        } else {
            for (int i = 0; i < 5; i++) {
                int shake = (me->roll_ticks > 0) ? (((me->roll_ticks + i) & 1) ? -1 : 1) : 0;
                dice_draw_single(spx, 6 + shake, 14 + i * 22, 19, show[i], is_right);
            }
        }
        return;
    }

    g_rect(spx, 1, 2, 30, 9, is_right, true);
    g_text_center(spx, 4, (dice_submode == DICE_2D) ? "2D" : "1D", !is_right);
    char sc[8];
    snprintf(sc, sizeof(sc), "%u:%u", (unsigned)dice_score_l, (unsigned)dice_score_r);
    g_text_center(spx, 14, sc, true);
    for (int x = 2; x < 30; x += 2) spx(x, 22, true);

    if (me->roll_ticks > 0) g_text_center(spx, 28, "ROLL", true);
    else if (me->result == DICE_RES_WIN) { g_rows(spx, 11, 25, g_icon_crown, 4, true); g_text_center(spx, 31, "WIN!", true); }
    else if (me->result == DICE_RES_LOSE) g_text_center(spx, 29, "LOSE", true);
    else if (me->result == DICE_RES_DRAW) g_text_center(spx, 29, "DRAW", true);
    else g_text_center(spx, 29, "GO!", true);

    int shake = (me->roll_ticks > 0) ? ((me->roll_ticks & 1) ? -1 : 1) : 0;
    if (dice_submode == DICE_2D) {
        dice_draw_single(spx, 4 + shake, 40, 24, show[0], is_right);
        dice_draw_single(spx, 4 - shake, 68, 24, show[1], is_right);
        if (me->roll_ticks == 0) {
            char pt[8];
            snprintf(pt, sizeof(pt), "%u PT", (unsigned)(show[0] + show[1]));
            g_rect(spx, 2, 100, 28, 11, !is_right, true);
            g_text_center(spx, 103, pt, is_right);
        }
    } else {
        dice_draw_single(spx, 2 + shake, 48, 28, show[0], is_right);
        if (me->roll_ticks == 0) {
            char pt[8];
            snprintf(pt, sizeof(pt), "%u PT", (unsigned)show[0]);
            g_rect(spx, 2, 88, 28, 11, !is_right, true);
            g_text_center(spx, 91, pt, is_right);
        }
    }
    g_text_center(spx, 117, "ROLL", true);
}

/* ============================================================================
 * GAME 2: WESTERN QUICK-DRAW DUEL (HARDWARE MS TIMER + 35-LED WHITE FLASH)
 * ============================================================================ */
enum duel_state_e { DUEL_IDLE = 0, DUEL_WAIT = 1, DUEL_FIRE = 2, DUEL_RESULT = 3 };

static uint8_t duel_state = DUEL_IDLE, duel_winner = 0;
static bool duel_foul = false;
static uint8_t duel_score_l = 0, duel_score_r = 0;
static uint16_t duel_ms_l = 0, duel_ms_r = 0;
#if IS_GAME_CENTRAL
static int64_t duel_fire_at_ms = 0, duel_result_at_ms = 0;
#endif

static void duel_reset_all(void) {
    duel_state = DUEL_IDLE; duel_winner = 0; duel_foul = false;
    duel_score_l = duel_score_r = 0; duel_ms_l = duel_ms_r = 0;
}

#if IS_GAME_CENTRAL
static void duel_central_sync(void) {
    uint32_t p1 = ((uint32_t)(duel_state & 0x7u)) | ((uint32_t)(duel_winner & 0x3u) << 3) |
                  ((uint32_t)(duel_foul ? 1u : 0u) << 5) | ((uint32_t)(duel_score_l & 0x3Fu) << 6) |
                  ((uint32_t)(duel_score_r & 0x3Fu) << 12);
    uint32_t p2 = ((uint32_t)(duel_ms_l & 0xFFFu)) | ((uint32_t)(duel_ms_r & 0xFFFu) << 12);
    bus_broadcast(BUS_CMD_DUEL_TIMES, p2);
    bus_broadcast(BUS_CMD_DUEL_STATE, p1);
}

static void duel_central_start_round(void) {
    duel_state = DUEL_WAIT; duel_winner = 0; duel_foul = false;
    duel_ms_l = duel_ms_r = 0;
    duel_fire_at_ms = k_uptime_get() + 1600 + (int64_t)(game_rand() % 3000u);
    duel_central_sync();
}
#endif

static bool duel_tick(void) {
#if IS_GAME_CENTRAL
    if (duel_state == DUEL_WAIT && k_uptime_get() >= duel_fire_at_ms) {
        duel_state = DUEL_FIRE;
        duel_central_sync();
        return true;
    } else if (duel_state == DUEL_FIRE && duel_winner != 0 && (k_uptime_get() - duel_result_at_ms) >= 600) {
        duel_state = DUEL_RESULT;
        duel_central_sync();
        return true;
    }
#endif
    return (duel_state == DUEL_WAIT && (g_frame % 6u) == 0);
}

static void duel_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;
    if (duel_state == DUEL_FIRE && duel_winner == 0) {
        g_rect(spx, 0, 0, 32, 128, true, true);
        g_rect(spx, 2, 2, 28, 124, false, false);
        g_text_center(spx, 14, "FIRE!", false);
        g_rows(spx, 4, 34, g_art_bolt, 14, false);
        g_rect(spx, 3, 64, 26, 22, true, false);
        g_text_center(spx, 72, "FIRE!", true);
        g_text_center(spx, 98, "SHOOT", false);
        g_text_center(spx, 108, "NOW!", false);
        return;
    }

    g_rect(spx, 0, 0, 32, 1, true, true);
    g_rect(spx, 0, 127, 32, 1, true, true);
    g_rect(spx, 1, 2, 30, 9, is_right, true);
    g_text_center(spx, 4, "DUEL", !is_right);
    char sc[10];
    snprintf(sc, sizeof(sc), "%u : %u", (unsigned)duel_score_l, (unsigned)duel_score_r);
    g_text_center(spx, 14, sc, true);
    for (int x = 2; x < 30; x += 2) spx(x, 22, true);

    if (duel_state == DUEL_IDLE) {
        g_text_center(spx, 32, "READY", true);
        g_rows(spx, 8, 48, g_art_crosshair, 16, true);
        g_rect(spx, 2, 76, 28, 12, !is_right, true);
        g_text_center(spx, 79, "START", is_right);
        g_text_center(spx, 100, is_right ? "ENTER" : "SPACE", true);
        return;
    }
    if (duel_state == DUEL_WAIT) {
        g_text_center(spx, 32, "HOLD", true);
        g_rows(spx, 8, 50, g_art_crosshair, 16, true);
        const char *dots = ((g_frame / 6u) % 3u == 0) ? "." : (((g_frame / 6u) % 3u == 1) ? ".." : "...");
        g_text_center(spx, 78, dots, true);
        g_text_center(spx, 98, "WAIT", true);
        return;
    }

    bool i_won = (!is_right && duel_winner == 1) || (is_right && duel_winner == 2);
    uint16_t my_ms = is_right ? duel_ms_r : duel_ms_l;
    uint16_t op_ms = is_right ? duel_ms_l : duel_ms_r;
    if (i_won) {
        g_rows(spx, 11, 27, g_icon_crown, 4, true);
        g_text_center(spx, 34, "WIN!", true);
        g_rows(spx, 4, 48, g_art_gun, 15, true);
        g_rect(spx, 1, 74, 30, 13, true, true);
        if (duel_foul) { g_text_center(spx, 78, "FOUL!", false); g_text_center(spx, 98, "SAFE", true); }
        else {
            char ms_str[10]; snprintf(ms_str, sizeof(ms_str), "%uMS", (unsigned)my_ms);
            g_text_center(spx, 78, ms_str, false); g_text_center(spx, 98, "FAST!", true);
        }
    } else {
        g_text_center(spx, 32, duel_foul ? "FOUL!" : "SLOW", true);
        g_rows(spx, 5, 47, g_art_skull, 16, true);
        g_rect(spx, 1, 74, 30, 13, false, true);
        if (duel_foul) { g_text_center(spx, 78, "EARLY", true); g_text_center(spx, 98, "LOSE", true); }
        else if (my_ms > 0) {
            char ms_str[10]; snprintf(ms_str, sizeof(ms_str), "%uMS", (unsigned)my_ms);
            g_text_center(spx, 78, ms_str, true);
            if (my_ms >= op_ms && op_ms > 0) {
                char diff[10]; snprintf(diff, sizeof(diff), "+%uMS", (unsigned)(my_ms - op_ms));
                g_text_center(spx, 98, diff, true);
            }
        } else { g_text_center(spx, 78, "---MS", true); g_text_center(spx, 98, "LATE!", true); }
    }
    g_text_center(spx, 114, "NEXT", true);
}

/* ============================================================================
 * GAME 3: PASS THE BOMB (RANDOM KEY DEFUSE + ACCELERATING RED RGB STROBE)
 * ============================================================================ */
enum bomb_state_e { BOMB_IDLE = 0, BOMB_ACTIVE = 1, BOMB_BOOM = 2 };

static const uint8_t bomb_keys_l[7] = { POS_Q, POS_W, POS_E, POS_A, POS_S, POS_D, POS_F };
static const char    bomb_ch_l[7]   = { 'Q',   'W',   'E',   'A',   'S',   'D',   'F'   };
static const uint8_t bomb_keys_r[7] = { POS_U, POS_I, POS_O, POS_H, POS_J, POS_K, POS_L };
static const char    bomb_ch_r[7]   = { 'U',   'I',   'O',   'H',   'J',   'K',   'L'   };

static uint8_t bomb_state = BOMB_IDLE, bomb_holder = 0, bomb_target = 0, bomb_urgency = 0;
static uint8_t bomb_score_l = 0, bomb_score_r = 0, bomb_loser = 0;
#if IS_GAME_CENTRAL
static int64_t bomb_start_ms = 0, bomb_end_ms = 0, bomb_boom_at_ms = 0;
#endif

static void bomb_reset_all(void) {
    bomb_state = BOMB_IDLE; bomb_holder = 0; bomb_target = 0; bomb_urgency = 0;
    bomb_score_l = bomb_score_r = 0; bomb_loser = 0;
}

#if IS_GAME_CENTRAL
static void bomb_central_sync(void) {
    uint32_t p = ((uint32_t)(bomb_state & 0x3u)) | ((uint32_t)(bomb_holder & 0x1u) << 2) |
                 ((uint32_t)(bomb_target & 0x7u) << 3) | ((uint32_t)(bomb_urgency & 0x3u) << 6) |
                 ((uint32_t)(bomb_score_l & 0x3Fu) << 8) | ((uint32_t)(bomb_score_r & 0x3Fu) << 14) |
                 ((uint32_t)(bomb_loser & 0x3u) << 20);
    bus_broadcast(BUS_CMD_BOMB_STATE, p);
}

static void bomb_central_start_round(void) {
    bomb_state = BOMB_ACTIVE;
    bomb_holder = (uint8_t)(game_rand() & 1u);
    bomb_target = (uint8_t)(game_rand() % 7u);
    bomb_urgency = 0; bomb_loser = 0;
    bomb_start_ms = k_uptime_get();
    bomb_end_ms = bomb_start_ms + 7500 + (int64_t)(game_rand() % 10500u);
    bomb_central_sync();
}
#endif

static bool bomb_tick(void) {
#if IS_GAME_CENTRAL
    if (bomb_state == BOMB_ACTIVE) {
        int64_t now = k_uptime_get();
        if (now >= bomb_end_ms) {
            bomb_state = BOMB_BOOM; bomb_boom_at_ms = now;
            if (bomb_holder == 0) { bomb_loser = 1; if (bomb_score_r < 63) bomb_score_r++; }
            else { bomb_loser = 2; if (bomb_score_l < 63) bomb_score_l++; }
            bomb_central_sync();
            return true;
        }
        int64_t total = bomb_end_ms - bomb_start_ms, rem = bomb_end_ms - now;
        uint8_t urg = 0;
        if (total > 0) {
            if (rem * 100 < total * 15) urg = 3;
            else if (rem * 100 < total * 35) urg = 2;
            else if (rem * 100 < total * 65) urg = 1;
        }
        if (urg != bomb_urgency) { bomb_urgency = urg; bomb_central_sync(); }
    }
#endif
    return (bomb_state == BOMB_ACTIVE && (g_frame % 5u) == 0);
}

static void bomb_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;
    char sc[10];
    snprintf(sc, sizeof(sc), "%u : %u", (unsigned)bomb_score_l, (unsigned)bomb_score_r);

    if (bomb_state == BOMB_BOOM) {
        bool i_lost = (!is_right && bomb_loser == 1) || (is_right && bomb_loser == 2);
        if (i_lost) {
            g_rect(spx, 0, 0, 32, 128, false, true); g_rect(spx, 2, 2, 28, 124, false, true);
            g_text_center(spx, 10, "BOMB", true); g_rows(spx, 2, 24, g_art_boom, 20, true);
            g_text_center(spx, 52, "BOOM!", true); g_rect(spx, 3, 66, 26, 13, true, true);
            g_text_center(spx, 70, "LOSE", false); g_text_center(spx, 90, sc, true);
            g_text_center(spx, 110, "NEXT", true);
        } else {
            g_rect(spx, 0, 0, 32, 1, true, true); g_rect(spx, 0, 127, 32, 1, true, true);
            g_rect(spx, 1, 2, 30, 9, is_right, true); g_text_center(spx, 4, "BOMB", !is_right);
            g_text_center(spx, 14, sc, true); for (int x = 2; x < 30; x += 2) spx(x, 22, true);
            g_rows(spx, 11, 28, g_icon_crown, 4, true); g_text_center(spx, 35, "WIN!", true);
            g_rows(spx, 6, 52, g_art_shield, 18, true); g_text_center(spx, 84, "SAFE!", true);
            g_text_center(spx, 110, "NEXT", true);
        }
        return;
    }

    g_rect(spx, 0, 0, 32, 1, true, true); g_rect(spx, 0, 127, 32, 1, true, true);
    g_rect(spx, 1, 2, 30, 9, is_right, true); g_text_center(spx, 4, "BOMB", !is_right);
    g_text_center(spx, 14, sc, true); for (int x = 2; x < 30; x += 2) spx(x, 22, true);

    if (bomb_state == BOMB_IDLE) {
        g_rows(spx, 3, 34, g_art_bomb, 24, true);
        g_rect(spx, 2, 72, 28, 12, !is_right, true); g_text_center(spx, 75, "START", is_right);
        g_text_center(spx, 98, is_right ? "ENTER" : "SPACE", true);
        return;
    }

    bool i_hold = (!is_right && bomb_holder == 0) || (is_right && bomb_holder == 1);
    if (i_hold) {
        bool blink = ((g_frame / 5u) & 1u) == 0;
        g_rect(spx, 2, 26, 28, 9, blink, true); g_text_center(spx, 28, "PRESS", !blink);
        g_rows(spx, 3, 40, g_art_bomb, 24, true);
        g_rect(spx, 3, 72, 26, 27, false, true); g_rect(spx, 4, 73, 24, 25, false, true);
        char tc = is_right ? bomb_ch_r[bomb_target % 7u] : bomb_ch_l[bomb_target % 7u];
        g_big_char(spx, 10, 78, tc, 3, true);
        g_text_center(spx, 106, "PASS!", true);
        g_text_center(spx, 115, is_right ? "<<<" : ">>>", true);
    } else {
        g_text_center(spx, 32, "SAFE", true); g_rows(spx, 6, 48, g_art_shield, 18, true);
        g_text_center(spx, 80, "WAIT", true); g_text_center(spx, 92, is_right ? "<<<" : ">>>", true);
        g_text_center(spx, 110, "READY", true);
    }
}

/* ============================================================================
 * GAME 4: FULL-KEY RGB MINEFIELD (23 LIT KEYS/SIDE, 1..3 HIDDEN MINES/SIDE)
 * ============================================================================ */
enum mine_state_e { MINE_PLAY = 0, MINE_BOOM = 1 };

static uint8_t mine_state = MINE_PLAY, mine_count = 1;
static uint32_t mine_lit_l = FIELD_ALL_LIT, mine_lit_r = FIELD_ALL_LIT;
static uint32_t mine_mask_l = 0, mine_mask_r = 0;
static uint8_t mine_loser = 0, mine_stepped_idx = 0, mine_stepped_side = 0;
static uint8_t mine_score_l = 0, mine_score_r = 0;
#if IS_GAME_CENTRAL
static int64_t mine_boom_at_ms = 0;
#endif

#if IS_GAME_CENTRAL
static uint32_t mine_plant_random(uint8_t count) {
    uint32_t mask = 0;
    uint8_t planted = 0;
    for (int tries = 0; tries < 64 && planted < count; tries++) {
        uint8_t idx = (uint8_t)(game_rand() % FIELD_KEY_COUNT);
        uint32_t bit = (1u << idx);
        if ((mask & bit) == 0) { mask |= bit; planted++; }
    }
    if (mask == 0) mask = 1u;
    return mask;
}

static void mine_central_sync(bool reveal) {
    uint32_t p_l = (mine_lit_l & FIELD_ALL_LIT) | ((uint32_t)(mine_count & 0x3u) << 23) |
                   ((uint32_t)(mine_state & 0x3u) << 25) | ((uint32_t)(mine_loser & 0x3u) << 27);
    uint32_t p_r = (mine_lit_r & FIELD_ALL_LIT) | ((uint32_t)(mine_score_l & 0xFu) << 23) |
                   ((uint32_t)(mine_score_r & 0xFu) << 27);
    bus_broadcast(BUS_CMD_MINE_LIT_L, p_l);
    bus_broadcast(BUS_CMD_MINE_LIT_R, p_r);
    if (reveal) {
        uint32_t p_rev = (mine_mask_r & FIELD_ALL_LIT) | ((uint32_t)(mine_stepped_idx & 0x1Fu) << 23) |
                         ((uint32_t)(mine_stepped_side & 0x1u) << 28);
        bus_broadcast(BUS_CMD_MINE_REVEAL, p_rev);
    }
}

static void mine_central_new_round(bool reset_scores) {
    if (reset_scores) { mine_score_l = 0; mine_score_r = 0; }
    mine_state = MINE_PLAY; mine_loser = 0;
    mine_lit_l = FIELD_ALL_LIT; mine_lit_r = FIELD_ALL_LIT;
    mine_mask_l = mine_plant_random(mine_count);
    mine_mask_r = mine_plant_random(mine_count);
    mine_central_sync(false);
}
#endif

static void mine_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;
    char sc[10];
    snprintf(sc, sizeof(sc), "%u : %u", (unsigned)mine_score_l, (unsigned)mine_score_r);

    if (mine_state == MINE_BOOM) {
        bool i_lost = (!is_right && mine_loser == 1) || (is_right && mine_loser == 2);
        if (i_lost) {
            g_rect(spx, 0, 0, 32, 128, false, true); g_rect(spx, 2, 2, 28, 124, false, true);
            g_text_center(spx, 10, "MINE", true); g_rows(spx, 2, 24, g_art_boom, 20, true);
            g_text_center(spx, 52, "BOOM!", true); g_rect(spx, 3, 66, 26, 13, true, true);
            g_text_center(spx, 70, "LOSE", false); g_text_center(spx, 90, sc, true);
            g_text_center(spx, 110, "NEXT", true);
        } else {
            g_rect(spx, 0, 0, 32, 1, true, true); g_rect(spx, 0, 127, 32, 1, true, true);
            g_rect(spx, 1, 2, 30, 9, is_right, true); g_text_center(spx, 4, "MINE", !is_right);
            g_text_center(spx, 14, sc, true); for (int x = 2; x < 30; x += 2) spx(x, 22, true);
            g_rows(spx, 11, 28, g_icon_crown, 4, true); g_text_center(spx, 35, "WIN!", true);
            g_rows(spx, 6, 52, g_art_shield, 18, true); g_text_center(spx, 84, "SAFE!", true);
            g_text_center(spx, 110, "NEXT", true);
        }
        return;
    }

    g_rect(spx, 0, 0, 32, 1, true, true); g_rect(spx, 0, 127, 32, 1, true, true);
    g_rect(spx, 1, 2, 30, 9, is_right, true);
    char hdr[8]; snprintf(hdr, sizeof(hdr), "M %uB", (unsigned)mine_count);
    g_text_center(spx, 4, hdr, !is_right);
    g_text_center(spx, 14, sc, true); for (int x = 2; x < 30; x += 2) spx(x, 22, true);
    g_rows(spx, 3, 28, g_art_bomb, 24, true);

    uint8_t my_rem = popcount23(is_right ? mine_lit_r : mine_lit_l);
    uint8_t op_rem = popcount23(is_right ? mine_lit_l : mine_lit_r);
    g_rect(spx, 2, 60, 28, 22, !is_right, true);
    g_big_num2(spx, 66, my_rem, 2, is_right);
    g_text_center(spx, 88, "LEFT", true);
    char op_str[10]; snprintf(op_str, sizeof(op_str), "VS %u", (unsigned)op_rem);
    g_text_center(spx, 100, op_str, true);
    g_text_center(spx, 114, "SAFE?", true);
}

/* ============================================================================
 * GAME 5: FULL-KEY RGB WHACK-A-MOLE (30 SECOND FRANTIC DUEL!)
 * ============================================================================ */
enum mole_state_e { MOLE_IDLE = 0, MOLE_PLAY = 1, MOLE_OVER = 2 };

static uint8_t mole_state = MOLE_IDLE;
static uint8_t mole_idx_l = 0, mole_idx_r = 0;
static uint8_t mole_sec_rem = 30;
static uint8_t mole_score_l = 0, mole_score_r = 0;
static uint8_t mole_hit_flash = 0; /* Local hit green flash ticks */
#if IS_GAME_CENTRAL
static int64_t mole_end_ms = 0, mole_over_at_ms = 0;
#endif

static void mole_reset_all(void) {
    mole_state = MOLE_IDLE;
    mole_idx_l = 8; mole_idx_r = 8;
    mole_sec_rem = 30;
    mole_score_l = mole_score_r = 0;
    mole_hit_flash = 0;
}

#if IS_GAME_CENTRAL
static void mole_central_sync(void) {
    uint32_t p = ((uint32_t)(mole_state & 0x3u)) |
                 ((uint32_t)(mole_idx_l & 0x1Fu) << 2) |
                 ((uint32_t)(mole_idx_r & 0x1Fu) << 7) |
                 ((uint32_t)(mole_sec_rem & 0x1Fu) << 12) |
                 ((uint32_t)(mole_score_l & 0x7Fu) << 17) |
                 ((uint32_t)(mole_score_r & 0x7Fu) << 24);
    bus_broadcast(BUS_CMD_MOLE_STATE, p);
}

static void mole_central_start(void) {
    mole_state = MOLE_PLAY;
    mole_score_l = mole_score_r = 0;
    mole_sec_rem = 30;
    mole_idx_l = (uint8_t)(game_rand() % FIELD_KEY_COUNT);
    mole_idx_r = (uint8_t)(game_rand() % FIELD_KEY_COUNT);
    mole_end_ms = k_uptime_get() + 30000;
    mole_central_sync();
}
#endif

static bool mole_tick(void) {
    if (mole_hit_flash > 0) mole_hit_flash--;
#if IS_GAME_CENTRAL
    if (mole_state == MOLE_PLAY) {
        int64_t now = k_uptime_get();
        if (now >= mole_end_ms) {
            mole_state = MOLE_OVER;
            mole_sec_rem = 0;
            mole_over_at_ms = now;
            mole_central_sync();
            return true;
        }
        uint8_t sec = (uint8_t)((mole_end_ms - now + 999) / 1000);
        if (sec > 30) sec = 30;
        if (sec != mole_sec_rem) {
            mole_sec_rem = sec;
            mole_central_sync();
            return true;
        }
    }
#endif
    return false;
}

static void mole_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;
    g_rect(spx, 0, 0, 32, 1, true, true); g_rect(spx, 0, 127, 32, 1, true, true);
    g_rect(spx, 1, 2, 30, 9, is_right, true); g_text_center(spx, 4, "MOLE", !is_right);

    if (mole_state == MOLE_IDLE) {
        g_text_center(spx, 18, "30 SEC", true);
        g_rows(spx, 8, 34, g_art_crosshair, 16, true);
        g_text_center(spx, 58, "HIT", true);
        g_text_center(spx, 68, "LIT!", true);
        g_rect(spx, 2, 84, 28, 12, !is_right, true);
        g_text_center(spx, 87, "START", is_right);
        g_text_center(spx, 108, is_right ? "ENTER" : "SPACE", true);
        return;
    }

    if (mole_state == MOLE_OVER) {
        char sc[10]; snprintf(sc, sizeof(sc), "%u:%u", (unsigned)mole_score_l, (unsigned)mole_score_r);
        bool draw = (mole_score_l == mole_score_r);
        bool i_won = (!is_right && mole_score_l > mole_score_r) || (is_right && mole_score_r > mole_score_l);
        g_text_center(spx, 16, "TIME!", true);
        for (int x = 2; x < 30; x += 2) spx(x, 24, true);
        if (draw) {
            g_text_center(spx, 38, "DRAW!", true);
        } else if (i_won) {
            g_rows(spx, 11, 32, g_icon_crown, 4, true);
            g_text_center(spx, 40, "WIN!", true);
        } else {
            g_text_center(spx, 40, "LOSE", true);
        }
        g_rect(spx, 2, 58, 28, 22, !is_right, true);
        g_big_num2(spx, 64, is_right ? mole_score_r : mole_score_l, 2, is_right);
        g_text_center(spx, 88, sc, true);
        g_text_center(spx, 110, "NEXT", true);
        return;
    }

    /* MOLE_PLAY */
    char tstr[8]; snprintf(tstr, sizeof(tstr), "%uS", (unsigned)mole_sec_rem);
    g_text_center(spx, 15, tstr, true);
    /* Timer progress bar */
    g_rect(spx, 1, 24, 30, 4, false, true);
    int bar_w = (int)((28u * mole_sec_rem) / 30u);
    if (bar_w > 0) g_rect(spx, 2, 25, bar_w, 2, true, true);

    /* My Giant Score */
    uint8_t my_sc = is_right ? mole_score_r : mole_score_l;
    uint8_t op_sc = is_right ? mole_score_l : mole_score_r;
    g_rect(spx, 2, 38, 28, 24, !is_right, true);
    g_big_num2(spx, 45, my_sc, 2, is_right);

    g_text_center(spx, 70, "SCORE", true);
    char op[10]; snprintf(op, sizeof(op), "VS %u", (unsigned)op_sc);
    g_text_center(spx, 84, op, true);
    g_text_center(spx, 108, "WHACK!", true);
}

/* ============================================================================
 * GAME 6: RGB SIMON SAYS (3x3 COLORFUL MEMORY SEQUENCE DUEL!)
 * ============================================================================ */
enum simon_state_e { SIMON_IDLE = 0, SIMON_SHOW = 1, SIMON_INPUT = 2, SIMON_OVER = 3 };

#define SIMON_PAD_COUNT 9
#define SIMON_MAX_SEQ   16

/* Mirror-symmetric 3x3 center pad on each half */
static const uint8_t simon_pos_l[SIMON_PAD_COUNT] = {
    POS_W, POS_E, POS_R,
    POS_S, POS_D, POS_F,
    POS_X, POS_C, POS_V
};
static const uint8_t simon_pos_r[SIMON_PAD_COUNT] = {
    POS_U, POS_I, POS_O,
    POS_J, POS_K, POS_L,
    POS_M, POS_COMMA, POS_DOT
};

/* 9 Vivid Distinct RGB Colors for the 3x3 Simon Pad */
static const uint8_t simon_rgb[SIMON_PAD_COUNT][3] = {
    {255,  30,  30}, /* 0: Red */
    {255, 140,   0}, /* 1: Orange */
    {255, 240,  20}, /* 2: Yellow */
    { 30, 255,  60}, /* 3: Green */
    { 20, 240, 255}, /* 4: Cyan */
    { 40, 100, 255}, /* 5: Blue */
    {170,  40, 255}, /* 6: Violet */
    {255,  40, 190}, /* 7: Magenta */
    {255, 255, 255}, /* 8: Pure White */
};

static uint8_t simon_state = SIMON_IDLE;
static uint8_t simon_level = 1;
static uint8_t simon_show_key = 15; /* 0..8 when lit, 15 when gap/off */
static uint8_t simon_prog_l = 0, simon_prog_r = 0;
static bool simon_done_l = false, simon_done_r = false;
static uint8_t simon_loser = 0; /* 1=L, 2=R */
static uint8_t simon_local_flash_key = 15;
static uint8_t simon_local_flash_ticks = 0;
#if IS_GAME_CENTRAL
static uint8_t simon_seq[SIMON_MAX_SEQ];
static uint8_t simon_seq_len = 3;
static uint8_t simon_show_idx = 0;
static bool simon_show_on = false;
static int64_t simon_next_step_ms = 0;
static int64_t simon_over_at_ms = 0;
#endif

static int simon_find_idx(const uint8_t arr[SIMON_PAD_COUNT], uint32_t pos) {
    for (int i = 0; i < SIMON_PAD_COUNT; i++) {
        if (arr[i] == pos) return i;
    }
    return -1;
}

static void simon_reset_all(void) {
    simon_state = SIMON_IDLE; simon_level = 1; simon_show_key = 15;
    simon_prog_l = simon_prog_r = 0; simon_done_l = simon_done_r = false;
    simon_loser = 0; simon_local_flash_key = 15; simon_local_flash_ticks = 0;
}

#if IS_GAME_CENTRAL
static void simon_central_sync(void) {
    uint32_t p = ((uint32_t)(simon_state & 0x3u)) |
                 ((uint32_t)(simon_level & 0x1Fu) << 2) |
                 ((uint32_t)(simon_show_key & 0xFu) << 7) |
                 ((uint32_t)(simon_prog_l & 0x1Fu) << 11) |
                 ((uint32_t)(simon_prog_r & 0x1Fu) << 16) |
                 ((uint32_t)(simon_done_l ? 1u : 0u) << 21) |
                 ((uint32_t)(simon_done_r ? 1u : 0u) << 22) |
                 ((uint32_t)(simon_loser & 0x3u) << 23);
    bus_broadcast(BUS_CMD_SIMON_STATE, p);
}

static void simon_central_start_level(uint8_t lvl) {
    simon_level = lvl;
    simon_seq_len = (uint8_t)MIN(2 + lvl, SIMON_MAX_SEQ); /* Lvl 1 -> 3 steps, Lvl 2 -> 4 steps ... */
    if (lvl == 1) {
        for (int i = 0; i < SIMON_MAX_SEQ; i++) {
            simon_seq[i] = (uint8_t)(game_rand() % SIMON_PAD_COUNT);
        }
    }
    simon_state = SIMON_SHOW;
    simon_show_idx = 0;
    simon_show_on = false;
    simon_show_key = 15;
    simon_prog_l = simon_prog_r = 0;
    simon_done_l = simon_done_r = false;
    simon_loser = 0;
    simon_next_step_ms = k_uptime_get() + 450;
    simon_central_sync();
}
#endif

static bool simon_tick(void) {
    if (simon_local_flash_ticks > 0) simon_local_flash_ticks--;
#if IS_GAME_CENTRAL
    int64_t now = k_uptime_get();
    if (simon_state == SIMON_SHOW && now >= simon_next_step_ms) {
        if (!simon_show_on) {
            if (simon_show_idx >= simon_seq_len) {
                /* Finished showing sequence -> players' turn! */
                simon_state = SIMON_INPUT;
                simon_show_key = 15;
                simon_central_sync();
                return true;
            }
            simon_show_on = true;
            simon_show_key = simon_seq[simon_show_idx];
            simon_next_step_ms = now + 480;
            simon_central_sync();
            return true;
        } else {
            simon_show_on = false;
            simon_show_key = 15;
            simon_show_idx++;
            simon_next_step_ms = now + 220;
            simon_central_sync();
            return true;
        }
    } else if (simon_state == SIMON_INPUT && simon_done_l && simon_done_r && now >= simon_next_step_ms) {
        if (simon_level < 14) simon_central_start_level((uint8_t)(simon_level + 1u));
        else simon_central_start_level(1);
        return true;
    }
#endif
    return false;
}

static void simon_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;
    g_rect(spx, 0, 0, 32, 1, true, true); g_rect(spx, 0, 127, 32, 1, true, true);
    g_rect(spx, 1, 2, 30, 9, is_right, true); g_text_center(spx, 4, "SIMON", !is_right);

    if (simon_state == SIMON_IDLE) {
        g_text_center(spx, 18, "3X3", true);
        g_text_center(spx, 28, "MEMORY", true);
        /* Draw mini 3x3 pad icon */
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                g_rect(spx, 5 + c * 8, 42 + r * 8, 6, 6, ((r + c) & 1) == 0, true);
            }
        }
        g_rect(spx, 2, 78, 28, 12, !is_right, true); g_text_center(spx, 81, "START", is_right);
        g_text_center(spx, 102, is_right ? "ENTER" : "SPACE", true);
        return;
    }

    char lv[8]; snprintf(lv, sizeof(lv), "LVL %u", (unsigned)simon_level);
    g_text_center(spx, 15, lv, true);
    for (int x = 2; x < 30; x += 2) spx(x, 23, true);

    if (simon_state == SIMON_OVER) {
        bool i_lost = (!is_right && simon_loser == 1) || (is_right && simon_loser == 2);
        if (i_lost) {
            g_text_center(spx, 34, "MISS!", true);
            g_rows(spx, 5, 48, g_art_skull, 16, true);
            g_rect(spx, 3, 74, 26, 12, true, true); g_text_center(spx, 77, "LOSE", false);
        } else {
            g_rows(spx, 11, 32, g_icon_crown, 4, true);
            g_text_center(spx, 40, "WIN!", true);
            g_rows(spx, 6, 54, g_art_shield, 18, true);
        }
        g_text_center(spx, 104, "NEXT", true);
        return;
    }

    /* Draw live 3x3 mini pad mirror on OLED */
    uint8_t active_cell = (simon_state == SIMON_SHOW) ? simon_show_key : 15;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            uint8_t idx = (uint8_t)(r * 3 + c);
            g_rect(spx, 4 + c * 8, 36 + r * 8, 7, 7, (idx == active_cell), true);
        }
    }

    uint8_t seq_len = (uint8_t)MIN(2 + simon_level, SIMON_MAX_SEQ);
    if (simon_state == SIMON_SHOW) {
        g_rect(spx, 2, 74, 28, 11, true, true);
        g_text_center(spx, 77, "WATCH", false);
        g_text_center(spx, 96, "MEM!", true);
    } else {
        bool i_done = is_right ? simon_done_r : simon_done_l;
        uint8_t my_p = is_right ? simon_prog_r : simon_prog_l;
        if (i_done) {
            g_rect(spx, 2, 74, 28, 11, true, true);
            g_text_center(spx, 77, "OK!", false);
            g_text_center(spx, 96, "WAIT", true);
        } else {
            g_text_center(spx, 74, "GO!", true);
            char pr[10]; snprintf(pr, sizeof(pr), "%u/%u", (unsigned)my_p, (unsigned)seq_len);
            g_text_center(spx, 90, pr, true);
        }
    }
}

/* ============================================================================
 * GAME 7: BLIND STOPWATCH DUEL (5.00S / 7.77S / 10.00S, 0.01S ACCURACY!)
 * ============================================================================ */
enum time_state_e { TIME_IDLE = 0, TIME_RUN = 1, TIME_RESULT = 2 };

static const uint16_t time_targets_cs[3] = { 500, 777, 1000 };

static uint8_t time_state = TIME_IDLE;
static uint16_t time_target_cs = 1000;
static bool time_locked_l = false, time_locked_r = false;
static uint8_t time_winner = 0; /* 1=L, 2=R, 3=DRAW */
static uint8_t time_score_l = 0, time_score_r = 0;
static uint16_t time_stop_l_cs = 0, time_stop_r_cs = 0;
static int64_t time_local_start_ms = 0;
#if IS_GAME_CENTRAL
static int64_t time_result_at_ms = 0;
#endif

static void time_reset_all(void) {
    time_state = TIME_IDLE; time_target_cs = 1000;
    time_locked_l = time_locked_r = false; time_winner = 0;
    time_score_l = time_score_r = 0; time_stop_l_cs = time_stop_r_cs = 0;
}

#if IS_GAME_CENTRAL
static void time_central_sync(void) {
    uint32_t p1 = ((uint32_t)(time_state & 0x3u)) |
                  ((uint32_t)(time_target_cs & 0x7FFu) << 2) |
                  ((uint32_t)(time_locked_l ? 1u : 0u) << 13) |
                  ((uint32_t)(time_locked_r ? 1u : 0u) << 14) |
                  ((uint32_t)(time_winner & 0x3u) << 15) |
                  ((uint32_t)(time_score_l & 0x3Fu) << 17) |
                  ((uint32_t)(time_score_r & 0x3Fu) << 23);
    uint32_t p2 = ((uint32_t)(time_stop_l_cs & 0xFFFu)) |
                  ((uint32_t)(time_stop_r_cs & 0xFFFu) << 12);
    bus_broadcast(BUS_CMD_TIME_VALS, p2);
    bus_broadcast(BUS_CMD_TIME_STATE, p1);
}

static void time_central_start_round(void) {
    time_state = TIME_RUN;
    time_target_cs = time_targets_cs[game_rand() % 3u];
    time_locked_l = time_locked_r = false;
    time_winner = 0;
    time_stop_l_cs = time_stop_r_cs = 0;
    time_local_start_ms = k_uptime_get();
    time_central_sync();
}

static void time_central_finish(void) {
    int diff_l = (int)time_stop_l_cs - (int)time_target_cs;
    int diff_r = (int)time_stop_r_cs - (int)time_target_cs;
    if (diff_l < 0) diff_l = -diff_l;
    if (diff_r < 0) diff_r = -diff_r;
    if (!time_locked_l) diff_l = 9999;
    if (!time_locked_r) diff_r = 9999;

    if (diff_l < diff_r) {
        time_winner = 1;
        if (time_score_l < 63) time_score_l++;
    } else if (diff_r < diff_l) {
        time_winner = 2;
        if (time_score_r < 63) time_score_r++;
    } else {
        time_winner = 3;
    }
    time_state = TIME_RESULT;
    time_result_at_ms = k_uptime_get();
    time_central_sync();
}
#endif

static bool time_tick(void) {
    if (time_state == TIME_RUN) {
        int64_t elapsed_ms = k_uptime_get() - time_local_start_ms;
#if IS_GAME_CENTRAL
        /* Auto timeout 5s after target if someone forgot to press */
        if (elapsed_ms >= ((int64_t)time_target_cs * 10 + 5000)) {
            time_central_finish();
            return true;
        }
#endif
        /* Only animate OLED during first 2.2s visible phase -> zero wasted I2C while blind! */
        return (elapsed_ms <= 2200);
    }
    return false;
}

static void time_fmt_cs(char *out, size_t n, uint16_t cs) {
    snprintf(out, n, "%u.%02u", (unsigned)(cs / 100u), (unsigned)(cs % 100u));
}

static void time_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;
    g_rect(spx, 0, 0, 32, 1, true, true); g_rect(spx, 0, 127, 32, 1, true, true);
    g_rect(spx, 1, 2, 30, 9, is_right, true); g_text_center(spx, 4, "TIME", !is_right);

    char sc[10]; snprintf(sc, sizeof(sc), "%u : %u", (unsigned)time_score_l, (unsigned)time_score_r);
    g_text_center(spx, 14, sc, true);
    for (int x = 2; x < 30; x += 2) spx(x, 22, true);

    if (time_state == TIME_IDLE) {
        g_rows(spx, 7, 30, g_art_clock, 16, true);
        g_text_center(spx, 54, "BLIND", true);
        g_text_center(spx, 64, "COUNT", true);
        g_rect(spx, 2, 80, 28, 12, !is_right, true); g_text_center(spx, 83, "START", is_right);
        g_text_center(spx, 104, is_right ? "ENTER" : "SPACE", true);
        return;
    }

    char tgt[10]; time_fmt_cs(tgt, sizeof(tgt), time_target_cs);
    g_text_center(spx, 27, "GOAL", true);
    g_rect(spx, 2, 35, 28, 11, false, true);
    g_text_center(spx, 38, tgt, true);

    if (time_state == TIME_RUN) {
        bool i_locked = is_right ? time_locked_r : time_locked_l;
        if (i_locked) {
            g_rect(spx, 2, 60, 28, 14, true, true);
            g_text_center(spx, 65, "LOCK!", false);
            g_text_center(spx, 88, "WAIT", true);
            return;
        }
        int64_t elapsed_ms = k_uptime_get() - time_local_start_ms;
        if (elapsed_ms < 2000) {
            uint16_t cur_cs = (uint16_t)(elapsed_ms / 10);
            char cur[10]; time_fmt_cs(cur, sizeof(cur), cur_cs);
            g_rect(spx, 2, 60, 28, 14, true, true);
            g_text_center(spx, 65, cur, false);
            g_text_center(spx, 88, "COUNT", true);
        } else {
            g_rect(spx, 2, 60, 28, 14, false, true);
            g_text_center(spx, 65, "?.??", true);
            g_text_center(spx, 88, "BLIND", true);
            g_text_center(spx, 102, "PRESS", true);
        }
        return;
    }

    /* TIME_RESULT */
    bool draw = (time_winner == 3);
    bool i_won = (!is_right && time_winner == 1) || (is_right && time_winner == 2);
    uint16_t my_cs = is_right ? time_stop_r_cs : time_stop_l_cs;
    bool my_ok = is_right ? time_locked_r : time_locked_l;

    if (draw) {
        g_text_center(spx, 54, "DRAW!", true);
    } else if (i_won) {
        g_rows(spx, 11, 50, g_icon_crown, 4, true);
        g_text_center(spx, 57, "WIN!", true);
    } else {
        g_text_center(spx, 56, "LOSE", true);
    }

    g_rect(spx, 2, 70, 28, 13, i_won, true);
    if (my_ok) {
        char my_s[10]; time_fmt_cs(my_s, sizeof(my_s), my_cs);
        g_text_center(spx, 74, my_s, !i_won);
        int err = (int)my_cs - (int)time_target_cs;
        char err_s[10];
        if (err >= 0) snprintf(err_s, sizeof(err_s), "+%u.%02u", (unsigned)(err / 100), (unsigned)(err % 100));
        else { int ae = -err; snprintf(err_s, sizeof(err_s), "-%u.%02u", (unsigned)(ae / 100), (unsigned)(ae % 100)); }
        g_text_center(spx, 90, err_s, true);
    } else {
        g_text_center(spx, 74, "LATE!", !i_won);
    }
    g_text_center(spx, 112, "NEXT", true);
}

/* ============================================================================
 * 30 FPS PER-KEY + UNDERGLOW RGB GAME OVERRIDE ENGINE
 * ============================================================================ */
static struct led_rgb rgb_scale(uint8_t r, uint8_t g, uint8_t b, uint8_t mv) {
    return (struct led_rgb){
        .r = (uint8_t)(((uint16_t)r * mv) / 255u),
        .g = (uint8_t)(((uint16_t)g * mv) / 255u),
        .b = (uint8_t)(((uint16_t)b * mv) / 255u),
    };
}

bool custom_games_needs_rgb(void) {
    return g_active && (g_game_id != GAME_DICE);
}

bool custom_games_override_rgb(struct led_rgb *pixels, uint8_t max_val, uint32_t anim_tick) {
    if (!custom_games_needs_rgb()) return false;

    const bool is_right = !IS_GAME_CENTRAL;
    memset(pixels, 0, sizeof(struct led_rgb) * NUM_LEDS);

    if (g_game_id == GAME_DUEL) {
        struct led_rgb col = {0, 0, 0};
        if (duel_state == DUEL_IDLE) {
            uint8_t p = (uint8_t)(40 + (((anim_tick * 3u) & 63u) < 32u ? ((anim_tick * 3u) & 31u) * 2u : (31u - ((anim_tick * 3u) & 31u)) * 2u));
            col = is_right ? rgb_scale(p, (uint8_t)(p * 3 / 4), p, max_val) : rgb_scale(0, p, p, max_val);
        } else if (duel_state == DUEL_WAIT) {
            uint8_t p = (uint8_t)(28 + (((anim_tick * 4u) & 31u) < 16u ? ((anim_tick * 4u) & 15u) * 3u : (15u - ((anim_tick * 4u) & 15u)) * 3u));
            col = rgb_scale(p, (uint8_t)(p / 3), 0, max_val);
        } else if (duel_state == DUEL_FIRE && duel_winner == 0) {
            col = rgb_scale(255, 250, 220, max_val);
        } else {
            bool i_won = (!is_right && duel_winner == 1) || (is_right && duel_winner == 2);
            bool flash = ((anim_tick >> 2) & 1u) == 0;
            col = i_won ? (flash ? rgb_scale(40, 255, 160, max_val) : rgb_scale(20, 140, 100, max_val))
                        : (flash ? rgb_scale(255, 25, 20, max_val) : rgb_scale(60, 0, 0, max_val));
        }
        for (int i = 0; i < NUM_LEDS; i++) pixels[i] = col;
        return true;
    }

    if (g_game_id == GAME_BOMB) {
        struct led_rgb col = {0, 0, 0};
        if (bomb_state == BOMB_IDLE) {
            col = rgb_scale(140, 50, 10, max_val);
        } else if (bomb_state == BOMB_ACTIVE) {
            bool i_hold = (!is_right && bomb_holder == 0) || (is_right && bomb_holder == 1);
            if (i_hold) {
                uint32_t period = (bomb_urgency == 3) ? 4u : ((bomb_urgency == 2) ? 7u : ((bomb_urgency == 1) ? 12u : 18u));
                bool on = (anim_tick % period) < (period / 2u);
                col = on ? rgb_scale(255, 15, 10, max_val) : rgb_scale(45, 0, 0, max_val);
            } else {
                col = rgb_scale(15, 95, 55, max_val);
            }
        } else {
            bool i_lost = (!is_right && bomb_loser == 1) || (is_right && bomb_loser == 2);
            bool flash = ((anim_tick >> 1) & 1u) == 0;
            col = i_lost ? (flash ? rgb_scale(255, 20, 0, max_val) : rgb_scale(180, 70, 0, max_val))
                         : rgb_scale(30, 220, 120, max_val);
        }
        for (int i = 0; i < NUM_LEDS; i++) pixels[i] = col;
        return true;
    }

    if (g_game_id == GAME_MINE) {
        const uint8_t *pos_tbl = is_right ? field_pos_r : field_pos_l;
        uint32_t my_lit  = is_right ? mine_lit_r : mine_lit_l;
        uint32_t my_mine = is_right ? mine_mask_r : mine_mask_l;

        if (mine_state == MINE_PLAY) {
            struct led_rgb ug = is_right ? rgb_scale(90, 55, 35, max_val) : rgb_scale(10, 65, 95, max_val);
            for (int i = 0; i < NUM_UNDERGLOW; i++) pixels[i] = ug;
            struct led_rgb lit_col = is_right ? rgb_scale(255, 170, 110, max_val) : rgb_scale(30, 220, 255, max_val);
            for (int i = 0; i < FIELD_KEY_COUNT; i++) {
                if (my_lit & (1u << i)) {
                    int8_t led = custom_rgb_pos_to_led(pos_tbl[i]);
                    if (led >= NUM_UNDERGLOW && led < NUM_LEDS) pixels[led] = lit_col;
                }
            }
        } else {
            bool i_lost = (!is_right && mine_loser == 1) || (is_right && mine_loser == 2);
            bool fast_flash = ((anim_tick >> 2) & 1u) == 0;
            bool mine_blink = ((anim_tick >> 3) & 1u) == 0;
            struct led_rgb bg = i_lost ? (fast_flash ? rgb_scale(200, 15, 10, max_val) : rgb_scale(50, 0, 0, max_val))
                                       : rgb_scale(15, 150, 75, max_val);
            for (int i = 0; i < NUM_UNDERGLOW; i++) pixels[i] = bg;
            for (int i = 0; i < FIELD_KEY_COUNT; i++) {
                int8_t led = custom_rgb_pos_to_led(pos_tbl[i]);
                if (led < NUM_UNDERGLOW || led >= NUM_LEDS) continue;
                bool is_mine = (my_mine & (1u << i)) != 0;
                bool is_stepped = (mine_stepped_side == (is_right ? 1u : 0u)) && (mine_stepped_idx == (uint8_t)i);
                if (is_stepped) pixels[led] = fast_flash ? rgb_scale(255, 0, 0, max_val) : rgb_scale(255, 220, 200, max_val);
                else if (is_mine) pixels[led] = mine_blink ? rgb_scale(255, 0, 220, max_val) : rgb_scale(255, 180, 0, max_val);
                else if (i_lost) pixels[led] = fast_flash ? rgb_scale(120, 5, 5, max_val) : (struct led_rgb){0, 0, 0};
                else pixels[led] = rgb_scale(10, 80, 45, max_val);
            }
        }
        return true;
    }

    if (g_game_id == GAME_MOLE) {
        const uint8_t *pos_tbl = is_right ? field_pos_r : field_pos_l;
        if (mole_state == MOLE_IDLE) {
            uint8_t idx = (uint8_t)((anim_tick / 5u) % FIELD_KEY_COUNT);
            int8_t led = custom_rgb_pos_to_led(pos_tbl[idx]);
            if (led >= NUM_UNDERGLOW && led < NUM_LEDS) {
                pixels[led] = is_right ? rgb_scale(255, 160, 200, max_val) : rgb_scale(40, 240, 255, max_val);
            }
        } else if (mole_state == MOLE_PLAY) {
            /* Underglow: urgent red in last 5s, green hit flash on whack, else calm ambient */
            struct led_rgb ug;
            if (mole_hit_flash > 0) ug = rgb_scale(40, 255, 120, max_val);
            else if (mole_sec_rem <= 5 && ((anim_tick >> 2) & 1u) == 0) ug = rgb_scale(220, 30, 10, max_val);
            else ug = is_right ? rgb_scale(60, 35, 55, max_val) : rgb_scale(10, 45, 70, max_val);
            for (int i = 0; i < NUM_UNDERGLOW; i++) pixels[i] = ug;

            /* Bright glowing MOLE target key! */
            uint8_t m_idx = (is_right ? mole_idx_r : mole_idx_l) % FIELD_KEY_COUNT;
            int8_t m_led = custom_rgb_pos_to_led(pos_tbl[m_idx]);
            if (m_led >= NUM_UNDERGLOW && m_led < NUM_LEDS) {
                bool pulse = ((anim_tick >> 2) & 1u) == 0;
                pixels[m_led] = is_right
                    ? (pulse ? rgb_scale(255, 220, 80, max_val) : rgb_scale(255, 110, 180, max_val))
                    : (pulse ? rgb_scale(80, 255, 255, max_val) : rgb_scale(255, 255, 255, max_val));
            }
        } else {
            bool draw = (mole_score_l == mole_score_r);
            bool i_won = (!is_right && mole_score_l > mole_score_r) || (is_right && mole_score_r > mole_score_l);
            bool flash = ((anim_tick >> 2) & 1u) == 0;
            struct led_rgb c = draw ? rgb_scale(255, 200, 40, max_val)
                                    : (i_won ? (flash ? rgb_scale(40, 255, 160, max_val) : rgb_scale(20, 140, 100, max_val))
                                             : rgb_scale(110, 15, 15, max_val));
            for (int i = 0; i < NUM_LEDS; i++) pixels[i] = c;
        }
        return true;
    }

    if (g_game_id == GAME_SIMON) {
        const uint8_t *pad_tbl = is_right ? simon_pos_r : simon_pos_l;
        if (simon_state == SIMON_OVER) {
            bool i_lost = (!is_right && simon_loser == 1) || (is_right && simon_loser == 2);
            bool flash = ((anim_tick >> 2) & 1u) == 0;
            struct led_rgb c = i_lost ? (flash ? rgb_scale(255, 15, 15, max_val) : rgb_scale(60, 0, 0, max_val))
                                      : rgb_scale(30, 230, 120, max_val);
            for (int i = 0; i < NUM_LEDS; i++) pixels[i] = c;
            return true;
        }

        /* Subtle dim background on all 9 Simon pad keys so you see the 3x3 grid clearly! */
        for (int i = 0; i < SIMON_PAD_COUNT; i++) {
            int8_t led = custom_rgb_pos_to_led(pad_tbl[i]);
            if (led < NUM_UNDERGLOW || led >= NUM_LEDS) continue;
            if (simon_state == SIMON_IDLE) {
                pixels[led] = rgb_scale((uint8_t)(simon_rgb[i][0] / 4), (uint8_t)(simon_rgb[i][1] / 4), (uint8_t)(simon_rgb[i][2] / 4), max_val);
            } else {
                pixels[led] = rgb_scale(22, 22, 28, max_val);
            }
        }

        if (simon_state == SIMON_SHOW && simon_show_key < SIMON_PAD_COUNT) {
            int8_t led = custom_rgb_pos_to_led(pad_tbl[simon_show_key]);
            if (led >= NUM_UNDERGLOW && led < NUM_LEDS) {
                pixels[led] = rgb_scale(simon_rgb[simon_show_key][0], simon_rgb[simon_show_key][1], simon_rgb[simon_show_key][2], max_val);
            }
            for (int u = 0; u < NUM_UNDERGLOW; u++) {
                pixels[u] = rgb_scale((uint8_t)(simon_rgb[simon_show_key][0] / 3), (uint8_t)(simon_rgb[simon_show_key][1] / 3), (uint8_t)(simon_rgb[simon_show_key][2] / 3), max_val);
            }
        } else if (simon_state == SIMON_INPUT) {
            bool i_done = is_right ? simon_done_r : simon_done_l;
            if (i_done) {
                for (int u = 0; u < NUM_UNDERGLOW; u++) pixels[u] = rgb_scale(20, 200, 100, max_val);
            }
            if (simon_local_flash_ticks > 0 && simon_local_flash_key < SIMON_PAD_COUNT) {
                int8_t led = custom_rgb_pos_to_led(pad_tbl[simon_local_flash_key]);
                if (led >= NUM_UNDERGLOW && led < NUM_LEDS) {
                    pixels[led] = rgb_scale(simon_rgb[simon_local_flash_key][0], simon_rgb[simon_local_flash_key][1], simon_rgb[simon_local_flash_key][2], max_val);
                }
            }
        }
        return true;
    }

    if (g_game_id == GAME_TIME) {
        if (time_state == TIME_IDLE) {
            struct led_rgb c = is_right ? rgb_scale(130, 100, 150, max_val) : rgb_scale(30, 110, 160, max_val);
            for (int i = 0; i < NUM_UNDERGLOW; i++) pixels[i] = c;
        } else if (time_state == TIME_RUN) {
            bool i_locked = is_right ? time_locked_r : time_locked_l;
            int64_t elapsed_ms = k_uptime_get() - time_local_start_ms;
            if (i_locked) {
                /* Dim purple lock glow */
                for (int i = 0; i < NUM_UNDERGLOW; i++) pixels[i] = rgb_scale(100, 30, 180, max_val);
            } else if (elapsed_ms < 2000) {
                /* Tempo guide sweep during first 2.00s, then PITCH BLACK for pure blind counting! */
                int lit_n = (int)((elapsed_ms * NUM_LEDS) / 2000);
                struct led_rgb c = rgb_scale(50, 210, 255, max_val);
                for (int i = 0; i < lit_n && i < NUM_LEDS; i++) pixels[i] = c;
            }
            /* After 2.00s and unlocked: ALL LEDs stay OFF (0,0,0) so you can't cheat! */
        } else {
            bool draw = (time_winner == 3);
            bool i_won = (!is_right && time_winner == 1) || (is_right && time_winner == 2);
            struct led_rgb c = draw ? rgb_scale(255, 200, 40, max_val)
                                    : (i_won ? rgb_scale(40, 255, 150, max_val) : rgb_scale(140, 20, 20, max_val));
            for (int i = 0; i < NUM_LEDS; i++) pixels[i] = c;
        }
        return true;
    }

    return false;
}

/* ============================================================================
 * PUBLIC ENGINE DISPATCH (CENTRAL + PERIPHERAL)
 * ============================================================================ */
bool custom_games_is_active(void) {
    return g_active;
}

void custom_games_set_active(bool active) {
#if IS_GAME_CENTRAL
    if (active == g_active) return;
    g_active = active;

    if (active) {
        static bool inited = false;
        if (!inited) {
            dice_reset_defaults();
            duel_reset_all();
            bomb_reset_all();
            mole_reset_all();
            simon_reset_all();
            time_reset_all();
            mine_count = 1;
            mine_score_l = mine_score_r = 0;
            mine_lit_l = mine_lit_r = FIELD_ALL_LIT;
            mine_mask_l = mine_plant_random(mine_count);
            mine_mask_r = mine_plant_random(mine_count);
            inited = true;
        }
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)(g_game_id & 0xFu) << 1));
        if (g_game_id == GAME_DICE) dice_central_sync(true, false, true, false);
        else if (g_game_id == GAME_DUEL) duel_central_sync();
        else if (g_game_id == GAME_BOMB) bomb_central_sync();
        else if (g_game_id == GAME_MINE) mine_central_sync(mine_state == MINE_BOOM);
        else if (g_game_id == GAME_MOLE) mole_central_sync();
        else if (g_game_id == GAME_SIMON) simon_central_sync();
        else if (g_game_id == GAME_TIME) time_central_sync();
    } else {
        bus_broadcast(BUS_CMD_MODE, 0u);
    }
    g_dirty = true;
#else
    ARG_UNUSED(active);
#endif
}

void custom_games_on_bus_packet(uint8_t cmd, uint32_t payload) {
    switch (cmd) {
    case BUS_CMD_MODE: {
        bool act = (payload & 0x1u) != 0;
        uint8_t gid = (uint8_t)((payload >> 1) & 0xFu);
        if (gid >= GAME_COUNT) gid = GAME_DICE;
        g_active = act;
        g_game_id = gid;
        g_dirty = true;
        break;
    }
    case BUS_CMD_DICE_L: dice_unpack(&dice_l, payload); break;
    case BUS_CMD_DICE_R: dice_unpack(&dice_r, payload); break;
    case BUS_CMD_DUEL_STATE:
        duel_state   = (uint8_t)(payload & 0x7u);
        duel_winner  = (uint8_t)((payload >> 3) & 0x3u);
        duel_foul    = ((payload >> 5) & 0x1u) != 0;
        duel_score_l = (uint8_t)((payload >> 6) & 0x3Fu);
        duel_score_r = (uint8_t)((payload >> 12) & 0x3Fu);
        g_dirty = true;
        break;
    case BUS_CMD_DUEL_TIMES:
        duel_ms_l = (uint16_t)(payload & 0xFFFu);
        duel_ms_r = (uint16_t)((payload >> 12) & 0xFFFu);
        g_dirty = true;
        break;
    case BUS_CMD_BOMB_STATE:
        bomb_state   = (uint8_t)(payload & 0x3u);
        bomb_holder  = (uint8_t)((payload >> 2) & 0x1u);
        bomb_target  = (uint8_t)((payload >> 3) & 0x7u);
        bomb_urgency = (uint8_t)((payload >> 6) & 0x3u);
        bomb_score_l = (uint8_t)((payload >> 8) & 0x3Fu);
        bomb_score_r = (uint8_t)((payload >> 14) & 0x3Fu);
        bomb_loser   = (uint8_t)((payload >> 20) & 0x3u);
        g_dirty = true;
        break;
    case BUS_CMD_MINE_LIT_L:
        mine_lit_l = payload & FIELD_ALL_LIT;
        mine_count = (uint8_t)((payload >> 23) & 0x3u);
        if (mine_count < 1 || mine_count > 3) mine_count = 1;
        mine_state = (uint8_t)((payload >> 25) & 0x3u);
        mine_loser = (uint8_t)((payload >> 27) & 0x3u);
        g_dirty = true;
        break;
    case BUS_CMD_MINE_LIT_R:
        mine_lit_r   = payload & FIELD_ALL_LIT;
        mine_score_l = (uint8_t)((payload >> 23) & 0xFu);
        mine_score_r = (uint8_t)((payload >> 27) & 0xFu);
        g_dirty = true;
        break;
    case BUS_CMD_MINE_REVEAL:
        mine_mask_r       = payload & FIELD_ALL_LIT;
        mine_stepped_idx  = (uint8_t)((payload >> 23) & 0x1Fu);
        mine_stepped_side = (uint8_t)((payload >> 28) & 0x1u);
        g_dirty = true;
        break;
    case BUS_CMD_MOLE_STATE: {
        uint8_t prev_my = IS_GAME_CENTRAL ? mole_score_l : mole_score_r;
        mole_state   = (uint8_t)(payload & 0x3u);
        mole_idx_l   = (uint8_t)((payload >> 2) & 0x1Fu);
        mole_idx_r   = (uint8_t)((payload >> 7) & 0x1Fu);
        mole_sec_rem = (uint8_t)((payload >> 12) & 0x1Fu);
        mole_score_l = (uint8_t)((payload >> 17) & 0x7Fu);
        mole_score_r = (uint8_t)((payload >> 24) & 0x7Fu);
        uint8_t new_my = IS_GAME_CENTRAL ? mole_score_l : mole_score_r;
        if (new_my > prev_my) mole_hit_flash = 4;
        g_dirty = true;
        break;
    }
    case BUS_CMD_SIMON_STATE:
        simon_state    = (uint8_t)(payload & 0x3u);
        simon_level    = (uint8_t)((payload >> 2) & 0x1Fu);
        simon_show_key = (uint8_t)((payload >> 7) & 0xFu);
        simon_prog_l   = (uint8_t)((payload >> 11) & 0x1Fu);
        simon_prog_r   = (uint8_t)((payload >> 16) & 0x1Fu);
        simon_done_l   = ((payload >> 21) & 0x1u) != 0;
        simon_done_r   = ((payload >> 22) & 0x1u) != 0;
        simon_loser    = (uint8_t)((payload >> 23) & 0x3u);
        g_dirty = true;
        break;
    case BUS_CMD_TIME_STATE: {
        uint8_t prev_st = time_state;
        time_state     = (uint8_t)(payload & 0x3u);
        time_target_cs = (uint16_t)((payload >> 2) & 0x7FFu);
        time_locked_l  = ((payload >> 13) & 0x1u) != 0;
        time_locked_r  = ((payload >> 14) & 0x1u) != 0;
        time_winner    = (uint8_t)((payload >> 15) & 0x3u);
        time_score_l   = (uint8_t)((payload >> 17) & 0x3Fu);
        time_score_r   = (uint8_t)((payload >> 23) & 0x3Fu);
        if (time_state == TIME_RUN && prev_st != TIME_RUN) {
            time_local_start_ms = k_uptime_get();
        }
        g_dirty = true;
        break;
    }
    case BUS_CMD_TIME_VALS:
        time_stop_l_cs = (uint16_t)(payload & 0xFFFu);
        time_stop_r_cs = (uint16_t)((payload >> 12) & 0xFFFu);
        g_dirty = true;
        break;
    case BUS_CMD_CELEBRATE: {
        uint8_t side = (uint8_t)(payload & 0xFFu);
        uint16_t hue = (uint16_t)((payload >> 8) & 0xFFFFu);
        bool match = (side == 2u) || (IS_GAME_CENTRAL && side == 0u) || (!IS_GAME_CENTRAL && side == 1u);
        if (match) custom_rgb_trigger_celebration(hue);
        break;
    }
    default:
        break;
    }
}

void custom_games_on_key(uint32_t pos, bool pressed) {
    if (!g_active || !pressed) {
        return;
    }

    /* Instant local visual feedback on Simon 3x3 pad (0ms latency on BOTH halves!) */
    if (g_game_id == GAME_SIMON && simon_state == SIMON_INPUT) {
        int sidx = simon_find_idx(IS_GAME_CENTRAL ? simon_pos_l : simon_pos_r, pos);
        if (sidx >= 0) {
            simon_local_flash_key = (uint8_t)sidx;
            simon_local_flash_ticks = 4;
        }
    }

#if IS_GAME_CENTRAL
    /* Global Game Selector: Top Row Keys '1' .. '7' */
    if (pos == POS_1 && g_game_id != GAME_DICE) {
        g_game_id = GAME_DICE;
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_DICE << 1));
        dice_central_sync(true, false, true, false);
        return;
    }
    if (pos == POS_2 && g_game_id != GAME_DUEL) {
        g_game_id = GAME_DUEL; duel_reset_all();
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_DUEL << 1));
        duel_central_sync();
        return;
    }
    if (pos == POS_3 && g_game_id != GAME_BOMB) {
        g_game_id = GAME_BOMB; bomb_reset_all();
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_BOMB << 1));
        bomb_central_sync();
        return;
    }
    if (pos == POS_4 && g_game_id != GAME_MINE) {
        g_game_id = GAME_MINE;
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_MINE << 1));
        mine_central_new_round(true);
        return;
    }
    if (pos == POS_5 && g_game_id != GAME_MOLE) {
        g_game_id = GAME_MOLE; mole_reset_all();
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_MOLE << 1));
        mole_central_sync();
        return;
    }
    if (pos == POS_6 && g_game_id != GAME_SIMON) {
        g_game_id = GAME_SIMON; simon_reset_all();
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_SIMON << 1));
        simon_central_sync();
        return;
    }
    if (pos == POS_7 && g_game_id != GAME_TIME) {
        g_game_id = GAME_TIME; time_reset_all();
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_TIME << 1));
        time_central_sync();
        return;
    }

    int64_t now = k_uptime_get();

    /* -------- GAME 1: DICE -------- */
    if (g_game_id == GAME_DICE) {
        switch (pos) {
        case POS_SPACE: case POS_D: dice_central_roll(true, false); break;
        case POS_ENTER: case POS_J: dice_central_roll(false, true); break;
        case POS_R: dice_central_roll(true, true); break;
        case POS_T:
            dice_submode = (uint8_t)((dice_submode + 1u) % DICE_SUB_COUNT);
            dice_l.hidden = dice_r.hidden = false;
            dice_l.rolled_round = dice_r.rolled_round = false;
            dice_l.result = dice_r.result = DICE_RES_NONE;
            if (dice_submode == DICE_5D) { dice_sort5(dice_l.vals); dice_sort5(dice_r.vals); }
            dice_central_sync(true, false, true, false);
            break;
        case POS_F:
            if (dice_submode == DICE_5D) { dice_l.hidden = !dice_l.hidden; dice_central_sync(true, false, false, false); }
            break;
        case POS_H:
            if (dice_submode == DICE_5D) { dice_r.hidden = !dice_r.hidden; dice_central_sync(false, false, true, false); }
            break;
        case POS_O: case POS_G:
            if (dice_submode == DICE_5D) { dice_l.hidden = dice_r.hidden = false; dice_central_sync(true, false, true, false); }
            break;
        default: break;
        }
        return;
    }

    /* -------- GAME 2: QUICK-DRAW DUEL -------- */
    if (g_game_id == GAME_DUEL) {
        if (pos == POS_R) { duel_reset_all(); duel_central_sync(); return; }
        bool is_l = (pos == POS_SPACE || pos == POS_D);
        bool is_r = (pos == POS_ENTER || pos == POS_J);
        if (!is_l && !is_r) return;
        if (duel_state == DUEL_IDLE) {
            duel_central_start_round();
        } else if (duel_state == DUEL_WAIT) {
            duel_foul = true; duel_state = DUEL_RESULT; duel_result_at_ms = now;
            if (is_l) { duel_winner = 2; if (duel_score_r < 63) duel_score_r++; }
            else { duel_winner = 1; if (duel_score_l < 63) duel_score_l++; }
            duel_central_sync();
        } else if (duel_state == DUEL_FIRE) {
            uint16_t ms = (uint16_t)CLAMP(now - duel_fire_at_ms, 1, 999);
            if (duel_winner == 0) {
                duel_result_at_ms = now;
                if (is_l) { duel_winner = 1; duel_ms_l = ms; if (duel_score_l < 63) duel_score_l++; }
                else { duel_winner = 2; duel_ms_r = ms; if (duel_score_r < 63) duel_score_r++; }
                duel_central_sync();
            } else {
                if (is_l && duel_ms_l == 0) { duel_ms_l = ms; duel_state = DUEL_RESULT; duel_central_sync(); }
                else if (is_r && duel_ms_r == 0) { duel_ms_r = ms; duel_state = DUEL_RESULT; duel_central_sync(); }
            }
        } else if (duel_state == DUEL_RESULT && (now - duel_result_at_ms) >= 750) {
            duel_central_start_round();
        }
        return;
    }

    /* -------- GAME 3: PASS THE BOMB -------- */
    if (g_game_id == GAME_BOMB) {
        if (pos == POS_R) { bomb_reset_all(); bomb_central_sync(); return; }
        if (bomb_state == BOMB_IDLE) {
            if (pos == POS_SPACE || pos == POS_ENTER || pos == POS_D || pos == POS_J) bomb_central_start_round();
            return;
        }
        if (bomb_state == BOMB_BOOM) {
            if ((now - bomb_boom_at_ms) >= 850 && (pos == POS_SPACE || pos == POS_ENTER || pos == POS_D || pos == POS_J)) {
                bomb_central_start_round();
            }
            return;
        }
        if (bomb_holder == 0) {
            if (pos == bomb_keys_l[bomb_target % 7u]) {
                bomb_holder = 1;
                uint8_t nt = (uint8_t)(game_rand() % 7u);
                if (nt == bomb_target) nt = (uint8_t)((nt + 1u) % 7u);
                bomb_target = nt; bomb_central_sync();
            } else {
                for (int i = 0; i < 7; i++) if (pos == bomb_keys_l[i]) { bomb_end_ms -= 600; break; }
            }
        } else {
            if (pos == bomb_keys_r[bomb_target % 7u]) {
                bomb_holder = 0;
                uint8_t nt = (uint8_t)(game_rand() % 7u);
                if (nt == bomb_target) nt = (uint8_t)((nt + 1u) % 7u);
                bomb_target = nt; bomb_central_sync();
            } else {
                for (int i = 0; i < 7; i++) if (pos == bomb_keys_r[i]) { bomb_end_ms -= 600; break; }
            }
        }
        return;
    }

    /* -------- GAME 4: RGB MINEFIELD -------- */
    if (g_game_id == GAME_MINE) {
        if (pos == POS_8 || pos == POS_9) { mine_central_new_round(false); return; }
        if (pos == POS_0) { mine_count = (uint8_t)((mine_count % 3u) + 1u); mine_central_new_round(false); return; }
        if (mine_state == MINE_BOOM) {
            if ((now - mine_boom_at_ms) >= 1000 && (pos == POS_SPACE || pos == POS_ENTER)) mine_central_new_round(false);
            return;
        }
        int li = field_find_idx(field_pos_l, pos);
        if (li >= 0) {
            uint32_t bit = (1u << li);
            if ((mine_lit_l & bit) == 0) return;
            if (mine_mask_l & bit) {
                mine_state = MINE_BOOM; mine_loser = 1; mine_stepped_idx = (uint8_t)li; mine_stepped_side = 0;
                mine_boom_at_ms = now; if (mine_score_r < 15) mine_score_r++;
                mine_central_sync(true);
            } else { mine_lit_l &= ~bit; mine_central_sync(false); }
            return;
        }
        int ri = field_find_idx(field_pos_r, pos);
        if (ri >= 0) {
            uint32_t bit = (1u << ri);
            if ((mine_lit_r & bit) == 0) return;
            if (mine_mask_r & bit) {
                mine_state = MINE_BOOM; mine_loser = 2; mine_stepped_idx = (uint8_t)ri; mine_stepped_side = 1;
                mine_boom_at_ms = now; if (mine_score_l < 15) mine_score_l++;
                mine_central_sync(true);
            } else { mine_lit_r &= ~bit; mine_central_sync(false); }
            return;
        }
        return;
    }

    /* -------- GAME 5: RGB WHACK-A-MOLE -------- */
    if (g_game_id == GAME_MOLE) {
        if (pos == POS_8 || pos == POS_9) { mole_central_start(); return; }
        if (mole_state == MOLE_IDLE) {
            if (pos == POS_SPACE || pos == POS_ENTER) mole_central_start();
            return;
        }
        if (mole_state == MOLE_OVER) {
            if ((now - mole_over_at_ms) >= 900 && (pos == POS_SPACE || pos == POS_ENTER)) mole_central_start();
            return;
        }
        int li = field_find_idx(field_pos_l, pos);
        if (li >= 0 && (uint8_t)li == mole_idx_l) {
            if (mole_score_l < 127) mole_score_l++;
            uint8_t nx = (uint8_t)(game_rand() % FIELD_KEY_COUNT);
            if (nx == mole_idx_l) nx = (uint8_t)((nx + 3u) % FIELD_KEY_COUNT);
            mole_idx_l = nx;
            mole_central_sync();
            return;
        }
        int ri = field_find_idx(field_pos_r, pos);
        if (ri >= 0 && (uint8_t)ri == mole_idx_r) {
            if (mole_score_r < 127) mole_score_r++;
            uint8_t nx = (uint8_t)(game_rand() % FIELD_KEY_COUNT);
            if (nx == mole_idx_r) nx = (uint8_t)((nx + 3u) % FIELD_KEY_COUNT);
            mole_idx_r = nx;
            mole_central_sync();
            return;
        }
        return;
    }

    /* -------- GAME 6: RGB SIMON SAYS -------- */
    if (g_game_id == GAME_SIMON) {
        if (pos == POS_8 || pos == POS_9) { simon_central_start_level(1); return; }
        if (simon_state == SIMON_IDLE) {
            if (pos == POS_SPACE || pos == POS_ENTER) simon_central_start_level(1);
            return;
        }
        if (simon_state == SIMON_OVER) {
            if ((now - simon_over_at_ms) >= 850 && (pos == POS_SPACE || pos == POS_ENTER)) simon_central_start_level(1);
            return;
        }
        if (simon_state != SIMON_INPUT) return;

        int li = simon_find_idx(simon_pos_l, pos);
        if (li >= 0 && !simon_done_l) {
            if ((uint8_t)li == simon_seq[simon_prog_l]) {
                simon_prog_l++;
                if (simon_prog_l >= simon_seq_len) {
                    simon_done_l = true;
                    if (simon_done_r) simon_next_step_ms = now + 700;
                }
                simon_central_sync();
            } else {
                simon_state = SIMON_OVER; simon_loser = 1; simon_over_at_ms = now;
                simon_central_sync();
            }
            return;
        }
        int ri = simon_find_idx(simon_pos_r, pos);
        if (ri >= 0 && !simon_done_r) {
            if ((uint8_t)ri == simon_seq[simon_prog_r]) {
                simon_prog_r++;
                if (simon_prog_r >= simon_seq_len) {
                    simon_done_r = true;
                    if (simon_done_l) simon_next_step_ms = now + 700;
                }
                simon_central_sync();
            } else {
                simon_state = SIMON_OVER; simon_loser = 2; simon_over_at_ms = now;
                simon_central_sync();
            }
            return;
        }
        return;
    }

    /* -------- GAME 7: BLIND STOPWATCH DUEL -------- */
    if (g_game_id == GAME_TIME) {
        if (pos == POS_R) { time_reset_all(); time_central_sync(); return; }
        bool is_l = (pos == POS_SPACE || pos == POS_D);
        bool is_r = (pos == POS_ENTER || pos == POS_J);
        if (!is_l && !is_r) return;

        if (time_state == TIME_IDLE) {
            time_central_start_round();
        } else if (time_state == TIME_RUN) {
            int64_t elapsed_ms = now - time_local_start_ms;
            if (elapsed_ms < 500) return; /* Ignore accidental double-tap right at start */
            uint16_t cs = (uint16_t)CLAMP(elapsed_ms / 10, 1, 4095);
            if (is_l && !time_locked_l) {
                time_locked_l = true; time_stop_l_cs = cs;
                if (time_locked_r) time_central_finish();
                else time_central_sync();
            } else if (is_r && !time_locked_r) {
                time_locked_r = true; time_stop_r_cs = cs;
                if (time_locked_l) time_central_finish();
                else time_central_sync();
            }
        } else if (time_state == TIME_RESULT && (now - time_result_at_ms) >= 850) {
            time_central_start_round();
        }
        return;
    }
#endif
}

bool custom_games_tick(void) {
    if (!g_active) return false;
    g_frame++;
    bool anim = false;
    if (g_game_id == GAME_DICE) anim = dice_tick();
    else if (g_game_id == GAME_DUEL) anim = duel_tick();
    else if (g_game_id == GAME_BOMB) anim = bomb_tick();
    else if (g_game_id == GAME_MOLE) anim = mole_tick();
    else if (g_game_id == GAME_SIMON) anim = simon_tick();
    else if (g_game_id == GAME_TIME) anim = time_tick();

    if (g_dirty || anim) {
        g_dirty = false;
        return true;
    }
    return false;
}

void custom_games_render(game_set_px_fn set_px) {
    if (!g_active || set_px == NULL) return;
    if (g_game_id == GAME_DICE) dice_render(set_px);
    else if (g_game_id == GAME_DUEL) duel_render(set_px);
    else if (g_game_id == GAME_BOMB) bomb_render(set_px);
    else if (g_game_id == GAME_MINE) mine_render(set_px);
    else if (g_game_id == GAME_MOLE) mole_render(set_px);
    else if (g_game_id == GAME_SIMON) simon_render(set_px);
    else if (g_game_id == GAME_TIME) time_render(set_px);
}
