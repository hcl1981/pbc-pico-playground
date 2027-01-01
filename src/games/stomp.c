/* stomp.c -- STOMP GLADE: 2-Player Jump 'n Bump Forest Glade Diorama.
 *
 * Two plump woodland bunnies (P1 Cream-White with Sky-Blue scarf, P2 Cinnamon-Russet
 * with Crimson scarf) leap across a lush 320 x 240 parallax forest diorama with
 * mossy ledges, timber logs, slippery frost ice, springy spotted toadstool mushrooms,
 * and a sparkling brook below. Bounce on your rival's head to score a Stomp — first
 * to 7 stomps wins!
 *
 * Supports Solo vs Smart CPU (role == -1) and deterministic 2P USB-C Link lockstep
 * (role == 0 Host/P1, role == 1 Join/P2) with personalized per-handheld cameras and
 * crisp off-screen rival arrows.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "../sp.h"

#define WW          320.0f
#define WH          240.0f
#define VIEW_Y      44          /* viewport top below sp_hud_row */
#define VIEW_W      240
#define VIEW_H      (SP_H - VIEW_Y) /* 236 */
#define WATER_Y     212.0f
#define FLOOR_Y     234.0f
#define GOAL_STOMPS 7

#define MAX_PLATS   14
#define MAX_SHROOMS 4
#define MAX_PARTS   96
#define MAX_MOTES   28
#define MAX_POPS    6
#define MAX_RIPPLES 8

enum {
    PT_MOSS   = 0,              /* mossy earth / foliage bank */
    PT_LOG    = 1,              /* carved timber log bridge */
    PT_ICE    = 2,              /* slippery glacial ice ledge (FROST) */
};

enum {
    ST_INTRO = 0,
    ST_PLAY  = 1,
    ST_OVER  = 2,
};

typedef struct {
    float x, y, w, h;
    uint8_t type;
    bool solid_full;            /* true = full AABB bank, false = one-way top platform */
} plat_t;

typedef struct {
    float x, y;                 /* center-bottom on platform */
    float r;                    /* cap half-width */
    float squish;               /* > 0 bouncy spring animation */
} shroom_t;

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t kind;               /* 0=fur puff, 1=star, 2=water drop, 3=dust */
    uint8_t sz;
} part_t;

typedef struct {
    float x, y, vx, vy, ph;
    uint8_t sz;
} mote_t;

typedef struct {
    float x, y, life, max_life;
    const char *text;
    px_t col;
} pop_t;

typedef struct {
    float x, life, max_life;
} ripple_t;

typedef struct {
    float x, y;                 /* bottom-center of bunny feet */
    float vx, vy;
    int8_t facing;              /* -1 left, +1 right */
    bool grounded;
    bool on_ice;
    bool in_water;
    bool diving;
    bool alive;
    float coyote;               /* forgiving ledge-jump timer */
    float jump_buf;             /* forgiving early-press jump buffer */
    float dive_cd;
    float invuln;
    float respawn_t;
    float run_ph;
    float squash;               /* +stretch on jump, -squash on land */
    float ear_lag;
} bunny_t;

typedef struct {
    plat_t   plats[MAX_PLATS];
    int      nplats;
    shroom_t shrooms[MAX_SHROOMS];
    int      nshrooms;
    part_t   parts[MAX_PARTS];
    mote_t   motes[MAX_MOTES];
    pop_t    pops[MAX_POPS];
    ripple_t ripples[MAX_RIPPLES];
} world_t;

static world_t *W;

/* Compact static game state (< 1 KB) */
static int     g_mode;          /* 0=GLADE, 1=AUTUMN, 2=FROST */
static int     g_role;          /* -1=Solo CPU, 0=Host(P1), 1=Join(P2) */
static int     g_state;
static int     g_stomps[2];
static int     g_winner;        /* 1=P1, 2=P2 */
static float   g_time;
static float   g_match_t;
static float   g_state_t;
static float   g_shake;
static float   g_cam_x;
static float   g_cam_y;
static bunny_t g_b[2];
static float   g_ai_jump_cd;

/* ---- 3 Lush Diorama Palettes ----------------------------------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg              bg2 */
    { { 96, 214, 92 },  { 242, 255, 216 }, { 16, 44, 26 },  { 28, 68, 42 } },   /* 0: GLADE */
    { { 246, 148, 52 }, { 255, 236, 200 }, { 42, 18, 16 },  { 72, 34, 26 } },   /* 1: AUTUMN */
    { { 108, 214, 255 },{ 232, 248, 255 }, { 12, 22, 46 },  { 24, 42, 78 } },   /* 2: FROST */
};

typedef struct {
    px_t sky_top, sky_mid, sky_bot;
    px_t sun, sun_glow, beam;
    px_t cloud_hi, cloud_mid, cloud_sh;
    px_t hill_far, hill_far_hi, hill_near, hill_near_hi;
    px_t tree_dk, tree_mid, tree_hi, tree_dapple;
    px_t trunk_dk, trunk, trunk_hi;
    px_t turf_hi, turf, turf_dk, earth_hi, earth, earth_dk;
    px_t log_hi, log_mid, log_dk, log_end, log_ring;
    px_t ice_hi, ice_mid, ice_dk;
    px_t shroom_cap, shroom_dk, shroom_hi, shroom_spot, shroom_stem, shroom_stem_sh, shroom_gill;
    px_t water_top, water_mid, water_deep, water_foam;
    px_t mote_a, mote_b;
    px_t detail_a, detail_b;
} wpal_t;

static const wpal_t wpals[3] = {
    /* 0: GLADE -- Storybook spring meadow, sunlit oak canopies, mossy logs, scarlet toadstools */
    {
        RGB(64, 158, 238),  RGB(134, 210, 248), RGB(214, 246, 224),
        RGB(255, 250, 198), RGB(68, 64, 34),    RGB(18, 22, 12),
        RGB(254, 255, 255), RGB(236, 246, 252), RGB(178, 206, 226),
        RGB(108, 182, 134), RGB(152, 214, 156), RGB(66, 144, 88),   RGB(98, 180, 106),
        RGB(26, 78, 48),    RGB(44, 118, 62),   RGB(82, 168, 76),   RGB(148, 218, 104),
        RGB(64, 38, 22),    RGB(106, 66, 38),   RGB(144, 96, 56),
        RGB(152, 234, 102), RGB(76, 188, 68),   RGB(42, 130, 50),   RGB(146, 98, 60),   RGB(116, 74, 44),   RGB(74, 44, 26),
        RGB(188, 136, 80),  RGB(146, 96, 52),   RGB(92, 56, 30),    RGB(232, 198, 146), RGB(166, 118, 70),
        RGB(204, 246, 255), RGB(118, 208, 246), RGB(64, 148, 204),
        RGB(228, 42, 54),   RGB(156, 22, 36),   RGB(255, 118, 106), RGB(255, 248, 232), RGB(246, 234, 206), RGB(204, 182, 148), RGB(196, 154, 114),
        RGB(64, 178, 242),  RGB(38, 134, 212),  RGB(22, 86, 162),   RGB(220, 248, 255),
        RGB(255, 252, 196), RGB(212, 255, 184),
        RGB(255, 252, 236), RGB(255, 214, 72),
    },
    /* 1: AUTUMN -- Warm golden-amber storybook dusk, crimson maples, carved oak logs, honey toadstools */
    {
        RGB(62, 34, 78),    RGB(178, 84, 82),   RGB(252, 186, 102),
        RGB(255, 226, 136), RGB(76, 42, 18),    RGB(24, 14, 8),
        RGB(255, 216, 168), RGB(236, 164, 132), RGB(154, 84, 96),
        RGB(134, 64, 74),   RGB(184, 96, 86),   RGB(98, 44, 48),    RGB(142, 66, 52),
        RGB(76, 26, 28),    RGB(144, 52, 34),   RGB(206, 98, 38),   RGB(250, 174, 62),
        RGB(48, 26, 20),    RGB(84, 48, 32),    RGB(122, 74, 46),
        RGB(252, 182, 72),  RGB(220, 102, 38),  RGB(146, 52, 26),   RGB(126, 76, 44),   RGB(98, 56, 34),    RGB(62, 34, 20),
        RGB(162, 108, 60),  RGB(118, 72, 38),   RGB(72, 40, 22),    RGB(216, 170, 118), RGB(144, 94, 52),
        RGB(200, 236, 250), RGB(116, 196, 234), RGB(64, 138, 190),
        RGB(236, 152, 28),  RGB(162, 86, 18),   RGB(255, 214, 96),  RGB(255, 248, 222), RGB(240, 218, 182), RGB(194, 162, 126), RGB(180, 132, 84),
        RGB(88, 136, 172),  RGB(54, 92, 136),   RGB(34, 56, 94),    RGB(252, 212, 152),
        RGB(255, 168, 54),  RGB(232, 68, 46),
        RGB(246, 182, 62),  RGB(218, 64, 44),
    },
    /* 2: FROST -- Starlit alpine aurora twilight, faceted snow peaks, frosted pines, crystal toadstools */
    {
        RGB(16, 28, 68),    RGB(44, 86, 150),   RGB(146, 204, 240),
        RGB(236, 246, 255), RGB(34, 50, 74),    RGB(8, 16, 24),
        RGB(232, 244, 255), RGB(186, 214, 240), RGB(114, 146, 186),
        RGB(62, 98, 144),   RGB(196, 224, 248), RGB(42, 72, 114),   RGB(122, 164, 208),
        RGB(20, 44, 72),    RGB(34, 72, 102),   RGB(56, 108, 138),  RGB(224, 242, 255),
        RGB(40, 36, 48),    RGB(68, 60, 74),    RGB(102, 94, 112),
        RGB(246, 252, 255), RGB(196, 226, 248), RGB(126, 166, 204), RGB(98, 112, 142),  RGB(72, 86, 116),   RGB(44, 54, 78),
        RGB(144, 122, 108), RGB(102, 84, 74),   RGB(64, 52, 48),    RGB(206, 198, 190), RGB(132, 118, 110),
        RGB(232, 252, 255), RGB(124, 218, 252), RGB(62, 150, 210),
        RGB(82, 220, 255),  RGB(44, 138, 194),  RGB(214, 252, 255), RGB(255, 255, 255), RGB(204, 228, 246), RGB(144, 174, 206), RGB(122, 184, 220),
        RGB(52, 140, 204),  RGB(32, 98, 164),   RGB(18, 56, 112),   RGB(222, 248, 255),
        RGB(255, 255, 255), RGB(182, 232, 255),
        RGB(154, 236, 255), RGB(236, 252, 255),
    },
};

/* ---- Joyful Woodland Hop Folk-Chiptune (16 bars, exact 64 quarter beats) --- */
static const sp_song_t song = {
    .bpm = 136, .wave = { SP_WV_TRI, SP_WV_SQUARE }, .vol = { 11, 5 },
    .ch = {
        /* Bouncy G-major woodland melody: 16 bars x 8 eighth-notes = 64.00 beats */
        "l8 o5 g a b >d< b g d4 | e g >c< a g e d4 | g a b >d e d< b g | a g f+ e d4 r4 |"
        " g a b >d< b g d4 | e g >c e d< b g4 | a b >c< a b g f+ a | g4 d4 g4 r4 |"
        " >e r d c< b r >d< b | >c< r b a g r b g | a r b >c d< r b g | a g f+ e d4 r4 |"
        " o5 g a b >d e r d c | o5 b >d< g e d r <b g | o5 a b >c< a b d f+ a | g4 >d4< g4 r4",
        /* Playful oom-pah bass: 16 bars x 4 quarter-notes = 64.00 beats */
        "l4 o3 g >d< g >d< | c g d a | g >d< e b | d a d r |"
        " g >d< g >d< | c g g >d< | d a d a | g d g r |"
        " c g g >d< | a e e b | d a g >d< | d a d r |"
        " g >d< c g | g >d< e b | d a d a | g d g r",
    },
};

/* ---- SFX & Particles ------------------------------------------------------- */
static void sfx_jump(bool in_water)
{
    sp_voice(SP_WV_TRI);
    if (in_water) sp_sweep(260, 580, 65);
    else          sp_sweep(340, 740, 55);
}

static void sfx_boing(void)
{
    sp_voice(SP_WV_PULSE);
    sp_sweep(260, 980, 95);
    sp_tone(1120, 35);
}

static void sfx_dive(void)
{
    sp_voice(SP_WV_PULSE);
    sp_sweep(780, 310, 45);
}

static void sfx_splash(void)
{
    sp_voice(SP_WV_SQUARE);
    sp_noise(28);
    sp_sweep(520, 240, 45);
}

static void sfx_stomp(void)
{
    sp_snd_flush();
    sp_voice(SP_WV_PULSE);
    sp_tone(660, 32);
    sp_tone(990, 40);
    sp_tone(1320, 75);
}

static void add_part(float x, float y, float vx, float vy, float life, px_t col, uint8_t kind, uint8_t sz)
{
    if (!W) return;
    int slot = -1;
    for (int i = 0; i < MAX_PARTS; i++) {
        if (W->parts[i].life <= 0.0f) { slot = i; break; }
    }
    if (slot < 0) return;
    W->parts[slot] = (part_t){ x, y, vx, vy, life, life, col, kind, sz };
}

static void emit_splash(float x, float power)
{
    const wpal_t *wp = &wpals[g_mode];
    for (int i = 0; i < 12; i++) {
        float vx = (sp_rndf() - 0.5f) * 110.0f;
        float vy = -(65.0f + sp_rndf() * 95.0f) * power;
        px_t c = (i & 1) ? wp->water_foam : wp->water_top;
        add_part(x + (sp_rndf() - 0.5f) * 10.0f, WATER_Y, vx, vy, 0.35f + sp_rndf() * 0.25f, c, 2, (uint8_t)(1 + (i & 1)));
    }
    int rslot = 0;
    for (int i = 0; i < MAX_RIPPLES; i++) {
        if (W->ripples[i].life <= 0.0f) { rslot = i; break; }
        if (W->ripples[i].life < W->ripples[rslot].life) rslot = i;
    }
    W->ripples[rslot] = (ripple_t){ x, 0.55f, 0.55f };
    sfx_splash();
}

