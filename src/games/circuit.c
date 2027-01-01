/* circuit.c -- CIRCUIT CLASH: 2-Player Tron Lightcycle Duel on a High-Tech PCB.
 *
 * Two glowing lightcycles race across a 54 x 54 printed-circuit board (216 x 216 px)
 * etched with copper routing traces, solder vias, and raised 3D IC chips / capacitors.
 * Leave high-voltage plasma light-trails, hold B to engage Turbo Boost, press A to
 * Over-Trace Jump over trail walls, and grab PCB power-ups (Gold Capacitor & Emerald
 * Phase Diode). Best of 5 rounds (first to 3 wins).
 *
 * Supports Solo vs Smart CPU (role == -1) and deterministic 2P USB-C Link lockstep
 * (role == 0 Host/P1, role == 1 Join/P2).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "../sp.h"

#define GW        54
#define GH        54
#define GSIZE     (GW * GH)
#define CELL      4
#define OX        12            /* playfield x: 12 .. 227 */
#define OY        48            /* playfield y: 48 .. 263 */
#define PW        (GW * CELL)   /* 216 */
#define PH        (GH * CELL)   /* 216 */

#define WIN_ROUNDS 3
#define MAX_CHIPS  8
#define MAX_TRACES 40
#define MAX_VIAS   36
#define MAX_SPARKS 96
#define MAX_RINGS  8
#define MAX_PUPS   2

/* grid occupancy values */
enum {
    C_EMPTY = 0,
    C_P1    = 1,
    C_P2    = 2,
    C_CHIP  = 3,
};

/* cardinal directions: 0=RIGHT, 1=DOWN, 2=LEFT, 3=UP (opposite is dir ^ 2) */
enum { D_R = 0, D_D = 1, D_L = 2, D_U = 3 };
static const int8_t DX[4] = { 1, 0, -1, 0 };
static const int8_t DY[4] = { 0, 1, 0, -1 };

/* direction bitmasks stored in trail_dir[] for seamless 4px trace joins */
enum { B_R = 1, B_D = 2, B_L = 4, B_U = 8 };
static const uint8_t DBIT[4] = { B_R, B_D, B_L, B_U };

enum {
    ST_COUNTDOWN = 0,
    ST_PLAY      = 1,
    ST_ROUND_END = 2,
    ST_MATCH_END = 3,
};

enum {
    PUP_CAP   = 0,              /* Gold Capacitor: full boost + instant jump ready */
    PUP_DIODE = 1,              /* Emerald Diode: 2.2s trail eraser / phase shield */
};

typedef struct {
    int8_t gx, gy;              /* cell top-left */
    int8_t gw, gh;              /* cell width/height */
    uint8_t kind;               /* 0 = DIP IC, 1 = QFP square IC, 2 = SMD capacitor */
    char tag[4];                /* tiny silkscreen label */
} chip_t;

typedef struct {
    int16_t x0, y0, x1, y1, x2, y2; /* 2-segment copper trace with 45-deg bend */
} trace_t;

typedef struct {
    int16_t x, y;
    uint8_t r;
} via_t;

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t size;
} spark_t;

typedef struct {
    float x, y, r, max_r;
    float life, max_life;
    px_t col;
} ring_t;

typedef struct {
    bool active;
    int8_t gx, gy;
    uint8_t kind;
    float pulse;
} pup_t;

typedef struct {
    int8_t gx, gy;              /* current grid cell */
    int8_t pgx, pgy;            /* previous grid cell (for smooth interpolation) */
    uint8_t dir;                /* current moving direction 0..3 */
    int8_t queued;              /* buffered next direction, -1 = none */
    float prog;                 /* 0..1 progress from (pgx,pgy) to (gx,gy) */
    float boost;                /* 0..1 turbo boost tank */
    float boost_delay;          /* refill delay after draining */
    bool boosting;
    float jump_cd;              /* seconds until next Over-Trace Jump */
    float jump_cells;           /* > 0 while airborne over traces */
    float jump_total;           /* total jump span in cells */
    float phase_t;              /* > 0 while Emerald Diode phase/eraser active */
    float turn_flash;           /* brief turn glow */
    bool alive;
} bike_t;

/* Arena storage allocated from sp_alloc() (well under 96 KB) */
typedef struct {
    uint8_t  grid[GSIZE];
    uint8_t  tdir[GSIZE];       /* connected neighbor bits per trail cell */
    uint16_t tage[GSIZE];       /* tick stamp when trail cell was laid */
    uint16_t bfs_q[256];
    uint16_t bfs_vis[GSIZE];
    uint16_t bfs_stamp;
    chip_t   chips[MAX_CHIPS];
    int      nchips;
    trace_t  traces[MAX_TRACES];
    int      ntraces;
    via_t    vias[MAX_VIAS];
    int      nvias;
    spark_t  sparks[MAX_SPARKS];
    ring_t   rings[MAX_RINGS];
    pup_t    pups[MAX_PUPS];
} arena_t;

static arena_t *A;

/* Small static game state (< 1 KB) */
static int      g_mode;         /* 0=EMERALD, 1=SILICON, 2=COPPER */
static int      g_role;         /* -1=Solo vs CPU, 0=Host(P1), 1=Join(P2) */
static int      g_state;
static int      g_round;        /* 1.. */
static int      g_wins[2];
static int      g_round_win;    /* 0=draw, 1=P1, 2=P2 */
static int      g_match_win;    /* 1=P1, 2=P2 */
static float    g_timer;        /* state countdown / round end delay */
static float    g_time;         /* total animation clock */
static float    g_pup_t;        /* next power-up spawn timer */
static float    g_shake;
static float    g_flash;
static px_t     g_flash_col;
static uint16_t g_tick;
static int      g_cd_last;
static bike_t   g_bike[2];
static float    g_ai_think;

/* ---- 3 Handcrafted PCB Palettes -------------------------------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 52, 234, 168 }, { 210, 255, 238 }, { 6, 26, 20 },  { 12, 50, 38 } },  /* 0: EMERALD */
    { { 48, 218, 255 }, { 214, 246, 255 }, { 8, 12, 24 },  { 18, 26, 50 } },  /* 1: SILICON */
    { { 246, 144, 62 }, { 255, 232, 206 }, { 24, 10, 12 }, { 48, 20, 22 } },  /* 2: COPPER */
};

typedef struct {
    px_t bg_top, bg_bot;        /* outer background gradient */
    px_t board_a, board_b;      /* solder-mask vertical gradient */
    px_t board_grid;            /* subtle 4px pitch grid */
    px_t trace, trace_hi;       /* etched copper routing traces */
    px_t via_ring, via_hole;    /* plated through-hole vias */
    px_t rim_hi, rim_lo;        /* beveled PCB frame */
    px_t pin_gold, pin_shade;   /* edge-connector gold fingers */
    px_t ic_body, ic_pin;       /* raised 3D IC chip body & metallic leads */
    px_t silk;                  /* silkscreen markings */
    px_t p_main[2], p_core[2], p_halo[2]; /* P1 & P2 plasma light-trails */
} look_t;

static const look_t looks[3] = {
    /* 0: EMERALD -- Deep emerald solder-mask, gold traces, Cyan vs Amber-Gold */
    {
        RGB(4, 20, 16),   RGB(8, 36, 28),
        RGB(9, 54, 38),   RGB(14, 72, 50),
        RGB(14, 64, 46),
        RGB(26, 98, 66),  RGB(52, 134, 88),
        RGB(218, 178, 72), RGB(6, 26, 18),
        RGB(204, 170, 74), RGB(24, 78, 56),
        RGB(234, 192, 74), RGB(148, 108, 34),
        RGB(22, 28, 30),  RGB(196, 206, 214),
        RGB(178, 226, 198),
        { RGB(40, 228, 255), RGB(255, 192, 42) },
        { RGB(226, 252, 255), RGB(255, 248, 208) },
        { RGB(16, 108, 152), RGB(154, 92, 16) },
    },
    /* 1: SILICON -- Matte midnight-obsidian board, silver traces, Electric Cyan vs Hot Magenta */
    {
        RGB(5, 8, 18),    RGB(11, 16, 34),
        RGB(12, 16, 30),  RGB(18, 24, 44),
        RGB(20, 28, 50),
        RGB(40, 54, 88),  RGB(76, 96, 140),
        RGB(176, 194, 224), RGB(8, 11, 22),
        RGB(154, 178, 214), RGB(34, 46, 76),
        RGB(188, 204, 230), RGB(98, 112, 142),
        RGB(24, 26, 38),  RGB(208, 218, 232),
        RGB(162, 186, 224),
        { RGB(44, 226, 255), RGB(255, 58, 184) },
        { RGB(228, 252, 255), RGB(255, 224, 246) },
        { RGB(18, 106, 166), RGB(152, 22, 102) },
    },
    /* 2: COPPER -- Rich espresso-burgundy board, burnished copper traces, Turquoise vs Molten Orange */
    {
        RGB(16, 6, 8),    RGB(32, 12, 14),
        RGB(38, 15, 18),  RGB(56, 22, 24),
        RGB(52, 22, 24),
        RGB(114, 52, 36), RGB(166, 84, 52),
        RGB(228, 138, 76), RGB(24, 9, 12),
        RGB(218, 128, 70), RGB(84, 34, 26),
        RGB(238, 148, 82), RGB(136, 68, 34),
        RGB(28, 20, 22),  RGB(226, 164, 118),
        RGB(232, 194, 162),
        { RGB(40, 240, 206), RGB(255, 112, 34) },
        { RGB(222, 255, 248), RGB(255, 236, 204) },
        { RGB(16, 124, 110), RGB(162, 52, 14) },
    },
};

