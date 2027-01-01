/* gridpen.c -- GRID PEN: DOTS & BOXES PAPER DUEL.
 *
 * Authentic 2-player USB-C Link Dots & Boxes (Kaesekaestchen) on three
 * grounded stationery surfaces: KARO (school grid notebook), MILLI (green
 * engineering millimeter paper), and CHALK (classroom slate chalkboard).
 * 5x5 boxes (6x6 dots, 25 boxes total — never ties!), effortless unified
 * 2D lattice edge cursor, diagonal pen-hatch box fills, bonus-turn chains,
 * and a smart tactical CPU fallback for solo play.
 */
#include "../sp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- board geometry --------------------------------------------------------- */
#define NBOX   5                        /* 5x5 boxes = 25 boxes (odd: zero ties) */
#define NDOT   6                        /* 6x6 dots */
#define CELL   34                       /* 5 * 34 = 170 px */
#define HALF   17
#define OX     35                       /* x = 35 .. 205 */
#define OY     62                       /* y = 62 .. 232 */
#define MAXSP  56

typedef struct {
    float x, y, vx, vy, life;
    px_t col;
    uint8_t sz;
} spark_t;

typedef struct {
    uint8_t h_edge[NDOT][NBOX];         /* horizontal edges [row 0..5][col 0..4]: 0/1/2 */
    uint8_t v_edge[NBOX][NDOT];         /* vertical edges   [row 0..4][col 0..5]: 0/1/2 */
    uint8_t box[NBOX][NBOX];            /* box owner [row 0..4][col 0..4]: 0/1/2 */
    float   box_pop[NBOX][NBOX];        /* celebratory pop anim 1 -> 0 */
    int     cur_lx[2], cur_ly[2];       /* unified lattice cursor 0..10, (lx+ly)%2 == 1 */
    int     last_lx, last_ly;           /* most recently drawn edge */
    float   last_t;                     /* pulse timer for last drawn edge */
    int     turn;                       /* 0 = P1, 1 = P2 */
    int     score_p[2];                 /* boxes owned by P1, P2 */
    int     boxes_left;                 /* remaining unclaimed boxes (starts 25) */
    int     chain;                      /* consecutive boxes scored in current turn */
    bool    bonus_flag;                 /* just earned a bonus turn */
    float   ai_delay;
    bool    ended;
    float   end_t;
    spark_t sparks[MAXSP];
} gridpen_t;

static gridpen_t *S;
static int cur_mode;
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host/P1, 1 Join/P2 */
static float gtime, intro_t;
static uint32_t rng_st;

static uint32_t g_rand(void)
{
    rng_st = rng_st * 1664525u + 1013904223u;
    return rng_st;
}

/* ---- stationery themes ------------------------------------------------------ */
typedef struct {
    px_t paper;
    px_t subgrid;
    px_t majgrid;
    px_t margin_line;
    px_t dot;
    px_t dot_hi;
    px_t pcol[2];
    px_t phi[2];
    px_t wash[2];
    bool dark_surface;
} paper_look_t;

static const paper_look_t looks[3] = {
    { /* 0: KARO — School Grid Notebook Sheet */
        .paper        = RGB(246, 244, 236),
        .subgrid      = RGB(204, 224, 242),
        .majgrid      = RGB(178, 206, 232),
        .margin_line  = RGB(228, 126, 126),
        .dot          = RGB(46, 54, 70),
        .dot_hi       = RGB(114, 126, 146),
        .pcol         = { RGB(28, 86, 212),  RGB(206, 38, 56) },
        .phi          = { RGB(108, 162, 248), RGB(246, 126, 138) },
        .wash         = { RGB(214, 228, 248), RGB(248, 218, 222) },
        .dark_surface = false,
    },
    { /* 1: MILLI — Green Engineering Millimeter Paper */
        .paper        = RGB(228, 242, 226),
        .subgrid      = RGB(194, 222, 192),
        .majgrid      = RGB(144, 192, 146),
        .margin_line  = RGB(54, 118, 72),
        .dot          = RGB(32, 68, 44),
        .dot_hi       = RGB(86, 138, 98),
        .pcol         = { RGB(44, 62, 182),  RGB(214, 92, 22) },
        .phi          = { RGB(122, 142, 238), RGB(248, 166, 92) },
        .wash         = { RGB(202, 216, 238), RGB(244, 222, 196) },
        .dark_surface = false,
    },
    { /* 2: CHALK — Classroom Dark Slate Chalkboard */
        .paper        = RGB(28, 38, 36),
        .subgrid      = RGB(37, 50, 47),
        .majgrid      = RGB(46, 62, 58),
        .margin_line  = RGB(128, 88, 52),
        .dot          = RGB(214, 224, 218),
        .dot_hi       = RGB(246, 250, 248),
        .pcol         = { RGB(106, 232, 242), RGB(248, 222, 92) },
        .phi          = { RGB(206, 250, 254), RGB(255, 246, 186) },
        .wash         = { RGB(40, 74, 78),    RGB(76, 70, 38) },
        .dark_surface = true,
    },
};

/* ---- lattice edge helpers --------------------------------------------------- */
static inline bool is_h_edge(int lx, int ly) { return (lx & 1) == 1 && (ly & 1) == 0; }
static inline bool is_v_edge(int lx, int ly) { return (lx & 1) == 0 && (ly & 1) == 1; }

static uint8_t get_edge(int lx, int ly)
{
    if (is_h_edge(lx, ly)) return S->h_edge[ly / 2][lx / 2];
    if (is_v_edge(lx, ly)) return S->v_edge[ly / 2][lx / 2];
    return 1;
}

static void set_edge(int lx, int ly, uint8_t owner)
{
    if (is_h_edge(lx, ly)) S->h_edge[ly / 2][lx / 2] = owner;
    else if (is_v_edge(lx, ly)) S->v_edge[ly / 2][lx / 2] = owner;
}

static int box_sides_arr(const uint8_t h[NDOT][NBOX], const uint8_t v[NBOX][NDOT], int r, int c)
{
    return (h[r][c] ? 1 : 0) + (h[r + 1][c] ? 1 : 0) + (v[r][c] ? 1 : 0) + (v[r][c + 1] ? 1 : 0);
}

static void spawn_ink(int x, int y, px_t col, int count)
{
    for (int i = 0; i < MAXSP && count > 0; i++) {
        if (S->sparks[i].life > 0) continue;
        float a = (float)(g_rand() & 255u) * (SP_TAU / 256.0f);
        float spd = 24.0f + (float)(g_rand() % 64u);
        S->sparks[i] = (spark_t){
            (float)x, (float)y, sp_cos(a) * spd, sp_sin(a) * spd,
            0.20f + (float)(g_rand() % 22u) * 0.01f, col,
            (uint8_t)(1 + (g_rand() & 1u)),
        };
        count--;
    }
}