static void emit_fur_poof(float x, float y, int victim)
{
    px_t fur = victim == 0 ? RGB(252, 246, 234) : RGB(214, 136, 84);
    px_t scarf = victim == 0 ? RGB(48, 178, 255) : RGB(238, 48, 72);
    /* Charming fluffy fur-tufts & golden stars (zero gore!) */
    for (int i = 0; i < 16; i++) {
        float a = sp_rndf() * SP_TAU;
        float v = 35.0f + sp_rndf() * 88.0f;
        px_t c = (i % 5 == 0) ? scarf : fur;
        add_part(x, y - 8.0f, sp_cos(a) * v, sp_sin(a) * v - 38.0f,
                 0.45f + sp_rndf() * 0.35f, c, 0, (uint8_t)(2 + sp_rnd(3)));
    }
    for (int i = 0; i < 9; i++) {
        float a = (float)i * (SP_TAU / 9.0f) + sp_rndf() * 0.3f;
        float v = 55.0f + sp_rndf() * 65.0f;
        add_part(x, y - 10.0f, sp_cos(a) * v, sp_sin(a) * v - 30.0f,
                 0.42f + sp_rndf() * 0.25f, (i & 1) ? SP_GOLD : SP_WHITE, 1, 2);
    }
}

static void add_pop(float x, float y, const char *text, px_t col)
{
    int slot = 0;
    for (int i = 0; i < MAX_POPS; i++) {
        if (W->pops[i].life <= 0.0f) { slot = i; break; }
        if (W->pops[i].life < W->pops[slot].life) slot = i;
    }
    W->pops[slot] = (pop_t){ x, y, 0.95f, 0.95f, text, col };
}

/* ---- Symmetric Diorama Arena Construction ---------------------------------- */
static void add_plat(float x, float y, float w, float h, uint8_t type, bool solid_full)
{
    if (!W || W->nplats >= MAX_PLATS) return;
    W->plats[W->nplats++] = (plat_t){ x, y, w, h, type, solid_full };
}

static void add_shroom(float x, float y, float r)
{
    if (!W || W->nshrooms >= MAX_SHROOMS) return;
    W->shrooms[W->nshrooms++] = (shroom_t){ x, y, r, 0.0f };
}

static void build_world(void)
{
    memset(W, 0, sizeof *W);

    /* Left & right lush banks flanking the central brook (x = 96..224) */
    add_plat(0.0f,   202.0f, 96.0f, 38.0f, PT_MOSS, true);
    add_plat(224.0f, 202.0f, 96.0f, 38.0f, PT_MOSS, true);

    if (g_mode == 0) {
        /* GLADE: classic sunlit meadow with log bridge & 3 bouncy red toadstools */
        add_plat(132.0f, 184.0f, 56.0f, 10.0f, PT_LOG,  false);
        add_plat(16.0f,  144.0f, 76.0f, 14.0f, PT_MOSS, false);
        add_plat(228.0f, 144.0f, 76.0f, 14.0f, PT_MOSS, false);
        add_plat(112.0f, 122.0f, 96.0f, 11.0f, PT_LOG,  false);
        add_plat(40.0f,  84.0f,  72.0f, 13.0f, PT_MOSS, false);
        add_plat(208.0f, 84.0f,  72.0f, 13.0f, PT_MOSS, false);
        add_plat(132.0f, 54.0f,  56.0f, 10.0f, PT_LOG,  false);

        add_shroom(82.0f,  202.0f, 11.0f);
        add_shroom(238.0f, 202.0f, 11.0f);
        add_shroom(160.0f, 122.0f, 10.0f);
    } else if (g_mode == 1) {
        /* AUTUMN: staggered maple terraces & carved oak logs */
        add_plat(124.0f, 182.0f, 72.0f, 10.0f, PT_LOG,  false);
        add_plat(26.0f,  148.0f, 68.0f, 13.0f, PT_MOSS, false);
        add_plat(226.0f, 148.0f, 68.0f, 13.0f, PT_MOSS, false);
        add_plat(96.0f,  112.0f, 52.0f, 10.0f, PT_LOG,  false);
        add_plat(172.0f, 112.0f, 52.0f, 10.0f, PT_LOG,  false);
        add_plat(18.0f,  82.0f,  66.0f, 13.0f, PT_MOSS, false);
        add_plat(236.0f, 82.0f,  66.0f, 13.0f, PT_MOSS, false);
        add_plat(122.0f, 58.0f,  76.0f, 12.0f, PT_MOSS, false);

        add_shroom(74.0f,  202.0f, 11.0f);
        add_shroom(246.0f, 202.0f, 11.0f);
        add_shroom(160.0f, 182.0f, 10.0f);
    } else {
        /* FROST: snow-capped pine ledges + slippery glacial ice platforms! */
        add_plat(126.0f, 184.0f, 68.0f, 10.0f, PT_ICE,  false);
        add_plat(18.0f,  144.0f, 78.0f, 12.0f, PT_ICE,  false);
        add_plat(224.0f, 144.0f, 78.0f, 12.0f, PT_ICE,  false);
        add_plat(114.0f, 120.0f, 92.0f, 13.0f, PT_MOSS, false);
        add_plat(36.0f,  82.0f,  74.0f, 11.0f, PT_ICE,  false);
        add_plat(210.0f, 82.0f,  74.0f, 11.0f, PT_ICE,  false);
        add_plat(132.0f, 52.0f,  56.0f, 10.0f, PT_ICE,  false);

        add_shroom(82.0f,  202.0f, 11.0f);
        add_shroom(238.0f, 202.0f, 11.0f);
        add_shroom(160.0f, 120.0f, 10.0f);
    }

    /* Ambient drifting dandelion seeds / autumn leaves / snowflakes */
    for (int i = 0; i < MAX_MOTES; i++) {
        W->motes[i] = (mote_t){
            .x = sp_rndf() * WW,
            .y = sp_rndf() * (WATER_Y - 12.0f),
            .vx = g_mode == 0 ? (6.0f + sp_rndf() * 10.0f) :
                  g_mode == 1 ? (-14.0f + sp_rndf() * 28.0f) : (-8.0f + sp_rndf() * 16.0f),
            .vy = g_mode == 0 ? (3.0f + sp_rndf() * 7.0f) :
                  g_mode == 1 ? (16.0f + sp_rndf() * 18.0f) : (12.0f + sp_rndf() * 16.0f),
            .ph = sp_rndf() * SP_TAU,
            .sz = (uint8_t)(1 + (i & 1)),
        };
    }
}

static void spawn_bunny(int who, bool initial)
{
    static const float sp_x[6] = { 46.0f, 274.0f, 54.0f, 266.0f, 160.0f, 160.0f };
    static const float sp_y[6] = { 202.0f, 202.0f, 144.0f, 144.0f, 122.0f, 54.0f };

    float sx, sy;
    if (initial) {
        sx = who == 0 ? 46.0f : 274.0f;
        sy = 202.0f;
    } else {
        /* Pick spawn point furthest from rival so respawns are always safe & fair */
        const bunny_t *foe = &g_b[1 - who];
        int best = 0;
        float best_d = -1.0f;
        for (int i = 0; i < 6; i++) {
            float dx = sp_x[i] - foe->x;
            float dy = sp_y[i] - foe->y;
            float d = dx * dx + dy * dy + sp_rndf() * 400.0f;
            if (d > best_d) { best_d = d; best = i; }
        }
        sx = sp_x[best];
        sy = sp_y[best];
    }

    g_b[who] = (bunny_t){
        .x = sx, .y = sy,
        .vx = 0.0f, .vy = 0.0f,
        .facing = (int8_t)(sx < WW * 0.5f ? 1 : -1),
        .grounded = true,
        .alive = true,
        .invuln = initial ? 0.4f : 1.55f,
    };

    if (!initial) {
        px_t c = who == 0 ? RGB(252, 246, 234) : RGB(214, 136, 84);
        for (int i = 0; i < 10; i++) {
            float a = (float)i * (SP_TAU / 10.0f);
            add_part(sx, sy - 8.0f, sp_cos(a) * 48.0f, sp_sin(a) * 48.0f - 12.0f, 0.35f, c, 0, 2);
        }
    }
}

/* ---- Smart Deterministic CPU AI (P2 when g_role == -1) --------------------- */
static sp_in_t compute_cpu_input(float dt)
{
    sp_in_t in;
    memset(&in, 0, sizeof in);
    const bunny_t *me = &g_b[1];
    const bunny_t *foe = &g_b[0];
    if (!me->alive) return in;

    if (g_ai_jump_cd > 0.0f) g_ai_jump_cd -= dt;

    float dx = foe->x - me->x;
    float adx = fabsf(dx);

    /* 1. Emergency dodge if rival is directly above and falling toward our head! */
    if (foe->alive && foe->y < me->y - 8.0f && foe->vy > 25.0f && adx < 30.0f) {
        int away = (me->x < 44.0f) ? 1 : (me->x > WW - 44.0f) ? -1 : (dx >= 0.0f ? -1 : 1);
        in.dx = away;
        if (away < 0) in.held |= SP_LEFT; else in.held |= SP_RIGHT;
        if (me->grounded && me->dive_cd <= 0.0f && adx < 22.0f) {
            in.pressed |= SP_A;
            in.held |= SP_A;
        }
        return in;
    }

    /* 2. Get out of the brook immediately */
    if (me->in_water) {
        if (g_ai_jump_cd <= 0.0f) {
            in.pressed |= SP_B;
            in.held |= SP_B;
            g_ai_jump_cd = 0.24f;
        }
        in.dx = me->x < WW * 0.5f ? -1 : 1;
        if (in.dx < 0) in.held |= SP_LEFT; else in.held |= SP_RIGHT;
        return in;
    }

    /* 3. If we have high ground over rival, line up and STOMP DIVE! */
    if (foe->alive && me->y < foe->y - 10.0f) {
        float pred_x = foe->x + foe->vx * (g_mode == 0 ? 0.10f : 0.18f);
        float pdx = pred_x - me->x;
        if (fabsf(pdx) > 5.0f) {
            in.dx = pdx > 0.0f ? 1 : -1;
            if (in.dx > 0) in.held |= SP_RIGHT; else in.held |= SP_LEFT;
        }
        if (!me->grounded && fabsf(pdx) < 16.0f && me->vy > -30.0f && me->dive_cd <= 0.0f) {
            in.pressed |= SP_A;
            in.held |= SP_A;
        }
        if (me->grounded && fabsf(pdx) < 58.0f && g_ai_jump_cd <= 0.0f) {
            in.pressed |= SP_B;
            in.held |= SP_B;
            g_ai_jump_cd = 0.36f;
        }
        return in;
    }

    /* 4. Otherwise seek higher ground (nearest mushroom or higher ledge) */
    float target_x = foe->x;
    bool want_jump = false;

    if (foe->y < me->y - 16.0f || me->y > 170.0f) {
        /* Head toward nearest bouncy mushroom if it's close and at/below our height */
        float best_md = 9999.0f;
        int best_m = -1;
        for (int i = 0; i < W->nshrooms; i++) {
            float d = fabsf(W->shrooms[i].x - me->x) + fabsf(W->shrooms[i].y - me->y) * 1.4f;
            if (W->shrooms[i].y >= me->y - 28.0f && d < best_md) {
                best_md = d;
                best_m = i;
            }
        }
        if (best_m >= 0 && best_md < 120.0f) {
            target_x = W->shrooms[best_m].x;
            if (fabsf(target_x - me->x) < 26.0f && me->grounded) want_jump = true;
        } else {
            /* Hop onto higher platform */
            want_jump = me->grounded && (sp_rnd(100) < (g_mode == 0 ? 10 : 18));
        }
    } else {
        /* Close fight at similar height: hop aggressively over rival! */
        if (adx < 56.0f && me->grounded) want_jump = true;
    }

    /* Jump over the central brook when crossing banks */
    if (me->grounded && me->y >= 198.0f) {
        if ((me->x > 74.0f && me->x < 98.0f && target_x > me->x) ||
            (me->x > 222.0f && me->x < 246.0f && target_x < me->x))
            want_jump = true;
    }

    float tdx = target_x - me->x;
    if (fabsf(tdx) > 4.0f) {
        in.dx = tdx > 0.0f ? 1 : -1;
        if (in.dx > 0) in.held |= SP_RIGHT; else in.held |= SP_LEFT;
    }
    if (want_jump && g_ai_jump_cd <= 0.0f) {
        in.pressed |= SP_B;
        in.held |= SP_B;
        g_ai_jump_cd = g_mode == 0 ? 0.34f : g_mode == 1 ? 0.24f : 0.18f;
    } else if (!me->grounded && me->vy < -40.0f && me->y > foe->y - 18.0f) {
        in.held |= SP_B; /* hold for full jump height */
    }

    return in;
}