/* ---- High-Energy Synthwave / Chiptune PCB Duel Theme (16 bars, exact 64 beats) ---- */
static const sp_song_t song = {
    .bpm = 138, .wave = { SP_WV_PULSE, SP_WV_SQUARE }, .vol = { 9, 6 },
    .ch = {
        /* 16 bars of 8 eighth-notes each = 128 eighths = 64.00 quarter notes */
        "l8 o5 d r f a >d< a f a | c r e g >c< g e g | <b-> r d f b- f d f | a r >c+ e< a4 r4 |"
        " o5 d r f a >d< f >e d< | o5 c r e g >c< e >d c< | o4 b- r >d f< b- >d c< b- | o5 a g f e d4 r4 |"
        " o6 f r e d c r d e | d r c <b- a4 r4 | o5 g r a b- >c< r b- a | b- a g f e4 r4 |"
        " o5 d r f a >d r e f | g r f e d r c <b- | o5 a r >c+ e g r f e< | o5 d4 r4 d4 r4",
        /* Driving octave synth bass: 16 bars of 8 eighth-notes = 64.00 quarter notes */
        "l8 o3 d >d< d >d< d >d< d >d< | c >c< c >c< c >c< c >c< | o2 b- >b-< b- >b-< b- >b-< b- >b-< | a >a< a >a< a e a >c+< |"
        " o3 d >d< d >d< d >d< d >d< | c >c< c >c< c >c< c >c< | o2 b- >b-< b- >b-< b- >b-< b- >b-< | a >a< a >a< >d< a >d4< |"
        " o2 b- >b-< b- >b-< >c >c< c >c<< | o3 d >d< d >d< d a f d | o2 g >g< g >g< >c >c< c >c<< | o2 f >f< f >f< a e a4 |"
        " o2 b- >b-< b- >b-< b- >b-< b- >b-< | g >g< g >g< g >g< g >g< | a >a< a >a< a >a< a >a< | o3 d >d< a f d4 r4",
    },
};

/* ---- helpers & SFX --------------------------------------------------------- */
static inline int cell_idx(int gx, int gy) { return gy * GW + gx; }
static inline bool in_bounds(int gx, int gy) { return gx >= 0 && gx < GW && gy >= 0 && gy < GH; }
static inline int cell_cx(int gx) { return OX + gx * CELL + CELL / 2; }
static inline int cell_cy(int gy) { return OY + gy * CELL + CELL / 2; }

static void sfx_turn(int who)
{
    sp_voice(SP_WV_PULSE);
    sp_tone(who == 0 ? 1180 : 940, 14);
}

static void sfx_jump(void)
{
    sp_voice(SP_WV_TRI);
    sp_sweep(420, 1480, 75);
}

static void sfx_phase_cut(void)
{
    sp_voice(SP_WV_THIN);
    sp_noise(10);
    sp_sweep(1650, 780, 28);
}

static void sfx_crash(void)
{
    sp_snd_flush();
    sp_voice(SP_WV_SAW);
    sp_noise(70);
    sp_sweep(460, 68, 280);
}

static void emit_sparks(float x, float y, px_t col, int n, float spd, uint8_t size)
{
    if (!A) return;
    for (int i = 0; i < n; i++) {
        int slot = -1;
        for (int k = 0; k < MAX_SPARKS; k++) {
            if (A->sparks[k].life <= 0.0f) { slot = k; break; }
        }
        if (slot < 0) return;
        float a = sp_rndf() * SP_TAU;
        float v = (0.35f + sp_rndf() * 0.85f) * spd;
        spark_t *s = &A->sparks[slot];
        s->x = x; s->y = y;
        s->vx = sp_cos(a) * v;
        s->vy = sp_sin(a) * v;
        s->max_life = 0.22f + sp_rndf() * 0.34f;
        s->life = s->max_life;
        s->col = col;
        s->size = size;
    }
}

static void emit_ring(float x, float y, float max_r, float dur, px_t col)
{
    if (!A) return;
    int slot = 0;
    for (int i = 0; i < MAX_RINGS; i++) {
        if (A->rings[i].life <= 0.0f) { slot = i; break; }
        if (A->rings[i].life < A->rings[slot].life) slot = i;
    }
    A->rings[slot] = (ring_t){ x, y, 2.0f, max_r, dur, dur, col };
}

/* ---- symmetric PCB layout generation --------------------------------------- */
static void add_chip(int gx, int gy, int gw, int gh, uint8_t kind, const char *tag)
{
    if (!A || A->nchips >= MAX_CHIPS) return;
    chip_t *c = &A->chips[A->nchips++];
    c->gx = (int8_t)gx; c->gy = (int8_t)gy;
    c->gw = (int8_t)gw; c->gh = (int8_t)gh;
    c->kind = kind;
    c->tag[0] = tag[0]; c->tag[1] = tag[1]; c->tag[2] = tag[2]; c->tag[3] = 0;
    for (int y = gy; y < gy + gh; y++)
        for (int x = gx; x < gx + gw; x++)
            if (in_bounds(x, y))
                A->grid[cell_idx(x, y)] = C_CHIP;
}

static bool via_clear_of_chips(int vx, int vy, int vr)
{
    int pad = vr + 4;
    if (vx - pad < OX + 2 || vx + pad > OX + PW - 2 ||
        vy - pad < OY + 2 || vy + pad > OY + PH - 2)
        return false;
    for (int i = 0; i < A->nchips; i++) {
        const chip_t *c = &A->chips[i];
        /* Chip body + 2px external pins/pads + clearance margin */
        int x0 = OX + c->gx * CELL - 2 - pad;
        int y0 = OY + c->gy * CELL - 2 - pad;
        int x1 = OX + (c->gx + c->gw) * CELL + 2 + pad;
        int y1 = OY + (c->gy + c->gh) * CELL + 2 + pad;
        if (vx >= x0 && vx <= x1 && vy >= y0 && vy <= y1)
            return false;
    }
    for (int i = 0; i < A->nvias; i++) {
        int dx = vx - A->vias[i].x;
        int dy = vy - A->vias[i].y;
        int md = vr + (int)A->vias[i].r + 4;
        if (dx * dx + dy * dy < md * md)
            return false;
    }
    return true;
}

static void build_pcb_bg(void)
{
    A->ntraces = 0;
    A->nvias = 0;
    /* Deterministic symmetric etched copper traces & DRC-clean vias (never cutting chip pads) */
    for (int tries = 0; tries < 64 && A->ntraces + 2 <= MAX_TRACES; tries++) {
        int gx0 = 3 + sp_rnd(22);
        int gy0 = 3 + sp_rnd(GH - 6);
        int seg1 = 4 + sp_rnd(10);
        int diag = 2 + sp_rnd(5);
        int dir = sp_rnd(2) ? 1 : -1;
        int gx1 = sp_clampi(gx0 + seg1, 2, 26);
        int gy1 = gy0;
        int gx2 = sp_clampi(gx1 + diag, 2, 26);
        int gy2 = sp_clampi(gy1 + diag * dir, 2, GH - 3);
        int16_t lx0 = (int16_t)cell_cx(gx0), ly0 = (int16_t)cell_cy(gy0);
        int16_t rx0 = (int16_t)(OX + PW - (lx0 - OX));
        uint8_t vr = (uint8_t)(2 + (A->ntraces & 1));
        if (!via_clear_of_chips(lx0, ly0, vr) || !via_clear_of_chips(rx0, ly0, vr))
            continue;

        trace_t *tL = &A->traces[A->ntraces++];
        tL->x0 = lx0; tL->y0 = ly0;
        tL->x1 = (int16_t)cell_cx(gx1); tL->y1 = (int16_t)cell_cy(gy1);
        tL->x2 = (int16_t)cell_cx(gx2); tL->y2 = (int16_t)cell_cy(gy2);
        /* mirror horizontally for crisp PCB symmetry */
        trace_t *tR = &A->traces[A->ntraces++];
        tR->x0 = rx0; tR->y0 = tL->y0;
        tR->x1 = (int16_t)(OX + PW - (tL->x1 - OX)); tR->y1 = tL->y1;
        tR->x2 = (int16_t)(OX + PW - (tL->x2 - OX)); tR->y2 = tL->y2;
        if (A->nvias + 2 <= MAX_VIAS) {
            A->vias[A->nvias++] = (via_t){ tL->x0, tL->y0, vr };
            A->vias[A->nvias++] = (via_t){ tR->x0, tR->y0, vr };
        }
    }
}

static void init_round(void)
{
    memset(A->grid, 0, sizeof A->grid);
    memset(A->tdir, 0, sizeof A->tdir);
    memset(A->tage, 0, sizeof A->tage);
    memset(A->sparks, 0, sizeof A->sparks);
    memset(A->rings, 0, sizeof A->rings);
    memset(A->pups, 0, sizeof A->pups);
    A->nchips = 0;

    /* Pick a symmetric IC schematic that varies cleanly across modes & rounds */
    int pat = (g_mode * 3 + (g_round - 1)) % 3;
    if (pat == 0) {
        /* Central DIP Microcontroller + 4 corner SMD capacitors */
        add_chip(24, 22, 6, 10, 0, "U1");
        add_chip(11, 10, 4, 3, 2, "C1");
        add_chip(39, 10, 4, 3, 2, "C2");
        add_chip(11, 41, 4, 3, 2, "C3");
        add_chip(39, 41, 4, 3, 2, "C4");
    } else if (pat == 1) {
        /* 4 Quadrant QFP Silicon Dies + 2 top/bottom clock crystals */
        add_chip(14, 12, 5, 5, 1, "Q1");
        add_chip(35, 12, 5, 5, 1, "Q2");
        add_chip(14, 37, 5, 5, 1, "Q3");
        add_chip(35, 37, 5, 5, 1, "Q4");
        add_chip(24, 7,  6, 3, 2, "X1");
        add_chip(24, 44, 6, 3, 2, "X2");
    } else {
        /* Twin vertical bus controllers + 4 outer capacitors */
        add_chip(18, 17, 4, 7, 0, "U2");
        add_chip(32, 17, 4, 7, 0, "U3");
        add_chip(18, 30, 4, 7, 0, "U4");
        add_chip(32, 30, 4, 7, 0, "U5");
        add_chip(25, 11, 4, 3, 2, "R1");
        add_chip(25, 40, 4, 3, 2, "R2");
    }

    build_pcb_bg();

    /* Spawn lightcycles symmetrically on left & right open lanes */
    int sy = 27;
    g_bike[0] = (bike_t){
        .gx = 7, .gy = (int8_t)sy, .pgx = 6, .pgy = (int8_t)sy,
        .dir = D_R, .queued = -1, .prog = 1.0f,
        .boost = 1.0f, .jump_cd = 0.0f, .alive = true,
    };
    g_bike[1] = (bike_t){
        .gx = GW - 8, .gy = (int8_t)sy, .pgx = GW - 7, .pgy = (int8_t)sy,
        .dir = D_L, .queued = -1, .prog = 1.0f,
        .boost = 1.0f, .jump_cd = 0.0f, .alive = true,
    };

    /* Mark initial cells */
    g_tick = 1;
    A->grid[cell_idx(g_bike[0].gx, g_bike[0].gy)] = C_P1;
    A->tdir[cell_idx(g_bike[0].gx, g_bike[0].gy)] = B_L;
    A->tage[cell_idx(g_bike[0].gx, g_bike[0].gy)] = g_tick;
    A->grid[cell_idx(g_bike[1].gx, g_bike[1].gy)] = C_P2;
    A->tdir[cell_idx(g_bike[1].gx, g_bike[1].gy)] = B_R;
    A->tage[cell_idx(g_bike[1].gx, g_bike[1].gy)] = g_tick;

    g_state = ST_COUNTDOWN;
    g_timer = 1.65f;
    g_cd_last = 4;
    g_pup_t = 4.2f;
    g_round_win = 0;
    g_ai_think = 0.0f;
}

