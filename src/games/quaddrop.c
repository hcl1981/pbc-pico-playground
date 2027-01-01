/* quaddrop.c -- QUAD DROP: PLASTIC 4-IN-A-ROW DUEL.
 *
 * The iconic 80s/90s injection-molded plastic Connect Four rack for 2-player
 * USB-C Link (and 1P vs smart Minimax CPU) across three tactile plastic colorways:
 *   0 CLASSIC -- Cobalt-blue molded frame, Cherry-Red vs Sunshine-Yellow discs
 *   1 RETRO   -- Cream-white vintage frame, Tangerine-Orange vs Teal-Turquoise discs
 *   2 SMOKE   -- Translucent smoked-graphite frame, Signal-Red vs Electric-Lime discs
 */
#include "../sp.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define COLS       7
#define ROWS       6
#define CELL       26
#define BX         29                   /* 29..210 (182px wide, centered) */
#define BY         76                   /* 76..231 (156px tall, clear of 42px corners) */
#define BW         (COLS * CELL)
#define BH         (ROWS * CELL)
#define WIN_RNDS   2
#define MAX_SPARKS 48

#define DISC_SZ    21                   /* 21x21 precomputed ridged disc template (R=10) */

enum {
    ST_INTRO,
    ST_AIM,
    ST_DROP,
    ST_WIN_HOLD,
    ST_DUMP,
    ST_OVER,
};

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t sz;
} spark_t;

typedef struct {
    uint8_t grid[ROWS][COLS];               /* 0 empty, 1 P1, 2 P2 */
    uint8_t win_cell[ROWS][COLS];           /* 1 if part of winning 4-in-a-row */
    uint8_t cell_alpha[CELL][CELL];         /* 0..32 smooth anti-aliased cutout alpha */
    uint8_t cell_shade[CELL][CELL];         /* 0..255 smooth 3D molded bevel shading */
    uint8_t disc_alpha[DISC_SZ][DISC_SZ];   /* 0..32 smooth anti-aliased disc alpha */
    uint8_t disc_shade[DISC_SZ][DISC_SZ];   /* 0..255 concentric ridged disc shading */
    px_t    frame_lut[256];                 /* glossy plastic shading ramp */
    px_t    disc_lut[2][256];               /* P1 / P2 ridged disc shading ramps */
    spark_t sparks[MAX_SPARKS];
} board_t;

/* Compact static state (< 256 bytes); board & mask live in sp_alloc() */
static board_t *B;
static int g_mode;
static int mp_role = -1;                /* -1 1P vs CPU, 0 Host(P1), 1 Join(P2) */
static int g_state;
static int turn;                        /* 0 = P1, 1 = P2 */
static int round_no;
static int wins[2];
static int round_winner;                /* 0 draw, 1 P1, 2 P2 */
static int match_winner;                /* 0 none, 1 P1, 2 P2 */
static int sel_col;                     /* 0..6 */
static float cursor_x;                  /* smooth hovering disc X */
static float anim_t;
static float state_t;
static float rack_bump;                 /* tactile micro-jolt on disc impact */

/* Falling disc physics */
static int drop_col;
static int drop_row;
static int drop_player;                 /* 1 or 2 */
static float drop_y;
static float drop_vy;
static int drop_bounces;

/* Release-bar cascade dump between rounds */
static float dump_slider;               /* 0..18 px */
static float dump_y;
static float dump_vy;

/* Deterministic CPU thinking */
static bool ai_picked;
static int ai_col;
static float ai_step_t;

/* ---- palettes & authentic molded plastic colorways -------------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { {  52, 134, 244 }, { 220, 240, 255 }, { 20, 24, 34 }, { 32, 42, 62 } }, /* 0 CLASSIC */
    { { 246, 134,  52 }, { 255, 236, 206 }, { 24, 22, 20 }, { 44, 38, 34 } }, /* 1 RETRO */
    { { 146, 236,  68 }, { 232, 255, 204 }, { 16, 18, 24 }, { 30, 34, 44 } }, /* 2 SMOKE */
};

typedef struct {
    px_t wall_top, wall_bot, wall_glow, wainscot, wainscot_hi;
    px_t table_top, table_bot, table_edge, table_grain_hi, table_grain_lo;
    px_t hole_bg, hole_shd;
    px_t frame_face, frame_hi, frame_lo, frame_spec, frame_leg, frame_leg_hi, frame_leg_lo;
    px_t slider_col, slider_hi, slider_lo;
    px_t p1_main, p1_hi, p1_spec, p1_dark;
    px_t p2_main, p2_hi, p2_spec, p2_dark;
    bool translucent;
    uint8_t table_kind;                 /* 0 honey oak, 1 dark walnut, 2 brushed slate */
} style_t;

static const style_t styles[3] = {
    /* 0: CLASSIC -- Glossy Cobalt-Blue plastic, Cherry-Red vs Sunshine-Yellow, warm honey-oak tabletop */
    { RGB(204, 194, 178), RGB(176, 164, 148), RGB(234, 224, 206), RGB(156, 142, 126), RGB(214, 204, 188),
      RGB(168, 118, 72),  RGB(114, 72, 38),   RGB(204, 158, 108), RGB(182, 132, 84),  RGB(134, 88, 48),
      RGB(174, 164, 150), RGB(116, 106, 94),
      RGB(24, 92, 214),   RGB(92, 164, 255),  RGB(10, 42, 118),   RGB(206, 234, 255),
      RGB(20, 76, 184),   RGB(82, 148, 246),  RGB(10, 38, 102),
      RGB(22, 80, 188),   RGB(92, 156, 248),  RGB(10, 40, 106),
      RGB(222, 30, 44),   RGB(255, 118, 128), RGB(255, 224, 228), RGB(104, 10, 18),
      RGB(246, 196, 22),  RGB(255, 236, 116), RGB(255, 254, 224), RGB(132, 86, 6),
      false, 0 },
    /* 1: RETRO -- Warm glossy Cream-Ivory plastic, Tangerine-Orange vs Teal, dark walnut tabletop */
    { RGB(68, 60, 52),    RGB(46, 40, 36),    RGB(96, 84, 70),    RGB(40, 34, 30),    RGB(82, 72, 62),
      RGB(92, 60, 38),    RGB(48, 30, 18),    RGB(128, 92, 64),   RGB(106, 72, 46),   RGB(62, 38, 24),
      RGB(54, 48, 44),    RGB(28, 24, 22),
      RGB(232, 220, 194), RGB(252, 248, 236), RGB(144, 130, 104), RGB(255, 254, 248),
      RGB(214, 200, 172), RGB(248, 242, 226), RGB(128, 114, 90),
      RGB(208, 194, 166), RGB(246, 238, 218), RGB(124, 110, 86),
      RGB(242, 108, 28),  RGB(255, 176, 108), RGB(255, 238, 214), RGB(118, 42, 8),
      RGB(20, 170, 164),  RGB(102, 232, 224), RGB(214, 255, 252), RGB(8, 72, 74),
      false, 1 },
    /* 2: SMOKE -- Translucent Smoked-Graphite plastic, Signal-Red vs Electric-Lime, brushed slate tabletop */
    { RGB(44, 50, 66),    RGB(26, 30, 42),    RGB(66, 74, 96),    RGB(24, 28, 38),    RGB(64, 74, 94),
      RGB(38, 44, 58),    RGB(18, 22, 32),    RGB(86, 98, 120),   RGB(52, 60, 76),    RGB(24, 28, 40),
      RGB(36, 42, 56),    RGB(16, 20, 28),
      RGB(68, 76, 94),    RGB(154, 168, 194), RGB(20, 24, 34),    RGB(228, 238, 252),
      RGB(54, 62, 78),    RGB(134, 148, 172), RGB(18, 22, 32),
      RGB(58, 66, 84),    RGB(142, 156, 180), RGB(20, 24, 34),
      RGB(244, 38, 64),   RGB(255, 126, 146), RGB(255, 226, 232), RGB(110, 10, 22),
      RGB(128, 234, 38),  RGB(198, 255, 122), RGB(242, 255, 214), RGB(44, 106, 10),
      true, 2 },
};

