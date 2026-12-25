/*
 * Sofle V2 Extensible Split-Screen Game Engine (32x128 Dual-OLED + BLE Sync)
 *
 * Full-screen pure-game UI (zero LXY/YSH clutter) with two built-in 2-player split games:
 *   1) Split Dice (5D Liar's Dice with Cup Hide/Open, 2D Sum Battle, 1D Quick Duel)
 *   2) Cross-Screen Badminton (shuttlecock physically flies across the air gap between OLEDs!)
 *
 * Extensible: adding a 3rd, 4th, ... game only requires adding its state + tick/key/render functions.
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
#define POS_W     14
#define POS_R     16
#define POS_T     17
#define POS_I     20
#define POS_O     21
#define POS_S     26
#define POS_D     27
#define POS_F     28
#define POS_G     29
#define POS_H     30
#define POS_J     31
#define POS_K     32
#define POS_SPACE 54
#define POS_ENTER 55

/* ======================== SPLIT BLE BUS COMMANDS ======================== */
enum game_bus_cmd {
    BUS_CMD_MODE        = 0x01, /* payload: bit0=active, bits1..4=game_id */
    BUS_CMD_DICE_L      = 0x02, /* payload: packed 5 dice + submode + hide + roll + res + scores */
    BUS_CMD_DICE_R      = 0x03, /* payload: packed 5 dice + submode + hide + roll + res + scores */
    BUS_CMD_BADM_SYNC   = 0x04, /* payload: bx(7)|by(7)|vx(6)|vy(6)|sl(3)|sr(3) */
    BUS_CMD_BADM_META   = 0x05, /* payload: state(3)|serve(1)|winner(2)|pl_y(7)|pr_y(7)|smash(1) */
    BUS_CMD_CELEBRATE   = 0x06, /* payload: side(0=L,1=R,2=both) | (hue << 8) */
};

/* ======================== CENTRAL -> PERIPHERAL ASYNC BUS QUEUE ======================== */
#if IS_GAME_CENTRAL
#define BUS_Q_SIZE 16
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

    while (bus_q_tail != bus_q_head) {
        struct bus_msg m = bus_q[bus_q_tail];
        bus_q_tail = (uint8_t)((bus_q_tail + 1u) % BUS_Q_SIZE);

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
    uint8_t next = (uint8_t)((bus_q_head + 1u) % BUS_Q_SIZE);
    if (next == bus_q_tail) {
        /* Queue full: drop oldest to keep freshest state */
        bus_q_tail = (uint8_t)((bus_q_tail + 1u) % BUS_Q_SIZE);
    }
    bus_q[bus_q_head].cmd = cmd;
    bus_q[bus_q_head].payload = payload;
    bus_q_head = next;
    k_work_submit(&game_bus_tx_work);
}
#endif /* IS_GAME_CENTRAL */