/* ---- Simulation ------------------------------------------------------------ */
static void step_bunny(int who, const sp_in_t *in, float dt)
{
    bunny_t *b = &g_b[who];
    if (!b->alive) {
        b->respawn_t -= dt;
        if (b->respawn_t <= 0.0f)
            spawn_bunny(who, false);
        return;
    }

    if (b->invuln > 0.0f) { b->invuln -= dt; if (b->invuln < 0.0f) b->invuln = 0.0f; }
    if (b->dive_cd > 0.0f) { b->dive_cd -= dt; if (b->dive_cd < 0.0f) b->dive_cd = 0.0f; }
    if (b->coyote > 0.0f) b->coyote -= dt;
    if (b->jump_buf > 0.0f) b->jump_buf -= dt;

    /* Smooth squash-and-stretch recovery */
    b->squash *= (1.0f - sp_clampf(dt * 11.0f, 0.0f, 1.0f));
    float target_ear = sp_clampf(-b->vx * 0.025f, -3.5f, 3.5f);
    b->ear_lag += (target_ear - b->ear_lag) * sp_clampf(dt * 12.0f, 0.0f, 1.0f);

    if (in->pressed & SP_B) b->jump_buf = 0.13f;

    /* Horizontal acceleration (icy slide on FROST ice platforms!) */
    int dir = in->dx;
    if (dir == 0) {
        if (in->held & SP_LEFT) dir = -1;
        else if (in->held & SP_RIGHT) dir = 1;
    }
    if (dir != 0) b->facing = (int8_t)dir;

    float max_spd = b->in_water ? 82.0f : 132.0f;
    float accel   = b->in_water ? 420.0f : (b->grounded && b->on_ice ? 340.0f : (b->grounded ? 960.0f : 680.0f));
    float decel   = b->in_water ? 320.0f : (b->grounded && b->on_ice ? 150.0f : (b->grounded ? 880.0f : 180.0f));

    if (dir != 0) {
        b->vx += (float)dir * accel * dt;
        if (b->vx > max_spd) b->vx = max_spd;
        if (b->vx < -max_spd) b->vx = -max_spd;
    } else {
        if (b->vx > 0.0f) { b->vx -= decel * dt; if (b->vx < 0.0f) b->vx = 0.0f; }
        else if (b->vx < 0.0f) { b->vx += decel * dt; if (b->vx > 0.0f) b->vx = 0.0f; }
    }

    /* Jump (B press with coyote time & jump buffer, or swim-hop out of brook) */
    if (b->jump_buf > 0.0f && (b->coyote > 0.0f || b->in_water)) {
        b->vy = b->in_water ? -210.0f : -244.0f;
        b->grounded = false;
        b->on_ice = false;
        b->diving = false;
        b->coyote = 0.0f;
        b->jump_buf = 0.0f;
        b->squash = 0.34f;
        sfx_jump(b->in_water);
        if (!b->in_water) {
            for (int k = 0; k < 4; k++)
                add_part(b->x + (sp_rndf() - 0.5f) * 8.0f, b->y - 1.0f,
                         (sp_rndf() - 0.5f) * 36.0f, -15.0f - sp_rndf() * 20.0f,
                         0.22f, wpals[g_mode].turf_hi, 3, 1);
        }
    }

    /* Variable jump height: release B early for snappy short hop */
    if ((in->released & SP_B) && b->vy < -85.0f)
        b->vy *= 0.56f;

    /* A button: Mid-air Stomp Dive OR Ground Dash-Hop */
    if ((in->pressed & SP_A) && b->dive_cd <= 0.0f) {
        if (!b->grounded && !b->in_water) {
            b->diving = true;
            b->vy = 295.0f;
            b->vx *= 0.45f;
            b->dive_cd = 0.45f;
            b->squash = 0.40f;
            sfx_dive();
            for (int k = 0; k < 5; k++)
                add_part(b->x + (sp_rndf() - 0.5f) * 10.0f, b->y - 12.0f,
                         (sp_rndf() - 0.5f) * 30.0f, -45.0f, 0.20f, SP_GOLD, 1, 1);
        } else {
            /* Ground Dash-Hop to dodge or close gap */
            b->vx = (float)b->facing * 198.0f;
            b->vy = -126.0f;
            b->grounded = false;
            b->coyote = 0.0f;
            b->dive_cd = 0.55f;
            b->squash = -0.25f;
            sfx_jump(false);
            for (int k = 0; k < 5; k++)
                add_part(b->x, b->y - 2.0f, -(float)b->facing * (30.0f + sp_rndf() * 45.0f),
                         -18.0f - sp_rndf() * 20.0f, 0.24f, SP_WHITE, 3, 1);
        }
    }

    /* Gravity & water buoyancy */
    float grav = b->in_water ? 235.0f : (b->diving ? 760.0f : 565.0f);
    float term = b->in_water ? 96.0f : (b->diving ? 340.0f : 270.0f);
    b->vy += grav * dt;
    if (b->vy > term) b->vy = term;

    float prev_x = b->x;
    float prev_y = b->y;
    bool prev_water = b->in_water;

    /* Move X & collide with world bounds + solid banks */
    b->x += b->vx * dt;
    if (b->x < 10.0f) { b->x = 10.0f; if (b->vx < 0.0f) b->vx = 0.0f; }
    if (b->x > WW - 10.0f) { b->x = WW - 10.0f; if (b->vx > 0.0f) b->vx = 0.0f; }

    for (int i = 0; i < W->nplats; i++) {
        const plat_t *p = &W->plats[i];
        if (!p->solid_full) continue;
        if (b->y > p->y + 3.0f && b->y - 16.0f < p->y + p->h) {
            if (prev_x <= p->x - 6.0f && b->x > p->x - 6.0f) {
                b->x = p->x - 6.0f; b->vx = 0.0f;
            } else if (prev_x >= p->x + p->w + 6.0f && b->x < p->x + p->w + 6.0f) {
                b->x = p->x + p->w + 6.0f; b->vx = 0.0f;
            }
        }
    }

    /* Move Y & collide with platforms / riverbed */
    b->y += b->vy * dt;
    bool landed = false;
    b->on_ice = false;

    if (b->vy >= 0.0f) {
        for (int i = 0; i < W->nplats; i++) {
            const plat_t *p = &W->plats[i];
            if (b->x + 5.5f > p->x && b->x - 5.5f < p->x + p->w) {
                if (prev_y <= p->y + 4.0f && b->y >= p->y) {
                    b->y = p->y;
                    if (!b->grounded && b->vy > 110.0f)
                        b->squash = -0.32f;
                    b->vy = 0.0f;
                    landed = true;
                    b->on_ice = (p->type == PT_ICE);
                    break;
                }
            }
        }
    }

    /* Riverbed floor under the central brook */
    if (b->y >= FLOOR_Y) {
        b->y = FLOOR_Y;
        b->vy = 0.0f;
        landed = true;
    }

    if (landed) {
        b->grounded = true;
        b->diving = false;
        b->coyote = 0.10f;
    } else {
        b->grounded = false;
    }

    /* Bouncy Toadstool Mushrooms! */
    if (b->vy >= -10.0f) {
        for (int i = 0; i < W->nshrooms; i++) {
            shroom_t *m = &W->shrooms[i];
            float cap_y = m->y - 9.0f;
            if (fabsf(b->x - m->x) <= m->r + 5.0f &&
                prev_y <= cap_y + 7.0f && b->y >= cap_y - 2.0f && b->y <= m->y + 2.0f) {
                b->y = cap_y;
                b->vy = -336.0f;
                b->grounded = false;
                b->diving = false;
                b->coyote = 0.0f;
                b->squash = 0.45f;
                m->squish = 1.0f;
                sfx_boing();
                for (int k = 0; k < 8; k++) {
                    float a = SP_PI + sp_rndf() * SP_PI;
                    add_part(m->x + (sp_rndf() - 0.5f) * m->r, cap_y,
                             sp_cos(a) * 65.0f, sp_sin(a) * 75.0f - 20.0f,
                             0.35f, (k & 1) ? SP_WHITE : wpals[g_mode].shroom_hi, 1, 1);
                }
                break;
            }
        }
    }

    /* Brook water check & animated splashes */
    b->in_water = (b->x > 94.0f && b->x < 226.0f && b->y > WATER_Y + 2.0f);
    if (b->in_water && !prev_water) {
        b->vy *= 0.45f;
        b->diving = false;
        emit_splash(b->x, 1.0f);
    } else if (!b->in_water && prev_water && b->vy < -40.0f) {
        emit_splash(b->x, 0.72f);
    }

    /* Hop cycle animation */
    if (b->grounded && fabsf(b->vx) > 8.0f)
        b->run_ph += fabsf(b->vx) * dt * 0.14f;
    else if (b->grounded)
        b->run_ph = 0.0f;
}

static void check_stomps(void)
{
    bunny_t *a = &g_b[0], *b = &g_b[1];
    if (!a->alive || !b->alive) return;
    if (a->invuln > 0.0f || b->invuln > 0.0f) return;

    float dx = a->x - b->x;
    float dy = a->y - b->y;
    if (fabsf(dx) > 15.0f || fabsf(dy) > 17.0f) return;

    bool a_stomps = (a->vy > 16.0f || a->diving) && (a->y <= b->y - 4.0f);
    bool b_stomps = (b->vy > 16.0f || b->diving) && (b->y <= a->y - 4.0f);

    if (a_stomps && !b_stomps) {
        g_stomps[0]++;
        a->vy = -228.0f;
        a->diving = false;
        a->squash = 0.42f;
        b->alive = false;
        b->respawn_t = 1.15f;
        emit_fur_poof(b->x, b->y, 1);
        add_pop(b->x, b->y - 16.0f, "+1 STOMP!", RGB(48, 178, 255));
        g_shake = 6.5f;
        sfx_stomp();
    } else if (b_stomps && !a_stomps) {
        g_stomps[1]++;
        b->vy = -228.0f;
        b->diving = false;
        b->squash = 0.42f;
        a->alive = false;
        a->respawn_t = 1.15f;
        emit_fur_poof(a->x, a->y, 0);
        add_pop(a->x, a->y - 16.0f, "+1 STOMP!", RGB(238, 48, 72));
        g_shake = 6.5f;
        sfx_stomp();
    } else {
        /* Playful side bump / head-on bounce */
        float push = dx >= 0.0f ? 1.0f : -1.0f;
        a->vx = push * 115.0f;
        b->vx = -push * 115.0f;
        if (a_stomps && b_stomps) {
            a->vy = -170.0f;
            b->vy = -170.0f;
        }
        sp_voice(SP_WV_TRI);
        sp_tone(520, 22);
    }

    if (g_stomps[0] >= GOAL_STOMPS || g_stomps[1] >= GOAL_STOMPS) {
        g_winner = g_stomps[0] >= GOAL_STOMPS ? 1 : 2;
        g_state = ST_OVER;
        g_state_t = 1.55f;
        sp_sfx_win();
    }
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed; /* sp_core already called sp_seed(seed) */
    W = sp_alloc(sizeof(world_t));
    g_mode = mode % 3;
    g_role = role;
    g_stomps[0] = g_stomps[1] = 0;
    g_winner = 0;
    g_time = 0.0f;
    g_match_t = 0.0f;
    g_shake = 0.0f;
    g_ai_jump_cd = 0.0f;
    if (!W) return;

    build_world();
    spawn_bunny(0, true);
    spawn_bunny(1, true);

    /* Snap personal camera to local player's bunny */
    const bunny_t *me = &g_b[g_role == 1 ? 1 : 0];
    g_cam_x = sp_clampf(me->x - (float)VIEW_W * 0.5f, 0.0f, WW - (float)VIEW_W);
    g_cam_y = 0.0f;

    g_state = ST_INTRO;
    g_state_t = 1.15f;
    sp_voice(SP_WV_TRI);
    sp_sfx_pick();
}

static void start(int mode)
{
    start_mp(mode, -1, 0u);
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!W) return false;
    g_time += dt;

    if (g_shake > 0.0f) { g_shake -= dt * 19.0f; if (g_shake < 0.0f) g_shake = 0.0f; }

    /* Update mushroom squish springs */
    for (int i = 0; i < W->nshrooms; i++)
        if (W->shrooms[i].squish > 0.0f) {
            W->shrooms[i].squish -= dt * 3.2f;
            if (W->shrooms[i].squish < 0.0f) W->shrooms[i].squish = 0.0f;
        }

    /* Update particles, water ripples, popups & ambient woodland motes */
    for (int i = 0; i < MAX_PARTS; i++) {
        part_t *p = &W->parts[i];
        if (p->life <= 0.0f) continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        if (p->kind == 2) p->vy += 320.0f * dt;
        else if (p->kind == 0) { p->vx *= (1.0f - 2.6f * dt); p->vy += 90.0f * dt; }
        else { p->vx *= (1.0f - 3.5f * dt); p->vy *= (1.0f - 3.5f * dt); }
        p->life -= dt;
    }
    for (int i = 0; i < MAX_RIPPLES; i++)
        if (W->ripples[i].life > 0.0f) W->ripples[i].life -= dt;
    for (int i = 0; i < MAX_POPS; i++) {
        if (W->pops[i].life <= 0.0f) continue;
        W->pops[i].y -= 26.0f * dt;
        W->pops[i].life -= dt;
    }
    for (int i = 0; i < MAX_MOTES; i++) {
        mote_t *m = &W->motes[i];
        m->x += (m->vx + sp_sin(g_time * 1.8f + m->ph) * 8.0f) * dt;
        m->y += m->vy * dt;
        if (m->y > WATER_Y - 4.0f) { m->y = -4.0f; m->x = sp_rndf() * WW; }
        if (m->x < -4.0f) m->x += WW + 8.0f;
        if (m->x > WW + 4.0f) m->x -= WW + 8.0f;
    }

    if (g_state == ST_INTRO) {
        g_state_t -= dt;
        if (g_state_t <= 0.0f) g_state = ST_PLAY;
    } else if (g_state == ST_PLAY) {
        g_match_t += dt;
        sp_in_t cpu_in;
        const sp_in_t *in2 = p2;
        if (g_role < 0) {
            cpu_in = compute_cpu_input(dt);
            in2 = &cpu_in;
        }
        step_bunny(0, p1, dt);
        step_bunny(1, in2, dt);
        check_stomps();
    } else {
        g_state_t -= dt;
        if (g_state_t <= 0.0f) return false;
    }

    /* Personal camera (purely visual — never alters deterministic lockstep state!) */
    const bunny_t *focus = &g_b[g_role == 1 ? 1 : 0];
    float tx = sp_clampf(focus->x - (float)VIEW_W * 0.5f + (float)focus->facing * 14.0f,
                         0.0f, WW - (float)VIEW_W);
    float ty = sp_clampf((focus->y - 128.0f) * 0.14f, 0.0f, WH - (float)VIEW_H);
    float k = sp_clampf(dt * 7.5f, 0.0f, 1.0f);
    g_cam_x += (tx - g_cam_x) * k;
    g_cam_y += (ty - g_cam_y) * k;

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    static const sp_in_t zero;
    return update_mp(in, &zero, dt);
}