/* ---- sound effects ---------------------------------------------------------- */
static void sfx_move(void)
{
    sp_voice(SP_WV_TRI);
    sp_tone(540, 14);
}

static void sfx_drop_start(void)
{
    sp_voice(SP_WV_TRI);
    sp_sweep(640, 320, 42);
}

static void sfx_clack(int row, int bounce)
{
    /* Rising pitch as the column stack fills higher (row 5 = bottom, 0 = top) */
    unsigned base = (unsigned)(420 + (ROWS - 1 - row) * 52 + bounce * 95);
    sp_voice(SP_WV_PULSE);
    sp_tone(base, bounce == 0 ? 18 : 11);
    sp_tone(base + 220, bounce == 0 ? 12 : 8);
}

static void sfx_dump(void)
{
    sp_voice(SP_WV_SAW);
    sp_noise(35);
    sp_sweep(380, 130, 110);
}

/* ---- precomputed smooth 3D-molded faceplate, disc & shading LUTs ------------ */
static void fill_plastic_lut(px_t lut[256], px_t lo, px_t mid, px_t hi, px_t spec)
{
    for (int i = 0; i < 256; i++) {
        if (i < 128)
            lut[i] = sp_mix(lo, mid, i * 2);
        else if (i < 216)
            lut[i] = sp_mix(mid, hi, ((i - 128) * 256) / 88);
        else
            lut[i] = sp_mix(hi, spec, ((i - 216) * 256) / 40);
    }
}

static void build_cell_mask(void)
{
    const style_t *st = &styles[g_mode];
    fill_plastic_lut(B->frame_lut, st->frame_lo, st->frame_face, st->frame_hi, st->frame_spec);
    fill_plastic_lut(B->disc_lut[0], st->p1_dark, st->p1_main, st->p1_hi, st->p1_spec);
    fill_plastic_lut(B->disc_lut[1], st->p2_dark, st->p2_main, st->p2_hi, st->p2_spec);

    /* 26x26 silky-smooth injection-molded cell faceplate (R = 10 circular cutout) */
    for (int ly = 0; ly < CELL; ly++) {
        float dy = (float)ly - 12.5f;
        for (int lx = 0; lx < CELL; lx++) {
            float dx = (float)lx - 12.5f;
            float r = sqrtf(dx * dx + dy * dy);

            uint8_t a;
            if (r <= 9.35f) {
                a = 0;
            } else if (r < 10.45f) {
                float cov = (r - 9.35f) / 1.10f;
                a = (uint8_t)sp_clampi((int)lroundf(cov * 32.0f), 1, 31);
            } else {
                a = 32;
            }
            B->cell_alpha[ly][lx] = a;

            /* Smooth directional overhead lighting (top-left L = (-0.707, -0.707)) */
            float sh = 128.0f;
            if (r > 9.2f && r < 12.55f) {
                /* Concave beveled circular lip: normal points INWARD toward hole center
                 * -> top-left rim gets deep curved shadow, bottom-right catches bright specular lip! */
                float ndotl = (dx + dy) / (r * 1.4142135f);
                float u = sp_clampf((r - 9.3f) / 3.25f, 0.0f, 1.0f);
                float bell = sinf(u * SP_PI);
                sh += ndotl * bell * 96.0f;
                if (ndotl > 0.35f && r > 9.75f && r < 11.75f)
                    sh += (ndotl - 0.35f) * bell * 62.0f;
                if (ndotl < -0.20f && r < 11.55f)
                    sh += (ndotl + 0.20f) * bell * 38.0f;
            } else if (r >= 12.55f) {
                /* Subtle pillowed glossy faceplate sheen between holes */
                sh += (-dx - dy) * 0.45f;
            }

            /* Vertical glossy injection-molded plastic ribs between columns */
            if (lx == 0)            sh += 46.0f;
            else if (lx == 1)       sh += 18.0f;
            else if (lx == CELL - 2) sh -= 16.0f;
            else if (lx == CELL - 1) sh -= 54.0f;

            /* Subtle horizontal seam molding */
            if (ly == 0)            sh += 14.0f;
            else if (ly == CELL - 1) sh -= 22.0f;

            B->cell_shade[ly][lx] = (uint8_t)sp_clampi((int)lroundf(sh), 0, 255);
        }
    }

    /* 21x21 silky-smooth ridged Connect-Four plastic disc template (R = 10) */
    for (int ly = 0; ly < DISC_SZ; ly++) {
        float dy = (float)(ly - 10);
        for (int lx = 0; lx < DISC_SZ; lx++) {
            float dx = (float)(lx - 10);
            float r = sqrtf(dx * dx + dy * dy);

            uint8_t a;
            if (r >= 10.45f) {
                a = 0;
            } else if (r > 9.45f) {
                float cov = (10.45f - r) / 1.0f;
                a = (uint8_t)sp_clampi((int)lroundf(cov * 32.0f), 1, 31);
            } else {
                a = 32;
            }
            B->disc_alpha[ly][lx] = a;

            float od = r > 0.01f ? ((-dx - dy) / (r * 1.4142135f)) : 0.0f;
            float sh = 128.0f;
            if (r > 8.2f) {
                /* Smooth rounded outer plastic rim bevel */
                float u = sp_clampf((r - 8.2f) / 2.2f, 0.0f, 1.0f);
                sh += od * (44.0f + u * 52.0f) - u * 26.0f;
            } else if (r > 6.3f) {
                /* Concentric molded grip ridge #1 (outer ring) */
                float slope = sinf((r - 7.25f) * (SP_PI / 0.95f));
                sh += od * slope * 64.0f + 12.0f * cosf((r - 7.25f) * (SP_PI / 0.95f));
                /* Crisp curved glossy plastic specular highlight arc on upper-left shoulder */
                if (od > 0.62f && r > 6.7f && r < 8.1f)
                    sh += (od - 0.62f) * 210.0f;
            } else if (r > 4.6f) {
                /* Concentric molded grip ridge #2 (inner ring) */
                float slope = sinf((r - 5.45f) * (SP_PI / 0.85f));
                sh += od * slope * 58.0f + 10.0f * cosf((r - 5.45f) * (SP_PI / 0.85f));
            } else {
                /* Recessed center face with concave bowl shading & subtle molded cross-hatch */
                sh = 114.0f - od * 16.0f;
                if (r < 3.8f)
                    sh += (((lx + ly) & 1) ? 5.0f : -5.0f);
                /* Tiny curved specular sheen inside inner basin */
                if (dx < -1.0f && dy < -1.0f && r > 2.2f && r < 4.1f && od > 0.72f)
                    sh += 42.0f;
            }

            B->disc_shade[ly][lx] = (uint8_t)sp_clampi((int)lroundf(sh), 0, 255);
        }
    }
}

/* ---- board logic & win check ------------------------------------------------ */
static int col_drop_row(const uint8_t g[ROWS][COLS], int col)
{
    if (col < 0 || col >= COLS) return -1;
    for (int r = ROWS - 1; r >= 0; r--)
        if (g[r][col] == 0)
            return r;
    return -1;
}

static bool board_full(const uint8_t g[ROWS][COLS])
{
    for (int c = 0; c < COLS; c++)
        if (g[0][c] == 0) return false;
    return true;
}

static bool check_win(const uint8_t g[ROWS][COLS], uint8_t p, uint8_t mark[ROWS][COLS])
{
    static const int dr[4] = { 0, 1, 1, -1 };
    static const int dc[4] = { 1, 0, 1, 1 };
    bool found = false;
    if (mark) memset(mark, 0, ROWS * COLS);

    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            if (g[r][c] != p) continue;
            for (int d = 0; d < 4; d++) {
                int r3 = r + dr[d] * 3, c3 = c + dc[d] * 3;
                if (r3 < 0 || r3 >= ROWS || c3 < 0 || c3 >= COLS) continue;
                if (g[r + dr[d]][c + dc[d]] == p &&
                    g[r + dr[d] * 2][c + dc[d] * 2] == p &&
                    g[r3][c3] == p) {
                    found = true;
                    if (mark) {
                        for (int k = 0; k < 4; k++)
                            mark[r + dr[d] * k][c + dc[d] * k] = 1;
                    } else {
                        return true;
                    }
                }
            }
        }
    }
    return found;
}