static bool place_edge(int lx, int ly, int who)
{
    if (get_edge(lx, ly) != 0) return false;
    uint8_t ow = (uint8_t)(who + 1);
    set_edge(lx, ly, ow);
    S->last_lx = lx;
    S->last_ly = ly;
    S->last_t = 1.25f;

    /* Check up to 2 adjacent boxes for completion */
    int closed = 0;
    if (is_h_edge(lx, ly)) {
        int c = lx / 2, r = ly / 2;
        if (r > 0 && S->box[r - 1][c] == 0 && box_sides_arr(S->h_edge, S->v_edge, r - 1, c) == 4) {
            S->box[r - 1][c] = ow;
            S->box_pop[r - 1][c] = 1.0f;
            closed++;
            spawn_ink(OX + c * CELL + HALF, OY + (r - 1) * CELL + HALF, looks[cur_mode].pcol[who], 14);
        }
        if (r < NBOX && S->box[r][c] == 0 && box_sides_arr(S->h_edge, S->v_edge, r, c) == 4) {
            S->box[r][c] = ow;
            S->box_pop[r][c] = 1.0f;
            closed++;
            spawn_ink(OX + c * CELL + HALF, OY + r * CELL + HALF, looks[cur_mode].pcol[who], 14);
        }
    } else {
        int c = lx / 2, r = ly / 2;
        if (c > 0 && S->box[r][c - 1] == 0 && box_sides_arr(S->h_edge, S->v_edge, r, c - 1) == 4) {
            S->box[r][c - 1] = ow;
            S->box_pop[r][c - 1] = 1.0f;
            closed++;
            spawn_ink(OX + (c - 1) * CELL + HALF, OY + r * CELL + HALF, looks[cur_mode].pcol[who], 14);
        }
        if (c < NBOX && S->box[r][c] == 0 && box_sides_arr(S->h_edge, S->v_edge, r, c) == 4) {
            S->box[r][c] = ow;
            S->box_pop[r][c] = 1.0f;
            closed++;
            spawn_ink(OX + c * CELL + HALF, OY + r * CELL + HALF, looks[cur_mode].pcol[who], 14);
        }
    }

    int ex = OX + lx * HALF;
    int ey = OY + ly * HALF;
    spawn_ink(ex, ey, looks[cur_mode].phi[who], 6);

    if (closed > 0) {
        S->score_p[who] += closed;
        S->boxes_left -= closed;
        S->chain += closed;
        S->bonus_flag = true;

        /* Rising pitch chime as you chain boxes! */
        static const uint16_t scale[8] = { 523, 587, 659, 784, 880, 1047, 1175, 1319 };
        int idx = sp_clampi(S->chain - 1, 0, 7);
        sp_snd_flush();
        sp_voice(SP_WV_PULSE);
        sp_tone(scale[idx], 45);
        sp_tone(scale[idx] * 5u / 4u, 65);

        if (S->boxes_left <= 0) {
            S->ended = true;
            S->end_t = 3.0f;
            bool p1_won = S->score_p[0] > S->score_p[1];
            bool i_won = (mp_role < 0) ? p1_won : ((mp_role == 0) ? p1_won : !p1_won);
            sp_snd_flush();
            if (i_won) {
                sp_tone(523, 60); sp_tone(659, 60); sp_tone(784, 60); sp_tone(1047, 150);
            } else {
                sp_sweep(440, 220, 180);
            }
        }
    } else {
        S->chain = 0;
        S->bonus_flag = false;
        S->turn = 1 - S->turn;
        /* Crisp pen/chalk stroke sound */
        sp_snd_flush();
        sp_voice(cur_mode == 2 ? SP_WV_TRI : SP_WV_SQUARE);
        sp_noise(10);
        sp_sweep(cur_mode == 2 ? 420 : 680, cur_mode == 2 ? 560 : 940, 24);
    }

    S->ai_delay = closed > 0 ? 0.34f : 0.44f;
    return true;
}

/* ---- smart Dots & Boxes CPU (P2 in solo mode) ------------------------------- */
static int sim_chain_loss(int lx, int ly)
{
    uint8_t h[NDOT][NBOX];
    uint8_t v[NBOX][NDOT];
    memcpy(h, S->h_edge, sizeof h);
    memcpy(v, S->v_edge, sizeof v);

    if (is_h_edge(lx, ly)) h[ly / 2][lx / 2] = 2;
    else                   v[ly / 2][lx / 2] = 2;

    int lost = 0;
    bool progress = true;
    while (progress) {
        progress = false;
        for (int r = 0; r < NBOX; r++) {
            for (int c = 0; c < NBOX; c++) {
                if (box_sides_arr(h, v, r, c) == 3) {
                    if (!h[r][c])          h[r][c] = 1;
                    else if (!h[r + 1][c]) h[r + 1][c] = 1;
                    else if (!v[r][c])     v[r][c] = 1;
                    else                   v[r][c + 1] = 1;
                    lost++;
                    progress = true;
                }
            }
        }
    }
    return lost;
}

static void cpu_take_turn(void)
{
    int best_lx = -1, best_ly = -1;
    int best_score = -99999;

    for (int ly = 0; ly <= NBOX * 2; ly++) {
        for (int lx = 0; lx <= NBOX * 2; lx++) {
            if (((lx + ly) & 1) == 0) continue;
            if (get_edge(lx, ly) != 0) continue;

            int completes = 0, makes_three = 0;
            if (is_h_edge(lx, ly)) {
                int c = lx / 2, r = ly / 2;
                if (r > 0) {
                    int s = box_sides_arr(S->h_edge, S->v_edge, r - 1, c);
                    if (s == 3) completes++;
                    else if (s == 2) makes_three++;
                }
                if (r < NBOX) {
                    int s = box_sides_arr(S->h_edge, S->v_edge, r, c);
                    if (s == 3) completes++;
                    else if (s == 2) makes_three++;
                }
            } else {
                int c = lx / 2, r = ly / 2;
                if (c > 0) {
                    int s = box_sides_arr(S->h_edge, S->v_edge, r, c - 1);
                    if (s == 3) completes++;
                    else if (s == 2) makes_three++;
                }
                if (c < NBOX) {
                    int s = box_sides_arr(S->h_edge, S->v_edge, r, c);
                    if (s == 3) completes++;
                    else if (s == 2) makes_three++;
                }
            }

            int sc;
            if (completes > 0) {
                sc = 10000 + completes * 500;
            } else if (makes_three == 0) {
                /* Safe edge! Slight preference for interior structure + deterministic variety */
                int dist = abs(lx - 5) + abs(ly - 5);
                sc = 2000 - dist * 8 + (int)(g_rand() % 19u);
            } else {
                /* Must sacrifice: pick the edge that minimizes opponent's chain! */
                int loss = sim_chain_loss(lx, ly);
                sc = -loss * 100 + (int)(g_rand() % 7u);
            }

            if (sc > best_score) {
                best_score = sc;
                best_lx = lx;
                best_ly = ly;
            }
        }
    }

    if (best_lx >= 0) {
        S->cur_lx[1] = best_lx;
        S->cur_ly[1] = best_ly;
        place_edge(best_lx, best_ly, 1);
    }
}

/* ---- unified 2D lattice cursor navigation ----------------------------------- */
static void pivot_edge(int side)
{
    int lx = S->cur_lx[side], ly = S->cur_ly[side];
    static const int8_t off[4][2] = { {1, 1}, {-1, 1}, {-1, -1}, {1, -1} };
    int best_x = lx, best_y = ly;
    bool found_empty = false;
    for (int i = 0; i < 4; i++) {
        int nx = lx + off[i][0], ny = ly + off[i][1];
        if (nx < 0 || nx > 10 || ny < 0 || ny > 10) continue;
        if (get_edge(nx, ny) == 0) {
            best_x = nx; best_y = ny; found_empty = true;
            break;
        }
        if (!found_empty && best_x == lx && best_y == ly) {
            best_x = nx; best_y = ny;
        }
    }
    S->cur_lx[side] = best_x;
    S->cur_ly[side] = best_y;
}