/* ======================== FAST RNG ======================== */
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
    static const char *const gK[5] = {"#..#","#.#.","##..","#.#.","#..#"};
    static const char *const gL[5] = {"#...","#...","#...","#...","####"};
    static const char *const gM[5] = {"#..#","####","#..#","#..#","#..#"};
    static const char *const gN[5] = {"#..#","##.#","#.##","#..#","#..#"};
    static const char *const gO[5] = {".##.","#..#","#..#","#..#",".##."};
    static const char *const gP[5] = {"###.","#..#","###.","#...","#..."};
    static const char *const gR[5] = {"###.","#..#","###.","#.#.","#..#"};
    static const char *const gS[5] = {".###","#...",".##.","...#","###."};
    static const char *const gT[5] = {"###.",".#..",".#..",".#..",".#.."};
    static const char *const gU[5] = {"#..#","#..#","#..#","#..#",".##."};
    static const char *const gV[5] = {"#..#","#..#","#..#",".##.",".##."};
    static const char *const gW[5] = {"#..#","#..#","#..#","####","#..#"};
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
    static const char *const gSp[5] = {"..","..","..","..",".."};

    *w_out = 4;
    switch (toupper((unsigned char)c)) {
    case 'A': return gA; case 'B': return gB; case 'C': return gC; case 'D': return gD;
    case 'E': return gE; case 'F': return gF; case 'G': return gG; case 'H': return gH;
    case 'I': return gI; case 'K': return gK; case 'L': return gL; case 'M': return gM;
    case 'N': return gN; case 'O': return gO; case 'P': return gP; case 'R': return gR;
    case 'S': return gS; case 'T': return gT; case 'U': return gU; case 'V': return gV;
    case 'W': return gW; case '0': return g0;
    case '1': *w_out = 3; return g1;
    case '2': return g2; case '3': return g3; case '4': return g4; case '5': return g5;
    case '6': return g6; case '7': return g7; case '8': return g8; case '9': return g9;
    case '!': *w_out = 3; return gEx;
    case ':': *w_out = 3; return gCl;
    case '?': return gQs;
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

static const char *const g_icon_crown[4] = {
    "#...#...#",
    "##.###.##",
    "#########",
    ".#######."
};

/* ======================== ENGINE GLOBAL STATE ======================== */
static bool g_active = false;
static uint8_t g_game_id = GAME_DICE;
static bool g_dirty = true;
static uint32_t g_frame = 0;

/* ============================================================================
 * GAME 1: SPLIT DICE (5D LIAR'S DICE + 2D BATTLE + 1D DUEL)
 * ============================================================================ */
enum dice_submode {
    DICE_5D = 0, /* 5-dice Liar's Dice (吹牛大话骰, sorted + Cup Hide/Open) */
    DICE_2D = 1, /* 2-dice Sum Battle (双骰比大小) */
    DICE_1D = 2, /* 1-dice Quick Duel (单骰极速对决) */
    DICE_SUB_COUNT = 3
};

enum dice_result {
    DICE_RES_NONE = 0,
    DICE_RES_WIN  = 1,
    DICE_RES_LOSE = 2,
    DICE_RES_DRAW = 3
};

struct dice_side_state {
    uint8_t vals[5];    /* 1..6 */
    uint8_t anim_vals[5];
    uint8_t roll_ticks; /* >0 while rolling animation plays */
    bool hidden;        /* 5D cup cover state */
    bool rolled_round;  /* used in 1D/2D to judge when both rolled */
    uint8_t result;     /* DICE_RES_* */
};

static uint8_t dice_submode = DICE_5D;
static uint8_t dice_score_l = 0;
static uint8_t dice_score_r = 0;
static struct dice_side_state dice_l;
static struct dice_side_state dice_r;

static void dice_sort5(uint8_t v[5]) {
    for (int i = 0; i < 4; i++) {
        for (int j = i + 1; j < 5; j++) {
            if (v[j] < v[i]) {
                uint8_t t = v[i];
                v[i] = v[j];
                v[j] = t;
            }
        }
    }
}

static uint32_t dice_pack(const struct dice_side_state *s, bool trigger_roll) {
    uint32_t p = 0;
    for (int i = 0; i < 5; i++) {
        p |= ((uint32_t)(s->vals[i] & 0x7u)) << (i * 3);
    }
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
    if (dice_submode >= DICE_SUB_COUNT) {
        dice_submode = DICE_5D;
    }
    s->hidden = ((p >> 17) & 0x1u) != 0;
    bool trigger_roll = ((p >> 18) & 0x1u) != 0;
    s->result = (uint8_t)((p >> 19) & 0x3u);
    dice_score_l = (uint8_t)((p >> 21) & 0x1Fu);
    dice_score_r = (uint8_t)((p >> 26) & 0x1Fu);
    if (trigger_roll) {
        s->roll_ticks = 14; /* ~700ms decelerating tumble */
    }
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
    dice_l.roll_ticks = 0;
    dice_r.roll_ticks = 0;
    dice_l.hidden = false;
    dice_r.hidden = false;
    dice_l.rolled_round = false;
    dice_r.rolled_round = false;
    dice_l.result = DICE_RES_NONE;
    dice_r.result = DICE_RES_NONE;
    dice_score_l = 0;
    dice_score_r = 0;
}

#if IS_GAME_CENTRAL
static void dice_central_sync(bool send_l, bool roll_l, bool send_r, bool roll_r) {
    if (send_l) {
        bus_broadcast(BUS_CMD_DICE_L, dice_pack(&dice_l, roll_l));
    }
    if (send_r) {
        bus_broadcast(BUS_CMD_DICE_R, dice_pack(&dice_r, roll_r));
    }
}

static void dice_central_roll(bool do_l, bool do_r) {
    if (dice_submode != DICE_5D && dice_l.result != DICE_RES_NONE) {
        /* Start fresh battle round */
        dice_l.rolled_round = false;
        dice_r.rolled_round = false;
        dice_l.result = DICE_RES_NONE;
        dice_r.result = DICE_RES_NONE;
    }

    if (do_l) {
        for (int i = 0; i < 5; i++) {
            dice_l.vals[i] = rand_die();
        }
        if (dice_submode == DICE_5D) {
            dice_sort5(dice_l.vals);
        }
        dice_l.rolled_round = true;
        dice_l.result = DICE_RES_NONE;
        if (dice_submode != DICE_5D) {
            dice_l.hidden = false;
        }
    }
    if (do_r) {
        for (int i = 0; i < 5; i++) {
            dice_r.vals[i] = rand_die();
        }
        if (dice_submode == DICE_5D) {
            dice_sort5(dice_r.vals);
        }
        dice_r.rolled_round = true;
        dice_r.result = DICE_RES_NONE;
        if (dice_submode != DICE_5D) {
            dice_r.hidden = false;
        }
    }

    /* Evaluate battle winner immediately for 1D / 2D once both sides rolled */
    if (dice_submode != DICE_5D && dice_l.rolled_round && dice_r.rolled_round) {
        int sum_l = (dice_submode == DICE_1D) ? dice_l.vals[0] : (dice_l.vals[0] + dice_l.vals[1]);
        int sum_r = (dice_submode == DICE_1D) ? dice_r.vals[0] : (dice_r.vals[0] + dice_r.vals[1]);
        if (sum_l > sum_r) {
            dice_l.result = DICE_RES_WIN;
            dice_r.result = DICE_RES_LOSE;
            if (dice_score_l < 31) dice_score_l++;
            bus_broadcast(BUS_CMD_CELEBRATE, 0u | (195u << 8));
        } else if (sum_r > sum_l) {
            dice_l.result = DICE_RES_LOSE;
            dice_r.result = DICE_RES_WIN;
            if (dice_score_r < 31) dice_score_r++;
            bus_broadcast(BUS_CMD_CELEBRATE, 1u | (335u << 8));
        } else {
            dice_l.result = DICE_RES_DRAW;
            dice_r.result = DICE_RES_DRAW;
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
        if (sz >= 22) {
            g_rect(spx, ox + 1, oy + 1, sz - 2, sz - 2, false, true);
        }
        spx(ox, oy, false); spx(ox + sz - 1, oy, false);
        spx(ox, oy + sz - 1, false); spx(ox + sz - 1, oy + sz - 1, false);
    }

    bool pip_on = !inverted;
    int pip_sz = (sz >= 26) ? 5 : ((sz >= 22) ? 4 : 3);
    int pad = (sz >= 26) ? 4 : ((sz >= 22) ? 3 : 3);
    int p0 = pad;
    int p1 = (sz - pip_sz) / 2;
    int p2 = sz - pad - pip_sz;

    /* 3x3 grid bitmask: bit = row*3 + col */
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

    int coords[3] = { p0, p1, p2 };
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            if (mask & (1u << (r * 3 + c))) {
                int px = ox + coords[c];
                int py = oy + coords[r];
                g_rect(spx, px, py, pip_sz, pip_sz, true, pip_on);
                if (pip_sz >= 4) {
                    spx(px, py, !pip_on);
                    spx(px + pip_sz - 1, py, !pip_on);
                    spx(px, py + pip_sz - 1, !pip_on);
                    spx(px + pip_sz - 1, py + pip_sz - 1, !pip_on);
                }
            }
        }
    }
}