/* ---- power-ups ------------------------------------------------------------- */
static void spawn_pup(void)
{
    int slot = -1;
    for (int i = 0; i < MAX_PUPS; i++)
        if (!A->pups[i].active) { slot = i; break; }
    if (slot < 0) return;

    for (int tries = 0; tries < 40; tries++) {
        int gx = 5 + sp_rnd(GW - 10);
        int gy = 5 + sp_rnd(GH - 10);
        if (A->grid[cell_idx(gx, gy)] != C_EMPTY) continue;
        /* keep 1-cell clearance from chips & existing powerups */
        bool ok = true;
        for (int dy = -1; dy <= 1 && ok; dy++)
            for (int dx = -1; dx <= 1 && ok; dx++)
                if (A->grid[cell_idx(gx + dx, gy + dy)] == C_CHIP) ok = false;
        for (int p = 0; p < 2 && ok; p++) {
            int d = abs(gx - g_bike[p].gx) + abs(gy - g_bike[p].gy);
            if (d < 7) ok = false;
        }
        for (int i = 0; i < MAX_PUPS && ok; i++)
            if (A->pups[i].active && abs(gx - A->pups[i].gx) + abs(gy - A->pups[i].gy) < 10)
                ok = false;
        if (!ok) continue;

        A->pups[slot].active = true;
        A->pups[slot].gx = (int8_t)gx;
        A->pups[slot].gy = (int8_t)gy;
        A->pups[slot].kind = (uint8_t)(sp_rnd(100) < 60 ? PUP_CAP : PUP_DIODE);
        A->pups[slot].pulse = 0.0f;
        emit_ring((float)cell_cx(gx), (float)cell_cy(gy), 12.0f, 0.35f,
                  A->pups[slot].kind == PUP_CAP ? SP_GOLD : SP_GREEN);
        return;
    }
}

/* ---- Smart Deterministic CPU AI (P2 when g_role == -1) --------------------- */
static int flood_space(int sx, int sy, int limit)
{
    if (!in_bounds(sx, sy) || A->grid[cell_idx(sx, sy)] != C_EMPTY)
        return 0;
    A->bfs_stamp++;
    if (A->bfs_stamp == 0) {
        memset(A->bfs_vis, 0, sizeof A->bfs_vis);
        A->bfs_stamp = 1;
    }
    uint16_t st = A->bfs_stamp;
    int head = 0, tail = 0;
    int start = cell_idx(sx, sy);
    A->bfs_vis[start] = st;
    A->bfs_q[tail++] = (uint16_t)start;
    int count = 0;
    while (head < tail && count < limit) {
        int cur = A->bfs_q[head++];
        count++;
        int cx = cur % GW, cy = cur / GW;
        for (int d = 0; d < 4; d++) {
            int nx = cx + DX[d], ny = cy + DY[d];
            if (!in_bounds(nx, ny)) continue;
            int ni = cell_idx(nx, ny);
            if (A->bfs_vis[ni] == st || A->grid[ni] != C_EMPTY) continue;
            A->bfs_vis[ni] = st;
            if (tail < 256) A->bfs_q[tail++] = (uint16_t)ni;
        }
    }
    return count;
}

static bool cell_passable_for(const bike_t *b, int gx, int gy)
{
    if (!in_bounds(gx, gy)) return false;
    uint8_t c = A->grid[cell_idx(gx, gy)];
    if (c == C_EMPTY) return true;
    if (b->phase_t > 0.0f && (c == C_P1 || c == C_P2)) return true;
    return false;
}

static sp_in_t compute_cpu_input(float dt)
{
    sp_in_t out;
    memset(&out, 0, sizeof out);
    bike_t *me = &g_bike[1];
    const bike_t *foe = &g_bike[0];
    if (!me->alive) return out;

    /* If jumping, keep straight */
    if (me->jump_cells > 0.0f) return out;

    g_ai_think -= dt;
    /* Immediate danger check every frame; strategic turning throttled slightly */
    int nx_ahead = me->gx + DX[me->dir];
    int ny_ahead = me->gy + DY[me->dir];
    bool blocked_ahead = !cell_passable_for(me, nx_ahead, ny_ahead);
    int nx2 = me->gx + DX[me->dir] * 2;
    int ny2 = me->gy + DY[me->dir] * 2;
    bool tight_ahead = blocked_ahead || !cell_passable_for(me, nx2, ny2);

    /* Consider Over-Trace Jump when straight ahead is a trail wall and landing 5 cells out is roomy */
    if (blocked_ahead && me->jump_cd <= 0.0f) {
        int lx = me->gx + DX[me->dir] * 5;
        int ly = me->gy + DY[me->dir] * 5;
        /* make sure we don't jump out of bounds */
        bool stays_in = in_bounds(lx, ly);
        if (stays_in && A->grid[cell_idx(lx, ly)] == C_EMPTY) {
            int land_space = flood_space(lx, ly, 42);
            /* compare against turning left/right */
            int best_turn = 0;
            for (int k = 1; k <= 3; k += 2) {
                int td = (me->dir + k) & 3;
                int spc = flood_space(me->gx + DX[td], me->gy + DY[td], 42);
                if (spc > best_turn) best_turn = spc;
            }
            if (land_space > best_turn + 6 || best_turn < 10) {
                out.pressed |= SP_A;
                out.held |= SP_A;
                return out;
            }
        }
    }

    int bfs_lim = g_mode == 0 ? 34 : g_mode == 1 ? 52 : 70;
    if (tight_ahead || g_ai_think <= 0.0f) {
        g_ai_think = g_mode == 0 ? 0.16f : g_mode == 1 ? 0.11f : 0.07f;

        /* Predicted foe future cell for aggressive cutoff */
        int fx = foe->gx + DX[foe->dir] * 4;
        int fy = foe->gy + DY[foe->dir] * 4;

        int best_d = me->dir;
        float best_score = -1e9f;
        int cands[3] = { me->dir, (me->dir + 1) & 3, (me->dir + 3) & 3 };

        for (int i = 0; i < 3; i++) {
            int d = cands[i];
            int cx = me->gx + DX[d];
            int cy = me->gy + DY[d];
            if (!cell_passable_for(me, cx, cy)) continue;

            int spc = flood_space(cx, cy, bfs_lim);
            float sc = (float)spc * 4.5f;

            /* Look-ahead runway length (prefer not hugging walls unless needed) */
            int run = 0;
            for (int s = 1; s <= 10; s++) {
                if (!cell_passable_for(me, me->gx + DX[d] * s, me->gy + DY[d] * s)) break;
                run++;
            }
            sc += (float)run * 2.2f;

            /* Neighbor openness */
            int open_nb = 0;
            for (int nb = 0; nb < 4; nb++)
                if (cell_passable_for(me, cx + DX[nb], cy + DY[nb])) open_nb++;
            sc += (float)open_nb * 3.5f;

            /* Slight preference to stay straight when safe so CPU doesn't zigzag wastefully */
            if (d == me->dir) sc += 3.0f;

            /* Seek cutoff toward foe's forward path when roomy */
            if (spc >= 24) {
                int dist_cut = abs(cx - fx) + abs(cy - fy);
                sc -= (float)dist_cut * (g_mode == 0 ? 0.25f : 0.45f);
            }

            /* Seek nearby power-ups when roomy */
            for (int p = 0; p < MAX_PUPS; p++) {
                if (!A->pups[p].active) continue;
                int dp = abs(cx - A->pups[p].gx) + abs(cy - A->pups[p].gy);
                if (dp < 16 && spc >= 20)
                    sc += (float)(16 - dp) * 1.4f;
            }

            /* Avoid head-on collision square */
            if (abs(cx - (foe->gx + DX[foe->dir])) + abs(cy - (foe->gy + DY[foe->dir])) == 0)
                sc -= 60.0f;

            /* Tiny deterministic jitter */
            sc += sp_rndf() * (g_mode == 0 ? 4.0f : 1.5f);

            if (sc > best_score) {
                best_score = sc;
                best_d = d;
            }
        }

        if (best_d != me->dir) {
            if (best_d == D_R) { out.dx = 1; out.pressed |= SP_RIGHT; }
            else if (best_d == D_L) { out.dx = -1; out.pressed |= SP_LEFT; }
            else if (best_d == D_D) { out.dy = 1; out.pressed |= SP_DOWN; }
            else if (best_d == D_U) { out.dy = -1; out.pressed |= SP_UP; }
        }
    }

    /* Turbo boost when racing foe in open lane */
    int dfoe = abs(me->gx - foe->gx) + abs(me->gy - foe->gy);
    if (!tight_ahead && me->boost > 0.35f && dfoe > 5 && dfoe < 16) {
        int run = 0;
        for (int s = 1; s <= 8; s++) {
            if (!cell_passable_for(me, me->gx + DX[me->dir] * s, me->gy + DY[me->dir] * s)) break;
            run++;
        }
        if (run >= 7) out.held |= SP_B;
    }

    return out;
}