/* ---- Drawing: Storybook Woodland Diorama ----------------------------------- */
static inline int wx2sx(float wx, int shx) { return (int)lroundf(wx - g_cam_x) + shx; }
static inline int wy2sy(float wy, int shy) { return VIEW_Y + (int)lroundf(wy - g_cam_y) + shy; }

/* Plump rounded capsule bunny ear (inspired by Bunny Hop), drawn with warm outline + pink inner ear */
static void draw_bunny_ear(int bx, int by, int tx, int ty, px_t ink, px_t fur, px_t fur_hi, px_t ear_in, bool show_pink)
{
    const int steps = 6;
    for (int i = 0; i <= steps; i++) {
        int ex = bx + (tx - bx) * i / steps;
        int ey = by + (ty - by) * i / steps;
        int rad = (i == 0 || i == steps) ? 2 : 3;
        sp_disc(ex, ey, rad + 1, ink);
    }
    for (int i = 0; i <= steps; i++) {
        int ex = bx + (tx - bx) * i / steps;
        int ey = by + (ty - by) * i / steps;
        int rad = (i == 0 || i == steps) ? 2 : 3;
        sp_disc(ex, ey, rad, fur);
        if (i >= 2 && i <= steps - 1)
            sp_px(ex - 1, ey - 1, fur_hi);
    }
    if (show_pink) {
        for (int i = 1; i <= steps - 1; i++) {
            int ex = bx + (tx - bx) * i / steps;
            int ey = by + (ty - by) * i / steps;
            sp_disc(ex, ey, 1, ear_in);
        }
    }
}

static void draw_bunny_sprite(int cx, int cy, int facing, int who, float squash, float run_ph,
                              float ear_lag, bool in_air, bool diving, bool invuln_blink, float t)
{
    if (invuln_blink) return;

    /* Distinct adorable palettes: P1 Cream Bunny + Sky-Blue scarf, P2 Cinnamon Bunny + Crimson scarf */
    const px_t ink     = who == 0 ? RGB(58, 42, 42)    : RGB(64, 34, 24);
    const px_t fur_hi  = who == 0 ? RGB(255, 254, 248) : RGB(242, 174, 120);
    const px_t fur     = who == 0 ? RGB(248, 240, 224) : RGB(212, 134, 82);
    const px_t fur_sh  = who == 0 ? RGB(204, 188, 172) : RGB(156, 88, 48);
    const px_t belly   = who == 0 ? RGB(255, 255, 252) : RGB(252, 232, 206);
    const px_t ear_in  = who == 0 ? RGB(255, 152, 178) : RGB(248, 172, 156);
    const px_t cheek   = RGB(255, 146, 168);
    const px_t scarf_d = who == 0 ? RGB(24, 118, 202)  : RGB(166, 24, 44);
    const px_t scarf   = who == 0 ? RGB(44, 178, 255)  : RGB(238, 48, 72);
    const px_t scarf_h = who == 0 ? RGB(164, 232, 255) : RGB(255, 148, 158);

    float hop = in_air ? 0.0f : fabsf(sp_sin(run_ph)) * 2.6f;
    int y = cy - (int)hop;
    int rx = 8 - (int)(squash * 3.0f);
    int ry = 7 + (int)(squash * 3.5f);
    if (rx < 6) rx = 6;
    if (ry < 5) ry = 5;

    /* Stomp-dive golden speed streaks */
    if (diving) {
        sp_line_add(cx - 7, y - 16, cx - 7, y - 28, SP_GOLD);
        sp_line_add(cx + 7, y - 16, cx + 7, y - 28, SP_GOLD);
        sp_line_add(cx,     y - 20, cx,     y - 33, SP_WHITE);
    }

    /* Lively 2-segment fluttering trailing scarf behind bunny */
    int neck_y = y - ry - 3;
    int fl1 = (int)lroundf(sp_sin(t * 12.5f + (float)who * 2.1f) * 2.0f);
    int fl2 = (int)lroundf(sp_sin(t * 12.5f + (float)who * 2.1f - 1.1f) * 2.6f);
    if (diving) { fl1 = -4; fl2 = -8; }
    int s1x = cx - facing * (rx + 1);
    int s2x = s1x - facing * 5;
    int s3x = s2x - facing * 4;
    sp_line(s1x, neck_y + 1, s2x, neck_y + fl1 + 1, scarf_d);
    sp_line(s1x, neck_y,     s2x, neck_y + fl1,     scarf);
    sp_line(s1x, neck_y - 1, s2x, neck_y + fl1 - 1, scarf_h);
    sp_line(s2x, neck_y + fl1 + 1, s3x, neck_y + fl2 + 1, scarf_d);
    sp_line(s2x, neck_y + fl1,     s3x, neck_y + fl2,     scarf);
    sp_px(s3x - facing, neck_y + fl2 - 1, scarf_h);
    sp_px(s3x - facing, neck_y + fl2 + 1, scarf);

    /* Fluffy cotton-ball tail (outlined, soft white puff) */
    int tail_x = cx - facing * (rx + 1);
    int tail_y = y - 5;
    sp_disc(tail_x, tail_y, 4, ink);
    sp_disc(tail_x, tail_y, 3, fur_sh);
    sp_disc(tail_x, tail_y - 1, 2, SP_WHITE);

    /* Back ear (slightly behind & shaded) */
    int el = (int)lroundf(ear_lag) + (diving ? -facing * 4 : (in_air ? -facing * 2 : 0));
    int head_x = cx + facing * 2;
    int head_y = y - ry * 2 + 1;
    int ear_h = diving ? 7 : 10;
    draw_bunny_ear(head_x - facing * 3, head_y - 4,
                   head_x - facing * 5 + el, head_y - 4 - ear_h + 1,
                   ink, fur_sh, fur, ear_in, false);

    /* Back foot (kicking during jump/dive, striding during run) */
    int foot_o = diving ? 3 : (in_air ? 3 : (int)lroundf(sp_sin(run_ph) * 3.5f));
    int bfx = cx - facing * 3 - foot_o;
    int bfy = y - 1 + (in_air && !diving ? 1 : 0);
    sp_ellipse(bfx, bfy, 4, 3, ink);
    sp_ellipse(bfx, bfy, 3, 2, fur_sh);

    /* Plump rounded body with dark warm outline, 3-tone fur & cozy cream belly */
    sp_ellipse(cx, y - ry, rx + 1, ry + 1, ink);
    sp_ellipse(cx, y - ry, rx, ry, fur_sh);
    sp_ellipse(cx - facing, y - ry - 1, rx - 1, ry - 1, fur);
    sp_ellipse(cx - facing, y - ry - 2, rx - 3, ry - 3, fur_hi);
    /* Warm cream belly patch on chest */
    sp_ellipse(cx + facing * 3, y - ry + 1, rx / 2, ry - 2, belly);

    /* Front paw (energetic kick when airborne/diving) */
    int ffx = cx + facing * 3 + foot_o;
    int ffy = y - 1 - (diving ? 2 : (in_air ? 1 : 0));
    sp_ellipse(ffx, ffy, 4, 3, ink);
    sp_ellipse(ffx, ffy, 3, 2, fur);
    sp_px(ffx + facing, ffy - 1, fur_hi);

    /* Cozy knitted scarf collar + knot */
    sp_rrect(cx - rx + 1, neck_y - 1, rx * 2 - 1, 4, 1, scarf_d);
    sp_fill(cx - rx + 2, neck_y - 1, rx * 2 - 3, 2, scarf);
    sp_fill(cx - rx + 3, neck_y - 1, rx, 1, scarf_h);
    sp_disc(cx - facing * (rx - 2), neck_y + 1, 2, scarf);

    /* Cute plump outlined head */
    sp_disc(head_x, head_y, 7, ink);
    sp_disc(head_x, head_y, 6, fur_sh);
    sp_disc(head_x, head_y - 1, 5, fur);
    sp_disc(head_x - facing, head_y - 2, 3, fur_hi);

    /* Front plump ear with rosy pink inner ear */
    draw_bunny_ear(head_x - facing * 1, head_y - 4,
                   head_x - facing * 1 + el, head_y - 4 - ear_h,
                   ink, fur, fur_hi, ear_in, true);

    /* Expressive face: dark eye + crisp white catchlight + rosy cheek + tiny pink nose */
    int ex = head_x + facing * 2;
    sp_fill(ex, head_y - 2, 2, 2, ink);
    sp_px(facing > 0 ? ex : ex + 1, head_y - 2, SP_WHITE);
    sp_px(head_x + facing * 1, head_y + 1, cheek);
    sp_px(head_x + facing * 2, head_y + 1, cheek);
    sp_fill(head_x + facing * 5 - (facing < 0 ? 1 : 0), head_y, 2, 1, ear_in);
}

static void draw_shroom(int cx, int cy, int r, float squish, const wpal_t *wp)
{
    float s = squish > 0.01f ? sp_sin(squish * SP_TAU * 1.5f) * squish : 0.0f;
    int cap_rx = r + (int)lroundf(s * 3.8f);
    int cap_ry = 7 - (int)lroundf(s * 2.4f);
    if (cap_ry < 4) cap_ry = 4;
    int stem_h = 9 - (int)lroundf(s * 2.2f);
    if (stem_h < 5) stem_h = 5;

    const px_t ink = RGB(48, 30, 26);

    /* Ground shadow */
    sp_shadow_ellipse(cx, cy, r, 2, 130);

    /* Curved plump shaded cream stalk */
    sp_rrect(cx - 5, cy - stem_h, 10, stem_h + 1, 3, ink);
    sp_rrect(cx - 4, cy - stem_h, 8, stem_h, 2, wp->shroom_stem_sh);
    sp_rrect(cx - 4, cy - stem_h, 6, stem_h, 2, wp->shroom_stem);
    sp_fill(cx - 3, cy - stem_h + 1, 2, stem_h - 2, SP_WHITE);
    /* Subtle stalk collar ring */
    sp_fill(cx - 4, cy - stem_h + 2, 8, 1, wp->shroom_stem_sh);

    /* Plump domed cap with dark rim, ribbed gill underside & glossy crescent */
    int cap_y = cy - stem_h;
    sp_ellipse(cx, cap_y, cap_rx + 1, cap_ry + 1, ink);
    sp_ellipse(cx, cap_y + 2, cap_rx - 1, 3, wp->shroom_gill);
    /* Gill ribs peeking under cap */
    for (int gx = -cap_rx + 4; gx <= cap_rx - 4; gx += 3)
        sp_px(cx + gx, cap_y + 3, wp->shroom_stem_sh);

    /* Main cap dome */
    sp_ellipse(cx, cap_y, cap_rx, cap_ry, wp->shroom_dk);
    sp_ellipse(cx, cap_y - 1, cap_rx - 1, cap_ry - 1, wp->shroom_cap);
    sp_ellipse(cx - 2, cap_y - 3, cap_rx - 4, cap_ry - 3, wp->shroom_hi);
    /* Glossy curved specular sheen */
    sp_line(cx - cap_rx / 2, cap_y - cap_ry + 2, cx - 2, cap_y - cap_ry + 1, SP_WHITE);

    /* Crisp cream/white toadstool spots */
    sp_disc(cx - cap_rx / 2 + 1, cap_y - 1, 2, wp->shroom_spot);
    sp_disc(cx + cap_rx / 2 - 2, cap_y - 1, 2, wp->shroom_spot);
    sp_disc(cx + 1, cap_y - cap_ry + 2, 2, wp->shroom_spot);
    sp_px(cx - 2, cap_y + 1, wp->shroom_spot);

    /* Little grass / moss / snow tuft hugging the base of the stem */
    sp_line(cx - 6, cy, cx - 8, cy - 3, wp->turf_dk);
    sp_line(cx - 5, cy, cx - 6, cy - 4, wp->turf_hi);
    sp_line(cx + 5, cy, cx + 7, cy - 3, wp->turf_hi);
    sp_line(cx + 6, cy, cx + 9, cy - 2, wp->turf_dk);
}

/* Miniature cattail reed cluster along brook banks */
static void draw_reeds(int bx, int by, const wpal_t *wp, float t)
{
    int sw = (int)lroundf(sp_sin(t * 2.4f + (float)bx * 0.08f) * 1.6f);
    px_t stalk = g_mode == 2 ? RGB(104, 146, 178) : (g_mode == 1 ? RGB(154, 98, 42) : RGB(56, 148, 62));
    px_t head  = g_mode == 2 ? RGB(204, 232, 248) : RGB(116, 62, 34);
    sp_line(bx - 3, by, bx - 5 + sw, by - 14, stalk);
    sp_line(bx,     by, bx + sw,     by - 18, stalk);
    sp_line(bx + 3, by, bx + 5 + sw, by - 12, stalk);
    sp_fill(bx + sw - 1, by - 17, 3, 5, head);
    sp_px(bx + sw, by - 18, stalk);
    sp_fill(bx - 5 + sw - 1, by - 13, 2, 4, head);
}