static void spawn_spark(float x, float y, float vx, float vy, float life, px_t col, int sz)
{
    for (int i = 0; i < MAX_SPARKS; i++) {
        if (B->sparks[i].life <= 0.0f) {
            B->sparks[i] = (spark_t){ x, y, vx, vy, life, life, col, (uint8_t)sz };
            return;
        }
    }
}

/* ---- smart alpha-beta Minimax CPU (plays P2 when mp_role < 0) --------------- */
static int eval_window(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    int ai = (a == 2) + (b == 2) + (c == 2) + (d == 2);
    int hu = (a == 1) + (b == 1) + (c == 1) + (d == 1);
    int em = (a == 0) + (b == 0) + (c == 0) + (d == 0);
    if (ai == 4) return 10000;
    if (hu == 4) return -10000;
    if (ai == 3 && em == 1) return 15;
    if (ai == 2 && em == 2) return 4;
    if (hu == 3 && em == 1) return -20;
    if (hu == 2 && em == 2) return -4;
    return 0;
}

static int eval_board(const uint8_t g[ROWS][COLS])
{
    int sc = 0;
    /* Strong center-column preference */
    for (int r = 0; r < ROWS; r++) {
        if (g[r][3] == 2) sc += 4;
        else if (g[r][3] == 1) sc -= 3;
        if (g[r][2] == 2 || g[r][4] == 2) sc += 1;
    }
    /* Horizontal */
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c <= COLS - 4; c++)
            sc += eval_window(g[r][c], g[r][c + 1], g[r][c + 2], g[r][c + 3]);
    /* Vertical */
    for (int c = 0; c < COLS; c++)
        for (int r = 0; r <= ROWS - 4; r++)
            sc += eval_window(g[r][c], g[r + 1][c], g[r + 2][c], g[r + 3][c]);
    /* Diagonals */
    for (int r = 0; r <= ROWS - 4; r++) {
        for (int c = 0; c <= COLS - 4; c++) {
            sc += eval_window(g[r][c], g[r + 1][c + 1], g[r + 2][c + 2], g[r + 3][c + 3]);
            sc += eval_window(g[r + 3][c], g[r + 2][c + 1], g[r + 1][c + 2], g[r][c + 3]);
        }
    }
    return sc;
}

static int minimax(uint8_t g[ROWS][COLS], int depth, int alpha, int beta, bool maxing)
{
    static const int order[COLS] = { 3, 2, 4, 1, 5, 0, 6 };
    if (check_win(g, 2, NULL)) return 100000 + depth * 100;
    if (check_win(g, 1, NULL)) return -100000 - depth * 100;
    if (depth == 0 || board_full(g)) return eval_board(g);

    if (maxing) {
        int best = -1000000;
        for (int i = 0; i < COLS; i++) {
            int c = order[i];
            int r = col_drop_row(g, c);
            if (r < 0) continue;
            g[r][c] = 2;
            int v = minimax(g, depth - 1, alpha, beta, false);
            g[r][c] = 0;
            if (v > best) best = v;
            if (best > alpha) alpha = best;
            if (alpha >= beta) break;
        }
        return best;
    } else {
        int best = 1000000;
        for (int i = 0; i < COLS; i++) {
            int c = order[i];
            int r = col_drop_row(g, c);
            if (r < 0) continue;
            g[r][c] = 1;
            int v = minimax(g, depth - 1, alpha, beta, true);
            g[r][c] = 0;
            if (v < best) best = v;
            if (best < beta) beta = best;
            if (alpha >= beta) break;
        }
        return best;
    }
}

static int ai_choose_col(void)
{
    static const int order[COLS] = { 3, 2, 4, 1, 5, 0, 6 };
    uint8_t tmp[ROWS][COLS];
    memcpy(tmp, B->grid, sizeof tmp);

    /* 1. Immediate winning drop */
    for (int i = 0; i < COLS; i++) {
        int c = order[i], r = col_drop_row(tmp, c);
        if (r < 0) continue;
        tmp[r][c] = 2;
        bool w = check_win(tmp, 2, NULL);
        tmp[r][c] = 0;
        if (w) return c;
    }
    /* 2. Immediate threat block */
    for (int i = 0; i < COLS; i++) {
        int c = order[i], r = col_drop_row(tmp, c);
        if (r < 0) continue;
        tmp[r][c] = 1;
        bool w = check_win(tmp, 1, NULL);
        tmp[r][c] = 0;
        if (w) return c;
    }
    /* 3. Depth-4 alpha-beta minimax with deterministic small tie-breaker */
    int best_c = -1;
    int best_v = -2000000;
    for (int i = 0; i < COLS; i++) {
        int c = order[i], r = col_drop_row(tmp, c);
        if (r < 0) continue;
        tmp[r][c] = 2;
        int v = minimax(tmp, 3, -2000000, 2000000, false) + sp_rnd(3);
        tmp[r][c] = 0;
        if (v > best_v) {
            best_v = v;
            best_c = c;
        }
    }
    return best_c >= 0 ? best_c : 3;
}

/* ---- lifecycle -------------------------------------------------------------- */
static void start_round(bool show_intro)
{
    memset(B->grid, 0, sizeof B->grid);
    memset(B->win_cell, 0, sizeof B->win_cell);
    round_winner = 0;
    turn = (round_no - 1) & 1;          /* Alternate who goes first each round */
    sel_col = 3;
    cursor_x = (float)(BX + sel_col * CELL + CELL / 2);
    dump_slider = 0.0f;
    dump_y = 0.0f;
    dump_vy = 0.0f;
    ai_picked = false;
    g_state = show_intro ? ST_INTRO : ST_AIM;
    state_t = show_intro ? 0.95f : 0.0f;
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    g_mode = sp_clampi(mode, 0, 2);
    mp_role = role;
    B = (board_t *)sp_alloc(sizeof *B);
    if (!B) return;

    build_cell_mask();
    wins[0] = wins[1] = 0;
    round_no = 1;
    match_winner = 0;
    anim_t = 0.0f;
    rack_bump = 0.0f;
    start_round(true);
}

static void start(int mode)
{
    start_mp(mode, -1, 1u);
}

static int next_open_col(int from, int dir)
{
    for (int step = 1; step <= COLS; step++) {
        int c = (from + dir * step + COLS) % COLS;
        if (col_drop_row(B->grid, c) >= 0) return c;
    }
    return from;
}

static void begin_drop(int col)
{
    int r = col_drop_row(B->grid, col);
    if (r < 0) return;
    drop_col = col;
    drop_row = r;
    drop_player = turn + 1;
    drop_y = 56.0f;
    drop_vy = 48.0f;
    drop_bounces = 0;
    cursor_x = (float)(BX + col * CELL + CELL / 2);
    sfx_drop_start();
    g_state = ST_DROP;
}