/* ---- simulation step ------------------------------------------------------- */
static void queue_steer(bike_t *b, const sp_in_t *in)
{
    int want = -1;
    if (in->pressed & SP_RIGHT)      want = D_R;
    else if (in->pressed & SP_LEFT)  want = D_L;
    else if (in->pressed & SP_DOWN)  want = D_D;
    else if (in->pressed & SP_UP)    want = D_U;
    else if (in->dx > 0 && b->dir != D_R) want = D_R;
    else if (in->dx < 0 && b->dir != D_L) want = D_L;
    else if (in->dy > 0 && b->dir != D_D) want = D_D;
    else if (in->dy < 0 && b->dir != D_U) want = D_U;

    if (want >= 0 && want != b->dir && want != (b->dir ^ 2))
        b->queued = (int8_t)want;
}

static void explode_bike(int i)
{
    bike_t *b = &g_bike[i];
    const look_t *lk = &looks[g_mode];
    float wx = (float)cell_cx(b->gx);
    float wy = (float)cell_cy(b->gy);
    b->alive = false;
    emit_sparks(wx, wy, lk->p_main[i], 22, 130.0f, 2);
    emit_sparks(wx, wy, SP_GOLD, 12, 95.0f, 1);
    emit_ring(wx, wy, 36.0f, 0.55f, lk->p_main[i]);
    emit_ring(wx, wy, 20.0f, 0.35f, SP_WHITE);
    g_shake = 7.0f;
    g_flash = 0.55f;
    g_flash_col = lk->p_main[i];
    sfx_crash();
}

static void erase_trails_around(int gx, int gy)
{
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            int x = gx + dx, y = gy + dy;
            if (!in_bounds(x, y)) continue;
            int idx = cell_idx(x, y);
            if (A->grid[idx] == C_P1 || A->grid[idx] == C_P2) {
                A->grid[idx] = C_EMPTY;
                A->tdir[idx] = 0;
            }
        }
    }
    emit_sparks((float)cell_cx(gx), (float)cell_cy(gy), SP_GREEN, 6, 75.0f, 1);
    sfx_phase_cut();
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed; /* sp_core already called sp_seed(seed) */
    A = sp_alloc(sizeof(arena_t));
    g_mode = mode % 3;
    g_role = role;
    g_round = 1;
    g_wins[0] = g_wins[1] = 0;
    g_round_win = 0;
    g_match_win = 0;
    g_time = 0.0f;
    g_shake = 0.0f;
    g_flash = 0.0f;
    if (!A) return;
    init_round();
    sp_voice(SP_WV_PULSE);
}

static void start(int mode)
{
    start_mp(mode, -1, 0u);
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!A) return false;
    g_time += dt;

    /* Update visual particles & rings */
    if (g_shake > 0.0f) { g_shake -= dt * 18.0f; if (g_shake < 0.0f) g_shake = 0.0f; }
    if (g_flash > 0.0f) { g_flash -= dt * 2.4f; if (g_flash < 0.0f) g_flash = 0.0f; }
    for (int i = 0; i < MAX_SPARKS; i++) {
        spark_t *s = &A->sparks[i];
        if (s->life <= 0.0f) continue;
        s->x += s->vx * dt;
        s->y += s->vy * dt;
        s->vx *= (1.0f - 3.0f * dt);
        s->vy *= (1.0f - 3.0f * dt);
        s->life -= dt;
    }
    for (int i = 0; i < MAX_RINGS; i++) {
        ring_t *r = &A->rings[i];
        if (r->life <= 0.0f) continue;
        r->life -= dt;
        float u = 1.0f - sp_clampf(r->life / r->max_life, 0.0f, 1.0f);
        r->r = 3.0f + (r->max_r - 3.0f) * u;
    }
    for (int i = 0; i < MAX_PUPS; i++)
        if (A->pups[i].active) A->pups[i].pulse += dt;

    /* State machine */
    if (g_state == ST_COUNTDOWN) {
        /* Let players pre-buffer first turn during countdown */
        queue_steer(&g_bike[0], p1);
        if (g_role >= 0) queue_steer(&g_bike[1], p2);

        g_timer -= dt;
        int n = (int)ceilf(g_timer / 0.55f);
        if (n < g_cd_last && n >= 1) {
            g_cd_last = n;
            sp_voice(SP_WV_PULSE);
            sp_tone(n == 1 ? 880 : 660, 45);
        }
        if (g_timer <= 0.0f) {
            g_state = ST_PLAY;
            sp_voice(SP_WV_PULSE);
            sp_tone(1320, 75);
        }
        return true;
    }

    if (g_state == ST_ROUND_END) {
        g_timer -= dt;
        if (g_timer <= 0.0f) {
            if (g_wins[0] >= WIN_ROUNDS || g_wins[1] >= WIN_ROUNDS) {
                g_match_win = g_wins[0] >= WIN_ROUNDS ? 1 : 2;
                g_state = ST_MATCH_END;
                g_timer = 1.1f;
                sp_sfx_win();
            } else {
                if (g_round_win != 0) g_round++;
                init_round();
            }
        }
        return true;
    }

    if (g_state == ST_MATCH_END) {
        g_timer -= dt;
        return g_timer > 0.0f;
    }

    /* ST_PLAY */
    sp_in_t cpu_in;
    const sp_in_t *ins[2] = { p1, p2 };
    if (g_role < 0) {
        cpu_in = compute_cpu_input(dt);
        ins[1] = &cpu_in;
    }

    /* Power-up spawning */
    g_pup_t -= dt;
    if (g_pup_t <= 0.0f) {
        spawn_pup();
        g_pup_t = 5.2f + sp_rndf() * 2.5f;
    }

    const float base_spd = g_mode == 0 ? 13.5f : g_mode == 1 ? 14.5f : 15.6f;
    const look_t *lk = &looks[g_mode];

    /* Process input & advance both lightcycles */
    bool moved[2] = { false, false };
    int next_gx[2] = { g_bike[0].gx, g_bike[1].gx };
    int next_gy[2] = { g_bike[0].gy, g_bike[1].gy };
    bool was_air[2] = { false, false };

    for (int i = 0; i < 2; i++) {
        bike_t *b = &g_bike[i];
        const sp_in_t *in = ins[i];
        if (!b->alive) continue;

        if (b->turn_flash > 0.0f) b->turn_flash -= dt * 4.0f;
        if (b->jump_cd > 0.0f) { b->jump_cd -= dt; if (b->jump_cd < 0.0f) b->jump_cd = 0.0f; }
        if (b->phase_t > 0.0f) { b->phase_t -= dt; if (b->phase_t < 0.0f) b->phase_t = 0.0f; }

        /* Steering (cannot steer mid-jump) */
        if (b->jump_cells <= 0.0f)
            queue_steer(b, in);

        /* Over-Trace Jump (A press) */
        if ((in->pressed & SP_A) && b->jump_cd <= 0.0f && b->jump_cells <= 0.0f) {
            b->jump_total = 5.0f;
            b->jump_cells = 5.0f;
            b->jump_cd = 3.5f;
            b->queued = -1;
            sfx_jump();
            float wx = (float)cell_cx(b->gx), wy = (float)cell_cy(b->gy);
            emit_ring(wx, wy, 14.0f, 0.28f, SP_WHITE);
            emit_sparks(wx, wy, lk->p_main[i], 8, 70.0f, 1);
        }

        /* Turbo Boost (B hold) */
        if ((in->held & SP_B) && b->boost > 0.02f) {
            b->boosting = true;
            b->boost -= 0.56f * dt;
            if (b->boost <= 0.0f) {
                b->boost = 0.0f;
                b->boost_delay = 0.38f;
            }
            if (sp_rnd(3) == 0) {
                float px = sp_lerp((float)cell_cx(b->pgx), (float)cell_cx(b->gx), b->prog);
                float py = sp_lerp((float)cell_cy(b->pgy), (float)cell_cy(b->gy), b->prog);
                emit_sparks(px, py, i == 0 ? lk->p_core[0] : SP_GOLD, 1, 55.0f, 1);
            }
        } else {
            b->boosting = false;
            if (b->boost_delay > 0.0f) {
                b->boost_delay -= dt;
            } else if (b->boost < 1.0f) {
                b->boost += 0.24f * dt;
                if (b->boost > 1.0f) b->boost = 1.0f;
            }
        }

        float spd = base_spd * (b->boosting ? 1.62f : 1.0f) * (b->jump_cells > 0.0f ? 1.15f : 1.0f);
        b->prog += spd * dt;
        if (b->prog >= 1.0f) {
            b->prog -= 1.0f;
            if (b->prog > 0.99f) b->prog = 0.99f;

            /* Apply queued 90-degree turn cleanly on grid boundary */
            if (b->queued >= 0 && b->jump_cells <= 0.0f) {
                if (b->queued != b->dir && b->queued != (b->dir ^ 2)) {
                    b->dir = (uint8_t)b->queued;
                    b->turn_flash = 1.0f;
                    /* Crisp golden + white-hot solder sparks burst on every 90-degree turn! */
                    emit_sparks((float)cell_cx(b->gx), (float)cell_cy(b->gy), SP_GOLD, 6, 86.0f, 1);
                    emit_sparks((float)cell_cx(b->gx), (float)cell_cy(b->gy), SP_WHITE, 3, 62.0f, 1);
                    sfx_turn(i);
                }
                b->queued = -1;
            }

            /* Record outgoing connection on cell we are leaving (if grounded) */
            if (b->jump_cells <= 0.0f && in_bounds(b->gx, b->gy)) {
                A->tdir[cell_idx(b->gx, b->gy)] |= DBIT[b->dir];
            }

            was_air[i] = b->jump_cells > 0.0f;
            if (b->jump_cells > 0.0f) {
                b->jump_cells -= 1.0f;
                if (b->jump_cells < 0.0f) b->jump_cells = 0.0f;
            }

            b->pgx = b->gx;
            b->pgy = b->gy;
            next_gx[i] = b->gx + DX[b->dir];
            next_gy[i] = b->gy + DY[b->dir];
            moved[i] = true;
        }
    }

    /* Resolve movement & collisions simultaneously so head-on crashes are fair */
    bool crash[2] = { false, false };

    /* Simultaneous head-on same-cell check */
    if (moved[0] && moved[1] && next_gx[0] == next_gx[1] && next_gy[0] == next_gy[1]) {
        bool air0 = g_bike[0].jump_cells > 0.0f;
        bool air1 = g_bike[1].jump_cells > 0.0f;
        if (air0 == air1) {
            crash[0] = true;
            crash[1] = true;
        }
    }

    g_tick++;
    for (int i = 0; i < 2; i++) {
        if (!moved[i] || crash[i]) continue;
        bike_t *b = &g_bike[i];
        int gx = next_gx[i], gy = next_gy[i];

        if (!in_bounds(gx, gy)) {
            crash[i] = true;
            continue;
        }

        b->gx = (int8_t)gx;
        b->gy = (int8_t)gy;

        /* Airborne over-trace jump: flies cleanly over walls & IC chips! */
        if (b->jump_cells > 0.0f) {
            /* Still allow grabbing powerups while skimming over them */
            for (int p = 0; p < MAX_PUPS; p++) {
                if (A->pups[p].active && abs(gx - A->pups[p].gx) <= 1 && abs(gy - A->pups[p].gy) <= 1) {
                    A->pups[p].active = false;
                    if (A->pups[p].kind == PUP_CAP) { b->boost = 1.0f; b->jump_cd = 0.0f; }
                    else                            { b->phase_t = 2.4f; }
                    sp_sfx_pick();
                    emit_ring((float)cell_cx(gx), (float)cell_cy(gy), 18.0f, 0.35f,
                              A->pups[p].kind == PUP_CAP ? SP_GOLD : SP_GREEN);
                }
            }
            continue;
        }

        /* Landing spark puff when finishing a jump */
        if (was_air[i]) {
            emit_sparks((float)cell_cx(gx), (float)cell_cy(gy), lk->p_core[i], 6, 65.0f, 1);
            emit_ring((float)cell_cx(gx), (float)cell_cy(gy), 10.0f, 0.22f, lk->p_main[i]);
        }

        int idx = cell_idx(gx, gy);
        uint8_t occ = A->grid[idx];

        /* Check if hitting rival head directly */
        int foe = 1 - i;
        if (g_bike[foe].alive && g_bike[foe].jump_cells <= 0.0f &&
            gx == g_bike[foe].gx && gy == g_bike[foe].gy) {
            crash[0] = true;
            crash[1] = true;
            continue;
        }

        if (occ == C_CHIP) {
            crash[i] = true;
            continue;
        }
        if (occ == C_P1 || occ == C_P2) {
            if (b->phase_t > 0.0f) {
                erase_trails_around(gx, gy);
            } else {
                crash[i] = true;
                continue;
            }
        }

        /* Lay plasma trail */
        A->grid[idx] = (uint8_t)(i == 0 ? C_P1 : C_P2);
        A->tdir[idx] = was_air[i] ? 0 : DBIT[b->dir ^ 2];
        A->tage[idx] = g_tick;

        /* Check power-up pickup */
        for (int p = 0; p < MAX_PUPS; p++) {
            if (!A->pups[p].active) continue;
            if (abs(gx - A->pups[p].gx) <= 1 && abs(gy - A->pups[p].gy) <= 1) {
                A->pups[p].active = false;
                if (A->pups[p].kind == PUP_CAP) {
                    b->boost = 1.0f;
                    b->boost_delay = 0.0f;
                    b->jump_cd = 0.0f;
                } else {
                    b->phase_t = 2.4f;
                }
                sp_sfx_pick();
                px_t pc = A->pups[p].kind == PUP_CAP ? SP_GOLD : SP_GREEN;
                emit_ring((float)cell_cx(gx), (float)cell_cy(gy), 20.0f, 0.40f, pc);
                emit_sparks((float)cell_cx(gx), (float)cell_cy(gy), pc, 10, 80.0f, 1);
            }
        }
    }

    if (crash[0] || crash[1]) {
        if (crash[0]) explode_bike(0);
        if (crash[1]) explode_bike(1);
        if (crash[0] && crash[1]) {
            g_round_win = 0;
        } else if (crash[0]) {
            g_round_win = 2;
            g_wins[1]++;
        } else {
            g_round_win = 1;
            g_wins[0]++;
        }
        g_state = ST_ROUND_END;
        g_timer = 1.55f;
    }

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    static const sp_in_t zero;
    return update_mp(in, &zero, dt);
}