static void jump_nearest_empty(int side)
{
    int lx = S->cur_lx[side], ly = S->cur_ly[side];
    int best_d = 999, bx = lx, by = ly;
    for (int y = 0; y <= 10; y++) {
        for (int x = 0; x <= 10; x++) {
            if (((x + y) & 1) == 0 || get_edge(x, y) != 0) continue;
            int d = abs(x - lx) + abs(y - ly);
            if (d > 0 && d < best_d) { best_d = d; bx = x; by = y; }
        }
    }
    S->cur_lx[side] = bx;
    S->cur_ly[side] = by;
}

static void handle_input(const sp_in_t *in, int side)
{
    int lx = S->cur_lx[side], ly = S->cur_ly[side];
    int nx = lx, ny = ly;
    bool moved = false;

    if (in->repeat & SP_LEFT) {
        if (lx > 0) { nx = lx - 1; ny = (ly == 10) ? 9 : (ly ^ 1); moved = true; }
    } else if (in->repeat & SP_RIGHT) {
        if (lx < 10) { nx = lx + 1; ny = (ly == 10) ? 9 : (ly ^ 1); moved = true; }
    } else if (in->repeat & SP_UP) {
        if (ly > 0) { ny = ly - 1; nx = (lx == 10) ? 9 : (lx ^ 1); moved = true; }
    } else if (in->repeat & SP_DOWN) {
        if (ly < 10) { ny = ly + 1; nx = (lx == 10) ? 9 : (lx ^ 1); moved = true; }
    }

    if (moved) {
        S->cur_lx[side] = nx;
        S->cur_ly[side] = ny;
        if (mp_role < 0 || mp_role == side) {
            sp_voice(SP_WV_TRI);
            sp_tone(840, 10);
        }
    }

    if (in->pressed & SP_A) {
        pivot_edge(side);
        if (mp_role < 0 || mp_role == side) {
            sp_voice(SP_WV_TRI);
            sp_tone(640, 14);
        }
    }

    if (in->pressed & SP_C) {
        jump_nearest_empty(side);
        if (mp_role < 0 || mp_role == side) sp_sfx_ui();
    }

    if (in->pressed & SP_B) {
        if (place_edge(S->cur_lx[side], S->cur_ly[side], side)) {
            if (!S->ended)
                jump_nearest_empty(side);
        } else {
            if (mp_role < 0 || mp_role == side) sp_sfx_bad();
        }
    }
}

/* ---- lifecycle -------------------------------------------------------------- */
static void start_mp(int mode, int role, uint32_t seed)
{
    cur_mode = sp_clampi(mode, 0, 2);
    mp_role = role;
    rng_st = seed ? seed : 0x621D9E4u;
    gtime = 0;
    intro_t = 1.5f;

    S = (gridpen_t *)sp_alloc(sizeof *S);
    if (!S) return;
    S->cur_lx[0] = 5; S->cur_ly[0] = 4;     /* center horizontal edge */
    S->cur_lx[1] = 5; S->cur_ly[1] = 6;
    S->last_lx = S->last_ly = -1;
    S->boxes_left = NBOX * NBOX;
    S->ai_delay = 0.45f;
}

static void start(int mode) { start_mp(mode, -1, 0x9E710Du + (uint32_t)mode * 97u); }

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!S) return false;
    gtime += dt;
    if (intro_t > 0) intro_t -= dt;
    if (S->last_t > 0) S->last_t = S->last_t > dt ? S->last_t - dt : 0;

    for (int r = 0; r < NBOX; r++)
        for (int c = 0; c < NBOX; c++)
            if (S->box_pop[r][c] > 0)
                S->box_pop[r][c] = S->box_pop[r][c] > dt * 3.5f ? S->box_pop[r][c] - dt * 3.5f : 0;

    for (int i = 0; i < MAXSP; i++) {
        spark_t *sp = &S->sparks[i];
        if (sp->life <= 0) continue;
        sp->x += sp->vx * dt;
        sp->y += sp->vy * dt;
        sp->vx *= 0.89f;
        sp->vy *= 0.89f;
        sp->life -= dt;
    }

    if (S->ended) {
        S->end_t -= dt;
        if (S->end_t <= 0) return false;
        return true;
    }

    if (S->turn == 0) {
        handle_input(p1, 0);
    } else if (mp_role >= 0) {
        handle_input(p2, 1);
    } else {
        S->ai_delay -= dt;
        if (S->ai_delay <= 0)
            cpu_take_turn();
    }

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    static const sp_in_t empty;
    return update_mp(in, &empty, dt);
}

/* ---- stationery & ink rendering --------------------------------------------- */
/* Realistic metallic double-wire spiral notebook binding ring */
static void draw_spiral_ring(int x0, int hx, int cy)
{
    /* Punched hole in the notebook sheet */
    sp_disc(hx, cy, 3, RGB(184, 182, 174));
    sp_disc(hx, cy, 2, RGB(58, 38, 22));
    /* Twin metallic steel wire loops arching from left edge into the hole */
    for (int k = 0; k < 2; k++) {
        int y = cy - 2 + k * 3;
        /* cast shadow on paper */
        sp_fill(x0 + 1, y + 2, hx - x0, 1, RGB(164, 162, 154));
        /* dark steel bottom + silver midtone + gleaming chrome top */
        sp_fill(x0, y + 1, hx - x0 + 1, 1, RGB(64, 72, 86));
        sp_fill(x0, y,     hx - x0 + 1, 1, RGB(162, 172, 188));
        sp_fill(x0 + 2, y - 1, hx - x0 - 3, 1, SP_WHITE);
        sp_px(x0 + 1, y, RGB(214, 222, 234));
    }
}

/* Miniature felt-and-wood chalkboard eraser resting on the wooden chalk tray */
static void draw_chalk_eraser(int ex, int ey)
{
    /* Dark charcoal felt pad + chalk dust streak along bottom */
    sp_fill(ex, ey + 3, 28, 3, RGB(44, 48, 52));
    sp_fill(ex + 1, ey + 5, 26, 1, RGB(144, 162, 160));
    /* Curved beveled wooden handle block on top */
    sp_fill(ex + 1, ey, 26, 3, RGB(154, 102, 56));
    sp_fill(ex + 2, ey, 24, 1, RGB(204, 148, 92));
    sp_fill(ex + 1, ey + 2, 26, 1, RGB(98, 62, 32));
    /* Finger grip groove along handle */
    sp_fill(ex + 5, ey + 1, 18, 1, RGB(118, 76, 40));
}