/* ---- update ----------------------------------------------------------------- */
static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!B) return false;
    anim_t += dt;
    if (rack_bump > 0.0f) {
        rack_bump -= dt * 16.0f;
        if (rack_bump < 0.0f) rack_bump = 0.0f;
    }

    /* Update celebratory sparks */
    for (int i = 0; i < MAX_SPARKS; i++) {
        spark_t *sp = &B->sparks[i];
        if (sp->life <= 0.0f) continue;
        sp->life -= dt;
        sp->vy += 120.0f * dt;
        sp->x += sp->vx * dt;
        sp->y += sp->vy * dt;
    }

    /* Smooth horizontal glide of hovering preview disc */
    float tgt_x = (float)(BX + sel_col * CELL + CELL / 2);
    cursor_x = sp_lerp(cursor_x, tgt_x, sp_clampf(dt * 18.0f, 0.0f, 1.0f));

    if (g_state == ST_INTRO) {
        state_t -= dt;
        if (state_t <= 0.0f) g_state = ST_AIM;
        return true;
    }

    if (g_state == ST_AIM) {
        /* Make sure selected column isn't full */
        if (col_drop_row(B->grid, sel_col) < 0)
            sel_col = next_open_col(sel_col, 1);

        if (mp_role < 0 && turn == 1) {
            /* Deterministic CPU glide & drop */
            if (!ai_picked) {
                ai_col = ai_choose_col();
                ai_picked = true;
                ai_step_t = 0.16f;
            }
            ai_step_t -= dt;
            if (ai_step_t <= 0.0f) {
                if (sel_col < ai_col) { sel_col++; ai_step_t = 0.09f; sfx_move(); }
                else if (sel_col > ai_col) { sel_col--; ai_step_t = 0.09f; sfx_move(); }
                else {
                    ai_picked = false;
                    begin_drop(sel_col);
                }
            }
            return true;
        }

        const sp_in_t *act = (turn == 0) ? p1 : p2;
        if (act->repeat & SP_LEFT) {
            int nc = next_open_col(sel_col, -1);
            if (nc != sel_col) { sel_col = nc; sfx_move(); }
        } else if (act->repeat & SP_RIGHT) {
            int nc = next_open_col(sel_col, 1);
            if (nc != sel_col) { sel_col = nc; sfx_move(); }
        }
        if (act->pressed & SP_B) {
            begin_drop(sel_col);
        }
        return true;
    }

    if (g_state == ST_DROP) {
        float target_y = (float)(BY + drop_row * CELL + CELL / 2);
        drop_vy += 1380.0f * dt;
        drop_y += drop_vy * dt;
        if (drop_y >= target_y) {
            drop_y = target_y;
            if (drop_bounces == 0 && drop_vy > 110.0f) {
                drop_vy = -drop_vy * 0.27f;
                drop_bounces = 1;
                rack_bump = 1.6f;
                sfx_clack(drop_row, 0);
            } else if (drop_bounces == 1 && drop_vy > 52.0f) {
                drop_vy = -drop_vy * 0.22f;
                drop_bounces = 2;
                sfx_clack(drop_row, 1);
            } else {
                /* Settle into slot */
                if (drop_bounces == 0) sfx_clack(drop_row, 0);
                B->grid[drop_row][drop_col] = (uint8_t)drop_player;

                if (check_win(B->grid, (uint8_t)drop_player, B->win_cell)) {
                    round_winner = drop_player;
                    wins[drop_player - 1]++;
                    bool i_won = (mp_role < 0) ? (round_winner == 1) : (round_winner == mp_role + 1);
                    if (i_won) sp_sfx_win(); else sp_sfx_bad();

                    /* Burst celebratory sparkles over winning 4-in-a-row discs */
                    for (int r = 0; r < ROWS; r++) {
                        for (int c = 0; c < COLS; c++) {
                            if (!B->win_cell[r][c]) continue;
                            float cx = (float)(BX + c * CELL + CELL / 2);
                            float cy = (float)(BY + r * CELL + CELL / 2);
                            for (int k = 0; k < 7; k++) {
                                float a = sp_rndf() * SP_TAU;
                                float s = 26.0f + sp_rndf() * 58.0f;
                                spawn_spark(cx, cy, cosf(a) * s, sinf(a) * s - 24.0f,
                                            0.45f + sp_rndf() * 0.45f,
                                            (k & 1) ? SP_GOLD : SP_WHITE, 2);
                            }
                        }
                    }

                    if (wins[drop_player - 1] >= WIN_RNDS) {
                        match_winner = drop_player;
                        g_state = ST_OVER;
                        state_t = 2.25f;
                    } else {
                        g_state = ST_WIN_HOLD;
                        state_t = 1.45f;
                    }
                } else if (board_full(B->grid)) {
                    round_winner = 0;
                    sp_sfx_ui();
                    g_state = ST_WIN_HOLD;
                    state_t = 1.25f;
                } else {
                    turn = 1 - turn;
                    ai_picked = false;
                    g_state = ST_AIM;
                }
            }
        }
        return true;
    }

    if (g_state == ST_WIN_HOLD) {
        state_t -= dt;
        if (state_t <= 0.0f) {
            /* Pull bottom release slider to dump discs out before next round */
            sfx_dump();
            dump_slider = 0.0f;
            dump_y = 0.0f;
            dump_vy = 20.0f;
            g_state = ST_DUMP;
            state_t = 0.68f;
        }
        return true;
    }

    if (g_state == ST_DUMP) {
        dump_slider = sp_lerp(dump_slider, 16.0f, sp_clampf(dt * 16.0f, 0.0f, 1.0f));
        dump_vy += 1280.0f * dt;
        dump_y += dump_vy * dt;
        state_t -= dt;
        if (state_t <= 0.0f) {
            round_no++;
            start_round(true);
        }
        return true;
    }

    /* ST_OVER */
    state_t -= dt;
    return state_t > 0.0f;
}

static bool update(const sp_in_t *in, float dt)
{
    sp_in_t dummy;
    memset(&dummy, 0, sizeof dummy);
    return update_mp(in, &dummy, dt);
}

/* ---- drawing: cozy physical tabletop, ridged plastic discs & molded rack ---- */
static inline px_t fast_mix5(px_t dst, px_t src, uint32_t k) /* k = 0..32: dst..src */
{
    uint32_t sd = ((uint32_t)dst | ((uint32_t)dst << 16)) & 0x07E0F81Fu;
    uint32_t ss = ((uint32_t)src | ((uint32_t)src << 16)) & 0x07E0F81Fu;
    uint32_t v  = ((sd * (32u - k) + ss * k) >> 5) & 0x07E0F81Fu;
    return (px_t)(v | (v >> 16));
}

static void draw_backdrop_and_table(const style_t *st, int y_table)
{
    /* Softly lit warm indoor backdrop wall with velvety smooth radial lamp glow */
    px_t wall_ramp[17];
    for (int i = 0; i <= 16; i++)
        wall_ramp[i] = sp_mix(st->wall_glow, st->wall_bot, i * 16);

    int wy_end = y_table - 10;
    for (int y = 0; y < wy_end; y++) {
        int dy = y - 108;
        int dy2 = dy * dy;
        px_t *row = sp_fb + y * SP_W;
        int d_row = (y & 1) ? 900 : 0;
        for (int x = 0; x < SP_W; x++) {
            int dx = x - (SP_W / 2);
            int d2 = dx * dx + dy2 + (((x & 1) ? 450 : 0) ^ d_row);
            int idx = d2 >> 11;
            if (idx > 16) idx = 16;
            row[x] = wall_ramp[idx];
        }
    }

    /* Subtle room wainscoting molding / chair rail right behind tabletop horizon */
    sp_fill(0, y_table - 10, SP_W, 10, st->wainscot);
    sp_fill(0, y_table - 10, SP_W, 2, st->wainscot_hi);
    sp_fill(0, y_table - 8, SP_W, 1, sp_mix(st->wainscot, SP_BLACK, 64));
    for (int x = 18; x < SP_W; x += 52) {
        sp_fill(x, y_table - 7, 1, 7, sp_mix(st->wainscot, SP_BLACK, 45));
        sp_fill(x + 1, y_table - 7, 1, 7, st->wainscot_hi);
    }

    /* Real physical oak / walnut / brushed-slate tabletop surface */
    sp_fill(0, y_table, SP_W, 2, st->table_edge);
    sp_fill(0, y_table + 2, SP_W, 1, sp_mix(st->table_top, st->table_edge, 140));
    sp_vgrad(0, y_table + 3, SP_W, SP_H - (y_table + 3), st->table_top, st->table_bot);

    if (st->table_kind <= 1) {
        /* Warm honey-oak or rich dark walnut woodgrain streaks & subtle plank seam */
        static const int g_off[9] = { 5, 10, 16, 23, 29, 36, 43, 49, 53 };
        for (int i = 0; i < 9; i++) {
            int gy = y_table + g_off[i];
            if (gy >= SP_H) break;
            px_t gc = (i & 1) ? st->table_grain_lo : st->table_grain_hi;
            int mix_k = (i == 3) ? 140 : 88;
            px_t *row = sp_fb + gy * SP_W;
            for (int x = 0; x < SP_W; x++) {
                /* Subtle organic grain variation across horizontal wood fibers */
                int w = (x + i * 37) & 31;
                if (w < 24)
                    row[x] = sp_mix(row[x], gc, mix_k);
            }
        }
        /* Crisp subtle tabletop plank join line */
        int py = y_table + 26;
        if (py + 1 < SP_H) {
            sp_fill(0, py, SP_W, 1, sp_mix(st->table_bot, SP_BLACK, 90));
            sp_fill(0, py + 1, SP_W, 1, sp_mix(st->table_top, st->table_edge, 110));
        }
    } else {
        /* Architectural brushed dark-slate tabletop micro-striations & cool sheen */
        sp_ellipse(SP_W / 2, y_table + 18, 108, 12, sp_mix(st->table_top, st->table_edge, 52));
        for (int gy = y_table + 6; gy < SP_H; gy += 5) {
            px_t gc = (gy & 2) ? st->table_grain_hi : st->table_grain_lo;
            px_t *row = sp_fb + gy * SP_W;
            for (int x = 0; x < SP_W; x++)
                if (((x * 7 + gy * 13) & 15) < 10)
                    row[x] = sp_mix(row[x], gc, 72);
        }
    }
}