/* Pixel Dice Cup (骰盅) drawn in 5D Hidden mode */
static void dice_draw_cup(game_set_px_fn spx, bool inverted) {
    /* Sleek tapered cup centered at y=36..96 */
    for (int row = 0; row < 54; row++) {
        int inset = (row * 4) / 54; /* wider at bottom, slightly tapered top */
        int x0 = 6 - (inset / 2);
        int w  = 20 + inset;
        int y  = 38 + row;
        if (inverted) {
            g_rect(spx, x0, y, w, 1, true, true);
        } else {
            spx(x0, y, true);
            spx(x0 + w - 1, y, true);
            if (row == 0 || row == 1 || row == 52 || row == 53) {
                g_rect(spx, x0, y, w, 1, true, true);
            }
        }
    }
    /* Cup rim base */
    g_rect(spx, 2, 92, 28, 4, true, true);
    /* Decorative stripes + ??? inside cup */
    g_text_center(spx, 60, "???", !inverted);
    g_text_center(spx, 104, "OPEN", true);
    g_text_center(spx, 113, "KEY O", true);
}

static bool dice_tick(void) {
    struct dice_side_state *me = IS_GAME_CENTRAL ? &dice_l : &dice_r;
    if (me->roll_ticks > 0) {
        me->roll_ticks--;
        /* Decelerate visual face flips as roll_ticks approaches 0 */
        bool flip = (me->roll_ticks > 6) || ((me->roll_ticks & 1u) == 0);
        if (flip && me->roll_ticks > 0) {
            for (int i = 0; i < 5; i++) {
                me->anim_vals[i] = rand_die();
            }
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

    /* Top & bottom sleek frame bars */
    g_rect(spx, 0, 0, 32, 1, true, true);
    g_rect(spx, 0, 127, 32, 1, true, true);

    if (dice_submode == DICE_5D) {
        /* 5D Liar's Dice (吹牛 5 颗): Full-screen layout */
        g_rect(spx, 1, 2, 30, 9, is_right, true);
        const char *hdr = me->hidden ? "5D CUP" : "5D";
        if (me->roll_ticks > 0) {
            hdr = "ROLL";
        }
        g_text_center(spx, 4, hdr, !is_right);

        if (me->hidden && me->roll_ticks == 0) {
            dice_draw_cup(spx, is_right);
        } else {
            /* 5 crisp 19x19 dice stacked cleanly from y=14 to y=120! */
            for (int i = 0; i < 5; i++) {
                int shake = (me->roll_ticks > 0) ? (((me->roll_ticks + i) & 1) ? -1 : 1) : 0;
                dice_draw_single(spx, 6 + shake, 14 + i * 22, 19, show[i], is_right);
            }
        }
        return;
    }

    /* 2D / 1D Head-to-Head Battle Mode */
    g_rect(spx, 1, 2, 30, 9, is_right, true);
    g_text_center(spx, 4, (dice_submode == DICE_2D) ? "2D" : "1D", !is_right);

    char sc[8];
    snprintf(sc, sizeof(sc), "%u:%u", (unsigned)dice_score_l, (unsigned)dice_score_r);
    g_text_center(spx, 14, sc, true);
    for (int x = 2; x < 30; x += 2) {
        spx(x, 22, true);
    }

    /* Result banner (only once animation settles) */
    if (me->roll_ticks > 0) {
        g_text_center(spx, 28, "ROLL", true);
    } else if (me->result == DICE_RES_WIN) {
        g_rows(spx, 11, 25, g_icon_crown, 4, true);
        g_text_center(spx, 31, "WIN!", true);
    } else if (me->result == DICE_RES_LOSE) {
        g_text_center(spx, 29, "LOSE", true);
    } else if (me->result == DICE_RES_DRAW) {
        g_text_center(spx, 29, "DRAW", true);
    } else {
        g_text_center(spx, 29, "GO!", true);
    }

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
        /* 1D Giant 28x28 Die */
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
 * GAME 2: CROSS-SCREEN BADMINTON (VIRTUAL 64x114 COURT SPANNING BOTH HALVES!)
 * ============================================================================ */
#define COURT_TOP    15
#define COURT_BOT    125
#define RACKET_H     18
#define RACKET_SPEED 3
#define WIN_SCORE    5

enum badm_state {
    BADM_SERVE       = 0,
    BADM_PLAY        = 1,
    BADM_POINT_PAUSE = 2,
    BADM_MATCH_OVER  = 3
};

/* Fixed-point 1/16 px (Q4) coordinates */
static int16_t b_x = 12 * 16;  /* 0..63 in pixels */
static int16_t b_y = 70 * 16;  /* COURT_TOP..COURT_BOT */
static int16_t b_vx = 0;       /* Q4 px/tick */
static int16_t b_vy = 0;       /* Q4 px/tick */
static int16_t b_pl_y = 61;    /* Left racket top Y */
static int16_t b_pr_y = 61;    /* Right racket top Y */
static uint8_t b_score_l = 0;
static uint8_t b_score_r = 0;
static uint8_t b_state = BADM_SERVE;
static uint8_t b_serve_side = 0; /* 0 = Left, 1 = Right */
static uint8_t b_winner = 0;     /* 1 = Left, 2 = Right */
static uint8_t b_pause_ticks = 0;
static bool b_smash_active = false;
static uint8_t b_swing_l = 0;    /* Left swing/smash window ticks */
static uint8_t b_swing_r = 0;    /* Right swing/smash window ticks */

/* Held movement key flags */
static bool key_w_held = false;
static bool key_s_held = false;
static bool key_i_held = false;
static bool key_k_held = false;

/* Shuttlecock trail ring (last 3 pixel positions) */
static int8_t trail_x[3] = {-1, -1, -1};
static int8_t trail_y[3] = {-1, -1, -1};

static void badm_clear_trail(void) {
    for (int i = 0; i < 3; i++) {
        trail_x[i] = -1;
        trail_y[i] = -1;
    }
}

static void badm_push_trail(int px, int py) {
    trail_x[2] = trail_x[1]; trail_y[2] = trail_y[1];
    trail_x[1] = trail_x[0]; trail_y[1] = trail_y[0];
    trail_x[0] = (int8_t)px; trail_y[0] = (int8_t)py;
}

static void badm_reset_match(void) {
    b_score_l = 0;
    b_score_r = 0;
    b_serve_side = 0;
    b_winner = 0;
    b_state = BADM_SERVE;
    b_pl_y = 61;
    b_pr_y = 61;
    b_x = 12 * 16;
    b_y = (b_pl_y + RACKET_H / 2) * 16;
    b_vx = 0;
    b_vy = 0;
    b_smash_active = false;
    b_pause_ticks = 0;
    b_swing_l = 0;
    b_swing_r = 0;
    badm_clear_trail();
}

#if IS_GAME_CENTRAL
static void badm_central_sync(void) {
    int bx_px = CLAMP(b_x >> 4, 0, 63);
    int by_px = CLAMP(b_y >> 4, 0, 127);
    int vx_q = CLAMP(b_vx / 2, -31, 31); /* encode at 1/8 px precision -> range +-3.875 px/tick */
    int vy_q = CLAMP(b_vy / 2, -31, 31);

    uint32_t p1 = ((uint32_t)(bx_px & 0x7F)) |
                  ((uint32_t)(by_px & 0x7F) << 7) |
                  ((uint32_t)(vx_q & 0x3F) << 14) |
                  ((uint32_t)(vy_q & 0x3F) << 20) |
                  ((uint32_t)(b_score_l & 0x7) << 26) |
                  ((uint32_t)(b_score_r & 0x7) << 29);

    uint32_t p2 = ((uint32_t)(b_state & 0x7)) |
                  ((uint32_t)(b_serve_side & 0x1) << 3) |
                  ((uint32_t)(b_winner & 0x3) << 4) |
                  ((uint32_t)(b_pl_y & 0x7F) << 6) |
                  ((uint32_t)(b_pr_y & 0x7F) << 13) |
                  ((uint32_t)(b_smash_active ? 1u : 0u) << 20);

    bus_broadcast(BUS_CMD_BADM_META, p2);
    bus_broadcast(BUS_CMD_BADM_SYNC, p1);
}

static void badm_central_launch_serve(uint8_t side) {
    if (b_state != BADM_SERVE || b_serve_side != side) {
        return;
    }
    b_state = BADM_PLAY;
    b_smash_active = false;
    badm_clear_trail();
    int dir = (side == 0) ? 1 : -1;
    b_x = (side == 0) ? (12 * 16) : (51 * 16);
    b_y = ((side == 0 ? b_pl_y : b_pr_y) + RACKET_H / 2) * 16;
    b_vx = (int16_t)(dir * 26); /* ~1.62 px/tick -> smooth ~2 sec full court flight */
    int rand_ang = (int)(game_rand() % 5u) - 2; /* -2..+2 */
    b_vy = (int16_t)(rand_ang * 10);
    if (b_vy == 0) {
        b_vy = (dir > 0) ? 10 : -10;
    }
    badm_central_sync();
}
#endif

static bool badm_tick(void) {
    /* Smooth racket movement (runs locally on BOTH halves for 0ms visual latency!) */
    if (key_w_held && b_pl_y > COURT_TOP + 2) {
        b_pl_y = (int16_t)MAX(COURT_TOP + 2, b_pl_y - RACKET_SPEED);
    }
    if (key_s_held && b_pl_y < COURT_BOT - RACKET_H - 1) {
        b_pl_y = (int16_t)MIN(COURT_BOT - RACKET_H - 1, b_pl_y + RACKET_SPEED);
    }
    if (key_i_held && b_pr_y > COURT_TOP + 2) {
        b_pr_y = (int16_t)MAX(COURT_TOP + 2, b_pr_y - RACKET_SPEED);
    }
    if (key_k_held && b_pr_y < COURT_BOT - RACKET_H - 1) {
        b_pr_y = (int16_t)MIN(COURT_BOT - RACKET_H - 1, b_pr_y + RACKET_SPEED);
    }

    if (b_swing_l > 0) b_swing_l--;
    if (b_swing_r > 0) b_swing_r--;

    if (b_state == BADM_SERVE) {
        b_x = (b_serve_side == 0) ? (12 * 16) : (51 * 16);
        b_y = ((b_serve_side == 0 ? b_pl_y : b_pr_y) + RACKET_H / 2) * 16;
        return true;
    }

    if (b_state == BADM_POINT_PAUSE) {
#if IS_GAME_CENTRAL
        if (b_pause_ticks > 0) {
            b_pause_ticks--;
            if (b_pause_ticks == 0) {
                b_state = BADM_SERVE;
                b_vx = 0;
                b_vy = 0;
                b_smash_active = false;
                badm_clear_trail();
                badm_central_sync();
            }
        }
#endif
        return true;
    }

    if (b_state == BADM_MATCH_OVER) {
        return ((g_frame & 3u) == 0);
    }

    /* BADM_PLAY: advance shuttlecock */
    int prev_px = b_x >> 4;
    int prev_py = b_y >> 4;
    badm_push_trail(prev_px, prev_py);

    b_x += b_vx;
    b_y += b_vy;

    /* Gentle feather shuttlecock air drag when flying extra fast (smash decelerates smoothly) */
    if (b_vx > 32 && (g_frame & 3u) == 0) b_vx--;
    if (b_vx < -32 && (g_frame & 3u) == 0) b_vx++;

    /* Sideline top/bottom bounce */
    if (b_y < (COURT_TOP + 3) * 16) {
        b_y = (COURT_TOP + 3) * 16;
        b_vy = (int16_t)(-b_vy);
    } else if (b_y > (COURT_BOT - 4) * 16) {
        b_y = (COURT_BOT - 4) * 16;
        b_vy = (int16_t)(-b_vy);
    }

#if IS_GAME_CENTRAL
    int px = b_x >> 4;
    int py = b_y >> 4;

    /* Check Left racket collision (x <= 10 and moving left) */
    if (b_vx < 0 && px <= 10 && px >= 3) {
        if (py >= b_pl_y - 3 && py <= b_pl_y + RACKET_H + 3) {
            bool smash = (b_swing_l > 0);
            b_smash_active = smash;
            int offset = py - (b_pl_y + RACKET_H / 2); /* -12..+12 */
            int spd = smash ? 46 : 30;
            b_vx = (int16_t)spd;
            b_vy = (int16_t)CLAMP(offset * 3, -34, 34);
            if (b_vy == 0) b_vy = (offset >= 0) ? 8 : -8;
            b_x = 11 * 16;
            badm_central_sync();
            return true;
        }
    }

    /* Check Right racket collision (x >= 53 and moving right) */
    if (b_vx > 0 && px >= 53 && px <= 60) {
        if (py >= b_pr_y - 3 && py <= b_pr_y + RACKET_H + 3) {
            bool smash = (b_swing_r > 0);
            b_smash_active = smash;
            int offset = py - (b_pr_y + RACKET_H / 2);
            int spd = smash ? 46 : 30;
            b_vx = (int16_t)(-spd);
            b_vy = (int16_t)CLAMP(offset * 3, -34, 34);
            if (b_vy == 0) b_vy = (offset >= 0) ? 8 : -8;
            b_x = 52 * 16;
            badm_central_sync();
            return true;
        }
    }

    /* Check Point Scored (missed baseline) */
    if (px <= 1) {
        /* Right scored! */
        b_score_r++;
        b_serve_side = 1;
        b_vx = 0; b_vy = 0;
        if (b_score_r >= WIN_SCORE) {
            b_state = BADM_MATCH_OVER;
            b_winner = 2;
        } else {
            b_state = BADM_POINT_PAUSE;
            b_pause_ticks = 18;
        }
        bus_broadcast(BUS_CMD_CELEBRATE, 1u | (335u << 8));
        badm_central_sync();
    } else if (px >= 62) {
        /* Left scored! */
        b_score_l++;
        b_serve_side = 0;
        b_vx = 0; b_vy = 0;
        if (b_score_l >= WIN_SCORE) {
            b_state = BADM_MATCH_OVER;
            b_winner = 1;
        } else {
            b_state = BADM_POINT_PAUSE;
            b_pause_ticks = 18;
        }
        bus_broadcast(BUS_CMD_CELEBRATE, 0u | (195u << 8));
        badm_central_sync();
    }
#endif

    return true;
}

static const char *const g_shuttle_r[5] = {
    "#...",
    "###.",
    "####",
    "###.",
    "#..."
};

static const char *const g_shuttle_l[5] = {
    "...#",
    ".###",
    "####",
    ".###",
    "...#"
};

static void badm_draw_racket(game_set_px_fn spx, int x, int y, bool left_side, bool swinging) {
    int shift = swinging ? (left_side ? 2 : -2) : 0;
    int rx = x + shift;
    if (left_side) {
        g_rect(spx, rx, y + 8, 3, 2, true, true);
        g_rect(spx, rx + 3, y, 5, RACKET_H, false, true);
        spx(rx + 3, y, false); spx(rx + 7, y, false);
        spx(rx + 3, y + RACKET_H - 1, false); spx(rx + 7, y + RACKET_H - 1, false);
        g_rect(spx, rx + 5, y + 1, 1, RACKET_H - 2, true, true);
        for (int sy = y + 3; sy < y + RACKET_H - 2; sy += 4) {
            g_rect(spx, rx + 4, sy, 3, 1, true, true);
        }
    } else {
        g_rect(spx, rx + 5, y + 8, 3, 2, true, true);
        g_rect(spx, rx, y, 5, RACKET_H, false, true);
        spx(rx, y, false); spx(rx + 4, y, false);
        spx(rx, y + RACKET_H - 1, false); spx(rx + 4, y + RACKET_H - 1, false);
        g_rect(spx, rx + 2, y + 1, 1, RACKET_H - 2, true, true);
        for (int sy = y + 3; sy < y + RACKET_H - 2; sy += 4) {
            g_rect(spx, rx + 1, sy, 3, 1, true, true);
        }
    }
}

static void badm_render(game_set_px_fn spx) {
    const bool is_right = !IS_GAME_CENTRAL;

    /* Top Scoreboard (y=0..12) */
    g_rect(spx, 0, 0, 32, 13, is_right, true);
    char sc[8];
    snprintf(sc, sizeof(sc), "%u : %u", (unsigned)b_score_l, (unsigned)b_score_r);
    g_text_center(spx, 4, sc, !is_right);

    /* Serve dot indicator in top bar */
    if (b_state == BADM_SERVE && ((g_frame >> 2) & 1u) == 0) {
        if ((!is_right && b_serve_side == 0) || (is_right && b_serve_side == 1)) {
            g_rect(spx, is_right ? 27 : 2, 5, 3, 3, true, !is_right);
        }
    }

    /* Full-Screen Court Boundaries (y=14..127 -> 114px tall!) */
    g_rect(spx, 0, COURT_TOP - 1, 32, 1, true, true);
    g_rect(spx, 0, COURT_BOT + 1, 32, 1, true, true);
    if (!is_right) {
        g_rect(spx, 0, COURT_TOP - 1, 1, COURT_BOT - COURT_TOP + 3, true, true);
        /* Dashed Net on RIGHT edge (x=30..31) */
        for (int ny = COURT_TOP; ny <= COURT_BOT; ny += 4) {
            g_rect(spx, 30, ny, 2, 2, true, true);
        }
        /* Service line */
        for (int ny = COURT_TOP + 3; ny < COURT_BOT - 2; ny += 6) {
            spx(18, ny, true);
        }
    } else {
        g_rect(spx, 31, COURT_TOP - 1, 1, COURT_BOT - COURT_TOP + 3, true, true);
        /* Dashed Net on LEFT edge (x=0..1) */
        for (int ny = COURT_TOP; ny <= COURT_BOT; ny += 4) {
            g_rect(spx, 0, ny, 2, 2, true, true);
        }
        /* Service line */
        for (int ny = COURT_TOP + 3; ny < COURT_BOT - 2; ny += 6) {
            spx(13, ny, true);
        }
    }

    /* Match Over Overlay */
    if (b_state == BADM_MATCH_OVER) {
        bool i_won = (!is_right && b_winner == 1) || (is_right && b_winner == 2);
        if (i_won) {
            g_rows(spx, 11, 46, g_icon_crown, 4, true);
            g_text_center(spx, 55, "WIN!", true);
        } else {
            g_text_center(spx, 55, "LOSE", true);
        }
        g_text_center(spx, 74, "PLAY", true);
        g_text_center(spx, 84, "AGAIN", true);
        return;
    }

    /* Draw Local Player's Racket */
    if (!is_right) {
        badm_draw_racket(spx, 2, b_pl_y, true, b_swing_l > 0);
    } else {
        badm_draw_racket(spx, 22, b_pr_y, false, b_swing_r > 0);
    }

    /* Draw Shuttlecock + Trail if currently on THIS half of the virtual court! */
    int bx_px = b_x >> 4;
    int by_px = b_y >> 4;
    int local_x = is_right ? (bx_px - 32) : bx_px;

    if (b_state == BADM_PLAY) {
        int max_t = b_smash_active ? 3 : 2;
        for (int i = 0; i < max_t; i++) {
            if (trail_x[i] >= 0) {
                int lx = is_right ? (trail_x[i] - 32) : trail_x[i];
                if (lx >= 1 && lx <= 30) {
                    spx(lx, trail_y[i], true);
                    if (b_smash_active && i == 0) {
                        spx(lx, trail_y[i] - 1, true);
                    }
                }
            }
        }
    }

    if (local_x >= -2 && local_x <= 32) {
        bool going_right = (b_state == BADM_SERVE) ? (b_serve_side == 0) : (b_vx >= 0);
        g_rows(spx, local_x - 2, by_px - 2, going_right ? g_shuttle_r : g_shuttle_l, 5, true);
    }

    /* Brief SERVE prompt when waiting for local player to serve */
    if (b_state == BADM_SERVE) {
        if ((!is_right && b_serve_side == 0) || (is_right && b_serve_side == 1)) {
            g_text_center(spx, 24, "GO!", true);
        }
    }
}

/* ============================================================================
 * PUBLIC ENGINE DISPATCH (CENTRAL + PERIPHERAL)
 * ============================================================================ */

bool custom_games_is_active(void) {
    return g_active;
}

void custom_games_set_active(bool active) {
#if IS_GAME_CENTRAL
    if (active == g_active) {
        return;
    }
    g_active = active;
    key_w_held = key_s_held = key_i_held = key_k_held = false;

    if (active) {
        static bool inited = false;
        if (!inited) {
            dice_reset_defaults();
            badm_reset_match();
            inited = true;
        }
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)(g_game_id & 0xFu) << 1));
        if (g_game_id == GAME_DICE) {
            dice_central_sync(true, false, true, false);
        } else {
            badm_central_sync();
        }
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
        if (gid >= GAME_COUNT) {
            gid = GAME_DICE;
        }
        g_active = act;
        g_game_id = gid;
        if (!act) {
            key_w_held = key_s_held = key_i_held = key_k_held = false;
        }
        g_dirty = true;
        break;
    }
    case BUS_CMD_DICE_L:
        dice_unpack(&dice_l, payload);
        break;
    case BUS_CMD_DICE_R:
        dice_unpack(&dice_r, payload);
        break;
    case BUS_CMD_BADM_SYNC: {
        int bx_px = (int)(payload & 0x7Fu);
        int by_px = (int)((payload >> 7) & 0x7Fu);
        int vx_raw = (int)((payload >> 14) & 0x3Fu);
        if (vx_raw & 0x20) vx_raw -= 64;
        int vy_raw = (int)((payload >> 20) & 0x3Fu);
        if (vy_raw & 0x20) vy_raw -= 64;
        b_x = (int16_t)(bx_px << 4);
        b_y = (int16_t)(by_px << 4);
        b_vx = (int16_t)(vx_raw * 2);
        b_vy = (int16_t)(vy_raw * 2);
        b_score_l = (uint8_t)((payload >> 26) & 0x7u);
        b_score_r = (uint8_t)((payload >> 29) & 0x7u);
        g_dirty = true;
        break;
    }
    case BUS_CMD_BADM_META: {
        b_state = (uint8_t)(payload & 0x7u);
        b_serve_side = (uint8_t)((payload >> 3) & 0x1u);
        b_winner = (uint8_t)((payload >> 4) & 0x3u);
        b_pl_y = (int16_t)((payload >> 6) & 0x7Fu);
        b_pr_y = (int16_t)((payload >> 13) & 0x7Fu);
        b_smash_active = ((payload >> 20) & 0x1u) != 0;
        if (b_state != BADM_PLAY) {
            badm_clear_trail();
        }
        g_dirty = true;
        break;
    }
    case BUS_CMD_CELEBRATE: {
        uint8_t side = (uint8_t)(payload & 0xFFu);
        uint16_t hue = (uint16_t)((payload >> 8) & 0xFFFFu);
        bool match = (side == 2u) || (IS_GAME_CENTRAL && side == 0u) || (!IS_GAME_CENTRAL && side == 1u);
        if (match) {
            custom_rgb_trigger_celebration(hue);
        }
        break;
    }
    default:
        break;
    }
}