/* Tiny storybook wooden trail signpost on left meadow bank */
static void draw_signpost(int bx, int by, const wpal_t *wp)
{
    sp_fill(bx - 1, by - 17, 3, 17, wp->trunk_dk);
    sp_fill(bx,     by - 17, 1, 17, wp->trunk_hi);
    /* Pointed wooden arrow board */
    sp_fill(bx - 8, by - 15, 16, 6, wp->log_dk);
    sp_fill(bx - 7, by - 14, 14, 4, wp->log_mid);
    sp_fill(bx - 7, by - 14, 13, 1, wp->log_hi);
    sp_tri(bx + 7, by - 15, bx + 7, by - 10, bx + 11, by - 12, wp->log_mid);
    /* Tiny painted text dashes & snow/moss cap */
    sp_fill(bx - 5, by - 12, 9, 1, wp->trunk_dk);
    if (g_mode == 2)
        sp_fill(bx - 7, by - 16, 15, 2, wp->turf_hi);
    else if (g_mode == 0)
        sp_fill(bx - 6, by - 16, 6, 1, wp->turf_hi);
}

static void draw_platform(const plat_t *p, const wpal_t *wp, int shx, int shy)
{
    int x = wx2sx(p->x, shx);
    int y = wy2sy(p->y, shy);
    int w = (int)p->w;
    int h = (int)p->h;
    if (x + w < -10 || x > SP_W + 10) return;

    const px_t outline = RGB(36, 24, 20);

    if (p->type == PT_MOSS) {
        /* Sculpted earth & mossy stone body */
        if (!p->solid_full) {
            /* Floating woodland ledge with organic tapered shadow & delicate dangling roots */
            sp_rrect(x + 1, y + 3, w - 2, h - 2, 4, outline);
            sp_vgrad(x + 2, y + 4, w - 4, h - 4, wp->earth_hi, wp->earth_dk);
            /* Subtle hanging root tendrils beneath ledge */
            for (int rx = x + 10; rx < x + w - 10; rx += 19) {
                int rlen = 3 + ((rx * 7) & 3);
                sp_line(rx, y + h, rx + (((rx & 4) ? 1 : -1)), y + h + rlen, wp->earth_dk);
                sp_px(rx, y + h + 1, wp->earth);
            }
        } else {
            sp_vgrad(x, y + 3, w, h - 3, wp->earth_hi, wp->earth_dk);
            /* Dark rim along brook-side cliff edge */
            if (p->x < 10.0f) {
                sp_fill(x + w - 3, y + 4, 3, h - 4, wp->earth_dk);
                sp_fill(x + w - 1, y + 4, 1, h - 4, outline);
            } else {
                sp_fill(x, y + 4, 3, h - 4, wp->earth_dk);
                sp_fill(x, y + 4, 1, h - 4, outline);
            }
        }

        /* Embedded rounded mossy stones inside the earth bank */
        int sy_lim = p->solid_full ? (y + h - 8) : (y + h - 5);
        int stone_step = p->solid_full ? 22 : 28;
        for (int py = y + 9; py < sy_lim; py += 12) {
            for (int px = x + 9 + ((py * 5) & 7); px < x + w - 10; px += stone_step) {
                int sw_ = 4 + ((px + py) & 3);
                sp_ellipse(px, py, sw_, 2, wp->earth_dk);
                sp_fill(px - sw_ + 1, py - 1, sw_ * 2 - 2, 1, wp->earth);
                sp_px(px - 1, py - 1, wp->earth_hi);
            }
        }

        /* Lush scalloped overhanging turf / autumn foliage / snow cap */
        sp_rrect(x - 1, y, w + 2, 6, 3, wp->turf);
        sp_fill(x + 1, y, w - 2, 2, wp->turf_hi);
        sp_fill(x + 1, y + 5, w - 2, 1, wp->turf_dk);
        for (int px = x + 4; px < x + w - 4; px += 8) {
            int drop = 2 + (((px * 13 + y) >> 2) & 2);
            sp_disc(px, y + 5 + drop / 2, 2, wp->turf_dk);
            sp_fill(px - 1, y + 4, 3, 2, wp->turf);
        }

        /* Living meadow details along platform top: swaying grass, daisies, ferns, fallen leaves, ice crystals */
        int sway = (int)lroundf(sp_sin(g_time * 3.1f + p->x * 0.05f) * 1.3f);
        for (int gx = x + 5; gx < x + w - 6; gx += 11) {
            uint32_t hsh = sp_hash((uint32_t)(gx - shx + (int)p->x * 7 + (int)p->y * 13));
            if (g_mode == 0) {
                /* Swaying emerald grass blades */
                sp_line(gx, y, gx - 1 + sway, y - 3 - (int)(hsh & 1), wp->turf_hi);
                sp_line(gx + 2, y, gx + 3 + sway, y - 2, wp->turf_dk);
                /* Tiny wildflowers (white daisies & golden buttercups) */
                if ((hsh % 3u) == 0u) {
                    int fx = gx + 1 + sway, fy = y - 4;
                    sp_px(fx - 1, fy, wp->detail_a);
                    sp_px(fx + 1, fy, wp->detail_a);
                    sp_px(fx, fy - 1, wp->detail_a);
                    sp_px(fx, fy + 1, wp->detail_a);
                    sp_px(fx, fy, wp->detail_b);
                } else if ((hsh % 5u) == 1u) {
                    sp_fill(gx + sway, y - 3, 2, 2, wp->detail_b);
                }
            } else if (g_mode == 1) {
                /* Curled autumn fern fronds & fallen maple leaves */
                sp_line(gx, y, gx + 2 + sway, y - 3, wp->turf_dk);
                sp_fill(gx - 1, y - 1, 3, 2, (hsh & 1u) ? wp->detail_a : wp->detail_b);
                if ((hsh % 3u) == 0u)
                    sp_px(gx + 2 + sway, y - 4, wp->detail_a);
            } else {
                /* Sculpted snow tufts & glittering cyan ice crystals */
                if ((hsh % 3u) == 0u) {
                    int ch = 4 + (int)(hsh & 3u);
                    sp_tri(gx - 2, y, gx + 2, y, gx, y - ch, wp->detail_a);
                    sp_line(gx - 1, y, gx, y - ch, SP_WHITE);
                } else {
                    sp_ellipse(gx + 1, y, 4, 2, wp->turf_hi);
                }
            }
        }

        /* Bankside reeds & wooden trail signpost */
        if (p->solid_full) {
            if (p->x < 10.0f) {
                draw_signpost(x + 22, y, wp);
                draw_reeds(x + w - 9, y + 2, wp, g_time);
                /* Smooth mossy stone near bank edge */
                sp_ellipse(x + w - 18, y - 1, 5, 3, wp->earth_dk);
                sp_ellipse(x + w - 18, y - 2, 4, 2, wp->earth_hi);
                sp_fill(x + w - 21, y - 3, 5, 1, wp->turf_hi);
            } else {
                draw_reeds(x + 9, y + 2, wp, g_time + 1.2f);
                sp_ellipse(x + 21, y - 1, 5, 3, wp->earth_dk);
                sp_ellipse(x + 21, y - 2, 4, 2, wp->earth_hi);
                sp_fill(x + 18, y - 3, 5, 1, wp->turf_hi);
            }
        }
    } else if (p->type == PT_LOG) {
        /* Sculpted rustic timber log with bark outline, woodgrain, rings & perched moss tufts */
        sp_rrect(x - 1, y - 1, w + 2, h + 2, 5, outline);
        sp_rrect(x, y, w, h, 4, wp->log_mid);
        /* Cylindrical sunlit upper highlight & deep shaded belly */
        sp_fill(x + 4, y + 1, w - 8, 2, wp->log_hi);
        sp_fill(x + 5, y + 1, w - 10, 1, sp_mix(wp->log_hi, SP_WHITE, 56));
        sp_fill(x + 4, y + h - 3, w - 8, 3, wp->log_dk);
        /* Longitudinal bark striations & wood knot */
        for (int gx = x + 9; gx < x + w - 13; gx += 13) {
            sp_fill(gx, y + 4, 7, 1, wp->log_dk);
            sp_fill(gx + 3, y + 6, 5, 1, wp->log_hi);
        }
        sp_ellipse(x + w / 2, y + h / 2 + 1, 3, 2, wp->log_dk);
        sp_px(x + w / 2, y + h / 2 + 1, wp->log_hi);

        /* Rounded cut end-caps showing concentric tree rings */
        int er = h / 2;
        int lx0 = x + 3, rx0 = x + w - 4, cy_ = y + h / 2;
        sp_ellipse(lx0, cy_, 4, er, wp->log_dk);
        sp_ellipse(lx0, cy_, 3, er - 1, wp->log_end);
        sp_ellipse(lx0, cy_, 2, er - 2 > 1 ? er - 2 : 1, wp->log_ring);
        sp_px(lx0, cy_, wp->log_dk);

        sp_ellipse(rx0, cy_, 4, er, wp->log_dk);
        sp_ellipse(rx0, cy_, 3, er - 1, wp->log_end);
        sp_ellipse(rx0, cy_, 2, er - 2 > 1 ? er - 2 : 1, wp->log_ring);
        sp_px(rx0, cy_, wp->log_dk);

        /* Cozy overhanging moss tufts / autumn leaves draped across the timber log */
        for (int mx = x + 12; mx < x + w - 14; mx += 22) {
            sp_ellipse(mx + 4, y + 1, 6, 2, wp->turf);
            sp_fill(mx, y, 8, 1, wp->turf_hi);
            sp_disc(mx + 2, y + 3, 2, wp->turf_dk);
            sp_disc(mx + 6, y + 2, 1, wp->turf_dk);
        }
    } else {
        /* Crystalline glacial ice ledge with bright frost crust, specular glints & glittering icicles */
        sp_rrect(x - 1, y - 1, w + 2, h + 2, 4, RGB(34, 72, 118));
        sp_vgrad(x, y, w, h, wp->ice_hi, wp->ice_dk);
        sp_rrect(x + 1, y + 1, w - 2, h - 3, 2, wp->ice_mid);
        /* Thick bright snow/frost crust along top */
        sp_fill(x + 2, y, w - 4, 3, wp->ice_hi);
        sp_fill(x + 4, y, w - 8, 1, SP_WHITE);
        /* Crisp diagonal crystal sheen facets */
        for (int sx = x + 6; sx < x + w - 10; sx += 15) {
            sp_line(sx, y + 2, sx + 5, y + h - 3, SP_WHITE);
            sp_line(sx + 2, y + 2, sx + 6, y + h - 3, wp->ice_hi);
        }
        /* Varying-length glittering icicles underneath */
        for (int ix = x + 6; ix < x + w - 6; ix += 9) {
            int il = 3 + (((ix - shx) * 7) & 5);
            sp_tri(ix - 2, y + h, ix + 2, y + h, ix, y + h + il, wp->ice_mid);
            sp_line(ix - 1, y + h, ix, y + h + il, SP_WHITE);
            sp_line(ix + 1, y + h, ix, y + h + il, wp->ice_dk);
        }
    }
}

/* Sculpted volumetric sunlit cloud (flat cool underside, creamy body, sunlit top puffs) */
static void draw_vol_cloud(int cx, int cy, int rx, int ry, const wpal_t *wp)
{
    sp_ellipse(cx, cy + 2, rx, ry - 1, wp->cloud_sh);
    sp_ellipse(cx - rx / 2, cy + 2, rx / 2 + 1, ry - 2, wp->cloud_sh);
    sp_ellipse(cx + rx / 2, cy + 2, rx / 2 + 1, ry - 2, wp->cloud_sh);

    sp_ellipse(cx, cy, rx - 1, ry - 1, wp->cloud_mid);
    sp_ellipse(cx - rx / 2, cy, rx / 2, ry - 2, wp->cloud_mid);
    sp_ellipse(cx + rx / 2, cy, rx / 2, ry - 2, wp->cloud_mid);

    sp_ellipse(cx - rx / 4, cy - 3, rx / 2, ry - 2, wp->cloud_hi);
    sp_ellipse(cx + rx / 4, cy - 2, rx / 2 - 1, ry - 3, wp->cloud_hi);
    sp_ellipse(cx, cy - 4, rx / 3 + 2, ry - 3, wp->cloud_hi);
}

/* Lush mid-ground storybook tree: gnarled tapering trunk, branches & 4-shade layered canopy */
static void draw_story_tree(int tx, int ty, int scale, int mode, const wpal_t *wp)
{
    if (tx < -28 || tx > SP_W + 28) return;
    if (mode == 2) {
        /* Tall layered snow-laden alpine spruce */
        sp_fill(tx - 3, ty - 16, 6, 28, wp->trunk);
        sp_fill(tx - 3, ty - 16, 2, 28, wp->trunk_hi);
        for (int tier = 0; tier < 3; tier++) {
            int bw = 18 - tier * 3 + scale * 2;
            int by = ty - 12 - tier * 14;
            int top = by - (20 - tier * 2 + scale * 2);
            /* Dark spruce shadow tier + mid foliage */
            sp_tri(tx - bw, by + 2, tx + bw, by + 2, tx, top, wp->tree_dk);
            sp_tri(tx - bw + 2, by, tx + bw - 3, by, tx - 1, top, wp->tree_mid);
            /* Drooping scalloped snow cap on each tier */
            int sw = bw * 3 / 4;
            int sy = top + (by - top) * 3 / 5;
            sp_tri(tx - sw, sy, tx + sw, sy, tx, top, wp->tree_dapple);
            sp_disc(tx - sw / 2, sy, 2, wp->tree_dapple);
            sp_disc(tx + sw / 2, sy, 2, wp->tree_dapple);
            sp_disc(tx, sy + 1, 2, wp->tree_dapple);
        }
    } else {
        /* Storybook oak / crimson maple with tapering gnarled trunk, boughs & 4-tone leaf clusters */
        int trunk_h = 36 + scale * 6;
        int cy = ty - trunk_h;
        /* Gnarled tapering trunk with root flare */
        sp_tri(tx - 7, ty + 10, tx + 7, ty + 10, tx, cy - 4, wp->trunk_dk);
        sp_tri(tx - 5, ty + 10, tx + 4, ty + 10, tx, cy - 4, wp->trunk);
        sp_line(tx - 4, ty + 8, tx - 1, cy, wp->trunk_hi);
        /* Branching boughs */
        sp_line(tx, cy + 12, tx - 12, cy + 2, wp->trunk);
        sp_line(tx, cy + 10, tx + 11, cy + 3, wp->trunk_dk);

        int r = 15 + scale * 2;
        /* Layer 1: deep canopy underside shadow */
        sp_disc(tx - 10, cy + 3, r - 3, wp->tree_dk);
        sp_disc(tx + 10, cy + 4, r - 3, wp->tree_dk);
        sp_disc(tx,      cy + 2, r,     wp->tree_dk);
        /* Layer 2: rich mid-foliage billows */
        sp_disc(tx - 9,  cy - 1, r - 3, wp->tree_mid);
        sp_disc(tx + 9,  cy,     r - 4, wp->tree_mid);
        sp_disc(tx,      cy - 5, r,     wp->tree_mid);
        /* Layer 3: sunlit upper foliage clusters */
        sp_disc(tx - 6,  cy - 7, r - 5, wp->tree_hi);
        sp_disc(tx + 5,  cy - 8, r - 6, wp->tree_hi);
        /* Layer 4: warm sunlit canopy dapples */
        sp_disc(tx - 7,  cy - 10, 4, wp->tree_dapple);
        sp_disc(tx + 3,  cy - 12, 4, wp->tree_dapple);
    }
}