static void draw_disc(int cx, int cy, int player, int clip_y_max)
{
    const px_t *lut = B->disc_lut[player == 1 ? 0 : 1];
    int y0 = cy - 10;
    int x0 = cx - 10;

    /* Fast precomputed 21x21 silky-smooth ridged plastic disc (R = 10) */
    for (int ly = 0; ly < DISC_SZ; ly++) {
        int sy = y0 + ly;
        if (sy < 0 || sy >= clip_y_max || sy >= SP_H) continue;
        const uint8_t *arow = B->disc_alpha[ly];
        const uint8_t *srow = B->disc_shade[ly];
        px_t *dst = sp_fb + sy * SP_W;
        for (int lx = 0; lx < DISC_SZ; lx++) {
            uint8_t a = arow[lx];
            if (!a) continue;
            int sx = x0 + lx;
            if (sx < 0 || sx >= SP_W) continue;
            px_t col = lut[srow[lx]];
            dst[sx] = (a == 32) ? col : fast_mix5(dst[sx], col, a);
        }
    }
}

static void draw_faceplate(const style_t *st, int by_off)
{
    int y0 = BY + by_off;
    const px_t *lut = B->frame_lut;
    bool trans = st->translucent;

    /* Row-major silky-smooth 3D-molded faceplate scan with top-to-bottom light gradient */
    for (int r = 0; r < ROWS; r++) {
        int cy0 = y0 + r * CELL;
        for (int ly = 0; ly < CELL; ly++) {
            int sy = cy0 + ly;
            if (sy < 0 || sy >= SP_H) continue;
            /* Gentle vertical overhead studio light falloff across the 6 rows (+16 top -> -16 bottom) */
            int row_bias = 16 - ((r * CELL + ly) * 32) / BH;
            const uint8_t *arow = B->cell_alpha[ly];
            const uint8_t *srow = B->cell_shade[ly];
            px_t *dst = sp_fb + sy * SP_W + BX;
            if (!trans) {
                for (int c = 0; c < COLS; c++, dst += CELL) {
                    for (int lx = 0; lx < CELL; lx++) {
                        uint8_t a = arow[lx];
                        if (!a) continue;
                        int sh = (int)srow[lx] + row_bias;
                        if (sh < 0) sh = 0; else if (sh > 255) sh = 255;
                        px_t col = lut[sh];
                        dst[lx] = (a == 32) ? col : fast_mix5(dst[lx], col, a);
                    }
                }
            } else {
                /* Translucent Smoked-Graphite acrylic: blends visibly over falling/settled discs,
                 * while bright specular bevel lips stay crisper & catch gleaming light! */
                for (int c = 0; c < COLS; c++, dst += CELL) {
                    for (int lx = 0; lx < CELL; lx++) {
                        uint8_t a = arow[lx];
                        if (!a) continue;
                        int sh = (int)srow[lx] + row_bias;
                        if (sh < 0) sh = 0; else if (sh > 255) sh = 255;
                        px_t col = lut[sh];
                        uint32_t k = (sh > 186 || sh < 56) ? 27u : 21u;
                        if (a < 32) k = (k * (uint32_t)a) >> 5;
                        dst[lx] = fast_mix5(dst[lx], col, k);
                    }
                }
            }
        }
    }
}

static void draw_rack_hardware(const style_t *st, int by_off, int slider_shift)
{
    int y0 = BY + by_off;
    int y1 = y0 + BH;

    /* Sculpted beveled top slot bar with glossy highlight & 7 recessed entry throats */
    sp_rrect(BX - 3, y0 - 6, BW + 6, 7, 2, st->frame_face);
    sp_fill(BX - 2, y0 - 6, BW + 4, 1, st->frame_spec);
    sp_fill(BX - 2, y0 - 5, BW + 4, 1, st->frame_hi);
    sp_fill(BX - 2, y0 - 1, BW + 4, 1, st->frame_lo);
    for (int c = 0; c < COLS; c++) {
        int sx = BX + c * CELL + 3;
        sp_fill(sx, y0 - 4, CELL - 6, 3, st->frame_lo);
        sp_fill(sx + 1, y0 - 3, CELL - 8, 2, st->hole_shd);
        sp_fill(sx + 1, y0 - 1, CELL - 8, 1, st->frame_hi);
    }

    /* Sculpted vertical side bevel trims framing the faceplate */
    sp_fill(BX - 3, y0, 1, BH, st->frame_spec);
    sp_fill(BX - 2, y0, 2, BH, st->frame_hi);
    sp_fill(BX + BW, y0, 2, BH, st->frame_lo);
    sp_fill(BX + BW + 2, y0, 1, BH, sp_mix(st->frame_lo, SP_BLACK, 80));

    /* Recessed bottom release track + realistic sliding release bar with ridged thumb-tab */
    sp_fill(BX - 1, y1, BW + 2, 6, sp_mix(st->frame_lo, SP_BLACK, 95));
    int sl_x = BX - 1 + slider_shift;
    int sl_w = BW + 2 - slider_shift;
    if (sl_w > 10) {
        sp_fill(sl_x, y1, sl_w, 6, st->slider_col);
        sp_fill(sl_x, y1, sl_w, 1, st->frame_spec);
        sp_fill(sl_x, y1 + 1, sl_w, 1, st->slider_hi);
        sp_fill(sl_x, y1 + 5, sl_w, 1, st->slider_lo);
        /* Molded raised thumb-tab with 4 crisp tactile grip ridges */
        int tx = sl_x + sl_w - 18;
        if (tx > BX + 8) {
            sp_rrect(tx, y1 - 1, 14, 7, 1, st->slider_hi);
            sp_fill(tx + 1, y1 - 1, 12, 1, st->frame_spec);
            sp_fill(tx + 1, y1 + 5, 12, 1, st->slider_lo);
            for (int r = 0; r < 4; r++) {
                sp_fill(tx + 2 + r * 3, y1 + 1, 1, 4, st->slider_lo);
                sp_fill(tx + 3 + r * 3, y1 + 1, 1, 4, st->frame_spec);
            }
        }
    }

    /* Left & right clamped injection-molded side support legs + grip grooves + flared base feet */
    for (int side = 0; side < 2; side++) {
        int lx = side == 0 ? (BX - 10) : (BX + BW + 2);
        /* Main rounded 3D vertical support pillar */
        sp_rrect(lx, y0 + 5, 8, BH - 1, 3, st->frame_leg);
        sp_fill(lx + 1, y0 + 7, 1, BH - 5, st->frame_spec);
        sp_fill(lx + 2, y0 + 7, 2, BH - 5, st->frame_leg_hi);
        sp_fill(lx + 6, y0 + 7, 2, BH - 5, st->frame_leg_lo);

        /* Horizontal molded grip grooves along middle/lower pillar */
        for (int gy = y0 + 36; gy <= y0 + BH - 26; gy += 6) {
            sp_fill(lx + 1, gy, 6, 1, st->frame_leg_lo);
            sp_fill(lx + 1, gy + 1, 6, 1, st->frame_leg_hi);
        }

        /* Upper & lower molded clamp collars hugging the rack frame */
        for (int ci = 0; ci < 2; ci++) {
            int cy = ci == 0 ? (y0 + 3) : (y1 - 11);
            sp_rrect(lx - 1, cy, 10, 7, 2, st->frame_leg);
            sp_fill(lx, cy, 8, 1, st->frame_spec);
            sp_fill(lx, cy + 1, 8, 1, st->frame_leg_hi);
            sp_fill(lx, cy + 6, 8, 1, st->frame_leg_lo);
        }

        /* Sculpted rounded flared tabletop base foot with dark rubber pad underneath */
        int fx = side == 0 ? (BX - 15) : (BX + BW - 5);
        sp_rrect(fx, y1 + 2, 20, 7, 3, st->frame_leg);
        sp_fill(fx + 2, y1 + 2, 16, 1, st->frame_spec);
        sp_fill(fx + 2, y1 + 3, 16, 1, st->frame_leg_hi);
        sp_fill(fx + 1, y1 + 7, 18, 1, st->frame_leg_lo);
        sp_fill(fx + 2, y1 + 8, 16, 2, sp_mix(st->frame_leg_lo, SP_BLACK, 130));
    }
}