/* Sleek angled ballpoint pen (KARO/MILLI) or chunky chalk stick (CHALK) poised at (tx, ty) */
static void draw_pen_nib(int tx, int ty, px_t col, px_t hi, int mode)
{
    if (mode == 2) {
        /* Angled chunky chalk stick with powdery bright tip & paper wrapper cuff */
        sp_line(tx + 1, ty + 2, tx + 11, ty - 8, RGB(16, 22, 20)); /* subtle shadow */
        sp_line(tx,     ty,     tx + 10, ty - 10, hi);
        sp_line(tx + 1, ty,     tx + 11, ty - 10, col);
        sp_line(tx,     ty + 1, tx + 10, ty - 9,  col);
        sp_line(tx + 1, ty + 1, tx + 11, ty - 9,  sp_scale(col, 165));
        /* Paper wrapper cuff near back end */
        sp_line(tx + 7, ty - 7, tx + 10, ty - 10, RGB(224, 218, 198));
        sp_line(tx + 8, ty - 7, tx + 11, ty - 10, RGB(174, 166, 148));
        /* Powdery chalk tip */
        sp_px(tx, ty, SP_WHITE);
        sp_px(tx - 1, ty + 1, hi);
    } else {
        /* Soft paper shadow under nib */
        sp_line(tx + 1, ty + 2, tx + 12, ty - 9, RGB(182, 188, 196));
        /* Dark ink ballpoint + tapered metallic silver cone */
        sp_px(tx, ty, col);
        sp_line(tx + 1, ty - 1, tx + 4, ty - 4, RGB(162, 172, 186));
        sp_line(tx + 1, ty,     tx + 4, ty - 3, RGB(114, 124, 138));
        sp_px(tx + 2, ty - 2, SP_WHITE);
        /* 3px glossy colored ballpoint barrel with specular highlight & chrome clip */
        px_t shade = sp_scale(col, 160);
        sp_line(tx + 4, ty - 5, tx + 13, ty - 14, hi);
        sp_line(tx + 4, ty - 4, tx + 13, ty - 13, col);
        sp_line(tx + 5, ty - 4, tx + 14, ty - 13, col);
        sp_line(tx + 5, ty - 3, tx + 14, ty - 12, shade);
        /* Metallic pocket clip */
        sp_line(tx + 8, ty - 10, tx + 13, ty - 15, RGB(214, 222, 234));
    }
}

static void draw_stationery_bg(const paper_look_t *lk, int mode)
{
    if (mode == 0) {
        /* KARO: Warm oak desk peeking on left & bottom + paper shadow + spiral binding */
        sp_vgrad(0, 0, SP_W, SP_H, RGB(122, 78, 44), RGB(92, 56, 30));
        /* Oak woodgrain streaks on exposed desk border */
        for (int x = 2; x < 12; x += 3)
            sp_fill(x, 0, 1, SP_H, RGB(104, 64, 34));
        for (int y = 246; y < SP_H; y += 5)
            sp_fill(0, y, SP_W, 1, RGB(78, 46, 24));
        sp_fill(0, 244, SP_W, 2, RGB(144, 96, 58));

        /* Subtle paper drop shadow cast onto the oak desk */
        sp_fill(10, 0, 3, 245, RGB(64, 38, 20));
        sp_fill(10, 242, SP_W - 10, 4, RGB(64, 38, 20));

        /* Cream-white school notebook sheet */
        sp_fill(12, 0, SP_W - 12, 242, lk->paper);
        sp_fill(12, 241, SP_W - 12, 1, RGB(214, 210, 200));

        /* School notebook 17px sub-grid */
        for (int x = OX % HALF; x < SP_W; x += HALF) {
            if (x >= 13)
                sp_fill(x, 0, 1, 241, ((x - OX) % CELL == 0) ? lk->majgrid : lk->subgrid);
        }
        for (int y = OY % HALF; y < 241; y += HALF)
            sp_fill(13, y, SP_W - 13, 1, ((y - OY) % CELL == 0) ? lk->majgrid : lk->subgrid);

        /* Crisp vertical red notebook margin line */
        sp_fill(25, 42, 1, 198, lk->margin_line);
        sp_fill(26, 42, 1, 198, sp_mix(lk->paper, lk->margin_line, 95));

        /* Realistic metallic double-wire spiral notebook binding rings along left margin */
        for (int sy = 52; sy <= 223; sy += 19)
            draw_spiral_ring(4, 17, sy);
    } else if (mode == 1) {
        /* MILLI: Dark drafting-board border + green millimeter engineering sheet */
        sp_vgrad(0, 0, SP_W, SP_H, RGB(34, 42, 46), RGB(22, 28, 32));
        /* Subtle dark drafting-table bezel lines */
        sp_frame(4, 42, SP_W - 8, 204, RGB(48, 58, 64));
        /* Paper drop shadow on drafting board */
        sp_fill(14, 44, 216, 201, RGB(14, 18, 20));
        /* Green engineering millimeter paper sheet */
        sp_fill(12, 42, 216, 201, lk->paper);
        sp_frame(12, 42, 216, 201, RGB(164, 196, 166));

        /* Hairline sub-millimeter & 17px/34px major engineering grid */
        for (int x = 22; x <= 218; x += 8)
            sp_fill(x, 47, 1, 193, sp_mix(lk->paper, lk->subgrid, 145));
        for (int y = 47; y <= 240; y += 8)
            sp_fill(22, y, 196, 1, sp_mix(lk->paper, lk->subgrid, 145));
        for (int x = OX; x <= OX + NBOX * CELL; x += HALF)
            sp_fill(x, 47, 1, 193, ((x - OX) % CELL == 0) ? lk->majgrid : lk->subgrid);
        for (int y = OY; y <= OY + NBOX * CELL; y += HALF)
            sp_fill(22, y, 196, 1, ((y - OY) % CELL == 0) ? lk->majgrid : lk->subgrid);

        /* Double-rule green drafting border frame */
        sp_frame(20, 46, 200, 195, lk->margin_line);
        sp_frame(22, 48, 196, 191, sp_mix(lk->paper, lk->margin_line, 130));

        /* Crisp millimeter coordinate ticks along all 4 sides of engineering border */
        for (int x = 26; x <= 214; x += 6) {
            bool maj = ((x - OX) % CELL == 0) && x >= OX && x <= OX + NBOX * CELL;
            int tl = maj ? 5 : 2;
            sp_fill(x, 46, 1, tl, lk->margin_line);
            sp_fill(x, 241 - tl, 1, tl, lk->margin_line);
        }
        for (int y = 52; y <= 236; y += 6) {
            bool maj = ((y - OY) % CELL == 0) && y >= OY && y <= OY + NBOX * CELL;
            int tl = maj ? 5 : 2;
            sp_fill(20, y, tl, 1, lk->margin_line);
            sp_fill(220 - tl, y, tl, 1, lk->margin_line);
        }

        /* Tiny corner engineering title-block stamp (bottom-right of sheet, clear of dots!) */
        int tx = 166, ty = 232, tw = 52, th = 9;
        sp_fill(tx, ty, tw, th, sp_mix(lk->paper, lk->subgrid, 110));
        sp_frame(tx, ty, tw, th, lk->margin_line);
        sp_fill(tx + 24, ty, 1, th, lk->margin_line);
        sp_fill(tx + 40, ty, 1, th, lk->margin_line);
        /* Tiny micro-etched drafting marks inside stamp cells */
        sp_fill(tx + 3, ty + 3, 18, 1, lk->margin_line);
        sp_fill(tx + 3, ty + 5, 13, 1, sp_mix(lk->paper, lk->margin_line, 160));
        sp_fill(tx + 27, ty + 4, 10, 1, lk->margin_line);
        sp_fill(tx + 43, ty + 3, 6, 3, lk->margin_line);
        sp_fill(tx + 44, ty + 4, 4, 1, lk->paper);
    } else {
        /* CHALK: Classroom dark slate chalkboard with misty smudges & loaded wooden ledge */
        sp_clear(lk->paper);

        /* Subtle dark wooden classroom chalkboard frame rails along outer edges */
        sp_fill(0, 42, 6, 200, RGB(84, 54, 30));
        sp_fill(5, 42, 1, 200, RGB(122, 82, 48));
        sp_fill(SP_W - 6, 42, 6, 200, RGB(84, 54, 30));
        sp_fill(SP_W - 6, 42, 1, 200, RGB(52, 32, 18));

        /* Soft misty erased-chalk smudges & fine slate dust */
        for (int i = 0; i < 18; i++) {
            uint32_t h = sp_hash((uint32_t)(i * 73 + 19));
            int sx = 20 + (int)(h % 162u);
            int sy = 48 + (int)((h >> 8) % 182u);
            int sw = 20 + (int)((h >> 16) % 34u);
            int sh = 5 + (int)((h >> 22) & 7u);
            sp_ellipse_add(sx + sw / 2, sy + sh / 2, sw / 2, sh / 2, RGB(7, 10, 10));
            sp_fill_add(sx + 4, sy + sh / 2, sw - 8, 1, RGB(6, 9, 9));
        }
        for (int i = 0; i < 32; i++) {
            uint32_t h = sp_hash((uint32_t)(i * 131 + 7));
            int dx = 18 + (int)(h % 204u);
            int dy = 46 + (int)((h >> 9) % 192u);
            sp_px_add(dx, dy, RGB(18, 24, 22));
        }

        /* Subtle faint dotted guide lines between grid dots */
        for (int r = 0; r < NDOT; r++) {
            int y = OY + r * CELL;
            for (int x = OX; x <= OX + NBOX * CELL; x += 6)
                sp_px(x, y, lk->majgrid);
        }
        for (int c = 0; c < NDOT; c++) {
            int x = OX + c * CELL;
            for (int y = OY; y <= OY + NBOX * CELL; y += 6)
                sp_px(x, y, lk->majgrid);
        }

        /* Beveled oak woodgrain chalk ledge at bottom (x=42..198, y=269..278 — clear of corners) */
        sp_fill(42, 269, 156, 9, RGB(114, 74, 42));
        sp_fill(42, 269, 156, 2, RGB(164, 114, 68));
        sp_fill(42, 271, 156, 1, RGB(138, 92, 52));
        sp_fill(46, 273, 148, 1, RGB(94, 58, 32));
        sp_fill(42, 276, 156, 2, RGB(62, 38, 20));
        sp_frame(42, 269, 156, 9, RGB(52, 32, 16));

        /* Two colored chalk sticks (cyan & yellow) + felt-and-wood chalkboard eraser */
        sp_fill(54, 266, 22, 4, lk->pcol[0]);
        sp_fill(54, 266, 22, 1, lk->phi[0]);
        sp_fill(54, 269, 22, 1, sp_scale(lk->pcol[0], 160));
        sp_px(54, 267, SP_WHITE);

        draw_chalk_eraser(106, 263);

        sp_fill(162, 266, 20, 4, lk->pcol[1]);
        sp_fill(162, 266, 20, 1, lk->phi[1]);
        sp_fill(162, 269, 20, 1, sp_scale(lk->pcol[1], 160));
        sp_px(181, 267, SP_WHITE);
    }
}