static void draw_backdrop_diorama(const wpal_t *wp, int shx, int shy)
{
    /* Multi-stop atmospheric sky */
    sp_vgrad(0, VIEW_Y, SP_W, 84, wp->sky_top, wp->sky_mid);
    sp_vgrad(0, VIEW_Y + 84, SP_W, SP_H - (VIEW_Y + 84), wp->sky_mid, wp->sky_bot);

    /* Mode-specific sky phenomena */
    int sun_x = 188 - (int)(g_cam_x * 0.14f) + shx;
    int sun_y = 74 + shy;

    if (g_mode == 2) {
        /* Twinkling alpine stars */
        for (int i = 0; i < 18; i++) {
            uint32_t h = sp_hash((uint32_t)i * 73u + 11u);
            int sx = (int)(h % (uint32_t)SP_W);
            int sy = VIEW_Y + 4 + (int)((h >> 9) % 72u);
            int tw = 135 + (int)(sp_sin(g_time * 2.6f + (float)i * 1.3f) * 105.0f);
            sp_px(sx, sy, sp_scale(RGB(224, 240, 255), tw));
        }
        /* Shimmering multi-band northern lights aurora ribbons */
        for (int ax = 0; ax < SP_W; ax += 5) {
            float wave1 = sp_sin((float)ax * 0.032f + g_time * 0.95f) * 11.0f;
            float wave2 = sp_cos((float)ax * 0.022f - g_time * 0.65f) * 7.0f;
            int ay1 = VIEW_Y + 26 + (int)lroundf(wave1);
            int ay2 = VIEW_Y + 34 + (int)lroundf(wave2);
            sp_fill_add(ax, ay1, 5, 16, RGB(8, 38, 34));
            sp_fill_add(ax, ay1 + 5, 5, 6, RGB(14, 64, 52));
            sp_fill_add(ax, ay2, 5, 10, RGB(22, 20, 48));
        }
        /* Cratered silver-frost moon */
        sp_disc_add(sun_x, sun_y, 26, wp->sun_glow);
        sp_disc_add(sun_x, sun_y, 17, wp->sun_glow);
        sp_disc(sun_x, sun_y, 12, wp->sun);
        sp_disc(sun_x - 3, sun_y - 2, 3, RGB(194, 212, 232));
        sp_disc(sun_x + 4, sun_y + 3, 2, RGB(194, 212, 232));
        sp_px(sun_x + 1, sun_y - 5, RGB(204, 222, 240));
    } else {
        /* Warm sunlit halo & glowing solar disc */
        sp_disc_add(sun_x, sun_y, 32, sp_scale(wp->sun_glow, 130));
        sp_disc_add(sun_x, sun_y, 20, wp->sun_glow);
        sp_disc(sun_x, sun_y, 13, wp->sun);
        sp_disc(sun_x - 2, sun_y - 2, 9, SP_WHITE);
    }

    /* Sculpted volumetric sunlit clouds */
    for (int i = 0; i < 3; i++) {
        int cx = (int)fmodf((float)(i * 104) + g_time * (4.0f + (float)i * 1.8f) - g_cam_x * 0.18f + 420.0f, 310.0f) - 35;
        int cy = 68 + (i & 1) * 18 + (i == 2 ? 8 : 0) + shy;
        draw_vol_cloud(cx, cy, 20 + (i & 1) * 5, 7 + (i == 1 ? 2 : 0), wp);
    }

    /* Far parallax layer (0.20x): misty rolling hills / faceted snowy alpine ridges */
    int far_off = (int)(g_cam_x * 0.20f) - shx;
    int base_f = far_off / 78, rem_f = far_off % 78;
    for (int i = -1; i <= 4; i++) {
        int ti = base_f + i;
        int hx = i * 78 - rem_f + 39;
        if (hx < -64 || hx > SP_W + 64) continue;
        int hy = 214 + shy;
        if (g_mode == 2) {
            /* Faceted alpine snowy peak: left sunlit snow face, right cool slate shadow face */
            int ph = 58 + ((ti * 23 + 11) & 15);
            sp_tri(hx - 56, hy + 18, hx, hy + 18, hx, hy - ph, wp->hill_far_hi);
            sp_tri(hx, hy + 18, hx + 56, hy + 18, hx, hy - ph, wp->hill_far);
            /* Snow cap glacier facet */
            sp_tri(hx - 20, hy - ph + 24, hx, hy - ph + 20, hx, hy - ph, SP_WHITE);
            sp_tri(hx, hy - ph + 20, hx + 18, hy - ph + 25, hx, hy - ph, wp->hill_far_hi);
        } else {
            int hr = 44 + ((ti * 17 + 5) & 15);
            sp_ellipse(hx, hy + 16, 62, hr, wp->hill_far_hi);
            sp_ellipse(hx + 3, hy + 20, 60, hr - 2, wp->hill_far);
            /* Tiny distant woodland ridge silhouettes */
            for (int k = -1; k <= 1; k++) {
                int sx = hx + k * 20;
                int sy = hy + 16 - hr + 6 + (k * k) * 3;
                sp_disc(sx, sy, 5, wp->hill_near);
            }
        }
    }

    /* Mid-near rolling meadow bank (0.34x parallax) */
    int mid_off = (int)(g_cam_x * 0.34f) - shx;
    int base_m = mid_off / 88, rem_m = mid_off % 88;
    for (int i = -1; i <= 4; i++) {
        int ti = base_m + i;
        int hx = i * 88 - rem_m + 44;
        if (hx < -68 || hx > SP_W + 68) continue;
        int hy = 224 + shy;
        int hr = 28 + ((ti * 13 + 5) & 7);
        sp_ellipse(hx, hy + 12, 66, hr, wp->hill_near_hi);
        sp_ellipse(hx + 2, hy + 15, 64, hr - 2, wp->hill_near);
    }

    /* Mid-ground lush storybook trees (0.45x parallax) */
    int near_off = (int)(g_cam_x * 0.45f) - shx;
    int base_t = near_off / 56, rem_t = near_off % 56;
    for (int i = -1; i <= 5; i++) {
        int ti = base_t + i;
        int tx = i * 56 - rem_t + 24;
        int ty = 216 + ((ti * 13) & 7) + shy;
        draw_story_tree(tx, ty, (ti & 1), g_mode, wp);
    }

    /* Soft diagonal additive sunbeams streaming through the woodland canopy (GLADE & AUTUMN) */
    if (g_mode != 2) {
        for (int b = 0; b < 3; b++) {
            int bx0 = 36 + b * 76 + (int)(sp_sin(g_time * 0.4f + (float)b) * 4.0f) - (int)(g_cam_x * 0.25f);
            for (int s = -6; s <= 6; s += 3) {
                sp_line_add(bx0 + s + 44, VIEW_Y + 2, bx0 + s - 28, 226, wp->beam);
            }
        }
    }

    /* Ancient gnarled framing trunks at left & right world borders */
    int lx = wx2sx(0.0f, shx), rx = wx2sx(WW, shx);
    if (lx > -16) {
        sp_fill(lx - 10, VIEW_Y, 12, VIEW_H, wp->trunk);
        sp_fill(lx - 1,  VIEW_Y, 2,  VIEW_H, wp->trunk_hi);
        sp_fill(lx - 10, VIEW_Y, 3,  VIEW_H, wp->trunk_dk);
        for (int by = VIEW_Y + 12; by < SP_H - 20; by += 26)
            sp_line(lx - 6, by, lx - 3, by + 10, wp->trunk_dk);
        sp_disc(lx + 4, VIEW_Y + 6, 14, wp->tree_dk);
        sp_disc(lx + 2, VIEW_Y + 3, 11, wp->tree_mid);
        sp_disc(lx + 8, VIEW_Y + 1, 7,  wp->tree_hi);
    }
    if (rx < SP_W + 16) {
        sp_fill(rx - 2, VIEW_Y, 12, VIEW_H, wp->trunk);
        sp_fill(rx - 2, VIEW_Y, 2,  VIEW_H, wp->trunk_hi);
        sp_fill(rx + 6, VIEW_Y, 4,  VIEW_H, wp->trunk_dk);
        for (int by = VIEW_Y + 18; by < SP_H - 20; by += 26)
            sp_line(rx + 2, by, rx + 5, by + 10, wp->trunk_dk);
        sp_disc(rx - 4, VIEW_Y + 6, 14, wp->tree_dk);
        sp_disc(rx - 2, VIEW_Y + 3, 11, wp->tree_mid);
        sp_disc(rx - 8, VIEW_Y + 1, 7,  wp->tree_hi);
    }
}

static void draw_water(const wpal_t *wp, int shx, int shy)
{
    int x0 = wx2sx(92.0f, shx);
    int x1 = wx2sx(228.0f, shx);
    int wy = wy2sy(WATER_Y, shy);
    int w = x1 - x0;
    if (w <= 0) return;

    int wh = SP_H - wy;
    int half = wh / 2;
    sp_vgrad(x0, wy, w, half, wp->water_top, wp->water_mid);
    sp_vgrad(x0, wy + half, w, wh - half, wp->water_mid, wp->water_deep);

    /* Smooth river pebbles nestled along the riverbed */
    int bed_y = wy2sy(FLOOR_Y, shy);
    for (int px = x0 + 8; px < x1 - 8; px += 15) {
        uint32_t h = sp_hash((uint32_t)(px - shx));
        int prx = 4 + (int)(h & 3u);
        int py = bed_y - 1 + (int)((h >> 3) & 2u);
        sp_ellipse(px, py, prx, 2, sp_mix(wp->earth_dk, wp->water_deep, 130));
        sp_px(px - 1, py - 1, sp_mix(wp->earth_hi, wp->water_mid, 120));
    }

    /* Gentle shimmering underwater caustic streaks */
    for (int k = 0; k < 5; k++) {
        int cx = x0 + 12 + k * 24 + (int)lroundf(sp_sin(g_time * 2.1f + (float)k * 1.4f) * 5.0f);
        int cy = wy + 8 + (k & 1) * 7;
        sp_fill_add(cx, cy, 11, 1, RGB(18, 36, 48));
    }

    /* Sparkling animated surface ripples & sunlit glints */
    for (int wx = x0 + 4; wx < x1 - 6; wx += 11) {
        int wave = (int)lroundf(sp_sin((float)wx * 0.14f + g_time * 4.5f) * 1.5f);
        sp_fill(wx, wy + wave, 6, 2, wp->water_foam);
        if (((wx - shx) & 15) < 5)
            sp_px(wx + 2, wy + wave, SP_WHITE);
    }

    /* Bright frothy foam lapping gently against both mossy banks */
    int foam_w = 5 + (int)lroundf(sp_sin(g_time * 3.8f) * 1.5f);
    sp_fill(x0 + 3, wy, foam_w, 2, wp->water_foam);
    sp_fill(x1 - 3 - foam_w, wy, foam_w, 2, wp->water_foam);

    /* Expanding concentric splash ripples */
    for (int i = 0; i < MAX_RIPPLES; i++) {
        const ripple_t *r = &W->ripples[i];
        if (r->life <= 0.0f) continue;
        float u = 1.0f - r->life / r->max_life;
        int rx_ = wx2sx(r->x, shx);
        int rw = 5 + (int)(u * 24.0f);
        sp_fill(rx_ - rw, wy + 1, rw * 2, 1, wp->water_foam);
        if (rw > 9)
            sp_fill(rx_ - rw / 2, wy + 3, rw, 1, sp_mix(wp->water_foam, wp->water_top, 110));
    }
}