/* ---- drawing helpers ------------------------------------------------------- */
/* Crisp 3x5 micro-silkscreen glyph renderer for authentic etched PCB tags (U1, Q1, C1, X1, R1) */
static void draw_micro_char(int x, int y, char ch, px_t col)
{
    static const uint8_t G0[5] = { 7, 5, 5, 5, 7 }; /* 0 */
    static const uint8_t G1[5] = { 2, 6, 2, 2, 7 }; /* 1 */
    static const uint8_t G2[5] = { 7, 1, 7, 4, 7 }; /* 2 */
    static const uint8_t G3[5] = { 7, 1, 7, 1, 7 }; /* 3 */
    static const uint8_t G4[5] = { 5, 5, 7, 1, 1 }; /* 4 */
    static const uint8_t G5[5] = { 7, 4, 7, 1, 7 }; /* 5 */
    static const uint8_t GC[5] = { 7, 4, 4, 4, 7 }; /* C */
    static const uint8_t GQ[5] = { 7, 5, 5, 6, 3 }; /* Q */
    static const uint8_t GR[5] = { 7, 5, 7, 6, 5 }; /* R */
    static const uint8_t GU[5] = { 5, 5, 5, 5, 7 }; /* U */
    static const uint8_t GX[5] = { 5, 5, 2, 5, 5 }; /* X */
    const uint8_t *rows = NULL;
    switch (ch) {
    case '0': rows = G0; break;
    case '1': rows = G1; break;
    case '2': rows = G2; break;
    case '3': rows = G3; break;
    case '4': rows = G4; break;
    case '5': rows = G5; break;
    case 'C': rows = GC; break;
    case 'Q': rows = GQ; break;
    case 'R': rows = GR; break;
    case 'U': rows = GU; break;
    case 'X': rows = GX; break;
    default: return;
    }
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 3; c++)
            if (rows[r] & (1u << (2 - c)))
                sp_px(x + c, y + r, col);
}

static void draw_micro_tag(int cx, int cy, const char *tag, px_t col)
{
    int len = 0;
    while (tag[len] && len < 3) len++;
    if (len == 0) return;
    int tw = len * 4 - 1;
    int x0 = cx - tw / 2;
    int y0 = cy - 2;
    for (int i = 0; i < len; i++)
        draw_micro_char(x0 + i * 4, y0, tag[i], col);
}

static void draw_chip_raw(int x, int y, int w, int h, uint8_t kind, const char *tag, const look_t *lk)
{
    /* Crisp white/gold silkscreen courtyard corner brackets hugging the component */
    px_t silk_hi = sp_mix(lk->silk, SP_WHITE, 130);
    px_t pad_tin = sp_mix(lk->ic_pin, SP_WHITE, 75);
    px_t pad_lo  = sp_scale(lk->ic_pin, 155);

    /* Drop shadow on PCB */
    sp_dim_rect(x + 2, y + 2, w, h, 128);

    /* Gleaming tinned solder pads beneath each gull-wing pin + sculpted leads */
    if (kind == 0) {
        /* DIP IC: tinned solder pads + metallic gull-wing pins left & right */
        for (int py = y + 3; py < y + h - 2; py += 4) {
            /* tinned solder pads extending 1px past pin */
            sp_fill(x - 3, py - 1, 3, 4, pad_lo);
            sp_fill(x - 3, py,     3, 2, pad_tin);
            sp_px(x - 3, py, SP_WHITE);
            sp_fill(x + w, py - 1, 3, 4, pad_lo);
            sp_fill(x + w, py,     3, 2, pad_tin);
            sp_px(x + w + 2, py, SP_WHITE);
            /* metallic pin body */
            sp_fill(x - 2, py, 2, 2, lk->ic_pin);
            sp_fill(x + w, py, 2, 2, lk->ic_pin);
        }
        /* Top & bottom white/gold silkscreen courtyard rules */
        sp_fill(x - 1, y - 2, w + 2, 1, silk_hi);
        sp_fill(x - 1, y + h + 1, w + 2, 1, silk_hi);
        sp_px(x - 1, y - 1, silk_hi); sp_px(x + w, y - 1, silk_hi);
        sp_px(x - 1, y + h, silk_hi); sp_px(x + w, y + h, silk_hi);
    } else if (kind == 1) {
        /* QFP square die: tinned solder pads + pins on all 4 sides */
        for (int p = 3; p < w - 2; p += 4) {
            sp_fill(x + p - 1, y - 3, 4, 3, pad_lo);
            sp_fill(x + p,     y - 3, 2, 3, pad_tin);
            sp_px(x + p, y - 3, SP_WHITE);
            sp_fill(x + p - 1, y + h, 4, 3, pad_lo);
            sp_fill(x + p,     y + h, 2, 3, pad_tin);
            sp_px(x + p, y + h + 2, SP_WHITE);
            sp_fill(x + p, y - 2, 2, 2, lk->ic_pin);
            sp_fill(x + p, y + h, 2, 2, lk->ic_pin);
        }
        for (int p = 3; p < h - 2; p += 4) {
            sp_fill(x - 3, y + p - 1, 3, 4, pad_lo);
            sp_fill(x - 3, y + p,     3, 2, pad_tin);
            sp_px(x - 3, y + p, SP_WHITE);
            sp_fill(x + w, y + p - 1, 3, 4, pad_lo);
            sp_fill(x + w, y + p,     3, 2, pad_tin);
            sp_px(x + w + 2, y + p, SP_WHITE);
            sp_fill(x - 2, y + p, 2, 2, lk->ic_pin);
            sp_fill(x + w, y + p, 2, 2, lk->ic_pin);
        }
        /* Crisp 4-corner silkscreen L-brackets outside QFP pins */
        sp_fill(x - 3, y - 3, 3, 1, silk_hi); sp_fill(x - 3, y - 3, 1, 3, silk_hi);
        sp_fill(x + w, y - 3, 3, 1, silk_hi); sp_fill(x + w + 2, y - 3, 1, 3, silk_hi);
        sp_fill(x - 3, y + h + 2, 3, 1, silk_hi); sp_fill(x - 3, y + h, 1, 3, silk_hi);
        sp_fill(x + w, y + h + 2, 3, 1, silk_hi); sp_fill(x + w + 2, y + h, 1, 3, silk_hi);
    } else {
        /* SMD capacitor / crystal: tinned end landing pads + metallic end caps */
        sp_fill(x - 2, y, 4, h, pad_lo);
        sp_fill(x - 2, y + 1, 4, h - 2, lk->pin_gold);
        sp_fill(x - 2, y + 1, 1, h - 2, SP_WHITE);
        sp_fill(x + w - 2, y, 4, h, pad_lo);
        sp_fill(x + w - 2, y + 1, 4, h - 2, lk->pin_gold);
        sp_fill(x + w + 1, y + 1, 1, h - 2, SP_WHITE);
        /* Top & bottom silkscreen courtyard frame */
        sp_fill(x, y - 1, w, 1, silk_hi);
        sp_fill(x, y + h, w, 1, silk_hi);
    }

    /* 3D beveled dark epoxy body */
    px_t body = kind == 2 ? sp_mix(lk->ic_body, lk->pin_shade, 95) : lk->ic_body;
    sp_bevel(x, y, w, h, body, 2);

    /* Crisp white/gold silkscreen inner border, Pin-1 chamfer/triangle & laser-etched tag */
    if (kind < 2) {
        /* Pin-1 top-left chamfered triangle marker */
        sp_tri(x + 2, y + 2, x + 6, y + 2, x + 2, y + 6, SP_GOLD);
        sp_px(x + 3, y + 3, SP_WHITE);
        if (w >= 16 && h >= 16)
            sp_frame(x + 3, y + 3, w - 6, h - 6, sp_scale(silk_hi, 75));
        /* Etched component reference (U1, Q1, etc.) centered on epoxy body */
        draw_micro_tag(x + w / 2 + 1, y + h / 2 + 1, tag, sp_mix(lk->silk, SP_WHITE, 90));
    } else {
        /* Polarity stripe + etched component reference (C1, X1, R1) */
        sp_fill(x + 3, y + 2, w - 6, h - 4, sp_mix(body, lk->rim_hi, 24));
        sp_fill(x + 3, y + 2, 2, h - 4, lk->pin_gold);
        draw_micro_tag(x + w / 2 + 2, y + h / 2, tag, sp_mix(lk->silk, SP_WHITE, 120));
    }
}