void custom_games_on_key(uint32_t pos, bool pressed) {
    if (!g_active) {
        return;
    }

    /* Track movement keys locally on BOTH halves for instant 0ms response */
    if (pos == POS_W) key_w_held = pressed;
    if (pos == POS_S) key_s_held = pressed;
    if (pos == POS_I) key_i_held = pressed;
    if (pos == POS_K) key_k_held = pressed;

    /* Local visual swing animation feedback on Right too */
    if (pressed && g_game_id == GAME_BADMINTON) {
        if (pos == POS_SPACE || pos == POS_D) b_swing_l = 5;
        if (pos == POS_ENTER || pos == POS_J) b_swing_r = 5;
    }

#if IS_GAME_CENTRAL
    if (!pressed) {
        return;
    }

    /* Switch games anytime with '1' / '2' */
    if (pos == POS_1 && g_game_id != GAME_DICE) {
        g_game_id = GAME_DICE;
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_DICE << 1));
        dice_central_sync(true, false, true, false);
        return;
    }
    if (pos == POS_2 && g_game_id != GAME_BADMINTON) {
        g_game_id = GAME_BADMINTON;
        badm_reset_match();
        bus_broadcast(BUS_CMD_MODE, 1u | ((uint32_t)GAME_BADMINTON << 1));
        badm_central_sync();
        return;
    }

    if (g_game_id == GAME_DICE) {
        switch (pos) {
        case POS_SPACE:
        case POS_D:
            dice_central_roll(true, false);
            break;
        case POS_ENTER:
        case POS_J:
            dice_central_roll(false, true);
            break;
        case POS_R:
            dice_central_roll(true, true);
            break;
        case POS_T:
            dice_submode = (uint8_t)((dice_submode + 1u) % DICE_SUB_COUNT);
            dice_l.hidden = false;
            dice_r.hidden = false;
            dice_l.rolled_round = false;
            dice_r.rolled_round = false;
            dice_l.result = DICE_RES_NONE;
            dice_r.result = DICE_RES_NONE;
            if (dice_submode == DICE_5D) {
                dice_sort5(dice_l.vals);
                dice_sort5(dice_r.vals);
            }
            dice_central_sync(true, false, true, false);
            break;
        case POS_F:
            if (dice_submode == DICE_5D) {
                dice_l.hidden = !dice_l.hidden;
                dice_central_sync(true, false, false, false);
            }
            break;
        case POS_H:
            if (dice_submode == DICE_5D) {
                dice_r.hidden = !dice_r.hidden;
                dice_central_sync(false, false, true, false);
            }
            break;
        case POS_O:
        case POS_G:
            if (dice_submode == DICE_5D) {
                dice_l.hidden = false;
                dice_r.hidden = false;
                dice_central_sync(true, false, true, false);
            }
            break;
        default:
            break;
        }
    } else if (g_game_id == GAME_BADMINTON) {
        if (pos == POS_R) {
            badm_reset_match();
            badm_central_sync();
        } else if (b_state == BADM_MATCH_OVER &&
                   (pos == POS_SPACE || pos == POS_D || pos == POS_ENTER || pos == POS_J)) {
            badm_reset_match();
            badm_central_sync();
        } else if (pos == POS_SPACE || pos == POS_D) {
            badm_central_launch_serve(0);
        } else if (pos == POS_ENTER || pos == POS_J) {
            badm_central_launch_serve(1);
        }
    }
#endif /* IS_GAME_CENTRAL */
}

bool custom_games_tick(void) {
    if (!g_active) {
        return false;
    }
    g_frame++;
    bool anim = false;
    if (g_game_id == GAME_DICE) {
        anim = dice_tick();
    } else if (g_game_id == GAME_BADMINTON) {
        anim = badm_tick();
    }
    if (g_dirty || anim) {
        g_dirty = false;
        return true;
    }
    return false;
}

void custom_games_render(game_set_px_fn set_px) {
    if (!g_active || set_px == NULL) {
        return;
    }
    if (g_game_id == GAME_DICE) {
        dice_render(set_px);
    } else if (g_game_id == GAME_BADMINTON) {
        badm_render(set_px);
    }
}