static void draw(void)
{
    const wpal_t *wp = &wpals[g_mode];
    if (!W) {
        sp_clear(wp->sky_top);
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }

    int shx = 0, shy = 0;
    if (g_shake > 0.2f) {
        shx = (int)lroundf(sp_sin(g_time * 58.0f) * g_shake);
        shy = (int)lroundf(sp_cos(g_time * 51.0f) * g_shake);
    }

    draw_backdrop_diorama(wp, shx, shy);

    /* Ambient floating pollen/fireflies (GLADE), tumbling autumn leaves (AUTUMN), glittering snowflakes (FROST) */
    for (int i = 0; i < MAX_MOTES; i++) {
        const mote_t *m = &W->motes[i];
        int mx = wx2sx(m->x, shx), my = wy2sy(m->y, shy);
        if (mx < 0 || mx >= SP_W || my < VIEW_Y || my >= SP_H) continue;
        px_t mc = (i & 1) ? wp->mote_a : wp->mote_b;
        if (g_mode == 0) {
            /* Warm sunlit pollen & alternating glowing fireflies */
            if ((i & 3) == 0) {
                int glow = 90 + (int)(sp_sin(g_time * 4.2f + m->ph) * 60.0f);
                sp_disc_add(mx, my, 2, sp_scale(RGB(140, 132, 48), glow));
                sp_px(mx, my, SP_WHITE);
            } else {
                sp_px(mx, my, mc);
            }
        } else if (g_mode == 1) {
            /* Tumbling crimson & gold maple leaf */
            int tilt = (sp_sin(g_time * 4.0f + m->ph) > 0.0f) ? 1 : -1;
            sp_fill(mx, my, 3, 2, mc);
            sp_px(mx + tilt, my - 1, wp->detail_a);
        } else {
            /* Crisp glittering snowflakes */
            if (m->sz > 1) {
                sp_px(mx, my, SP_WHITE);
                sp_px(mx - 1, my, mc);
                sp_px(mx + 1, my, mc);
                sp_px(mx, my - 1, mc);
                sp_px(mx, my + 1, mc);
            } else {
                sp_px(mx, my, mc);
            }
        }
    }

    /* Sparkling brook water (behind banks, in front of background) */
    draw_water(wp, shx, shy);

    /* Lush platforms, sculpted timber logs & glacial ice ledges */
    for (int i = 0; i < W->nplats; i++)
        draw_platform(&W->plats[i], wp, shx, shy);

    /* Bouncy toadstool mushrooms */
    for (int i = 0; i < W->nshrooms; i++) {
        const shroom_t *m = &W->shrooms[i];
        int mx = wx2sx(m->x, shx), my = wy2sy(m->y, shy);
        if (mx < -18 || mx > SP_W + 18) continue;
        draw_shroom(mx, my, (int)m->r, m->squish, wp);
    }

    /* Bunnies! */
    for (int i = 0; i < 2; i++) {
        const bunny_t *b = &g_b[i];
        if (!b->alive) continue;
        int bx = wx2sx(b->x, shx);
        int by = wy2sy(b->y, shy);
        if (bx < -22 || bx > SP_W + 22) continue;
        bool blink = b->invuln > 0.0f && (((int)(g_time * 18.0f)) & 1);
        if (b->grounded) sp_shadow_ellipse(bx, by, 8, 2, 130);
        draw_bunny_sprite(bx, by, b->facing, i, b->squash, b->run_ph, b->ear_lag,
                          !b->grounded, b->diving, blink, g_time);
    }

    /* Particles: fluffy fur-tufts, golden stars, water splash droplets */
    for (int i = 0; i < MAX_PARTS; i++) {
        const part_t *p = &W->parts[i];
        if (p->life <= 0.0f) continue;
        int px = wx2sx(p->x, shx), py = wy2sy(p->y, shy);
        if (px < -4 || px >= SP_W + 4 || py < VIEW_Y || py >= SP_H) continue;
        if (p->kind == 0) {
            sp_disc(px, py, p->sz, p->col);
        } else if (p->kind == 1) {
            sp_fill(px - 2, py, 5, 1, p->col);
            sp_fill(px, py - 2, 1, 5, p->col);
        } else {
            sp_fill(px, py, p->sz, p->sz + 1, p->col);
        }
    }

    /* Floating score popups */
    for (int i = 0; i < MAX_POPS; i++) {
        const pop_t *p = &W->pops[i];
        if (p->life <= 0.0f) continue;
        int px = sp_clampi(wx2sx(p->x, shx), 36, SP_W - 36);
        int py = sp_clampi(wy2sy(p->y, shy), VIEW_Y + 6, SP_H - 36);
        sp_text_ink(SP_F_S, px - sp_text_w(SP_F_S, p->text) / 2 + 1, py + 1, p->text, RGB(18, 16, 24));
        sp_text(SP_F_S, px - sp_text_w(SP_F_S, p->text) / 2, py, p->text, p->col);
    }

    /* Crisp off-screen rival edge arrow + distance indicator (kept clear of 42px corners) */
    {
        int foe_id = g_role == 1 ? 0 : 1;
        const bunny_t *foe = &g_b[foe_id];
        if (foe->alive) {
            int fx = wx2sx(foe->x, 0);
            if (fx < 6 || fx > SP_W - 6) {
                bool right = fx > SP_W - 6;
                int iy = sp_clampi(wy2sy(foe->y - 10.0f, 0), 66, 224);
                px_t rc = foe_id == 0 ? RGB(44, 176, 255) : RGB(238, 48, 72);
                int dist_m = (int)(fabsf(foe->x - g_b[1 - foe_id].x) / 24.0f);
                if (dist_m < 1) dist_m = 1;
                if (right) {
                    sp_rrect(SP_W - 34, iy - 10, 26, 20, 5, sp_scale(sp_th.bg, 210));
                    sp_rrect_frame(SP_W - 34, iy - 10, 26, 20, 5, rc);
                    sp_tri(SP_W - 3, iy, SP_W - 8, iy - 5, SP_W - 8, iy + 5, rc);
                    sp_text_c(SP_F_S, SP_W - 21, iy - 5, sp_fmt("%dm", dist_m), SP_WHITE);
                } else {
                    sp_rrect(8, iy - 10, 26, 20, 5, sp_scale(sp_th.bg, 210));
                    sp_rrect_frame(8, iy - 10, 26, 20, 5, rc);
                    sp_tri(3, iy, 8, iy - 5, 8, iy + 5, rc);
                    sp_text_c(SP_F_S, 21, iy - 5, sp_fmt("%dm", dist_m), SP_WHITE);
                }
            }
        }
    }

    /* Top HUD band with subtle shade behind sp_hud_row so text pops on bright spring sky */
    sp_vgrad(0, 0, SP_W, VIEW_Y, sp_scale(sp_th.bg, 230), sp_scale(sp_th.bg2, 215));
    sp_fill(0, VIEW_Y - 1, SP_W, 1, sp_scale(sp_th.accent, 140));

    char v1[12], v2[12], v3[12];
    strcpy(v1, sp_fmt("%d", g_stomps[0]));
    strcpy(v2, sp_fmt("%d", g_stomps[1]));
    int sec = (int)g_match_t;
    strcpy(v3, sp_fmt("%d:%02d", sec / 60, sec % 60));
    sp_hud_row(g_role == 0 ? "P1*" : "P1", v1,
               g_role < 0 ? "CPU" : (g_role == 1 ? "P2*" : "P2"), v2,
               "GOAL 7", v3);

    /* Cute scarf-colored mini bunny badges inside P1 & P2 HUD boxes */
    sp_disc(68, 30, 5, RGB(250, 242, 228));
    sp_fill(65, 21, 2, 5, RGB(250, 242, 228));
    sp_fill(69, 21, 2, 5, RGB(250, 242, 228));
    sp_px(66, 23, RGB(255, 152, 178));
    sp_px(70, 23, RGB(255, 152, 178));
    sp_px(67, 29, RGB(48, 34, 34));
    sp_px(70, 29, RGB(48, 34, 34));
    sp_fill(64, 33, 9, 2, RGB(44, 178, 255));

    sp_disc(138, 30, 5, RGB(212, 134, 82));
    sp_fill(135, 21, 2, 5, RGB(212, 134, 82));
    sp_fill(139, 21, 2, 5, RGB(212, 134, 82));
    sp_px(136, 23, RGB(248, 172, 156));
    sp_px(140, 23, RGB(248, 172, 156));
    sp_px(137, 29, RGB(48, 30, 24));
    sp_px(140, 29, RGB(48, 30, 24));
    sp_fill(134, 33, 9, 2, RGB(238, 48, 72));

    /* Intro & Victory banners */
    if (g_state == ST_INTRO) {
        sp_banner(SP_W / 2, 132, "STOMP TO 7!", SP_GOLD);
        if (g_role >= 0)
            sp_banner(SP_W / 2, 158, g_role == 0 ? "YOU ARE CREAM (BLUE)" : "YOU ARE CINNAMON (RED)",
                      g_role == 0 ? RGB(96, 210, 255) : RGB(255, 112, 128));
    } else if (g_state == ST_OVER) {
        bool i_won = g_role == 1 ? (g_winner == 2) : (g_winner == 1);
        const char *msg = i_won ? "YOU WIN!" : (g_winner == 1 ? "P1 WINS!" : (g_role < 0 ? "CPU WINS!" : "P2 WINS!"));
        sp_banner(SP_W / 2, 138, msg, i_won ? SP_GREEN : SP_GOLD);
    }
}

static int32_t score(void)
{
    return g_role == 1 ? g_stomps[1] : g_stomps[0];
}

static const char *verdict(void)
{
    if (g_role == 0) return g_winner == 1 ? "YOU WIN!" : "P2 WINS!";
    if (g_role == 1) return g_winner == 2 ? "YOU WIN!" : "P1 WINS!";
    return g_winner == 1 ? "GLADE CHAMPION" : "OUT-HOPPED!";
}