static void draw_chip(const chip_t *c, const look_t *lk, int sx, int sy)
{
    int x = OX + c->gx * CELL + sx;
    int y = OY + c->gy * CELL + sy;
    int w = c->gw * CELL;
    int h = c->gh * CELL;
    draw_chip_raw(x, y, w, h, c->kind, c->tag, lk);
}

static void draw_lightcycle(int cx, int cy, int dir, int who, float jump_h, bool boosting,
                            bool phasing, float turn_flash, const look_t *lk)
{
    px_t main_c = lk->p_main[who];
    px_t core_c = lk->p_core[who];
    if (phasing) {
        main_c = SP_GREEN;
        core_c = SP_WHITE;
    } else if (turn_flash > 0.05f) {
        main_c = sp_mix(main_c, SP_WHITE, (int)(turn_flash * 140.0f));
    }

    /* Ground shadow when jumping over traces */
    if (jump_h > 0.5f) {
        int sr = 4 + (int)(jump_h * 0.12f);
        sp_shadow_ellipse(cx, cy + 1, sr, 3, 120);
    }

    int by = cy - (int)jump_h;

    /* Subtle additive plasma aura around bike */
    sp_disc_add(cx, by, boosting ? 8 : 5, sp_scale(lk->p_halo[who], boosting ? 190 : 125));

    /* Sleek directional Tron lightcycle with twin glowing wheel rims & plasma tail-cone */
    const px_t hull = RGB(20, 28, 42);
    const px_t hull_hi = RGB(74, 96, 130);
    int tail_len = boosting ? 11 : 6;

    if (dir == D_R || dir == D_L) {
        int f = dir == D_R ? 1 : -1;
        /* Bright tapered plasma tail-cone */
        sp_line_add(cx - f * 4, by - 1, cx - f * (4 + tail_len / 2), by, main_c);
        sp_line_add(cx - f * 4, by + 1, cx - f * (4 + tail_len / 2), by, main_c);
        sp_line_add(cx - f * 4, by, cx - f * (4 + tail_len), by, boosting ? SP_WHITE : core_c);

        /* Armored twin wheel housings with glowing wheel rims */
        sp_fill(cx - 5, by - 3, 4, 7, hull);
        sp_fill(cx + 2, by - 3, 4, 7, hull);
        sp_fill(cx - 4, by - 2, 2, 5, main_c);
        sp_fill(cx + 3, by - 2, 2, 5, main_c);
        sp_fill(cx - 4, by - 1, 1, 3, core_c);
        sp_fill(cx + 3, by - 1, 1, 3, core_c);

        /* Sleek sculpted canopy & bright nose visor */
        sp_fill(cx - 3, by - 2, 7, 5, hull);
        sp_fill(cx - 2, by - 2, 5, 1, hull_hi);
        sp_fill(cx - 2, by - 1, 5, 3, main_c);
        sp_fill(cx + f * 2, by - 1, 2, 3, core_c);
        sp_px(cx + f * 4, by, SP_WHITE);
        sp_px_add(cx + f * 5, by, core_c);
    } else {
        int f = dir == D_D ? 1 : -1;
        /* Bright tapered plasma tail-cone */
        sp_line_add(cx - 1, by - f * 4, cx, by - f * (4 + tail_len / 2), main_c);
        sp_line_add(cx + 1, by - f * 4, cx, by - f * (4 + tail_len / 2), main_c);
        sp_line_add(cx, by - f * 4, cx, by - f * (4 + tail_len), boosting ? SP_WHITE : core_c);

        /* Armored twin wheel housings with glowing wheel rims */
        sp_fill(cx - 3, by - 5, 7, 4, hull);
        sp_fill(cx - 3, by + 2, 7, 4, hull);
        sp_fill(cx - 2, by - 4, 5, 2, main_c);
        sp_fill(cx - 2, by + 3, 5, 2, main_c);
        sp_fill(cx - 1, by - 4, 3, 1, core_c);
        sp_fill(cx - 1, by + 3, 3, 1, core_c);

        /* Sleek sculpted canopy & bright nose visor */
        sp_fill(cx - 2, by - 3, 5, 7, hull);
        sp_fill(cx - 2, by - 2, 1, 5, hull_hi);
        sp_fill(cx - 1, by - 2, 3, 5, main_c);
        sp_fill(cx - 1, by + f * 2, 3, 2, core_c);
        sp_px(cx, by + f * 4, SP_WHITE);
        sp_px_add(cx, by + f * 5, core_c);
    }

    /* Crisp turn-corner solder flash glint */
    if (turn_flash > 0.35f) {
        int g = (int)(turn_flash * 5.0f);
        sp_line_add(cx - g, by, cx + g, by, SP_GOLD);
        sp_line_add(cx, by - g, cx, by + g, SP_GOLD);
        sp_px(cx, by, SP_WHITE);
    }

    if (phasing) {
        int pr = 6 + ((int)(g_time * 12.0f) & 1);
        sp_circle_add(cx, by, pr, sp_scale(SP_GREEN, 160));
    }
}

/* Subtle hatched copper ground-pour triangular accents in PCB corners */
static void draw_ground_pour_corners(int bx, int by, int pw, int ph, px_t col)
{
    const int sz = 22;
    for (int d = 4; d <= sz; d += 4) {
        /* Top-left */
        sp_line(bx + 2, by + d, bx + d, by + 2, col);
        /* Top-right */
        sp_line(bx + pw - 3, by + d, bx + pw - 1 - d, by + 2, col);
        /* Bottom-left */
        sp_line(bx + 2, by + ph - 1 - d, bx + d, by + ph - 3, col);
        /* Bottom-right */
        sp_line(bx + pw - 3, by + ph - 1 - d, bx + pw - 1 - d, by + ph - 3, col);
    }
}

static void draw_pup(const pup_t *p, int sx, int sy)
{
    int cx = cell_cx(p->gx) + sx;
    int cy = cell_cy(p->gy) + sy;
    float s = 0.5f + 0.5f * sp_sin(p->pulse * 6.0f);
    if (p->kind == PUP_CAP) {
        /* Gold Capacitor: glowing golden cylinder with dual leads */
        sp_disc_add(cx, cy, 7 + (int)(s * 2.0f), sp_scale(SP_GOLD, 95));
        sp_fill(cx - 4, cy - 3, 9, 7, RGB(96, 66, 18));
        sp_fill(cx - 3, cy - 2, 7, 5, SP_GOLD);
        sp_fill(cx - 2, cy - 2, 2, 5, SP_WHITE);
        sp_fill(cx - 5, cy - 1, 1, 3, RGB(214, 224, 232));
        sp_fill(cx + 5, cy - 1, 1, 3, RGB(214, 224, 232));
    } else {
        /* Emerald Phase Diode: diamond crystal with glowing emerald core */
        sp_disc_add(cx, cy, 7 + (int)(s * 2.0f), sp_scale(SP_GREEN, 95));
        int16_t xy[8] = {
            (int16_t)cx, (int16_t)(cy - 5),
            (int16_t)(cx + 5), (int16_t)cy,
            (int16_t)cx, (int16_t)(cy + 5),
            (int16_t)(cx - 5), (int16_t)cy,
        };
        sp_poly_fill(xy, 4, SP_GREEN);
        sp_poly(xy, 4, SP_WHITE);
        sp_fill(cx - 1, cy - 1, 3, 3, SP_WHITE);
    }
}