/* Draw a handcrafted 3px pen/chalk edge stroke with ink caps and optional highlight */
static void draw_edge_stroke(int lx, int ly, int who, bool is_last, const paper_look_t *lk)
{
    px_t col = lk->pcol[who];
    px_t hi  = lk->phi[who];
    if (is_last && S->last_t > 0) {
        int pulse = 60 + (int)(sp_sin(gtime * 12.0f) * 50.0f);
        col = sp_mix(col, hi, sp_clampi(pulse, 0, 180));
    }

    if (is_h_edge(lx, ly)) {
        int x0 = OX + (lx / 2) * CELL + 3;
        int y  = OY + (ly / 2) * CELL;
        int len = CELL - 6;
        sp_fill(x0, y - 1, len, 3, col);
        sp_px(x0 - 1, y, col);
        sp_px(x0 + len, y, col);
        if (lk->dark_surface) {
            /* Subtle chalk speckle along stroke */
            for (int k = 2; k < len - 2; k += 5)
                sp_px(x0 + k, y - 1, hi);
        } else {
            /* Crisp wet ballpoint highlight streak */
            sp_fill(x0 + 2, y - 1, len - 4, 1, sp_mix(col, hi, 110));
        }
        if (is_last) {
            sp_disc(x0 + len / 2, y, 2, hi);
            sp_px(x0 + len / 2, y, SP_WHITE);
        }
    } else {
        int x  = OX + (lx / 2) * CELL;
        int y0 = OY + (ly / 2) * CELL + 3;
        int len = CELL - 6;
        sp_fill(x - 1, y0, 3, len, col);
        sp_px(x, y0 - 1, col);
        sp_px(x, y0 + len, col);
        if (lk->dark_surface) {
            for (int k = 2; k < len - 2; k += 5)
                sp_px(x - 1, y0 + k, hi);
        } else {
            sp_fill(x - 1, y0 + 2, 1, len - 4, sp_mix(col, hi, 110));
        }
        if (is_last) {
            sp_disc(x, y0 + len / 2, 2, hi);
            sp_px(x, y0 + len / 2, SP_WHITE);
        }
    }
}

/* Draw diagonal pen-hatch box fill + centered player numeral '1' or '2' */
static void draw_box_fill(int r, int c, int who, float pop, const paper_look_t *lk)
{
    int x0 = OX + c * CELL + 3;
    int y0 = OY + r * CELL + 3;
    int sz = CELL - 6;                  /* 28x28 interior */
    px_t wash = lk->wash[who];
    px_t ink  = lk->pcol[who];
    px_t hatch = sp_mix(wash, ink, lk->dark_surface ? 115 : 95);

    if (pop > 0.02f)
        wash = sp_mix(wash, lk->phi[who], (int)(pop * 140.0f));
    sp_fill(x0, y0, sz, sz, wash);

    /* Diagonal pen-hatch lines: +45 deg for P1, -45 deg for P2 */
    for (int d = -sz; d < sz * 2; d += 6) {
        for (int i = 0; i < sz; i++) {
            int px = (who == 0) ? (x0 + i) : (x0 + sz - 1 - i);
            int py = y0 + i + d - sz / 2;
            if (px >= x0 && px < x0 + sz && py >= y0 && py < y0 + sz)
                sp_px(px, py, hatch);
        }
    }

    /* Bold centered '1' or '2' */
    const char *lbl = who == 0 ? "1" : "2";
    int tw = sp_text_w(SP_F_M, lbl);
    int tx = OX + c * CELL + (CELL - tw) / 2;
    int ty = OY + r * CELL + (CELL - sp_text_h(SP_F_M)) / 2;
    if (lk->dark_surface) {
        sp_text(SP_F_M, tx, ty, lbl, lk->phi[who]);
    } else {
        /* Crisp translucent wash backing right behind numeral so hatch never crowds it */
        sp_fill(tx - 2, ty, tw + 4, sp_text_h(SP_F_M), wash);
        sp_text_ink(SP_F_M, tx, ty, lbl, ink);
    }

    if (pop > 0.02f) {
        int rad = 6 + (int)((1.0f - pop) * 14.0f);
        sp_circle(OX + c * CELL + HALF, OY + r * CELL + HALF, rad, lk->phi[who]);
    }
}