/* ---- Launcher Icon: Lush Storybook Woodland Diorama (strictly clipped) ----- */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const wpal_t *wp = &wpals[m];

    const int x0 = cx - 99, y0 = cy - 49, w = 198, h = 98;
    const int x1 = x0 + w - 1, y1 = y0 + h - 1;

    /* Multi-stop storybook sky */
    sp_vgrad(x0, y0, w, 46, wp->sky_top, wp->sky_mid);
    sp_vgrad(x0, y0 + 46, w, h - 46, wp->sky_mid, wp->sky_bot);

    if (m == 2) {
        /* Twinkling stars + aurora ribbon clipped strictly inside [x0..x1, y0..y1] */
        for (int i = 0; i < 12; i++) {
            int sx = x0 + 6 + (int)(sp_hash((uint32_t)i * 29u) % 186u);
            int sy = y0 + 4 + (int)(sp_hash((uint32_t)i * 47u) % 34u);
            sp_px(sx, sy, RGB(224, 240, 255));
        }
        for (int ax = x0 + 2; ax < x1 - 4; ax += 6) {
            int ay = y0 + 16 + (int)lroundf(sp_sin((float)(ax - x0) * 0.045f + t * 1.1f) * 5.0f);
            sp_fill_add(ax, ay, 6, 8, RGB(10, 44, 38));
            sp_fill_add(ax, ay + 3, 6, 3, RGB(14, 64, 52));
        }
        sp_disc_add(cx - 64, y0 + 19, 13, wp->sun_glow);
        sp_disc(cx - 64, y0 + 19, 7, wp->sun);
        sp_disc(cx - 66, y0 + 18, 2, RGB(194, 212, 232));
    } else {
        /* Radiant sunlit disc + soft diagonal sunbeams strictly inside card */
        sp_disc_add(cx - 64, y0 + 19, 16, wp->sun_glow);
        sp_disc(cx - 64, y0 + 19, 8, wp->sun);
        sp_disc(cx - 65, y0 + 18, 5, SP_WHITE);
        for (int b = 0; b < 2; b++) {
            int bx = x0 + 46 + b * 74;
            for (int s = -4; s <= 4; s += 2)
                sp_line_add(bx + s + 18, y0 + 2, bx + s - 14, y1 - 24, wp->beam);
        }
    }

    /* Sculpted volumetric sunlit cloud floating cleanly in open upper sky */
    int clx = cx + 6 + (int)lroundf(sp_sin(t * 0.45f) * 10.0f);
    draw_vol_cloud(clx, y0 + 17, 17, 6, wp);

    /* Distant faceted snowy peaks (FROST) or misty rolling hills (GLADE/AUTUMN) */
    int hy = y0 + 74;
    if (m == 2) {
        sp_tri(x0 + 2,  hy, x0 + 52, hy, x0 + 52, y0 + 30, wp->hill_far_hi);
        sp_tri(x0 + 52, hy, x0 + 104, hy, x0 + 52, y0 + 30, wp->hill_far);
        sp_tri(x0 + 40, y0 + 42, x0 + 52, y0 + 40, x0 + 52, y0 + 30, SP_WHITE);
        sp_tri(x0 + 86, hy, x0 + 144, hy, x0 + 144, y0 + 26, wp->hill_far_hi);
        sp_tri(x0 + 144, hy, x1 - 2, hy, x0 + 144, y0 + 26, wp->hill_far);
        sp_tri(x0 + 132, y0 + 39, x0 + 144, y0 + 37, x0 + 144, y0 + 26, SP_WHITE);
    } else {
        /* Rolling hill silhouettes clamped neatly inside x0..x1 */
        sp_tri(x0, hy, x0 + 48, y0 + 48, x0 + 98, hy, wp->hill_far);
        sp_tri(x0 + 78, hy, x0 + 138, y0 + 44, x1, hy, wp->hill_far);
        sp_fill(x0, y0 + 58, w, 18, wp->hill_near);
    }

    /* Layered storybook trees flanking the glade (strictly within icon bounds) */
    const int tree_x[3] = { x0 + 24, x0 + 102, x0 + 174 };
    for (int k = 0; k < 3; k++) {
        int tx = tree_x[k], ty = y0 + 72;
        if (m == 2) {
            sp_fill(tx - 2, ty - 8, 4, 12, wp->trunk);
            sp_tri(tx - 12, ty - 4, tx + 12, ty - 4, tx, ty - 28, wp->tree_dk);
            sp_tri(tx - 10, ty - 14, tx + 10, ty - 14, tx, ty - 34, wp->tree_mid);
            sp_tri(tx - 7, ty - 22, tx + 7, ty - 22, tx, ty - 34, wp->tree_dapple);
        } else {
            sp_fill(tx - 2, ty - 16, 4, 20, wp->trunk);
            sp_disc(tx - 7, ty - 18, 9, wp->tree_dk);
            sp_disc(tx + 7, ty - 17, 9, wp->tree_dk);
            sp_disc(tx,     ty - 23, 11, wp->tree_mid);
            sp_disc(tx - 4, ty - 26, 7, wp->tree_hi);
            sp_disc(tx + 4, ty - 25, 6, wp->tree_hi);
            sp_disc(tx - 5, ty - 28, 3, wp->tree_dapple);
        }
    }

    /* Sparkling animated woodland brook along bottom middle */
    int brook_y = y0 + h - 18;
    sp_vgrad(x0, brook_y, w, 18, wp->water_top, wp->water_deep);
    for (int wx = x0 + 6; wx < x1 - 8; wx += 13) {
        int wave = (int)lroundf(sp_sin((float)wx * 0.2f + t * 5.0f) * 1.3f);
        sp_fill(wx, brook_y + 2 + wave, 7, 2, wp->water_foam);
    }

    /* Sculpted left & right mossy banks with scalloped overhang, stones & wildflowers/crystals */
    sp_vgrad(x0, y0 + h - 22, 64, 22, wp->earth_hi, wp->earth_dk);
    sp_fill(x0, y0 + h - 25, 64, 5, wp->turf);
    sp_fill(x0, y0 + h - 25, 63, 2, wp->turf_hi);
    for (int px = x0 + 4; px < x0 + 60; px += 8)
        sp_disc(px, y0 + h - 20, 2, wp->turf_dk);

    sp_vgrad(x0 + w - 64, y0 + h - 22, 64, 22, wp->earth_hi, wp->earth_dk);
    sp_fill(x0 + w - 64, y0 + h - 25, 64, 5, wp->turf);
    sp_fill(x0 + w - 63, y0 + h - 25, 63, 2, wp->turf_hi);
    for (int px = x0 + w - 60; px < x1 - 3; px += 8)
        sp_disc(px, y0 + h - 20, 2, wp->turf_dk);

    /* Tiny wildflowers / autumn leaves / ice crystals on the banks */
    for (int k = 0; k < 3; k++) {
        int fx = x0 + 10 + k * 14, fy = y0 + h - 27;
        if (m == 2) sp_tri(fx - 2, fy + 2, fx + 2, fy + 2, fx, fy - 3, wp->detail_a);
        else        sp_fill(fx, fy, 2, 2, (k & 1) ? wp->detail_b : wp->detail_a);
    }
    for (int k = 0; k < 3; k++) {
        int fx = x1 - 12 - k * 14, fy = y0 + h - 27;
        if (m == 2) sp_tri(fx - 2, fy + 2, fx + 2, fy + 2, fx, fy - 3, wp->detail_a);
        else        sp_fill(fx, fy, 2, 2, (k & 1) ? wp->detail_a : wp->detail_b);
    }

    /* Elevated rustic ringed timber / glacial ice ledge on left */
    int lx = x0 + 16, ly = y0 + 44, lw = 54;
    if (m == 2) {
        sp_rrect(lx, ly, lw, 8, 3, wp->ice_mid);
        sp_fill(lx + 2, ly, lw - 4, 2, wp->ice_hi);
        for (int ix = lx + 8; ix < lx + lw - 6; ix += 11)
            sp_tri(ix - 2, ly + 8, ix + 2, ly + 8, ix, ly + 12, wp->ice_hi);
    } else {
        sp_rrect(lx, ly, lw, 8, 3, wp->log_mid);
        sp_fill(lx + 3, ly + 1, lw - 6, 2, wp->log_hi);
        sp_fill(lx + 3, ly + 6, lw - 6, 2, wp->log_dk);
        sp_ellipse(lx + 3, ly + 4, 3, 3, wp->log_end);
        sp_ellipse(lx + lw - 4, ly + 4, 3, 3, wp->log_end);
        sp_px(lx + 3, ly + 4, wp->log_dk);
        sp_px(lx + lw - 4, ly + 4, wp->log_dk);
        sp_fill(lx + 14, ly, 12, 2, wp->turf_hi);
    }

    /* Physics-coherent Jump 'n Bump choreography:
     *   - Left bank:  x0..x0+64,      top = y0+h-25 (bank_y)
     *   - Right bank: x0+w-64..x1,    top = y0+h-25 (bank_y)
     *   - Toadstool:  x0+50,          cap top = bank_y - 10
     *   - Timber log: x0+16..x0+70,   top = y0+44
     * Every jump is a real parabola starting & ending on solid ground/mushroom/log,
     * and the toadstool ONLY squishes when P1 actually bounces off its cap! */
    const int bank_y = y0 + h - 25;
    const int shx = x0 + 50;
    const int sh_top = bank_y - 11;
    const float u = fmodf(t * 0.42f, 1.0f); /* smooth 2.38s full loop */

    /* P1 (Cream bunny, blue scarf):
     *   0.00..0.22: hops across left bank onto toadstool cap (x0+22 -> shx)
     *   0.22..0.60: spring-launched high arc over brook onto right bank (shx -> x1-36)
     *   0.60..0.76: quick landing settle & turn-around hop on right bank (x1-36 -> x1-46)
     *   0.76..1.00: soaring return leap over brook back to left bank (x1-46 -> x0+22) */
    float b1xf, b1yf, b1sq = 0.0f;
    int b1dir = 1;
    bool b1air = false, b1dive = false;
    float sh_squish = 0.0f;

    if (u < 0.22f) {
        float s = u / 0.22f;
        b1xf = sp_lerp((float)(x0 + 22), (float)shx, s);
        b1yf = sp_lerp((float)bank_y, (float)sh_top, s) - sp_sin(s * SP_PI) * 14.0f;
        b1dir = 1;
        b1air = (s > 0.06f && s < 0.94f);
        b1sq = (s < 0.14f || s > 0.88f) ? -0.22f : 0.18f * sp_sin(s * SP_PI);
    } else if (u < 0.60f) {
        float s = (u - 0.22f) / 0.38f;
        /* Mushroom spring compression right on bounce-off */
        if (s < 0.32f) sh_squish = 1.0f - s / 0.32f;
        b1xf = sp_lerp((float)shx, (float)(x1 - 34), s);
        b1yf = sp_lerp((float)sh_top, (float)bank_y, s) - sp_sin(s * SP_PI) * 34.0f;
        b1dir = 1;
        b1air = (s > 0.03f && s < 0.96f);
        b1dive = (s > 0.64f && s < 0.92f);
        b1sq = (s < 0.12f) ? -0.28f : (s > 0.90f ? -0.26f : 0.26f * sp_sin(s * SP_PI));
    } else if (u < 0.74f) {
        float s = (u - 0.60f) / 0.14f;
        b1xf = sp_lerp((float)(x1 - 34), (float)(x1 - 46), s);
        b1yf = (float)bank_y - sp_sin(s * SP_PI) * 8.0f;
        b1dir = -1;
        b1air = (s > 0.12f && s < 0.88f);
        b1sq = (s < 0.20f) ? -0.24f : 0.12f * sp_sin(s * SP_PI);
    } else {
        float s = (u - 0.74f) / 0.26f;
        b1xf = sp_lerp((float)(x1 - 46), (float)(x0 + 22), s);
        b1yf = (float)bank_y - sp_sin(s * SP_PI) * 36.0f;
        b1dir = -1;
        b1air = (s > 0.04f && s < 0.96f);
        b1sq = (s > 0.90f) ? -0.24f : 0.24f * sp_sin(s * SP_PI);
    }

    /* P2 (Cinnamon bunny, red scarf):
     *   0.00..0.34: playful grounded patrol hop on right bank (x1-24 -> x1-44)
     *   0.34..0.64: dodges P1's stomp-dive by leaping onto left timber log (x1-44 -> lx+34, ly)
     *   0.64..0.76: perches briefly & bounces on timber log (lx+34 -> lx+44, ly)
     *   0.76..1.00: leaps cleanly from timber log back onto right bank (lx+44 -> x1-24) */
    float b2xf, b2yf, b2sq = 0.0f;
    int b2dir = -1;
    bool b2air = false;
    const float log_x1 = (float)(lx + 34), log_x2 = (float)(lx + 44), log_y = (float)ly;

    if (u < 0.34f) {
        float s = u / 0.34f;
        b2xf = sp_lerp((float)(x1 - 22), (float)(x1 - 44), s);
        b2yf = (float)bank_y - fabsf(sp_sin(s * SP_PI * 2.0f)) * 9.0f;
        b2dir = -1;
        b2air = fabsf(sp_sin(s * SP_PI * 2.0f)) > 0.20f;
        b2sq = 0.14f * fabsf(sp_sin(s * SP_PI * 2.0f));
    } else if (u < 0.64f) {
        float s = (u - 0.34f) / 0.30f;
        b2xf = sp_lerp((float)(x1 - 44), log_x1, s);
        b2yf = sp_lerp((float)bank_y, log_y, s) - sp_sin(s * SP_PI) * 20.0f;
        b2dir = -1;
        b2air = (s > 0.04f && s < 0.96f);
        b2sq = (s < 0.12f || s > 0.90f) ? -0.22f : 0.22f * sp_sin(s * SP_PI);
    } else if (u < 0.76f) {
        float s = (u - 0.64f) / 0.12f;
        b2xf = sp_lerp(log_x1, log_x2, s);
        b2yf = log_y - sp_sin(s * SP_PI) * 6.0f;
        b2dir = 1;
        b2air = (s > 0.15f && s < 0.85f);
        b2sq = (s < 0.25f) ? -0.22f : 0.10f;
    } else {
        float s = (u - 0.76f) / 0.24f;
        b2xf = sp_lerp(log_x2, (float)(x1 - 22), s);
        b2yf = sp_lerp(log_y, (float)bank_y, s) - sp_sin(s * SP_PI) * 18.0f;
        b2dir = 1;
        b2air = (s > 0.04f && s < 0.96f);
        b2sq = (s > 0.88f) ? -0.24f : 0.20f * sp_sin(s * SP_PI);
    }

    draw_shroom(shx, bank_y, 10, sh_squish, wp);

    int b1x = sp_clampi((int)lroundf(b1xf), x0 + 16, x1 - 16);
    int b1y = sp_clampi((int)lroundf(b1yf), y0 + 26, bank_y);
    int b2x = sp_clampi((int)lroundf(b2xf), x0 + 16, x1 - 16);
    int b2y = sp_clampi((int)lroundf(b2yf), y0 + 26, bank_y);

    /* Subtle grounded contact shadows when bunnies are near solid ground/log */
    if (b1y > bank_y - 12 && (b1x <= x0 + 62 || b1x >= x0 + w - 62))
        sp_shadow_ellipse(b1x, bank_y, 7 - (bank_y - b1y) / 3, 2, 130);
    if (b2y > bank_y - 12 && (b2x <= x0 + 62 || b2x >= x0 + w - 62))
        sp_shadow_ellipse(b2x, bank_y, 7 - (bank_y - b2y) / 3, 2, 130);
    else if (b2x >= lx + 4 && b2x <= lx + lw - 4 && b2y <= ly + 2 && b2y > ly - 10)
        sp_shadow_ellipse(b2x, ly + 1, 6, 2, 130);

    draw_bunny_sprite(b2x, b2y, b2dir, 1, b2sq, t * 9.0f, (float)(-b2dir) * 1.4f, b2air, false, false, t);
    draw_bunny_sprite(b1x, b1y, b1dir, 0, b1sq, t * 9.0f, (float)(-b1dir) * 1.6f, b1air, b1dive, false, t);

    /* Golden bounce burst right above toadstool when P1 springs off it */
    if (sh_squish > 0.35f) {
        int sx = shx, sy = sh_top - 4;
        sp_fill(sx - 5, sy, 11, 1, SP_GOLD);
        sp_fill(sx, sy - 5, 1, 11, SP_GOLD);
        sp_px(sx, sy, SP_WHITE);
    }

    /* Ambient drifting pollen / leaves / snow strictly inside window */
    for (int i = 0; i < 7; i++) {
        int mx = x0 + 8 + (int)fmodf((float)(i * 31) + t * 14.0f, (float)(w - 16));
        int my = y0 + 8 + (int)fmodf((float)(i * 19) + t * (9.0f + (float)(i & 1) * 6.0f), (float)(h - 28));
        sp_fill(mx, my, 2, 2, (i & 1) ? wp->mote_a : wp->mote_b);
    }
}

/* ---- Boot Parade Mascot: Fluffy Cinnamon Bunny with Crimson Scarf (fixed RGB only) ---- */
static void mascot(int x, int y, float t)
{
    /* Strictly own fixed RGB colors (no sp_th!) */
    float cycle = fmodf(t * 2.7f, 1.0f);
    float arc = sp_sin(cycle * SP_PI);
    int hop_y = y - (int)(arc * 16.0f);
    float squash = cycle < 0.15f ? -0.30f : (arc > 0.65f ? 0.25f : 0.0f);
    draw_bunny_sprite(x, hop_y, 1, 1, squash, t * 10.0f, -2.0f * arc, arc > 0.08f, false, false, t);
}

const sp_game_t game_stomp = {
    .name = "STOMP GLADE",
    .sub = "WOODLAND HOP DUEL",
    .pal = pal,
    .ui = SP_UI_ROUND,
    .song = &song,
    .help = {
        "STICK: RUN     B: JUMP",
        "A: STOMP DIVE / DASH HOP",
        "STOMP RIVAL - FIRST TO 7!",
    },
    .unit = " STOMPS",
    .decimals = 0,
    .start = start,
    .update = update,
    .draw = draw,
    .score = score,
    .verdict = verdict,
    .icon = icon,
    .mascot = mascot,
    .modes = { "GLADE", "AUTUMN", "FROST" },
    .start_mp = start_mp,
    .update_mp = update_mp,
};