static void draw(void)
{
    const look_t *lk = &looks[g_mode];
    sp_vgrad(0, 0, SP_W, SP_H, lk->bg_top, lk->bg_bot);
    if (!A) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }

    int sx = 0, sy = 0;
    if (g_shake > 0.2f) {
        sx = (int)lroundf(sp_sin(g_time * 55.0f) * g_shake);
        sy = (int)lroundf(sp_cos(g_time * 49.0f) * g_shake);
    }

    /* Beveled PCB frame + gold edge-connector pin fingers at top & bottom */
    int bx = OX + sx, by = OY + sy;
    sp_fill(bx - 2, by - 2, PW + 4, PH + 4, lk->rim_lo);
    sp_frame(bx - 2, by - 2, PW + 4, PH + 4, lk->rim_hi);
    sp_frame(bx - 1, by - 1, PW + 2, PH + 2, sp_scale(lk->rim_hi, 145));

    /* Beveled gold edge-connector fingers strictly clear of 42px round corners (x = 36..200) */
    for (int px = 36; px <= 200; px += 8) {
        /* Top beveled gold finger */
        sp_fill(px + sx - 1, by - 5, 6, 4, lk->rim_lo);
        sp_fill(px + sx, by - 4, 4, 3, lk->pin_gold);
        sp_fill(px + sx + 1, by - 5, 2, 1, SP_WHITE);
        sp_fill(px + sx, by - 4, 1, 3, sp_mix(lk->pin_gold, SP_WHITE, 120));
        sp_fill(px + sx + 3, by - 4, 1, 3, lk->pin_shade);
        /* Bottom beveled gold finger */
        sp_fill(px + sx - 1, by + PH + 1, 6, 4, lk->rim_lo);
        sp_fill(px + sx, by + PH + 1, 4, 3, lk->pin_gold);
        sp_fill(px + sx, by + PH + 1, 1, 3, sp_mix(lk->pin_gold, SP_WHITE, 120));
        sp_fill(px + sx + 3, by + PH + 1, 1, 3, lk->pin_shade);
        sp_fill(px + sx + 1, by + PH + 4, 2, 1, lk->pin_shade);
    }

    /* Solder-mask board gradient */
    sp_vgrad(bx, by, PW, PH, lk->board_a, lk->board_b);

    /* Subtle hatched copper ground-pour corner accents */
    draw_ground_pour_corners(bx, by, PW, PH, sp_mix(lk->board_a, lk->trace, 108));

    /* Subtle etched copper grid (every 6 cells = 24px) */
    for (int x = bx + 24; x < bx + PW; x += 24)
        sp_fill(x, by, 1, PH, lk->board_grid);
    for (int y = by + 24; y < by + PH; y += 24)
        sp_fill(bx, y, PW, 1, lk->board_grid);

    /* Etched copper routing traces with 45-degree bends */
    for (int i = 0; i < A->ntraces; i++) {
        const trace_t *t = &A->traces[i];
        sp_line(t->x0 + sx, t->y0 + sy, t->x1 + sx, t->y1 + sy, lk->trace);
        sp_line(t->x1 + sx, t->y1 + sy, t->x2 + sx, t->y2 + sy, lk->trace);
    }
    /* Plated copper vias */
    for (int i = 0; i < A->nvias; i++) {
        const via_t *v = &A->vias[i];
        sp_disc(v->x + sx, v->y + sy, v->r, lk->via_ring);
        sp_px(v->x + sx, v->y + sy, lk->via_hole);
    }

    /* Raised 3D IC chips / capacitors */
    for (int i = 0; i < A->nchips; i++)
        draw_chip(&A->chips[i], lk, sx, sy);

    /* Luminous plasma light-trails: fast direct scan/fill for high FPS */
    const px_t t_main[2] = { lk->p_main[0], lk->p_main[1] };
    const px_t t_core[2] = { lk->p_core[0], lk->p_core[1] };
    const px_t t_halo[2] = { sp_scale(lk->p_halo[0], 115), sp_scale(lk->p_halo[1], 115) };
    int pulse_wave = (int)(g_time * 28.0f);

    for (int gy = 0; gy < GH; gy++) {
        int py = by + gy * CELL;
        const uint8_t *row = &A->grid[gy * GW];
        const uint8_t *rdir = &A->tdir[gy * GW];
        const uint16_t *rage = &A->tage[gy * GW];
        for (int gx = 0; gx < GW; gx++) {
            uint8_t v = row[gx];
            if (v != C_P1 && v != C_P2) continue;
            int w = v - 1;
            int px = bx + gx * CELL;
            uint8_t d = rdir[gx];
            /* Subtle additive halo around trace cell */
            sp_fill_add(px - 1, py - 1, CELL + 2, CELL + 2, t_halo[w]);
            /* Main luminous trace wall */
            sp_fill(px, py, CELL, CELL, t_main[w]);
            /* Bright white-hot plasma core connected along trail direction */
            px_t cc = ((int)(g_tick - rage[gx]) < 4 || ((rage[gx] + pulse_wave) & 15) == 0)
                      ? SP_WHITE : t_core[w];
            sp_fill(px + 1, py + 1, 2, 2, cc);
            if (d & B_R) sp_fill(px + 3, py + 1, 1, 2, cc);
            if (d & B_L) sp_fill(px,     py + 1, 1, 2, cc);
            if (d & B_D) sp_fill(px + 1, py + 3, 2, 1, cc);
            if (d & B_U) sp_fill(px + 1, py,     2, 1, cc);
        }
    }

    /* Power-ups on PCB pads */
    for (int i = 0; i < MAX_PUPS; i++)
        if (A->pups[i].active) draw_pup(&A->pups[i], sx, sy);

    /* Lightcycles (interpolated smoothly between cells) */
    for (int i = 0; i < 2; i++) {
        const bike_t *b = &g_bike[i];
        if (!b->alive) continue;
        float cx = sp_lerp((float)cell_cx(b->pgx), (float)cell_cx(b->gx), b->prog) + (float)sx;
        float cy = sp_lerp((float)cell_cy(b->pgy), (float)cell_cy(b->gy), b->prog) + (float)sy;
        float jh = 0.0f;
        if (b->jump_cells > 0.0f && b->jump_total > 0.0f) {
            float u = 1.0f - (b->jump_cells - (1.0f - b->prog)) / b->jump_total;
            u = sp_clampf(u, 0.0f, 1.0f);
            jh = sp_sin(u * SP_PI) * 14.0f;
        }
        draw_lightcycle((int)lroundf(cx), (int)lroundf(cy), b->dir, i, jh,
                        b->boosting, b->phase_t > 0.0f, b->turn_flash, lk);
    }

    /* Shockwave rings & solder sparks */
    for (int i = 0; i < MAX_RINGS; i++) {
        const ring_t *r = &A->rings[i];
        if (r->life <= 0.0f) continue;
        int alpha = (int)(sp_clampf(r->life / r->max_life, 0.0f, 1.0f) * 230.0f);
        sp_circle_add((int)r->x + sx, (int)r->y + sy, (int)r->r, sp_scale(r->col, alpha));
    }
    for (int i = 0; i < MAX_SPARKS; i++) {
        const spark_t *s = &A->sparks[i];
        if (s->life <= 0.0f) continue;
        int a = (int)(sp_clampf(s->life / s->max_life, 0.0f, 1.0f) * 255.0f);
        px_t c = sp_scale(s->col, a);
        int px = (int)s->x + sx, py = (int)s->y + sy;
        if (s->size > 1) sp_fill_add(px - 1, py - 1, 2, 2, c);
        else             sp_px_add(px, py, c);
    }

    if (g_flash > 0.02f)
        sp_fill_add(bx, by, PW, PH, sp_scale(g_flash_col, (int)(g_flash * 120.0f)));

    /* Top HUD row: P1 / P2 (or CPU) / RND with glowing round-win pips */
    char v1[8], v2[8], v3[12];
    strcpy(v1, sp_fmt("%d", g_wins[0]));
    strcpy(v2, sp_fmt("%d", g_wins[1]));
    strcpy(v3, sp_fmt("%d", g_round));
    sp_hud_row(g_role == 0 ? "P1*" : "P1", v1,
               g_role < 0 ? "CPU" : (g_role == 1 ? "P2*" : "P2"), v2,
               "RND", v3);

    /* Round-win pips (3 dots per player) tucked cleanly inside HUD boxes */
    for (int p = 0; p < 2; p++) {
        int hx = p == 0 ? 44 : 114;
        for (int k = 0; k < WIN_ROUNDS; k++) {
            int dx = hx + k * 11;
            int dy = 30;
            if (k < g_wins[p]) {
                sp_disc_add(dx, dy, 4, lk->p_halo[p]);
                sp_disc(dx, dy, 3, lk->p_main[p]);
                sp_px(dx - 1, dy - 1, SP_WHITE);
            } else {
                sp_circle(dx, dy, 3, sp_scale(lk->p_main[p], 90));
            }
        }
    }

    /* Bottom compact BOOST & JUMP gauges (x = 44..196, y = 268..274: 100% clear of 42px corners) */
    {
        int me = g_role == 1 ? 1 : 0;
        const bike_t *mb = &g_bike[me];
        px_t mc = lk->p_main[me];
        /* Left: Turbo Boost gauge */
        sp_text(SP_F_S, 44, 267, "B", mb->boosting ? SP_WHITE : mc);
        sp_bar(54, 269, 60, 5, mb->boost, mb->boosting ? SP_GOLD : mc);
        /* Right: Over-Trace Jump readiness gauge */
        float jfrac = 1.0f - sp_clampf(mb->jump_cd / 3.5f, 0.0f, 1.0f);
        px_t jc = jfrac >= 0.99f ? SP_GREEN : SP_MUTED;
        sp_text(SP_F_S, 126, 267, "A", jc);
        sp_bar(136, 269, 60, 5, jfrac, jc);
    }

    /* Center banners for countdown & round verdicts */
    if (g_state == ST_COUNTDOWN) {
        int n = (int)ceilf(g_timer / 0.55f);
        if (n < 1) n = 1;
        if (n > 3) n = 3;
        sp_banner(SP_W / 2, 134, sp_fmt("ROUND %d", g_round), sp_th.bright);
        sp_banner(SP_W / 2, 160, sp_fmt("%d", n), SP_GOLD);
    } else if (g_state == ST_ROUND_END) {
        const char *msg = g_round_win == 0 ? "HEAD-ON DRAW!" :
                          g_round_win == 1 ? (g_role == 0 ? "YOU SCORE!" : "P1 SCORES!") :
                                             (g_role == 1 ? "YOU SCORE!" : (g_role < 0 ? "CPU SCORES!" : "P2 SCORES!"));
        px_t mc = g_round_win == 0 ? SP_GOLD : lk->p_main[g_round_win - 1];
        sp_banner(SP_W / 2, 142, msg, mc);
    } else if (g_state == ST_MATCH_END) {
        bool i_won = (g_role == 1) ? (g_match_win == 2) : (g_match_win == 1);
        const char *msg = i_won ? "YOU WIN!" : (g_match_win == 1 ? "P1 WINS!" : (g_role < 0 ? "CPU WINS!" : "P2 WINS!"));
        sp_banner(SP_W / 2, 142, msg, i_won ? SP_GREEN : lk->p_main[g_match_win - 1]);
    }
}