static void draw(void)
{
    if (!B) {
        sp_clear(SP_BLACK);
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }

    const style_t *st = &styles[g_mode];
    int bump = (int)lroundf(rack_bump);

    /* Cozy warm indoor wall + real oak/walnut/slate tabletop */
    draw_backdrop_and_table(st, 224);

    /* Grounded multi-layered contact shadow beneath the rack & flared base feet */
    sp_shadow_ellipse(SP_W / 2, BY + BH + 11, 106, 8, 178);
    sp_shadow_ellipse(SP_W / 2, BY + BH + 10, 96, 5, 148);
    sp_shadow_ellipse(BX - 5, BY + BH + 10, 14, 4, 126);
    sp_shadow_ellipse(BX + BW + 5, BY + BH + 10, 14, 4, 126);

    /* Hovering preview disc above top slots during aiming */
    if (g_state == ST_AIM) {
        int hx = (int)lroundf(cursor_x);
        int bob = (int)lroundf(sp_sin(anim_t * 6.5f) * 2.0f);
        int hy = 55 + bob;
        draw_disc(hx, hy, turn + 1, SP_H);
        /* Crisp downward slot triangle indicator */
        px_t tc = (turn == 0) ? st->p1_hi : st->p2_hi;
        sp_tri(hx - 4, 67, hx + 4, 67, hx, 71, RGB(20, 22, 28));
        sp_tri(hx - 3, 67, hx + 3, 67, hx, 70, tc);
    }

    /* Recessed interior cavity behind empty rack holes (soft curved inner shadow) */
    int y0 = BY + bump;
    sp_fill(BX, y0, BW, BH, st->hole_bg);
    for (int r = 0; r < ROWS; r++) {
        int cy = y0 + r * CELL + CELL / 2;
        for (int c = 0; c < COLS; c++) {
            if (B->grid[r][c] && g_state != ST_DUMP) continue;
            int cx = BX + c * CELL + CELL / 2;
            /* Soft curved top-left interior wall shadow inside each empty hole */
            sp_disc(cx - 1, cy - 1, 10, st->hole_shd);
            sp_disc(cx + 1, cy + 2, 9, st->hole_bg);
        }
    }

    /* Draw ALL settled discs (or cascading dump discs) BEHIND the front faceplate */
    int dump_off = (g_state == ST_DUMP) ? (int)lroundf(dump_y) : 0;
    int clip_bot = BY + BH + 10;
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            uint8_t p = B->grid[r][c];
            if (!p) continue;
            int cx = BX + c * CELL + CELL / 2;
            int cy = y0 + r * CELL + CELL / 2 + dump_off;
            if (cy - 10 < clip_bot)
                draw_disc(cx, cy, p, clip_bot);
        }
    }

    /* Draw currently falling disc BEHIND the front faceplate! */
    if (g_state == ST_DROP) {
        int fx = BX + drop_col * CELL + CELL / 2;
        int fy = (int)lroundf(drop_y) + bump;
        draw_disc(fx, fy, drop_player, BY + BH + 2);
    }

    /* Silky-smooth 3D injection-molded plastic faceplate (masks discs cleanly!) */
    draw_faceplate(st, bump);

    /* Molded top slot rail, clamped side legs with grip grooves, flared feet & release slider */
    draw_rack_hardware(st, bump, g_state == ST_DUMP ? (int)lroundf(dump_slider) : 0);

    /* Winning 4-in-a-row gleam: pulsing gold-white halo + rotating specular rim glints! */
    if (g_state == ST_WIN_HOLD || g_state == ST_OVER) {
        float pulse = 0.55f + 0.45f * sp_sin(anim_t * 14.0f);
        px_t ring_c = sp_mix(SP_GOLD, SP_WHITE, (int)(pulse * 220.0f));
        for (int r = 0; r < ROWS; r++) {
            for (int c = 0; c < COLS; c++) {
                if (!B->win_cell[r][c]) continue;
                int cx = BX + c * CELL + CELL / 2;
                int cy = y0 + r * CELL + CELL / 2;
                sp_circle_add(cx, cy, 11, sp_scale(SP_GOLD, (int)(110.0f + pulse * 100.0f)));
                sp_circle(cx, cy, 10, ring_c);
                /* Twin orbiting golden-white rim glints */
                for (int g = 0; g < 2; g++) {
                    float a = anim_t * 5.2f + (float)(r + c) * 0.7f + (float)g * SP_PI;
                    int gx = cx + (int)lroundf(sp_cos(a) * 9.5f);
                    int gy = cy + (int)lroundf(sp_sin(a) * 9.5f);
                    sp_disc_add(gx, gy, 3, SP_GOLD);
                    sp_line_add(gx - 3, gy, gx + 3, gy, SP_WHITE);
                    sp_line_add(gx, gy - 3, gx, gy + 3, SP_WHITE);
                    sp_px(gx, gy, SP_WHITE);
                }
            }
        }
    }

    /* Celebratory win sparkles */
    for (int i = 0; i < MAX_SPARKS; i++) {
        const spark_t *sp = &B->sparks[i];
        if (sp->life <= 0.0f) continue;
        float k = sp->life / sp->max_life;
        sp_disc_add((int)lroundf(sp->x), (int)lroundf(sp->y), sp->sz,
                    sp_scale(sp->col, (int)(k * 256.0f)));
    }

    /* Top HUD row (opaque SP_UI_ROUND boxes) */
    const char *p1_lbl = (mp_role == 0) ? "YOU" : "P1";
    const char *p2_lbl = (mp_role == 1) ? "YOU" : (mp_role < 0 ? "CPU" : "P2");
    sp_hud_row(p1_lbl, sp_fmt("%d/%d", wins[0], WIN_RNDS),
               "ROUND", sp_fmt("%d", round_no),
               p2_lbl, sp_fmt("%d/%d", wins[1], WIN_RNDS));

    /* Corner-safe bottom status pill (x = 42..197, y = 248..268) */
    bool my_turn = (mp_role < 0) ? (turn == 0) : (turn == mp_role);
    px_t pill_edge = (turn == 0) ? st->p1_main : st->p2_main;
    const char *msg;
    if (g_state == ST_OVER) {
        bool i_won = (mp_role < 0) ? (match_winner == 1) : (match_winner == mp_role + 1);
        msg = i_won ? "MATCH VICTORY!" : (match_winner == 1 ? "P1 WINS MATCH!" : (mp_role < 0 ? "CPU WINS MATCH" : "P2 WINS MATCH!"));
        pill_edge = i_won ? SP_GREEN : SP_RED;
    } else if (g_state == ST_WIN_HOLD) {
        msg = round_winner == 0 ? "DRAW BOARD!" :
              (round_winner == 1 ? "P1 CONNECTS 4!" : (mp_role < 0 ? "CPU CONNECTS 4!" : "P2 CONNECTS 4!"));
        pill_edge = SP_GOLD;
    } else if (g_state == ST_DUMP) {
        msg = "CLEARING RACK...";
        pill_edge = sp_th.accent;
    } else if (my_turn) {
        msg = "YOUR TURN - DROP DISC";
    } else {
        msg = (mp_role < 0) ? "CPU THINKING..." : "RIVAL THINKING...";
    }

    sp_panel(42, 248, 156, 20, pill_edge);
    sp_text_c(SP_F_S, SP_W / 2, 254, msg, my_turn || g_state == ST_WIN_HOLD ? SP_GOLD : sp_th.bright);

    /* Brief intro banner */
    if (g_state == ST_INTRO) {
        sp_banner(SP_W / 2, 134, sp_fmt("ROUND %d", round_no), sp_th.bright);
        const char *who = (mp_role < 0) ? (turn == 0 ? "YOUR TURN FIRST" : "CPU GOES FIRST")
                                        : (turn == mp_role ? "YOU GO FIRST!" : "RIVAL GOES FIRST");
        sp_banner(SP_W / 2, 156, who, SP_GOLD);
    }
}