/* Draw hovering pen/chalk nib & dashed preview line at active edge cursor */
static void draw_edge_cursor(int lx, int ly, int who, bool mine, const paper_look_t *lk)
{
    px_t col = mine ? lk->pcol[who] : RGB(150, 158, 170);
    px_t hi  = mine ? lk->phi[who]  : RGB(210, 216, 224);
    bool taken = get_edge(lx, ly) != 0;
    bool blink = ((int)(gtime * 6.0f) & 1) == 0;

    if (is_h_edge(lx, ly)) {
        int x0 = OX + (lx / 2) * CELL + 4;
        int y  = OY + (ly / 2) * CELL;
        int len = CELL - 8;
        if (!taken) {
            for (int k = 0; k < len; k += 5)
                sp_fill(x0 + k, y - 1, 3, 3, blink ? col : hi);
        } else {
            sp_frame(x0 - 2, y - 4, len + 4, 9, RGB(224, 72, 72));
        }
    } else {
        int x  = OX + (lx / 2) * CELL;
        int y0 = OY + (ly / 2) * CELL + 4;
        int len = CELL - 8;
        if (!taken) {
            for (int k = 0; k < len; k += 5)
                sp_fill(x - 1, y0 + k, 3, 3, blink ? col : hi);
        } else {
            sp_frame(x - 4, y0 - 2, 9, len + 4, RGB(224, 72, 72));
        }
    }

    /* Crisp miniature ballpoint pen or chalk nib hovering right at the active edge */
    int mx = OX + lx * HALF;
    int my = OY + ly * HALF;
    int bob = (int)lroundf(sp_sin(gtime * 8.0f) * 2.0f);
    draw_pen_nib(mx + 2, my - 2 + bob, col, hi, cur_mode);
}

static void draw(void)
{
    const paper_look_t *lk = &looks[cur_mode];
    draw_stationery_bg(lk, cur_mode);
    if (!S) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }

    /* 1. Completed boxes (diagonal hatch + 1/2 numerals) */
    for (int r = 0; r < NBOX; r++)
        for (int c = 0; c < NBOX; c++)
            if (S->box[r][c] != 0)
                draw_box_fill(r, c, S->box[r][c] - 1, S->box_pop[r][c], lk);

    /* 2. Drawn horizontal & vertical edges */
    for (int r = 0; r < NDOT; r++)
        for (int c = 0; c < NBOX; c++)
            if (S->h_edge[r][c] != 0) {
                int lx = c * 2 + 1, ly = r * 2;
                draw_edge_stroke(lx, ly, S->h_edge[r][c] - 1, lx == S->last_lx && ly == S->last_ly, lk);
            }
    for (int r = 0; r < NBOX; r++)
        for (int c = 0; c < NDOT; c++)
            if (S->v_edge[r][c] != 0) {
                int lx = c * 2, ly = r * 2 + 1;
                draw_edge_stroke(lx, ly, S->v_edge[r][c] - 1, lx == S->last_lx && ly == S->last_ly, lk);
            }

    /* 3. Crisp cross-dots at all 6x6 intersections */
    for (int r = 0; r < NDOT; r++) {
        for (int c = 0; c < NDOT; c++) {
            int dx = OX + c * CELL, dy = OY + r * CELL;
            sp_fill(dx - 2, dy - 1, 5, 3, lk->dot);
            sp_fill(dx - 1, dy - 2, 3, 5, lk->dot);
            sp_px(dx - 1, dy - 1, lk->dot_hi);
        }
    }

    /* 4. Active edge cursor */
    if (!S->ended) {
        bool show = (mp_role >= 0) || (S->turn == 0);
        if (show) {
            int who = S->turn;
            bool mine = (mp_role < 0 && who == 0) || (mp_role == who);
            draw_edge_cursor(S->cur_lx[who], S->cur_ly[who], who, mine, lk);
        }
    }

    /* 5. Ink droplets / chalk dust particles */
    for (int i = 0; i < MAXSP; i++) {
        const spark_t *sp = &S->sparks[i];
        if (sp->life <= 0) continue;
        sp_fill((int)sp->x, (int)sp->y, sp->sz, sp->sz, sp->col);
    }

    /* 6. Top HUD row (separate buffers!) */
    char v1[8], v2[8], vl[8];
    snprintf(v1, sizeof v1, "%d", S->score_p[0]);
    snprintf(v2, sizeof v2, "%d", S->score_p[1]);
    snprintf(vl, sizeof vl, "%d", S->boxes_left);
    sp_hud_row("P1", v1, "P2", v2, "LEFT", vl);

    /* Colored pen ink dots inside P1 & P2 HUD boxes */
    sp_disc(70, 30, 4, lk->pcol[0]); sp_px(69, 29, lk->phi[0]);
    sp_disc(140, 30, 4, lk->pcol[1]); sp_px(139, 29, lk->phi[1]);

    /* 7. Bottom status pill (x=42..198, y=245..259 — clear of corners & chalk tray!) */
    {
        int bx = 42, by = 245, bw = 156, bh = 15;
        px_t edge = lk->pcol[S->turn];
        sp_rrect(bx, by, bw, bh, 5, sp_th.bg2);
        sp_rrect_frame(bx, by, bw, bh, 5, edge);

        const char *msg;
        px_t tc = lk->phi[S->turn];
        if (S->ended) {
            bool p1w = S->score_p[0] > S->score_p[1];
            msg = p1w ? "P1 WINS THE SHEET!" : "P2 WINS THE SHEET!";
            tc = SP_GOLD;
        } else {
            bool mine = (mp_role < 0 && S->turn == 0) || (mp_role == S->turn);
            if (mine) {
                msg = S->bonus_flag ? "BONUS TURN! DRAW AGAIN" : "YOUR TURN - DRAW LINE";
                if (S->bonus_flag) tc = SP_GOLD;
            } else {
                msg = (mp_role < 0) ? "RIVAL SKETCHING..." : "RIVAL TURN...";
            }
        }
        sp_text_c(SP_F_S, SP_W / 2, by + 3, msg, tc);
    }

    /* 8. Intro / Game-over banners */
    if (S->ended) {
        bool p1w = S->score_p[0] > S->score_p[1];
        bool i_won = (mp_role < 0) ? p1w : ((mp_role == 0) ? p1w : !p1w);
        const char *top = (mp_role >= 0) ? (i_won ? "YOU WIN!" : (p1w ? "P1 WINS!" : "P2 WINS!"))
                                         : (p1w ? "VICTORY!" : "OUTBOXED!");
        sp_banner(SP_W / 2, 122, top, i_won ? SP_GREEN : SP_RED);
        sp_banner(SP_W / 2, 147, sp_fmt("%d : %d BOXES", S->score_p[0], S->score_p[1]), SP_TEXT);
    } else if (intro_t > 0) {
        sp_banner(SP_W / 2, 122, mp_role >= 0 ? "2P PAPER DUEL" : "GRID PEN DUEL", sp_th.bright);
        sp_banner(SP_W / 2, 147, mp_role == 1 ? "YOU ARE P2" : "YOU ARE P1 - FIRST TO 13",
                  lk->phi[mp_role == 1 ? 1 : 0]);
    }
}