static int32_t score(void)
{
    return g_role == 1 ? g_wins[1] : g_wins[0];
}

static const char *verdict(void)
{
    if (g_role == 0) return g_match_win == 1 ? "YOU WIN!" : "P2 WINS!";
    if (g_role == 1) return g_match_win == 2 ? "YOU WIN!" : "P1 WINS!";
    return g_match_win == 1 ? "CIRCUIT MASTER" : "SHORT CIRCUIT";
}

/* ---- Launcher Icon: Miniature PCB Lightcycle Duel (strictly clipped) ------- */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const look_t *lk = &looks[m];

    /* Clipped strictly inside [cx-99..cx+99, cy-49..cy+49] */
    int x0 = cx - 99, y0 = cy - 49, w = 198, h = 98;
    sp_vgrad(x0, y0, w, h, lk->board_a, lk->board_b);

    /* Subtle PCB pitch grid + hatched copper ground-pour corners */
    for (int x = x0 + 18; x < x0 + w; x += 20)
        sp_fill(x, y0, 1, h, lk->board_grid);
    for (int y = y0 + 16; y < y0 + h; y += 20)
        sp_fill(x0, y, w, 1, lk->board_grid);
    draw_ground_pour_corners(x0, y0, w, h, sp_mix(lk->board_a, lk->trace, 108));

    /* Etched copper traces & plated vias */
    sp_line(x0 + 8, y0 + 18, x0 + 46, y0 + 18, lk->trace);
    sp_line(x0 + 46, y0 + 18, x0 + 62, y0 + 34, lk->trace);
    sp_line(x0 + 190, y0 + 78, x0 + 150, y0 + 78, lk->trace);
    sp_line(x0 + 150, y0 + 78, x0 + 134, y0 + 62, lk->trace);
    sp_line(x0 + 10, y0 + 80, x0 + 52, y0 + 80, lk->trace);
    sp_disc(x0 + 12, y0 + 18, 2, lk->via_ring); sp_px(x0 + 12, y0 + 18, lk->via_hole);
    sp_disc(x0 + 186, y0 + 78, 2, lk->via_ring); sp_px(x0 + 186, y0 + 78, lk->via_hole);
    sp_disc(x0 + 14, y0 + 80, 2, lk->via_ring); sp_px(x0 + 14, y0 + 80, lk->via_hole);

    /* Beveled gold edge-connector pin fingers along bottom */
    for (int px = x0 + 14; px <= x0 + w - 18; px += 10) {
        sp_fill(px, y0 + h - 5, 5, 5, lk->pin_gold);
        sp_fill(px, y0 + h - 5, 5, 1, SP_WHITE);
        sp_fill(px, y0 + h - 4, 1, 4, sp_mix(lk->pin_gold, SP_WHITE, 110));
        sp_fill(px + 4, y0 + h - 4, 1, 4, lk->pin_shade);
    }

    /* Central 3D beveled IC chip with tinned solder pads, silkscreen & etched U1 tag */
    draw_chip_raw(cx - 18, cy - 13, 36, 26, 0, "U1", lk);

    /* Animated glowing light-trails weaving around the central IC chip */
    float u = fmodf(t * 0.42f, 1.0f);
    /* P1 trail: left -> up -> right across top -> diving down */
    int p1_x[4] = { cx - 82, cx - 44, cx - 44, cx + 38 };
    int p1_y[4] = { cy + 20, cy + 20, cy - 28, cy - 28 };
    int p1_e = (int)(u * 3.0f);
    float p1_f = u * 3.0f - (float)p1_e;
    int b1x = p1_x[0], b1y = p1_y[0], b1d = D_R;
    for (int s = 0; s < 3; s++) {
        int sx0 = p1_x[s], sy0 = p1_y[s], sx1 = p1_x[s + 1], sy1 = p1_y[s + 1];
        if (s < p1_e) {
            sp_glow_line(sx0, sy0, sx1, sy1, lk->p_main[0]);
            sp_line(sx0, sy0, sx1, sy1, lk->p_core[0]);
        } else if (s == p1_e) {
            b1x = sx0 + (int)((float)(sx1 - sx0) * p1_f);
            b1y = sy0 + (int)((float)(sy1 - sy0) * p1_f);
            b1d = (sx1 > sx0) ? D_R : (sy1 < sy0 ? D_U : D_D);
            sp_glow_line(sx0, sy0, b1x, b1y, lk->p_main[0]);
            sp_line(sx0, sy0, b1x, b1y, lk->p_core[0]);
        }
    }

    /* P2 trail: right -> down -> left under chip */
    int p2_x[4] = { cx + 82, cx + 44, cx + 44, cx - 36 };
    int p2_y[4] = { cy - 16, cy - 16, cy + 28, cy + 28 };
    int p2_e = (int)(u * 3.0f);
    float p2_f = u * 3.0f - (float)p2_e;
    int b2x = p2_x[0], b2y = p2_y[0], b2d = D_L;
    for (int s = 0; s < 3; s++) {
        int sx0 = p2_x[s], sy0 = p2_y[s], sx1 = p2_x[s + 1], sy1 = p2_y[s + 1];
        if (s < p2_e) {
            sp_glow_line(sx0, sy0, sx1, sy1, lk->p_main[1]);
            sp_line(sx0, sy0, sx1, sy1, lk->p_core[1]);
        } else if (s == p2_e) {
            b2x = sx0 + (int)((float)(sx1 - sx0) * p2_f);
            b2y = sy0 + (int)((float)(sy1 - sy0) * p2_f);
            b2d = (sx1 < sx0) ? D_L : (sy1 > sy0 ? D_D : D_U);
            sp_glow_line(sx0, sy0, b2x, b2y, lk->p_main[1]);
            sp_line(sx0, sy0, b2x, b2y, lk->p_core[1]);
        }
    }

    /* Turn spark bursts at active corners */
    for (int k = 0; k < 4; k++) {
        float ang = t * 5.0f + (float)k * 1.57f;
        int dx = (int)(sp_cos(ang) * 4.5f), dy = (int)(sp_sin(ang) * 4.5f);
        if (p1_e >= 1) sp_px_add(p1_x[1] + dx, p1_y[1] + dy, SP_GOLD);
        if (p2_e >= 1) sp_px_add(p2_x[1] + dx, p2_y[1] + dy, SP_GOLD);
    }

    draw_lightcycle(b1x, b1y, b1d, 0, 0.0f, true, false, 0.0f, lk);
    draw_lightcycle(b2x, b2y, b2d, 1, 0.0f, true, false, 0.0f, lk);
}

/* ---- Boot Parade Mascot: Glowing Cyan Lightcycle (fixed RGB only, no sp_th) - */
static void mascot(int x, int y, float t)
{
    const px_t cyan   = RGB(40, 228, 255);
    const px_t core   = RGB(226, 254, 255);
    const px_t halo   = RGB(18, 112, 168);
    const px_t hull   = RGB(24, 34, 52);
    const px_t hullhi = RGB(68, 92, 128);
    const px_t gold   = RGB(255, 204, 56);

    int bob = (int)(sp_sin(t * 14.0f) * 1.2f);
    int by = y - 8 + bob;

    /* Luminous trailing plasma beam behind rear wheel */
    sp_fill_add(x - 24, by - 1, 14, 5, sp_scale(halo, 140));
    sp_fill(x - 22, by, 12, 3, cyan);
    sp_fill(x - 20, by + 1, 10, 1, core);

    /* Crackling solder sparks off the tail */
    for (int k = 0; k < 4; k++) {
        float phase = fmodf(t * 3.8f + (float)k * 0.27f, 1.0f);
        int sx = x - 11 - (int)(phase * 14.0f);
        int sy = by + (int)(sp_sin((float)k * 2.1f + t * 9.0f) * 4.5f * phase);
        sp_px_add(sx, sy, (k & 1) ? gold : core);
    }

    /* Soft underglow */
    sp_ellipse_add(x, by + 5, 11, 3, sp_scale(halo, 165));

    /* Rear & front energy wheels */
    sp_disc(x - 7, by + 2, 5, hull);
    sp_circle(x - 7, by + 2, 4, cyan);
    sp_disc(x - 7, by + 2, 2, gold);

    sp_disc(x + 8, by + 2, 5, hull);
    sp_circle(x + 8, by + 2, 4, cyan);
    sp_disc(x + 8, by + 2, 2, gold);

    /* Sleek aerodynamic cowling */
    sp_rrect(x - 8, by - 5, 18, 7, 3, hull);
    sp_fill(x - 6, by - 4, 13, 2, hullhi);
    sp_fill(x - 7, by - 1, 15, 2, cyan);
    sp_fill(x - 2, by - 1, 9, 1, core);

    /* Rider helmet visor & front headlight */
    sp_disc(x - 1, by - 7, 3, hull);
    sp_fill(x, by - 8, 3, 2, core);
    sp_disc_add(x + 13, by, 4, sp_scale(cyan, 160));
    sp_px(x + 12, by, SP_WHITE);
}

const sp_game_t game_circuit = {
    .name = "CIRCUIT CLASH",
    .sub = "PCB LIGHTCYCLE DUEL",
    .pal = pal,
    .ui = SP_UI_BLOCK,
    .song = &song,
    .help = {
        "STICK: STEER   A: JUMP WALL",
        "B (HOLD): TURBO BOOST",
        "FIRST TO 3 ROUNDS WINS",
    },
    .unit = " WINS",
    .decimals = 0,
    .start = start,
    .update = update,
    .draw = draw,
    .score = score,
    .verdict = verdict,
    .icon = icon,
    .mascot = mascot,
    .modes = { "EMERALD", "SILICON", "COPPER" },
    .start_mp = start_mp,
    .update_mp = update_mp,
};