static int32_t score(void)
{
    return mp_role == 1 ? wins[1] : wins[0];
}

static const char *verdict(void)
{
    if (match_winner == 0) return "DRAW MATCH";
    if (mp_role < 0) return match_winner == 1 ? "4 IN A ROW!" : "OUTPLAYED";
    bool i_won = (match_winner == 1 && mp_role == 0) || (match_winner == 2 && mp_role == 1);
    return i_won ? "YOU WIN!" : (match_winner == 1 ? "P1 WINS!" : "P2 WINS!");
}

/* ---- launcher icon: strictly inside [cx-99..cx+99, cy-49..cy+49] ------------ */
static void draw_mini_disc(int dcx, int dcy, int p, const style_t *st, int y_min, int y_max)
{
    px_t cm = p == 1 ? st->p1_main : st->p2_main;
    px_t ch = p == 1 ? st->p1_hi   : st->p2_hi;
    px_t cs = p == 1 ? st->p1_spec : st->p2_spec;
    px_t cd = p == 1 ? st->p1_dark : st->p2_dark;
    for (int dy = -7; dy <= 7; dy++) {
        int sy = dcy + dy;
        if (sy < y_min || sy > y_max) continue;
        for (int dx = -7; dx <= 7; dx++) {
            int r2 = dx * dx + dy * dy;
            if (r2 > 50) continue;
            px_t col;
            if (r2 > 36)       col = (dx + dy < 0) ? ch : cd;
            else if (r2 > 22)  col = (dx < -1 && dy < -1) ? cs : cm;
            else if (r2 > 14)  col = (dx + dy < 0) ? cd : ch;
            else               col = (dx == -2 && dy == -2) ? ch : sp_mix(cm, cd, 46);
            sp_fb[sy * SP_W + dcx + dx] = col;
        }
    }
}

static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const style_t *st = &styles[m];

    const int x0 = cx - 99, y0 = cy - 49, w = 198, h = 98;
    const int ty = y0 + 73;

    /* Cozy lit wall backdrop with soft warm glow + wainscoting + real wooden/slate tabletop */
    px_t iramp[17];
    for (int i = 0; i <= 16; i++)
        iramp[i] = sp_mix(st->wall_glow, st->wall_bot, i * 16);
    for (int py = y0; py < ty - 6; py++) {
        int dy = py - (y0 + 36);
        int dy2 = dy * dy;
        px_t *row = sp_fb + py * SP_W;
        for (int px = x0; px < x0 + w; px++) {
            int dx = px - cx;
            int idx = (dx * dx + dy2 * 2) >> 10;
            if (idx > 16) idx = 16;
            row[px] = iramp[idx];
        }
    }
    sp_fill(x0, ty - 6, w, 6, st->wainscot);
    sp_fill(x0, ty - 6, w, 1, st->wainscot_hi);
    sp_fill(x0, ty, w, 2, st->table_edge);
    sp_vgrad(x0, ty + 2, w, (y0 + h) - (ty + 2), st->table_top, st->table_bot);
    if (st->table_kind <= 1) {
        sp_fill(x0, ty + 6,  w, 1, sp_mix(st->table_top, st->table_grain_hi, 110));
        sp_fill(x0, ty + 11, w, 1, sp_mix(st->table_top, st->table_grain_lo, 110));
        sp_fill(x0, ty + 17, w, 1, sp_mix(st->table_bot, st->table_grain_hi, 90));
    } else {
        sp_fill(x0, ty + 7,  w, 1, sp_mix(st->table_top, st->table_grain_hi, 90));
        sp_fill(x0, ty + 14, w, 1, sp_mix(st->table_bot, st->table_grain_lo, 90));
    }

    /* Compact 7x4 glossy 3D-molded plastic rack cutaway (18px cells = 126 x 72) */
    const int cs = 18;
    int rx = cx - (7 * cs) / 2;
    int ry = y0 + 11;
    int rw = 7 * cs;
    int rh = 4 * cs;

    /* Grounded cast shadows under rack & base feet */
    sp_shadow_ellipse(cx, ry + rh + 7, 72, 5, 165);
    sp_shadow_ellipse(rx - 4, ry + rh + 6, 9, 3, 135);
    sp_shadow_ellipse(rx + rw + 4, ry + rh + 6, 9, 3, 135);

    /* Clamped side support legs with 3D shading, grip grooves & flared feet */
    for (int side = 0; side < 2; side++) {
        int lx = side == 0 ? (rx - 7) : (rx + rw + 1);
        sp_rrect(lx, ry + 3, 6, rh + 1, 2, st->frame_leg);
        sp_fill(lx + 1, ry + 4, 1, rh - 1, st->frame_spec);
        sp_fill(lx + 4, ry + 4, 2, rh - 1, st->frame_leg_lo);
        for (int gy = ry + 18; gy <= ry + rh - 12; gy += 6)
            sp_fill(lx + 1, gy, 4, 1, st->frame_leg_lo);
        int fx = side == 0 ? (rx - 10) : (rx + rw - 3);
        sp_rrect(fx, ry + rh + 1, 13, 5, 2, st->frame_leg);
        sp_fill(fx + 1, ry + rh + 1, 11, 1, st->frame_spec);
        sp_fill(fx + 1, ry + rh + 5, 11, 1, st->frame_leg_lo);
    }

    /* Static miniature game position: P1 disc drops col 4 to complete diagonal 4! */
    static const uint8_t demo[4][7] = {
        { 0, 1, 0, 0, 0, 0, 0 },
        { 0, 2, 1, 0, 0, 0, 0 },
        { 2, 1, 2, 1, 0, 0, 0 },
        { 1, 2, 1, 2, 0, 2, 0 },
    };

    /* Recessed cavity with soft curved top-left inner shadow */
    sp_fill(rx, ry, rw, rh, st->hole_bg);
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 7; c++) {
            int dcx = rx + c * cs + cs / 2;
            int dcy = ry + r * cs + cs / 2;
            sp_disc(dcx - 1, dcy - 1, 7, st->hole_shd);
            sp_disc(dcx + 1, dcy + 1, 6, st->hole_bg);
        }
    }

    /* Draw settled ridged mini discs */
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 7; c++) {
            uint8_t p = demo[r][c];
            if (!p) continue;
            draw_mini_disc(rx + c * cs + cs / 2, ry + r * cs + cs / 2, p, st, y0 + 2, ry + rh);
        }
    }

    /* Animated P1 disc: smoothly aims into col 4 throat, drops, bounces, then sparkles! */
    float cyc = fmodf(t * 0.65f, 2.0f);
    int fcx = rx + 4 * cs + cs / 2;
    int target_y = ry + 3 * cs + cs / 2;
    int fcy = ry + 2;
    bool landed = false;
    bool show_drop = true;
    if (cyc < 0.22f) {
        /* Slide gently into col 4 mouth right below top slot bar (never clips top card rim) */
        float u = cyc / 0.22f;
        fcx = rx + (int)lroundf(sp_lerp(3.0f, 4.0f, u) * (float)cs) + cs / 2;
        fcy = ry + 1;
    } else if (cyc < 0.78f) {
        float u = (cyc - 0.22f) / 0.56f;
        fcy = (ry + 1) + (int)lroundf(u * u * (float)(target_y - (ry + 1)));
    } else if (cyc < 0.96f) {
        float u = (cyc - 0.78f) / 0.18f;
        fcy = target_y - (int)lroundf(sinf(u * SP_PI) * 5.0f);
    } else {
        fcy = target_y;
        landed = true;
    }
    if (show_drop && fcy >= ry && fcy < ry + rh)
        draw_mini_disc(fcx, fcy, 1, st, ry, ry + rh);

    /* Smooth 3D-molded plastic faceplate overlay with beveled holes & glossy vertical ribs */
    for (int r = 0; r < 4; r++) {
        int cy0 = ry + r * cs;
        for (int ly = 0; ly < cs; ly++) {
            int sy = cy0 + ly;
            float dy = (float)ly - 8.5f;
            px_t *row = sp_fb + sy * SP_W;
            for (int c = 0; c < 7; c++) {
                int cx0 = rx + c * cs;
                for (int lx = 0; lx < cs; lx++) {
                    float dx = (float)lx - 8.5f;
                    float dist = sqrtf(dx * dx + dy * dy);
                    if (dist <= 6.2f) continue;
                    px_t col;
                    if (dist < 8.4f) {
                        float ndotl = (dx + dy) / (dist * 1.4142135f);
                        if (ndotl > 0.35f)      col = sp_mix(st->frame_hi, st->frame_spec, (int)((ndotl - 0.35f) * 320.0f));
                        else if (ndotl > 0.0f)  col = sp_mix(st->frame_face, st->frame_hi, (int)(ndotl * 700.0f));
                        else                    col = sp_mix(st->frame_face, st->frame_lo, (int)((-ndotl) * 240.0f));
                    } else if (lx == 0) {
                        col = st->frame_hi;
                    } else if (lx == cs - 1) {
                        col = st->frame_lo;
                    } else {
                        col = st->frame_face;
                    }
                    uint32_t k = st->translucent ? (dist < 8.4f ? 26u : 20u) : 32u;
                    if (dist < 7.1f) {
                        uint32_t aa = (uint32_t)sp_clampi((int)lroundf((dist - 6.2f) / 0.9f * 32.0f), 4, 32);
                        k = (k * aa) >> 5;
                    }
                    row[cx0 + lx] = (k == 32u) ? col : fast_mix5(row[cx0 + lx], col, k);
                }
            }
        }
    }

    /* Molded top slot bar & bottom release slider bar */
    sp_fill(rx - 2, ry - 4, rw + 4, 4, st->frame_face);
    sp_fill(rx - 2, ry - 4, rw + 4, 1, st->frame_spec);
    sp_fill(rx - 2, ry - 1, rw + 4, 1, st->frame_lo);
    for (int c = 0; c < 7; c++)
        sp_fill(rx + c * cs + 3, ry - 3, cs - 6, 2, st->hole_shd);
    sp_fill(rx - 1, ry + rh, rw + 2, 4, st->slider_col);
    sp_fill(rx - 1, ry + rh, rw + 2, 1, st->frame_spec);
    sp_fill(rx + rw - 12, ry + rh, 10, 4, st->slider_hi);

    /* Gleaming golden rim glints on winning diagonal 4-in-a-row when landed */
    if (landed) {
        float pulse = 0.5f + 0.5f * sp_sin(t * 14.0f);
        px_t rc = sp_mix(SP_GOLD, SP_WHITE, (int)(pulse * 220.0f));
        for (int k = 0; k < 4; k++) {
            int gx = rx + (1 + k) * cs + cs / 2;
            int gy = ry + k * cs + cs / 2;
            sp_circle(gx, gy, 7, rc);
            float a = t * 5.5f + (float)k * 0.9f;
            int sx = gx + (int)lroundf(sp_cos(a) * 6.5f);
            int sy = gy + (int)lroundf(sp_sin(a) * 6.5f);
            sp_disc_add(sx, sy, 2, SP_GOLD);
            sp_px(sx, sy, SP_WHITE);
        }
    }
}