static int32_t score(void)
{
    if (!S) return 0;
    return (int32_t)(mp_role == 1 ? S->score_p[1] : S->score_p[0]);
}

static const char *verdict(void)
{
    if (!S) return "GAME OVER";
    bool p1w = S->score_p[0] > S->score_p[1];
    if (mp_role >= 0) {
        bool i_won = (mp_role == 0) ? p1w : !p1w;
        return i_won ? "YOU WIN!" : (p1w ? "P1 WINS!" : "P2 WINS!");
    }
    return p1w ? "SHEET CLAIMED!" : "OUTBOXED!";
}

/* ---- world palette, launcher icon, parade mascot, pizzicato song ------------ */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 52, 118, 224 },  { 226, 238, 255 }, { 20, 30, 52 }, { 32, 46, 78 } }, /* KARO */
    { { 62, 174, 108 },  { 220, 250, 228 }, { 16, 36, 26 }, { 26, 56, 42 } }, /* MILLI */
    { { 92, 224, 232 },  { 234, 250, 252 }, { 18, 26, 24 }, { 30, 44, 42 } }, /* CHALK */
};

/* Mode-aware stationery grid closeup strictly clipped to [cx-99..cx+99, cy-49..cy+49] */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const paper_look_t *lk = &looks[m];

    int bx = cx - 98, by = cy - 46, bw = 196, bh = 92;
    if (m == 0) {
        /* Oak desk peeking along left & bottom + paper shadow + spiral binding */
        sp_fill(bx, by, bw, bh, RGB(114, 72, 40));
        sp_fill(bx + 7, by + 2, bw - 7, bh - 6, RGB(64, 38, 20));
        int px0 = bx + 8, pw = bw - 8, ph = bh - 6;
        sp_fill(px0, by, pw, ph, lk->paper);
        for (int x = px0 + 14; x < px0 + pw; x += 14)
            sp_fill(x, by, 1, ph, lk->subgrid);
        for (int y = by + 14; y < by + ph; y += 14)
            sp_fill(px0, y, pw, 1, lk->subgrid);
        sp_fill(px0 + 13, by, 1, ph, lk->margin_line);
        for (int sy = by + 14; sy <= by + ph - 12; sy += 18)
            draw_spiral_ring(bx + 1, px0 + 5, sy);
    } else if (m == 1) {
        /* Dark drafting-board border + green millimeter paper + ticks + title-block stamp */
        sp_fill(bx, by, bw, bh, RGB(30, 38, 42));
        int px0 = bx + 5, py0 = by + 3, pw = bw - 10, ph = bh - 6;
        sp_fill(px0 + 1, py0 + 1, pw, ph, RGB(14, 18, 20));
        sp_fill(px0, py0, pw, ph, lk->paper);
        for (int x = px0 + 12; x < px0 + pw; x += 12)
            sp_fill(x, py0, 1, ph, lk->subgrid);
        for (int y = py0 + 12; y < py0 + ph; y += 12)
            sp_fill(px0, y, pw, 1, lk->subgrid);
        sp_frame(px0 + 2, py0 + 2, pw - 4, ph - 4, lk->margin_line);
        for (int x = px0 + 8; x < px0 + pw - 6; x += 8) {
            sp_fill(x, py0 + 2, 1, 3, lk->margin_line);
            sp_fill(x, py0 + ph - 5, 1, 3, lk->margin_line);
        }
        /* Tiny corner title-block stamp */
        int sx = px0 + pw - 34, sy = py0 + ph - 10;
        sp_fill(sx, sy, 32, 8, sp_mix(lk->paper, lk->subgrid, 120));
        sp_frame(sx, sy, 32, 8, lk->margin_line);
        sp_fill(sx + 16, sy, 1, 8, lk->margin_line);
        sp_fill(sx + 3, sy + 3, 10, 1, lk->margin_line);
        sp_fill(sx + 19, sy + 3, 9, 1, lk->margin_line);
    } else {
        /* Slate chalkboard with misty smudges + beveled chalk tray, sticks & eraser */
        sp_fill(bx, by, bw, bh, lk->paper);
        sp_ellipse_add(cx - 32, cy - 10, 26, 8, RGB(8, 12, 11));
        sp_ellipse_add(cx + 38, cy + 8, 22, 6, RGB(8, 12, 11));
        for (int x = bx + 14; x < bx + bw; x += 14)
            sp_fill(x, by, 1, bh - 7, lk->subgrid);
        for (int y = by + 14; y < by + bh - 7; y += 14)
            sp_fill(bx, y, bw, 1, lk->subgrid);
        sp_fill(bx, by + bh - 7, bw, 7, RGB(114, 74, 42));
        sp_fill(bx, by + bh - 7, bw, 2, RGB(164, 114, 68));
        sp_fill(bx, by + bh - 2, bw, 2, RGB(62, 38, 20));
        sp_fill(bx + 14, by + bh - 10, 18, 3, lk->pcol[0]);
        sp_fill(bx + 14, by + bh - 10, 18, 1, lk->phi[0]);
        draw_chalk_eraser(cx - 14, by + bh - 12);
        sp_fill(bx + bw - 34, by + bh - 10, 16, 3, lk->pcol[1]);
        sp_fill(bx + bw - 34, by + bh - 10, 16, 1, lk->phi[1]);
    }
    sp_frame(bx, by, bw, bh, lk->majgrid);

    /* 4x2 mini boxes (28x28 each) centered inside card */
    int ox = cx - 56, oy = cy - 28, sz = 28;
    /* Pre-filled boxes: (0,0)=P1, (0,1)=P2, (1,2)=P1 */
    static const int pre[3][3] = { {0, 0, 0}, {0, 1, 1}, {1, 2, 0} };
    for (int k = 0; k < 3; k++) {
        int br = pre[k][0], bc = pre[k][1], who = pre[k][2];
        int x0 = ox + bc * sz + 2, y0 = oy + br * sz + 2, w = sz - 4;
        sp_fill(x0, y0, w, w, lk->wash[who]);
        px_t ht = sp_mix(lk->wash[who], lk->pcol[who], 100);
        for (int d = -w; d < w * 2; d += 6)
            for (int i = 0; i < w; i++) {
                int px = who == 0 ? x0 + i : x0 + w - 1 - i;
                int py = y0 + i + d - w / 2;
                if (px >= x0 && px < x0 + w && py >= y0 && py < y0 + w)
                    sp_px(px, py, ht);
            }
        const char *num = who == 0 ? "1" : "2";
        if (lk->dark_surface)
            sp_text(SP_F_M, x0 + 8, y0 + 5, num, lk->phi[who]);
        else
            sp_text_ink(SP_F_M, x0 + 8, y0 + 5, num, lk->pcol[who]);
    }

    /* Drawn strokes around those boxes */
    int segs[][5] = {
        {0,0,1,0,0}, {0,1,1,1,0}, {0,0,0,1,0}, {1,0,1,1,0},
        {1,0,2,0,1}, {1,1,2,1,1}, {2,0,2,1,1},
        {2,1,3,1,0}, {2,2,3,2,0}, {2,1,2,2,0}, {3,1,3,2,0},
        {3,0,4,0,1}, {4,0,4,1,1}, {3,0,3,1,1},
    };
    for (int i = 0; i < 14; i++) {
        int x0 = ox + segs[i][0] * sz, y0 = oy + segs[i][1] * sz;
        int y1 = oy + segs[i][3] * sz;
        px_t c = lk->pcol[segs[i][4]];
        if (y0 == y1) sp_fill(x0 + 2, y0 - 1, sz - 4, 3, c);
        else          sp_fill(x0 - 1, y0 + 2, 3, sz - 4, c);
    }

    /* Animated pen drawing the closing bottom edge of box (0,3) — then claiming box "2"! */
    float prog = fmodf(t * 0.72f, 1.85f);
    float u = sp_clampf(prog / 0.95f, 0.0f, 1.0f);
    bool closed = (prog >= 0.95f);

    /* When 4th edge completes, fill box (0,3) with P2 wash + hatching + "2" + sparkle! */
    if (closed) {
        int x0 = ox + 3 * sz + 2, y0 = oy + 0 * sz + 2, w = sz - 4;
        sp_fill(x0, y0, w, w, lk->wash[1]);
        px_t ht = sp_mix(lk->wash[1], lk->pcol[1], 100);
        for (int d = -w; d < w * 2; d += 6)
            for (int i = 0; i < w; i++) {
                int px_ = x0 + w - 1 - i;
                int py_ = y0 + i + d - w / 2;
                if (px_ >= x0 && px_ < x0 + w && py_ >= y0 && py_ < y0 + w)
                    sp_px(px_, py_, ht);
            }
        if (lk->dark_surface)
            sp_text(SP_F_M, x0 + 8, y0 + 5, "2", lk->phi[1]);
        else
            sp_text_ink(SP_F_M, x0 + 8, y0 + 5, "2", lk->pcol[1]);
        if (prog < 1.32f) {
            int scx = x0 + w / 2, scy = y0 + w / 2;
            sp_fill(scx - 6, scy, 13, 1, SP_GOLD);
            sp_fill(scx, scy - 6, 1, 13, SP_GOLD);
            sp_px(scx, scy, SP_WHITE);
        }
    }

    int sx0 = ox + 3 * sz + 2, sy0 = oy + 1 * sz;
    int draw_len = (int)lroundf(u * (float)(sz - 4));
    if (draw_len > 0)
        sp_fill(sx0, sy0 - 1, draw_len, 3, lk->pcol[1]);
    int lift = closed ? (int)lroundf(sp_clampf((prog - 0.95f) * 20.0f, 0.0f, 6.0f)) : 0;
    int px = sx0 + draw_len, py = sy0 - lift;
    draw_pen_nib(px, py, lk->pcol[1], lk->phi[1], m);

    /* 5x3 grid dots */
    for (int r = 0; r <= 2; r++)
        for (int c = 0; c <= 4; c++) {
            int dx = ox + c * sz, dy = oy + r * sz;
            sp_fill(dx - 2, dy - 1, 5, 3, lk->dot);
            sp_fill(dx - 1, dy - 2, 3, 5, lk->dot);
        }
}

/* Parade mascot: blue ballpoint pen bobbing & sketching right (fixed RGB only, no sp_th) */
static void mascot(int x, int y, float t)
{
    int bob = (int)lroundf(fabsf(sp_sin(t * 5.2f)) * 4.0f);
    int tipx = x + 6, tipy = y - 3 - bob;
    /* Ink sketch trail behind the pen along the ground */
    for (int k = 0; k < 16; k++) {
        int wx = tipx - 2 - k;
        int wy = y - 2 + (int)lroundf(sp_sin(t * 7.0f - (float)k * 0.45f) * 1.5f);
        sp_fill(wx, wy, 2, 2, RGB(32, 92, 218));
    }
    /* Silver tapered pen cone */
    sp_line(tipx, tipy, tipx - 4, tipy - 7, RGB(214, 222, 234));
    sp_line(tipx + 1, tipy, tipx - 3, tipy - 7, RGB(152, 162, 178));
    sp_px(tipx, tipy, RGB(24, 68, 186));
    /* Glossy royal-blue ballpoint barrel tilted back */
    for (int w = -2; w <= 2; w++) {
        px_t c = (w == -2) ? RGB(114, 170, 252) : (w <= 0) ? RGB(32, 92, 218) : RGB(18, 52, 142);
        sp_line(tipx - 4 + w, tipy - 7, tipx - 15 + w, tipy - 26, c);
    }
    /* Chrome pocket clip & clicker button */
    sp_line(tipx - 13, tipy - 23, tipx - 9, tipy - 14, RGB(224, 232, 244));
    sp_disc(tipx - 16, tipy - 28, 2, RGB(224, 232, 244));
}

/* Light classroom pizzicato study in C major: 16 bars, exact 64.00 quarter notes per voice */
static const sp_song_t song = {
    .bpm = 124, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 7, 8 },
    .ch = {
        /* Voice 0: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o5 e r g r >c< r g r | a r g r e4 r4 | d r f r a r f r | g r f r d4 r4 |"
        " e r g r >c< r b r | a r g r f r e r | d r e f g r a r | g4 e4 c4 r4 |"
        " o5 g r e r c r e r | f r d r <b r> d r | e r c r <a r> c r | d r g r b r g r |"
        " >c< r g r e r g r | a r f r d r f r | g r e c d r g r | c4 e4 c4 r4",
        /* Voice 1: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o3 c r g r e r g r | c r g r c4 r4 | d r a r f r a r | g r >d< r g4 r4 |"
        " c r g r e r g r | f r >c< r a r >c< r | d r a r g r >d< r | c r g r c4 r4 |"
        " c r g r e r g r | g r >d< r <b r> d r | a r >e< r c r e r | g r >d< r g4 r4 |"
        " c r g r e r g r | f r >c< r d r a r | g r >d< r g r <g> r | c r g r c4 r4",
    },
};

const sp_game_t game_gridpen = {
    .name = "GRID PEN",
    .sub = "DOTS & BOXES PAPER DUEL",
    .pal = pal,
    .ui = SP_UI_ROUND,
    .song = &song,
    .help = {
        "STICK: MOVE EDGE  A: PIVOT",
        "B: DRAW LINE ON PAPER",
        "CLOSE BOXES FOR BONUS TURN",
    },
    .unit = " BOXES",
    .decimals = 0,
    .start = start,
    .update = update,
    .draw = draw,
    .score = score,
    .verdict = verdict,
    .icon = icon,
    .mascot = mascot,
    .modes = { "KARO", "MILLI", "CHALK" },
    .start_mp = start_mp,
    .update_mp = update_mp,
};

#ifdef SP_HOST
/* Host test hook for verifying Grid Pen state & deterministic box-closing */
int gridpen_dbg(int what, int a, int b);
int gridpen_dbg(int what, int a, int b)
{
    if (!S) return -1;
    switch (what) {
    case 0: return S->turn;
    case 1: return S->score_p[0];
    case 2: return S->score_p[1];
    case 3: return S->boxes_left;
    case 4: return S->cur_lx[0] * 100 + S->cur_ly[0];
    case 5: return place_edge(a, b, S->turn) ? 1 : 0;
    default: return 0;
    }
}
#endif