/* ---- boot parade mascot: smiling glossy red & yellow discs rolling right ---- */
static void mascot(int x, int y, float t)
{
    /* Fixed RGB colors only (never sp_th) */
    int bob = (int)(fabsf(sp_sin(t * 9.5f)) * 2.5f);
    int cy = y - 10 - bob;

    /* Trailing Sunshine-Yellow glossy ridged disc */
    int bx = x - 7, by = y - 9 - (int)(fabsf(sp_sin(t * 9.5f - 0.8f)) * 2.0f);
    sp_disc(bx, by, 8, RGB(124, 86, 8));
    sp_disc(bx, by, 7, RGB(248, 202, 26));
    sp_circle(bx, by, 5, RGB(188, 136, 12));
    sp_circle(bx, by, 3, RGB(255, 236, 124));
    sp_px(bx - 3, by - 3, RGB(255, 248, 186));
    sp_px(bx - 2, by - 4, SP_WHITE);

    /* Front Cherry-Red glossy smiling plastic disc */
    sp_disc(x + 3, cy, 9, RGB(102, 10, 18));
    sp_disc(x + 3, cy, 8, RGB(224, 34, 48));
    sp_circle(x + 3, cy, 6, RGB(156, 18, 30));
    sp_disc(x + 3, cy, 5, RGB(194, 26, 40));
    /* Specular shine */
    sp_px(x - 1, cy - 5, RGB(255, 196, 202));
    sp_px(x, cy - 6, SP_WHITE);
    /* Cute expressive eyes & grin facing right */
    sp_fill(x + 2, cy - 2, 2, 2, RGB(24, 18, 22));
    sp_fill(x + 6, cy - 2, 2, 2, RGB(24, 18, 22));
    sp_px(x + 2, cy - 2, SP_WHITE);
    sp_px(x + 6, cy - 2, SP_WHITE);
    sp_line(x + 2, cy + 2, x + 6, cy + 2, RGB(255, 236, 212));
    sp_px(x + 7, cy + 1, RGB(255, 236, 212));
}

/* ---- original 16-bar bouncy plastic tabletop groove (64.00 quarter notes) --- */
static const sp_song_t song = {
    .bpm = 132, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 9 },
    .ch = {
        "l8 o5 c4 e g >c4< a g | e4 g e d4 r4 | f4 a g f4 e d | e4 g e c4 r4 |"
        " c4 e g >c4< b a | g4 a g e4 d c | d4 f e d4 <b >d | c4 e g c4 r4 |"
        " a4 >c< a f4 a >c | <g4 >c< g e4 r4 | f4 a g f4 d f | e4 g >c< g4 r4 |"
        " a4 >c< a f4 g a | g4 e c d4 e f | e4 g e d4 <b >d | c4 <g g> c4 r4",
        "l8 o3 c r g r c r g r | c r g r g r d r | f r c r g r d r | c r g r c4 r4 |"
        " c r g r a r e r | e r b r c r g r | d r a r g r d r | c r g r c4 r4 |"
        " f r c r f r c r | c r g r c r g r | d r a r g r d r | c r g r c4 r4 |"
        " f r c r f r c r | c r g r f r c r | g r d r g r d r | c r g r c4 r4",
    },
};

const sp_game_t game_quaddrop = {
    .name = "QUAD DROP", .sub = "PLASTIC 4-IN-A-ROW DUEL",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "L/R: CHOOSE COLUMN", "B: DROP PLASTIC DISC", "FIRST TO 2 ROUNDS WINS!" },
    .unit = " WINS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "CLASSIC", "RETRO", "SMOKE" },
    .start_mp = start_mp, .update_mp = update_mp,
};
