/* tankridge.c -- TANK RIDGE: ARTILLERY TERRAIN DUEL.
 *
 * Classic turn-based 2-player USB-C Link (and 1P vs CPU) artillery duel over
 * real destructible 2D cross-section terrain across three lush worlds:
 *   0 HILLS  -- Golden-afternoon alpine valley, sunlit clouds, windmill & verdant strata
 *   1 DESERT -- Canyon twilight, glowing setting sun, red-rock mesas & sandstone strata
 *   2 WINTER -- Deep alpine aurora night, cratered frost moon, snowy peaks & permafrost
 */
#include "../sp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define GRAV          150.0f
#define WIND_ACCEL    5.8f
#define GROUND_MAX_Y  236
#define GROUND_MIN_Y  118
#define MAX_HP        100
#define MAX_SHELLS    4
#define MAX_TRAIL     44
#define MAX_PARTS     120
#define MAX_BLASTS    8
#define MAX_POPUPS    6
#define N_CLOUDS      5
#define N_FLAKES      30
#define N_STARS       36
#define STRATA_LUT_N  (SP_H + 40)

enum { WPN_SHELL = 0, WPN_HEAVY = 1, WPN_CLUSTER = 2 };
enum { ST_INTRO, ST_AIM, ST_FLIGHT, ST_SETTLE, ST_OVER };

typedef struct {
    float x, y;
    float vy;
    float tilt;                         /* gentle slope tilt (-0.36..0.36 rad) */
    int hp;
    float ang;                          /* elevation 5..85 deg from own facing dir */
    float pwr;                          /* 20..100 % */
    int weapon;                         /* WPN_* */
    int ammo[3];                        /* 99, 2, 2 */
    float recoil;                       /* 0..1 */
    float muzzle_t;
    float flash_t;
    float smoke_cd;
    bool dead;
} tank_t;

typedef struct {
    bool active;
    bool primary;                       /* records trail into prev_trail */
    bool split_done;
    int owner;
    int weapon;
    float x, y, vx, vy;
    float age;
    float trail_t;
} shell_t;

typedef struct {
    int16_t x, y;
} pt_t;

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t sz;
    uint8_t kind;                       /* 0=clod/grav, 1=smoke/rise, 2=add spark, 3=arc ember */
} part_t;

typedef struct {
    float x, y;
    float t, dur;
    float max_r;
    uint8_t heavy;
} blast_t;

typedef struct {
    float x, y, vx;
    int16_t rx, ry;
    uint8_t seed;
} cloud_t;

typedef struct {
    float x, y, vx, vy, ph;
    uint8_t sz;
} flake_t;

typedef struct {
    float x, y, life;
    px_t col;
    char txt[12];
} popup_t;

typedef struct {
    uint16_t height[SP_W];              /* destructible terrain surface Y */
    uint8_t scorch[SP_W];               /* crater char intensity 0..255 */
    uint8_t ember[SP_W];                /* fresh crater ember glow 0..255 */
    uint8_t decor[SP_W];                /* 0 none, 1..3 biome micro-props */
    int8_t strata_wv[SP_W];             /* smooth undulating geological strata wave */
    uint8_t soil_d[SP_W];               /* smooth soil/sandstone/permafrost thickness */
    px_t strata_lut[STRATA_LUT_N];      /* precomputed organic bedrock strata palette */
    uint32_t bg_seed;
    int16_t star_x[N_STARS];
    int16_t star_y[N_STARS];
    uint8_t star_p[N_STARS];
    cloud_t clouds[N_CLOUDS];
    flake_t flakes[N_FLAKES];
    shell_t shells[MAX_SHELLS];
    pt_t cur_trail[MAX_TRAIL];
    int cur_trail_n;
    pt_t prev_trail[2][MAX_TRAIL];
    int prev_trail_n[2];
    part_t parts[MAX_PARTS];
    blast_t blasts[MAX_BLASTS];
    popup_t popups[MAX_POPUPS];
} world_t;

/* Compact static state (< 512 bytes); large buffers live in sp_alloc() */
static world_t *W;
static tank_t tk[2];
static int g_mode;
static int mp_role = -1;                /* -1 1P vs CPU, 0 Host(P1), 1 Join(P2) */
static int g_state;
static int turn;                        /* 0 = P1, 1 = P2 */
static int wind;                        /* -9 .. +9 */
static int winner;                      /* 0 none/draw, 1 P1, 2 P2 */
static int turn_count;
static float anim_t;
static float state_t;
static float shake_t;
static float shake_amp;
static float flash_t;
static float aim_snd_cd;

/* Deterministic CPU solver state */
static bool ai_solved;
static float ai_tgt_ang;
static float ai_tgt_pwr;
static int ai_tgt_wpn;
static float ai_think_t;
static float ai_fire_delay;

/* ---- palettes & atmospheric themes ------------------------------------------ */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 126, 204,  76 }, { 244, 252, 212 }, { 16, 26, 20 }, { 26, 40, 32 } }, /* 0 HILLS */
    { { 242, 164,  68 }, { 255, 238, 198 }, { 30, 16, 20 }, { 48, 28, 24 } }, /* 1 DESERT */
    { { 112, 210, 250 }, { 234, 248, 255 }, { 12, 18, 34 }, { 20, 34, 54 } }, /* 2 WINTER */
};

typedef struct {
    px_t sky_top, sky_mid, sky_bot;
    px_t cloud_hi, cloud_mid, cloud_sh;
    px_t cap_hi, cap_mid, cap_lo;
    px_t soil_hi, soil_mid, soil_lo;
    px_t rock_hi, rock_mid, rock_lo, rock_deep;
    px_t scorch_hi, scorch_mid, scorch_lo;
    px_t decor_a, decor_b, decor_c;
} biome_t;

static const biome_t biomes[3] = {
    /* 0: HILLS -- golden afternoon sky, lush grass, warm loamy topsoil, natural slate strata */
    { RGB(44, 118, 204),  RGB(128, 202, 224), RGB(252, 234, 186),
      RGB(255, 253, 246), RGB(242, 238, 228), RGB(192, 202, 214),
      RGB(168, 226, 86),  RGB(92, 178, 56),   RGB(52, 124, 42),
      RGB(146, 98, 58),   RGB(116, 74, 44),   RGB(86, 54, 34),
      RGB(98, 96, 92),    RGB(76, 78, 84),    RGB(56, 60, 68),    RGB(34, 38, 46),
      RGB(68, 56, 48),    RGB(44, 36, 32),    RGB(24, 20, 18),
      RGB(114, 198, 66),  RGB(255, 222, 76),  RGB(255, 250, 240) },
    /* 1: DESERT -- dramatic canyon twilight, rippled sand, ochre sandstone, red-rock strata */
    { RGB(72, 34, 78),    RGB(228, 116, 72),  RGB(255, 220, 130),
      RGB(255, 220, 158), RGB(236, 152, 112), RGB(168, 82, 88),
      RGB(254, 224, 152), RGB(230, 184, 108), RGB(194, 138, 72),
      RGB(196, 116, 62),  RGB(168, 88, 48),   RGB(134, 66, 40),
      RGB(148, 78, 50),   RGB(118, 58, 42),   RGB(88, 42, 34),    RGB(52, 24, 26),
      RGB(72, 48, 40),    RGB(46, 30, 26),    RGB(24, 16, 16),
      RGB(132, 92, 66),   RGB(64, 138, 62),   RGB(98, 172, 78) },
    /* 2: WINTER -- alpine aurora twilight, sparkling snow cap, blue permafrost, dark granite */
    { RGB(12, 20, 52),    RGB(38, 74, 128),   RGB(126, 172, 208),
      RGB(198, 220, 244), RGB(132, 160, 196), RGB(76, 102, 142),
      RGB(250, 254, 255), RGB(212, 232, 248), RGB(154, 188, 220),
      RGB(126, 170, 206), RGB(92, 136, 174),  RGB(64, 100, 138),
      RGB(92, 106, 128),  RGB(68, 80, 102),   RGB(48, 58, 78),    RGB(26, 34, 48),
      RGB(72, 78, 88),    RGB(46, 50, 58),    RGB(24, 28, 36),
      RGB(34, 82, 68),    RGB(242, 250, 255), RGB(158, 224, 252) },
};

/* ---- sound effects ---------------------------------------------------------- */
static void sfx_fire(int wpn)
{
    sp_snd_flush();
    if (wpn == WPN_HEAVY) {
        sp_voice(SP_WV_SAW);
        sp_noise(55);
        sp_sweep(220, 62, 120);
    } else if (wpn == WPN_CLUSTER) {
        sp_voice(SP_WV_PULSE);
        sp_noise(28);
        sp_sweep(540, 180, 80);
    } else {
        sp_voice(SP_WV_SAW);
        sp_noise(34);
        sp_sweep(340, 110, 85);
    }
}

static void sfx_split(void)
{
    sp_voice(SP_WV_PULSE);
    sp_tone(780, 24);
    sp_tone(1120, 32);
}

static void sfx_explode(bool big)
{
    sp_snd_flush();
    sp_voice(SP_WV_SAW);
    sp_noise(big ? 115 : 70);
    sp_sweep(big ? 150 : 210, 44, big ? 135 : 85);
}

static void sfx_tick(void)
{
    sp_voice(SP_WV_TRI);
    sp_tone(620, 14);
}

/* ---- helpers ---------------------------------------------------------------- */
static float tank_world_rad(int idx, float deg)
{
    float r = deg * (SP_PI / 180.0f);
    return idx == 0 ? -r : (-SP_PI + r);
}

static float shell_speed(float pwr, int wpn)
{
    float s = 64.0f + pwr * 1.48f;
    if (wpn == WPN_HEAVY) s *= 0.94f;
    return s;
}

static float ground_at_span(float fx)
{
    int cx = sp_clampi((int)lroundf(fx), 5, SP_W - 6);
    int sum = 0;
    for (int dx = -5; dx <= 5; dx++)
        sum += (int)W->height[cx + dx];
    return (float)sum / 11.0f;
}

static float ground_slope(float fx)
{
    int x0 = sp_clampi((int)lroundf(fx) - 7, 0, SP_W - 1);
    int x1 = sp_clampi((int)lroundf(fx) + 7, 0, SP_W - 1);
    float dy = (float)((int)W->height[x1] - (int)W->height[x0]);
    return sp_clampf(atan2f(dy, 14.0f), -0.36f, 0.36f);
}

static void muzzle_pos(int idx, float *mx, float *my)
{
    const tank_t *t = &tk[idx];
    float rad = tank_world_rad(idx, t->ang);
    float tx = t->x;
    float ty = t->y - 11.0f;
    *mx = tx + cosf(rad) * 16.0f;
    *my = ty + sinf(rad) * 16.0f;
}

static void spawn_part(float x, float y, float vx, float vy, float life, px_t col, int sz, int kind)
{
    for (int i = 0; i < MAX_PARTS; i++) {
        if (W->parts[i].life <= 0.0f) {
            W->parts[i] = (part_t){ x, y, vx, vy, life, life, col, (uint8_t)sz, (uint8_t)kind };
            return;
        }
    }
}

static void spawn_blast(float x, float y, float max_r, float dur, bool heavy)
{
    for (int i = 0; i < MAX_BLASTS; i++) {
        if (W->blasts[i].dur <= 0.0f || W->blasts[i].t >= W->blasts[i].dur) {
            W->blasts[i] = (blast_t){ x, y, 0.0f, dur, max_r, heavy ? 1 : 0 };
            return;
        }
    }
}

static void spawn_popup(float x, float y, const char *txt, px_t col)
{
    for (int i = 0; i < MAX_POPUPS; i++) {
        if (W->popups[i].life <= 0.0f) {
            W->popups[i].x = sp_clampf(x, 28.0f, (float)SP_W - 28.0f);
            W->popups[i].y = sp_clampf(y, 58.0f, 220.0f);
            W->popups[i].life = 1.25f;
            W->popups[i].col = col;
            snprintf(W->popups[i].txt, sizeof W->popups[i].txt, "%s", txt);
            return;
        }
    }
}

/* ---- terrain & strata generation -------------------------------------------- */
static void build_strata_lut(uint32_t seed)
{
    const biome_t *bm = &biomes[g_mode];
    float ph1 = (float)(seed & 255u) * 0.025f;
    float ph2 = (float)((seed >> 8) & 255u) * 0.025f;

    for (int i = 0; i < STRATA_LUT_N; i++) {
        float fi = (float)i;
        /* Varied multi-frequency geological bedding bands (no repetitive zigzag!) */
        float b1 = sinf(fi * 0.13f + ph1);
        float b2 = cosf(fi * 0.29f + ph2) * 0.55f;
        float b3 = sinf(fi * 0.57f + ph1 * 1.7f) * 0.22f;
        float v = (b1 + b2 + b3) * 0.32f + 0.5f;
        v = sp_clampf(v, 0.0f, 1.0f);

        px_t base;
        if (v < 0.34f) {
            base = sp_mix(bm->rock_lo, bm->rock_mid, (int)(v / 0.34f * 256.0f));
        } else if (v < 0.72f) {
            base = sp_mix(bm->rock_mid, bm->rock_hi, (int)((v - 0.34f) / 0.38f * 256.0f));
        } else {
            /* Subtle mineral/sediment seam highlight */
            base = sp_mix(bm->rock_hi, bm->soil_lo, (int)((v - 0.72f) / 0.28f * 150.0f));
        }

        /* Natural depth shading: gradually deepens toward bottom bedrock */
        float depth = sp_clampf((fi - 148.0f) / 145.0f, 0.0f, 1.0f);
        int dt = (int)(depth * depth * 185.0f);
        W->strata_lut[i] = sp_mix(base, bm->rock_deep, dt);
    }
}

static void gen_terrain(void)
{
    W->bg_seed = sp_rand();
    float p1 = sp_rndf() * SP_TAU;
    float p2 = sp_rndf() * SP_TAU;
    float p3 = sp_rndf() * SP_TAU;
    float f1 = 0.022f + sp_rndf() * 0.014f;
    float f2 = 0.052f + sp_rndf() * 0.022f;
    float peak_x = 104.0f + sp_rndf() * 32.0f;
    float peak_h = (g_mode == 2 ? 42.0f : (g_mode == 1 ? 34.0f : 36.0f)) + sp_rndf() * 14.0f;
    float peak_w = (g_mode == 1 ? 34.0f : 42.0f) + sp_rndf() * 14.0f;

    int tx0 = 42 + sp_rnd(18);
    int tx1 = 180 + sp_rnd(18);

    build_strata_lut(W->bg_seed);

    for (int x = 0; x < SP_W; x++) {
        float fx = (float)x;
        float h = 195.0f;
        h += sinf(fx * f1 + p1) * 16.0f;
        h += sinf(fx * f2 + p2) * 7.5f;
        h += cosf(fx * 0.095f + p3) * 3.0f;

        /* Central tactical ridge / plateau */
        float d = (fx - peak_x) / peak_w;
        if (g_mode == 1) {
            /* Desert mesa: flat-topped stepped crest */
            float m = expf(-d * d * 1.4f);
            if (m > 0.62f) m = 0.62f + (m - 0.62f) * 0.25f;
            h -= peak_h * m;
        } else if (g_mode == 2) {
            /* Winter alpine crag */
            float m = expf(-fabsf(d) * 1.55f);
            h -= peak_h * m;
        } else {
            /* Rolling green hill */
            h -= peak_h * expf(-d * d);
        }

        W->height[x] = (uint16_t)sp_clampi((int)lroundf(h), GROUND_MIN_Y + 12, GROUND_MAX_Y - 14);
        W->scorch[x] = 0;
        W->ember[x] = 0;
        W->decor[x] = 0;

        /* Smooth organic geological strata wave & soil thickness */
        float sw = sinf(fx * 0.025f + p1) * 6.5f + cosf(fx * 0.058f + p2) * 3.2f + sinf(fx * 0.11f + p3) * 1.4f;
        W->strata_wv[x] = (int8_t)sp_clampi((int)lroundf(sw), -12, 12);

        float sd = 13.5f + sinf(fx * 0.044f + p2) * 3.0f + cosf(fx * 0.092f + p3) * 1.6f;
        W->soil_d[x] = (uint8_t)sp_clampi((int)lroundf(sd), 9, 19);
    }

    /* Level cozy firing pads under both tanks so they sit cleanly */
    int pads[2] = { tx0, tx1 };
    for (int p = 0; p < 2; p++) {
        int cx = pads[p];
        int base_h = sp_clampi((int)W->height[cx], 158, 212);
        for (int dx = -18; dx <= 18; dx++) {
            int x = cx + dx;
            if (x < 0 || x >= SP_W) continue;
            float w = 1.0f - (float)abs(dx) / 19.0f;
            w = w * w * (3.0f - 2.0f * w);
            W->height[x] = (uint16_t)lroundf(sp_lerp((float)W->height[x], (float)base_h, w));
        }
    }

    /* Scatter authentic surface props away from tank pads */
    for (int x = 8; x < SP_W - 8; x++) {
        if (abs(x - tx0) < 18 || abs(x - tx1) < 18) continue;
        int r = sp_rnd(100);
        if (g_mode == 0) {
            if (r < 14) W->decor[x] = 1;           /* lush grass tuft */
            else if (r < 17) W->decor[x] = 2;      /* daisy / buttercup wildflower */
            else if (r == 18) W->decor[x] = 3;     /* meadow pink flower */
        } else if (g_mode == 1) {
            if (r < 5) W->decor[x] = 1;            /* desert boulder */
            else if (r < 8 && (x % 3 == 0)) W->decor[x] = 2; /* saguaro cactus */
            else if (r < 13) W->decor[x] = 3;      /* dry desert scrub */
        } else {
            if (r < 6 && (x % 2 == 0)) W->decor[x] = 1; /* snow-dusted spruce */
            else if (r < 12) W->decor[x] = 2;      /* sparkling snow drift */
            else if (r == 13) W->decor[x] = 3;     /* frost boulder */
        }
    }

    /* Stars (used in WINTER) */
    for (int i = 0; i < N_STARS; i++) {
        W->star_x[i] = (int16_t)sp_rnd(SP_W);
        W->star_y[i] = (int16_t)(42 + sp_rnd(96));
        W->star_p[i] = (uint8_t)sp_rnd(256);
    }

    /* Volumetric clouds (spaced cleanly below HUD, wind vane, and moon) */
    for (int i = 0; i < N_CLOUDS; i++) {
        W->clouds[i].x = (float)(i * 54 + 16 + sp_rnd(18));
        W->clouds[i].y = (g_mode == 2 ? 84.0f : 68.0f) + (float)((i & 1) * 18 + sp_rnd(12));
        W->clouds[i].vx = 2.6f + sp_rndf() * 3.8f;
        W->clouds[i].rx = (int16_t)(16 + sp_rnd(10));
        W->clouds[i].ry = (int16_t)(6 + sp_rnd(3));
        W->clouds[i].seed = (uint8_t)(i * 41 + 7);
    }

    /* Ambient drifting particles (snowflakes in WINTER, warm dust motes in DESERT, pollen in HILLS) */
    for (int i = 0; i < N_FLAKES; i++) {
        W->flakes[i].x = sp_rndf() * (float)SP_W;
        W->flakes[i].y = 44.0f + sp_rndf() * 185.0f;
        W->flakes[i].vx = g_mode == 1 ? sp_rnd_range(6.0f, 14.0f) : sp_rnd_range(-5.0f, 5.0f);
        W->flakes[i].vy = g_mode == 2 ? sp_rnd_range(12.0f, 24.0f) : sp_rnd_range(2.5f, 7.5f);
        W->flakes[i].ph = sp_rndf() * SP_TAU;
        W->flakes[i].sz = (uint8_t)(1 + (sp_rnd(4) == 0 ? 1 : 0));
    }

    /* Place tanks */
    for (int i = 0; i < 2; i++) {
        memset(&tk[i], 0, sizeof tk[i]);
        tk[i].x = (float)pads[i];
        tk[i].y = ground_at_span(tk[i].x);
        tk[i].tilt = ground_slope(tk[i].x);
        tk[i].hp = MAX_HP;
        tk[i].ang = 46.0f;
        tk[i].pwr = 62.0f;
        tk[i].weapon = WPN_SHELL;
        tk[i].ammo[WPN_SHELL] = 99;
        tk[i].ammo[WPN_HEAVY] = 2;
        tk[i].ammo[WPN_CLUSTER] = 2;
    }
}

static void roll_wind(bool first)
{
    if (first) {
        wind = sp_rnd(11) - 5;
    } else {
        int delta = sp_rnd(7) - 3;
        wind = sp_clampi(wind + delta, -9, 9);
    }
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    g_mode = sp_clampi(mode, 0, 2);
    mp_role = role;
    W = (world_t *)sp_alloc(sizeof *W);
    if (!W) return;

    gen_terrain();
    roll_wind(true);
    turn = 0;
    winner = 0;
    turn_count = 0;
    anim_t = 0.0f;
    g_state = ST_INTRO;
    state_t = 1.05f;
    shake_t = 0.0f;
    shake_amp = 0.0f;
    flash_t = 0.0f;
    aim_snd_cd = 0.0f;
    ai_solved = false;
}

static void start(int mode)
{
    start_mp(mode, -1, 1u);
}

/* ---- crater carving & blast damage ------------------------------------------ */
static void detonate(float bx, float by, int wpn)
{
    const biome_t *bm = &biomes[g_mode];
    int crater_r = (wpn == WPN_HEAVY) ? 23 : (wpn == WPN_CLUSTER ? 11 : 15);
    float dmg_r  = (wpn == WPN_HEAVY) ? 38.0f : (wpn == WPN_CLUSTER ? 24.0f : 30.0f);
    float max_dmg = (wpn == WPN_HEAVY) ? 62.0f : (wpn == WPN_CLUSTER ? 25.0f : 48.0f);

    /* Carve circular crater into height[x], char rim, and ignite fresh crater embers */
    int ix = (int)lroundf(bx);
    for (int dx = -crater_r - 4; dx <= crater_r + 4; dx++) {
        int x = ix + dx;
        if (x < 0 || x >= SP_W) continue;
        int adx = abs(dx);
        if (adx <= crater_r) {
            float chord = sqrtf((float)(crater_r * crater_r - dx * dx));
            float bot_y = by + chord * 0.92f;
            if (bot_y > (float)W->height[x]) {
                int nh = sp_clampi((int)lroundf(bot_y), GROUND_MIN_Y, GROUND_MAX_Y);
                W->height[x] = (uint16_t)nh;
            }
            W->decor[x] = 0;
            W->scorch[x] = 255;
            int em = 255 - (adx * 95) / (crater_r + 1);
            if (em > (int)W->ember[x]) W->ember[x] = (uint8_t)em;
        } else {
            int add = 200 - (adx - crater_r) * 42;
            if (add > (int)W->scorch[x]) W->scorch[x] = (uint8_t)add;
            if (adx <= crater_r + 2) W->decor[x] = 0;
        }
    }

    /* Layered fireball & shockwave burst */
    spawn_blast(bx, by - 2.0f,
                (wpn == WPN_HEAVY) ? 25.0f : (wpn == WPN_CLUSTER ? 13.0f : 18.0f),
                (wpn == WPN_HEAVY) ? 0.56f : (wpn == WPN_CLUSTER ? 0.34f : 0.44f),
                wpn == WPN_HEAVY);

    /* Flying soil/rock clods */
    int n_clods = (wpn == WPN_HEAVY) ? 24 : (wpn == WPN_CLUSTER ? 11 : 17);
    for (int i = 0; i < n_clods; i++) {
        float a = -SP_PI * 0.08f - sp_rndf() * SP_PI * 0.84f;
        float spd = (wpn == WPN_HEAVY ? 68.0f : 50.0f) + sp_rndf() * 98.0f;
        px_t c = (i % 3 == 0) ? bm->soil_hi : (i % 3 == 1 ? bm->rock_mid : bm->cap_mid);
        spawn_part(bx + sp_rnd_range(-5.0f, 5.0f), by - 2.0f,
                   cosf(a) * spd, sinf(a) * spd - 22.0f,
                   0.48f + sp_rndf() * 0.58f, c, (i & 1) ? 2 : 1, 0);
    }

    /* Glowing arc debris & fiery core sparks */
    int n_fire = (wpn == WPN_HEAVY) ? 22 : (wpn == WPN_CLUSTER ? 10 : 16);
    for (int i = 0; i < n_fire; i++) {
        float a = (i < n_fire / 2) ? (-SP_PI * 0.10f - sp_rndf() * SP_PI * 0.80f) : (sp_rndf() * SP_TAU);
        float spd = (i < n_fire / 2) ? (56.0f + sp_rndf() * 88.0f) : (14.0f + sp_rndf() * (wpn == WPN_HEAVY ? 68.0f : 46.0f));
        px_t c = (i % 3 == 0) ? RGB(255, 250, 206) : (i % 3 == 1 ? RGB(255, 182, 46) : RGB(246, 78, 32));
        spawn_part(bx, by - 2.0f, cosf(a) * spd, sinf(a) * spd - 12.0f,
                   (i < n_fire / 2) ? (0.42f + sp_rndf() * 0.44f) : (0.20f + sp_rndf() * 0.30f),
                   c, (wpn == WPN_HEAVY ? 3 : 2), (i < n_fire / 2) ? 3 : 2);
    }

    /* Rising dark billowing smoke puffs */
    int n_smoke = (wpn == WPN_HEAVY) ? 16 : (wpn == WPN_CLUSTER ? 7 : 11);
    for (int i = 0; i < n_smoke; i++) {
        spawn_part(bx + sp_rnd_range(-7.0f, 7.0f), by + sp_rnd_range(-5.0f, 2.0f),
                   (float)wind * 1.5f + sp_rnd_range(-14.0f, 14.0f),
                   sp_rnd_range(-34.0f, -12.0f),
                   0.72f + sp_rndf() * 0.65f,
                   (i % 3 == 0) ? RGB(56, 52, 50) : ((i % 3 == 1) ? RGB(92, 86, 82) : RGB(132, 124, 118)),
                   (wpn == WPN_HEAVY ? 4 : 3), 1);
    }

    /* Apply direct & smooth splash damage to both tanks */
    for (int i = 0; i < 2; i++) {
        if (tk[i].dead) continue;
        float dx = bx - tk[i].x;
        float dy = by - (tk[i].y - 7.5f);
        float dist = sqrtf(dx * dx + dy * dy);
        if (dist < dmg_r) {
            float k = 1.0f - dist / dmg_r;
            int dmg = (int)lroundf(max_dmg * (dist < 10.5f ? 1.0f : (0.18f + 0.82f * k * k)));
            if (dmg < 4) dmg = 4;
            tk[i].hp -= dmg;
            if (tk[i].hp < 0) tk[i].hp = 0;
            tk[i].flash_t = 0.24f;
            spawn_popup(tk[i].x, tk[i].y - 24.0f,
                        dist < 10.5f ? sp_fmt("-%d!", dmg) : sp_fmt("-%d", dmg),
                        dist < 10.5f ? SP_GOLD : SP_RED);
            if (tk[i].hp == 0) {
                tk[i].dead = true;
                spawn_blast(tk[i].x, tk[i].y - 8.0f, 20.0f, 0.58f, true);
                for (int k2 = 0; k2 < 24; k2++) {
                    float a = sp_rndf() * SP_TAU;
                    float s = 24.0f + sp_rndf() * 88.0f;
                    spawn_part(tk[i].x, tk[i].y - 8.0f, cosf(a) * s, sinf(a) * s - 32.0f,
                               0.45f + sp_rndf() * 0.62f,
                               (k2 & 1) ? RGB(255, 198, 64) : RGB(246, 74, 34), 2, 3);
                }
            }
        }
    }

    shake_t = (wpn == WPN_HEAVY) ? 0.36f : 0.22f;
    shake_amp = (wpn == WPN_HEAVY) ? 4.5f : 2.6f;
    flash_t = (wpn == WPN_HEAVY) ? 0.14f : 0.08f;
    sfx_explode(wpn == WPN_HEAVY);
}

static void fire_tank(int idx)
{
    const biome_t *bm = &biomes[g_mode];
    tank_t *t = &tk[idx];
    int wpn = t->weapon;
    if (wpn != WPN_SHELL && t->ammo[wpn] <= 0) wpn = WPN_SHELL;
    if (wpn != WPN_SHELL) t->ammo[wpn]--;

    float mx, my;
    muzzle_pos(idx, &mx, &my);
    float rad = tank_world_rad(idx, t->ang);
    float spd = shell_speed(t->pwr, wpn);

    memset(W->shells, 0, sizeof W->shells);
    W->shells[0] = (shell_t){
        .active = true, .primary = true, .split_done = false,
        .owner = idx, .weapon = wpn,
        .x = mx, .y = my,
        .vx = cosf(rad) * spd, .vy = sinf(rad) * spd,
        .age = 0.0f, .trail_t = 0.0f,
    };
    W->cur_trail_n = 0;

    t->recoil = 1.0f;
    t->muzzle_t = 0.20f;

    /* Dramatic muzzle blast sparks, billowing smoke ring & kicked-up dirt clods */
    for (int i = 0; i < 12; i++) {
        float sa = rad + sp_rnd_range(-0.48f, 0.48f);
        float sv = (i < 6) ? (34.0f + sp_rndf() * 62.0f) : (14.0f + sp_rndf() * 32.0f);
        px_t c = (i < 4) ? RGB(255, 244, 174) :
                 ((i < 7) ? RGB(255, 168, 48) : RGB(226, 224, 218));
        spawn_part(mx, my, cosf(sa) * sv, sinf(sa) * sv,
                   (i < 7) ? (0.16f + sp_rndf() * 0.20f) : (0.36f + sp_rndf() * 0.34f),
                   c, (i < 7) ? 2 : 3, (i < 7) ? 2 : 1);
    }
    /* Recoil ground clods kicked up under tank treads */
    for (int i = 0; i < 5; i++) {
        float dir = (idx == 0) ? -1.0f : 1.0f;
        spawn_part(t->x + sp_rnd_range(-9.0f, 9.0f), t->y - 1.0f,
                   dir * sp_rnd_range(12.0f, 38.0f), sp_rnd_range(-38.0f, -16.0f),
                   0.34f + sp_rndf() * 0.26f, bm->cap_mid, 1, 0);
    }

    sfx_fire(wpn);
    g_state = ST_FLIGHT;
    state_t = 0.0f;
}

/* ---- smart ballistic-solving CPU (drives P2 when mp_role < 0) --------------- */
static float sim_shot_err(float deg, float pwr, int wpn)
{
    float mx, my;
    float saved_ang = tk[1].ang;
    tk[1].ang = deg;
    muzzle_pos(1, &mx, &my);
    tk[1].ang = saved_ang;

    float rad = tank_world_rad(1, deg);
    float spd = shell_speed(pwr, wpn);
    float x = mx, y = my;
    float vx = cosf(rad) * spd, vy = sinf(rad) * spd;
    float best_d = 9999.0f;
    const float dt = 0.025f;

    for (int step = 0; step < 260; step++) {
        vx += (float)wind * WIND_ACCEL * dt;
        vy += GRAV * dt;
        x += vx * dt;
        y += vy * dt;
        if (x < 0.0f || x >= (float)SP_W || y >= (float)GROUND_MAX_Y)
            break;
        float dx = x - tk[0].x;
        float dy = y - (tk[0].y - 7.0f);
        float d = sqrtf(dx * dx + dy * dy);
        if (d < best_d) best_d = d;
        if (d < 7.0f) return 0.0f;
        int ix = sp_clampi((int)lroundf(x), 0, SP_W - 1);
        if (step > 3 && y >= (float)W->height[ix]) {
            float id = sqrtf((x - tk[0].x) * (x - tk[0].x) + (y - tk[0].y) * (y - tk[0].y));
            return id < best_d ? id : best_d;
        }
    }
    return best_d;
}

static void ai_plan_shot(void)
{
    int wpn = WPN_SHELL;
    if (turn_count >= 2 && tk[1].ammo[WPN_HEAVY] > 0 && sp_rnd(100) < 42)
        wpn = WPN_HEAVY;
    else if (turn_count >= 1 && tk[1].ammo[WPN_CLUSTER] > 0 && sp_rnd(100) < 35)
        wpn = WPN_CLUSTER;

    float best_err = 9999.0f;
    float best_ang = 50.0f, best_pwr = 64.0f;

    for (float ang = 28.0f; ang <= 76.0f; ang += 6.0f) {
        for (float pwr = 32.0f; pwr <= 98.0f; pwr += 6.0f) {
            float e = sim_shot_err(ang, pwr, wpn);
            if (e < best_err) {
                best_err = e;
                best_ang = ang;
                best_pwr = pwr;
            }
        }
    }
    for (float da = -4.0f; da <= 4.0f; da += 2.0f) {
        for (float dp = -4.0f; dp <= 4.0f; dp += 2.0f) {
            float a = sp_clampf(best_ang + da, 12.0f, 82.0f);
            float p = sp_clampf(best_pwr + dp, 24.0f, 100.0f);
            float e = sim_shot_err(a, p, wpn);
            if (e < best_err) {
                best_err = e;
                best_ang = a;
                best_pwr = p;
            }
        }
    }

    float spread = sp_clampf(5.5f - (float)turn_count * 0.85f, 1.4f, 5.5f);
    ai_tgt_ang = sp_clampf(best_ang + sp_rnd_range(-spread, spread), 10.0f, 82.0f);
    ai_tgt_pwr = sp_clampf(best_pwr + sp_rnd_range(-spread * 1.15f, spread * 1.15f), 22.0f, 100.0f);
    ai_tgt_wpn = wpn;
    ai_think_t = 0.25f;
    ai_fire_delay = 0.22f;
    ai_solved = true;
}

static void ai_step_input(sp_in_t *out, float dt)
{
    memset(out, 0, sizeof *out);
    if (!ai_solved)
        ai_plan_shot();
    if (ai_think_t > 0.0f) {
        ai_think_t -= dt;
        return;
    }
    if (tk[1].weapon != ai_tgt_wpn) {
        out->pressed |= SP_A;
        return;
    }
    float da = ai_tgt_ang - tk[1].ang;
    float dp = ai_tgt_pwr - tk[1].pwr;
    bool aligned = true;
    if (fabsf(da) > 1.2f) {
        out->dy = da > 0.0f ? -1 : 1;
        out->held |= (da > 0.0f ? SP_UP : SP_DOWN);
        aligned = false;
    }
    if (fabsf(dp) > 1.2f) {
        out->dx = dp > 0.0f ? 1 : -1;
        out->held |= (dp > 0.0f ? SP_RIGHT : SP_LEFT);
        aligned = false;
    }
    if (aligned) {
        ai_fire_delay -= dt;
        if (ai_fire_delay <= 0.0f)
            out->pressed |= SP_B;
    }
}

/* ---- update ----------------------------------------------------------------- */
static void update_ambient(float dt)
{
    for (int i = 0; i < N_CLOUDS; i++) {
        W->clouds[i].x += (W->clouds[i].vx + (float)wind * 0.85f) * dt;
        if (W->clouds[i].x > (float)SP_W + 40.0f) W->clouds[i].x = -40.0f;
        if (W->clouds[i].x < -40.0f) W->clouds[i].x = (float)SP_W + 40.0f;
    }
    for (int i = 0; i < N_FLAKES; i++) {
        flake_t *f = &W->flakes[i];
        f->x += (f->vx + (float)wind * 2.1f + sp_sin(anim_t * 2.2f + f->ph) * 5.5f) * dt;
        f->y += f->vy * dt;
        if (f->x < 0.0f) f->x += (float)SP_W;
        if (f->x >= (float)SP_W) f->x -= (float)SP_W;
        if (f->y > 236.0f) {
            f->y = 42.0f + sp_rndf() * 14.0f;
            f->x = sp_rndf() * (float)SP_W;
        }
    }

    /* Cool down fresh crater ember glow gradually (~3.5s) */
    int cool = (int)lroundf(dt * 68.0f);
    if (cool < 1) cool = 1;
    for (int x = 0; x < SP_W; x++) {
        if (W->ember[x] > 0) {
            W->ember[x] = (W->ember[x] > cool) ? (uint8_t)(W->ember[x] - cool) : 0;
        }
    }

    /* Tank recoil, flash, settling onto eroded craters, damage smoke */
    for (int i = 0; i < 2; i++) {
        tank_t *t = &tk[i];
        if (t->recoil > 0.0f) t->recoil = sp_clampf(t->recoil - dt * 5.0f, 0.0f, 1.0f);
        if (t->muzzle_t > 0.0f) t->muzzle_t -= dt;
        if (t->flash_t > 0.0f) t->flash_t -= dt;

        float gy = ground_at_span(t->x);
        if (t->y < gy - 0.4f) {
            t->vy += 210.0f * dt;
            t->y += t->vy * dt;
            if (t->y >= gy) {
                t->y = gy;
                t->vy = 0.0f;
            }
        } else {
            t->y = gy;
            t->vy = 0.0f;
        }
        t->tilt = sp_lerp(t->tilt, ground_slope(t->x), sp_clampf(dt * 8.0f, 0.0f, 1.0f));

        /* Low-HP or destroyed tank smoke & embers */
        if (t->dead || t->hp <= 45) {
            t->smoke_cd -= dt;
            if (t->smoke_cd <= 0.0f) {
                t->smoke_cd = t->dead ? 0.07f : 0.16f;
                bool ember_p = t->dead && sp_rnd(3) == 0;
                spawn_part(t->x + sp_rnd_range(-4.0f, 4.0f), t->y - 11.0f,
                           (float)wind * 1.2f + sp_rnd_range(-5.0f, 5.0f),
                           sp_rnd_range(-26.0f, -12.0f),
                           0.55f + sp_rndf() * 0.45f,
                           ember_p ? RGB(255, 134, 38) : RGB(68, 64, 62),
                           2, ember_p ? 2 : 1);
            }
        }
    }

    /* Update active blast fireballs */
    for (int i = 0; i < MAX_BLASTS; i++) {
        if (W->blasts[i].dur > 0.0f && W->blasts[i].t < W->blasts[i].dur) {
            W->blasts[i].t += dt;
        }
    }

    /* Update particles */
    for (int i = 0; i < MAX_PARTS; i++) {
        part_t *p = &W->parts[i];
        if (p->life <= 0.0f) continue;
        p->life -= dt;
        if (p->kind == 0 || p->kind == 3) {
            p->vy += (p->kind == 3 ? 175.0f : 220.0f) * dt;
        } else if (p->kind == 1) {
            p->vx += ((float)wind * 1.4f - p->vx) * dt * 1.5f;
            p->vy -= 8.0f * dt;
        }
        p->x += p->vx * dt;
        p->y += p->vy * dt;
    }

    for (int i = 0; i < MAX_POPUPS; i++) {
        if (W->popups[i].life > 0.0f) {
            W->popups[i].life -= dt;
            W->popups[i].y -= 14.0f * dt;
        }
    }
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!W) return false;
    anim_t += dt;
    if (shake_t > 0.0f) shake_t -= dt;
    if (flash_t > 0.0f) flash_t -= dt;
    if (aim_snd_cd > 0.0f) aim_snd_cd -= dt;

    update_ambient(dt);

    sp_in_t ai_in;
    const sp_in_t *act = (turn == 0) ? p1 : p2;
    if (mp_role < 0 && turn == 1 && g_state == ST_AIM) {
        ai_step_input(&ai_in, dt);
        act = &ai_in;
    }

    if (g_state == ST_INTRO) {
        state_t -= dt;
        if (state_t <= 0.0f) {
            g_state = ST_AIM;
            ai_solved = false;
        }
        return true;
    }

    if (g_state == ST_AIM) {
        tank_t *t = &tk[turn];
        if (t->weapon != WPN_SHELL && t->ammo[t->weapon] <= 0)
            t->weapon = WPN_SHELL;

        float ang_dir = (float)(-act->dy);
        float pwr_dir = (float)(act->dx);
        if (ang_dir != 0.0f) {
            t->ang = sp_clampf(t->ang + ang_dir * 42.0f * dt, 5.0f, 85.0f);
            if (aim_snd_cd <= 0.0f) {
                aim_snd_cd = 0.09f;
                if (mp_role < 0 ? (turn == 0) : (turn == mp_role)) sfx_tick();
            }
        }
        if (pwr_dir != 0.0f) {
            t->pwr = sp_clampf(t->pwr + pwr_dir * 48.0f * dt, 20.0f, 100.0f);
            if (aim_snd_cd <= 0.0f) {
                aim_snd_cd = 0.09f;
                if (mp_role < 0 ? (turn == 0) : (turn == mp_role)) sfx_tick();
            }
        }
        if (act->pressed & SP_A) {
            for (int tries = 0; tries < 3; tries++) {
                t->weapon = (t->weapon + 1) % 3;
                if (t->weapon == WPN_SHELL || t->ammo[t->weapon] > 0) break;
            }
            if (mp_role < 0 ? (turn == 0) : (turn == mp_role)) sp_sfx_ui();
        }
        if (act->pressed & SP_B) {
            fire_tank(turn);
        }
        return true;
    }

    if (g_state == ST_FLIGHT) {
        int any_active = 0;
        for (int s = 0; s < MAX_SHELLS; s++) {
            shell_t *sh = &W->shells[s];
            if (!sh->active) continue;
            any_active++;

            const int sub = 3;
            float sdt = dt / (float)sub;
            bool hit = false;
            for (int k = 0; k < sub && sh->active; k++) {
                sh->age += sdt;
                sh->vx += (float)wind * WIND_ACCEL * sdt;
                sh->vy += GRAV * sdt;
                sh->x += sh->vx * sdt;
                sh->y += sh->vy * sdt;

                /* Cluster canister splits into 3 sub-munitions right after apex */
                if (sh->weapon == WPN_CLUSTER && !sh->split_done && sh->vy > 14.0f && sh->age > 0.25f) {
                    sh->split_done = true;
                    sfx_split();
                    for (int p = 0; p < 10; p++) {
                        float a = sp_rndf() * SP_TAU;
                        spawn_part(sh->x, sh->y, cosf(a) * 36.0f, sinf(a) * 36.0f,
                                   0.22f, SP_GOLD, 2, 2);
                    }
                    float dv[2] = { -26.0f, 26.0f };
                    for (int c = 0; c < 2; c++) {
                        for (int slot = 0; slot < MAX_SHELLS; slot++) {
                            if (!W->shells[slot].active) {
                                W->shells[slot] = *sh;
                                W->shells[slot].primary = false;
                                W->shells[slot].vx += dv[c];
                                W->shells[slot].vy -= 10.0f;
                                break;
                            }
                        }
                    }
                }

                if (sh->x < -10.0f || sh->x > (float)SP_W + 10.0f || sh->y > (float)GROUND_MAX_Y + 6.0f) {
                    sh->active = false;
                    break;
                }

                /* Direct tank hit check */
                if (sh->age > 0.09f) {
                    for (int ti = 0; ti < 2; ti++) {
                        if (tk[ti].dead) continue;
                        if (fabsf(sh->x - tk[ti].x) < 11.5f &&
                            sh->y >= tk[ti].y - 16.0f && sh->y <= tk[ti].y + 2.0f) {
                            detonate(sh->x, sh->y, sh->weapon);
                            sh->active = false;
                            hit = true;
                            break;
                        }
                    }
                    if (hit) break;
                }

                /* Terrain impact */
                if (sh->x >= 0.0f && sh->x < (float)SP_W) {
                    int ix = sp_clampi((int)lroundf(sh->x), 0, SP_W - 1);
                    if (sh->y >= (float)W->height[ix]) {
                        detonate(sh->x, (float)W->height[ix], sh->weapon);
                        sh->active = false;
                        hit = true;
                        break;
                    }
                }
            }

            if (sh->active) {
                sh->trail_t -= dt;
                if (sh->trail_t <= 0.0f) {
                    sh->trail_t = 0.048f;
                    if (sh->primary && W->cur_trail_n < MAX_TRAIL) {
                        W->cur_trail[W->cur_trail_n++] = (pt_t){ (int16_t)lroundf(sh->x), (int16_t)lroundf(sh->y) };
                    }
                    spawn_part(sh->x, sh->y, (float)wind * 0.6f, -4.0f,
                               0.28f, RGB(236, 232, 224), 1, 1);
                }
            }
        }

        if (any_active == 0) {
            W->prev_trail_n[turn] = W->cur_trail_n;
            memcpy(W->prev_trail[turn], W->cur_trail, sizeof W->cur_trail);
            g_state = ST_SETTLE;
            state_t = 0.90f;
        }
        return true;
    }

    if (g_state == ST_SETTLE) {
        state_t -= dt;
        if (state_t <= 0.0f) {
            if (tk[0].dead || tk[1].dead) {
                if (tk[0].dead && tk[1].dead) winner = (turn == 0) ? 2 : 1;
                else winner = tk[0].dead ? 2 : 1;
                g_state = ST_OVER;
                state_t = 2.15f;
                bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
                if (i_won) sp_sfx_win(); else sp_sfx_die();
            } else {
                turn = 1 - turn;
                turn_count++;
                roll_wind(false);
                g_state = ST_AIM;
                ai_solved = false;
            }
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

/* ---- atmospheric sky & scenic background helpers ---------------------------- */
/* Sculpted cumulus cloud: flat shaded underside, billowy asymmetric puffs, sunlit crown */
static void draw_vol_cloud(int cx, int cy, int rx, int ry, uint8_t seed,
                           px_t hi, px_t mid, px_t sh)
{
    int l_dx = rx * 5 / 9 - (seed & 2);
    int r_dx = rx * 5 / 9 - ((seed >> 2) & 2);
    int crown = (seed & 1) ? -rx / 6 : rx / 6;

    /* Soft flat-ish underside shadow (only along lower edge!) */
    sp_ellipse(cx, cy + 3, rx - 1, ry / 2 + 1, sh);
    sp_ellipse(cx - l_dx, cy + 3, rx / 2, ry / 2, sh);
    sp_ellipse(cx + r_dx, cy + 3, rx / 2, ry / 2, sh);

    /* Main billowy cumulus puffs */
    sp_ellipse(cx - l_dx, cy + 1, rx / 2 + 1, ry - 1, mid);
    sp_ellipse(cx + r_dx, cy + 1, rx / 2 + 1, ry - 1, mid);
    sp_ellipse(cx, cy, rx * 3 / 4, ry + 1, mid);
    sp_ellipse(cx + crown, cy - 3, rx / 2, ry, mid);

    /* Sunlit upper puff crowns (bright & fluffy along top!) */
    sp_ellipse(cx + crown, cy - 4, rx / 2 - 1, ry - 1, hi);
    sp_ellipse(cx - l_dx + 1, cy - 1, rx / 2 - 1, ry - 2, hi);
    sp_ellipse(cx + r_dx - 1, cy - 1, rx / 2 - 1, ry - 2, hi);
    sp_ellipse(cx, cy - 2, rx * 3 / 5, ry - 1, hi);
}

/* Tiny distant pine tree silhouette for mid-ground hills */
static void draw_bg_pine(int x, int y, int h, px_t col, px_t hi, bool snow)
{
    int hw = (h * 4) / 9;
    if (hw < 2) hw = 2;
    sp_tri(x - hw, y, x + hw, y, x, y - h + 2, col);
    sp_tri(x - hw + 1, y - h / 3, x + hw - 1, y - h / 3, x, y - h - 2, col);
    sp_line(x + 1, y - h, x + hw - 1, y - 1, hi);
    if (snow) {
        sp_tri(x - hw / 2 - 1, y - h + 3, x + hw / 2 + 1, y - h + 3, x, y - h - 2, RGB(234, 246, 255));
        sp_fill(x - hw / 2, y - h / 2, hw + 1, 1, RGB(196, 222, 244));
    }
}

/* Miniature distant farmhouse & animated windmill on HILLS mid-ground */
static void draw_farm_windmill(int fx, int fy, float t)
{
    /* Cozy whitewashed farmhouse with terracotta roof */
    sp_fill(fx - 11, fy - 6, 9, 6, RGB(238, 226, 198));
    sp_fill(fx - 11, fy - 6, 3, 6, RGB(188, 174, 152));
    sp_tri(fx - 12, fy - 6, fx - 1, fy - 6, fx - 7, fy - 10, RGB(178, 66, 54));
    sp_fill(fx - 5, fy - 10, 2, 3, RGB(126, 54, 48)); /* tiny chimney */
    sp_px(fx - 7, fy - 4, RGB(92, 68, 52));           /* tiny window */
    sp_px(fx - 4, fy - 3, RGB(92, 68, 52));

    /* Charming wooden windmill with gently turning sails */
    int wx = fx + 5;
    sp_tri(wx - 4, fy, wx + 4, fy, wx, fy - 14, RGB(166, 134, 96));
    sp_tri(wx, fy, wx + 4, fy, wx, fy - 14, RGB(214, 184, 138));
    sp_disc(wx, fy - 13, 2, RGB(132, 62, 48));

    int hy = fy - 13;
    float base_a = t * 1.35f;
    for (int b = 0; b < 4; b++) {
        float a = base_a + (float)b * (SP_PI * 0.5f);
        float c = sp_cos(a), s = sp_sin(a);
        int tx = wx + (int)lroundf(c * 8.5f);
        int ty = hy + (int)lroundf(s * 8.5f);
        int mx = wx + (int)lroundf(c * 4.5f - s * 2.0f);
        int my = hy + (int)lroundf(s * 4.5f + c * 2.0f);
        sp_line(wx, hy, tx, ty, RGB(92, 62, 42));
        sp_line(mx, my, tx, ty, RGB(246, 238, 214));
    }
    sp_px(wx, hy, RGB(255, 224, 128));
}

/* Tiny distant saguaro silhouette for DESERT canyon ridges */
static void draw_bg_saguaro(int x, int y, int h, px_t col)
{
    sp_fill(x, y - h, 2, h, col);
    int arm = h / 2;
    sp_fill(x - 3, y - arm, 3, 1, col);
    sp_fill(x - 3, y - arm - 3, 1, 3, col);
    sp_fill(x + 2, y - arm + 1, 3, 1, col);
    sp_fill(x + 4, y - arm - 2, 1, 4, col);
}

static void draw_backdrop(int ox, int oy)
{
    const biome_t *bm = &biomes[g_mode];
    int ho2 = ox / 2, vo2 = oy / 2;
    uint32_t sd = W->bg_seed;

    /* Find deepest visible ground line so sky gradient doesn't overdraw bedrock */
    int sky_bot_y = 0;
    for (int x = 0; x < SP_W; x++) {
        int gh = (int)W->height[x] + oy;
        if (gh > sky_bot_y) sky_bot_y = gh;
    }
    if (sky_bot_y > 236) sky_bot_y = 236;
    if (sky_bot_y < 140) sky_bot_y = 140;

    /* 3-stop atmospheric sky gradient */
    int mid_y = (g_mode == 1) ? 74 : (g_mode == 2 ? 78 : 82);
    int low_y = (g_mode == 1) ? 140 : 148;
    if (low_y > sky_bot_y) low_y = sky_bot_y;
    sp_vgrad(0, 0, SP_W, mid_y, bm->sky_top, bm->sky_mid);
    sp_vgrad(0, mid_y, SP_W, low_y - mid_y, bm->sky_mid, bm->sky_bot);
    if (sky_bot_y > low_y)
        sp_fill(0, low_y, SP_W, sky_bot_y - low_y, bm->sky_bot);

    if (g_mode == 0) {
        /* ---- HILLS: Golden afternoon sun, subtle diagonal god-rays, alpine peaks & emerald valley ---- */
        int sx = 194 + ho2, sy = 64 + vo2;

        /* Subtle diagonal additive sunbeams (God-Rays) */
        for (int r = 0; r < 3; r++) {
            float a = 2.08f + (float)r * 0.25f + sp_sin(anim_t * 0.4f + (float)r) * 0.015f;
            for (int w = -3; w <= 3; w += 3) {
                float wa = a + (float)w * 0.012f;
                int ex = sx + (int)lroundf(cosf(wa) * 195.0f);
                int ey = sy + (int)lroundf(sinf(wa) * 195.0f);
                sp_line_add(sx, sy, ex, ey, RGB(12, 10, 4));
            }
        }

        /* Silky multi-ring sunlit orb */
        sp_disc_add(sx, sy, 34, RGB(18, 15, 6));
        sp_disc_add(sx, sy, 23, RGB(28, 22, 8));
        sp_disc_add(sx, sy, 15, RGB(44, 34, 12));
        sp_disc(sx, sy, 10, RGB(255, 244, 188));
        sp_disc(sx - 2, sy - 2, 6, RGB(255, 254, 238));

        /* Volumetric sunlit cumulus clouds */
        for (int i = 0; i < N_CLOUDS; i++) {
            draw_vol_cloud((int)lroundf(W->clouds[i].x) + ho2,
                           (int)lroundf(W->clouds[i].y) + vo2,
                           W->clouds[i].rx, W->clouds[i].ry, W->clouds[i].seed,
                           bm->cloud_hi, bm->cloud_mid, bm->cloud_sh);
        }

        /* Distant tiny soaring birds */
        for (int b = 0; b < 3; b++) {
            int bx = (int)fmodf((float)(b * 12 + 24) + anim_t * 9.0f, 268.0f) - 14;
            int by = 78 + b * 4 + (int)lroundf(sp_sin(anim_t * 2.0f + (float)b) * 2.0f);
            int fl = (int)lroundf(sp_sin(anim_t * 7.5f + (float)b * 2.1f) * 1.6f);
            sp_line(bx - 3, by + fl, bx, by, RGB(94, 102, 114));
            sp_line(bx, by, bx + 3, by + fl, RGB(94, 102, 114));
        }

        /* Far misty alpine mountain range with organic asymmetric facets & jagged snow caps */
        int base_y = 204 + vo2;
        static const struct { int16_t x, lw, rw, h; } mtn[5] = {
            { 14, 38, 52, 68 }, { 74, 52, 42, 86 }, { 132, 44, 54, 72 },
            { 188, 54, 46, 82 }, { 236, 40, 38, 66 }
        };
        for (int i = 0; i < 5; i++) {
            uint32_t hsh = sp_hash(sd + (uint32_t)i * 31u);
            int px = mtn[i].x + (int)(hsh & 7u) - 3 + ho2;
            int ph = mtn[i].h + (int)((hsh >> 4) & 15u) - 7;
            int lw = mtn[i].lw, rw = mtn[i].rw;
            int top = base_y - ph;
            /* Shaded misty-blue left slope & warm sunlit right slope */
            sp_tri(px - lw, base_y, px, base_y, px, top, RGB(126, 158, 186));
            sp_tri(px, base_y, px + rw, base_y, px, top, RGB(184, 204, 212));
            /* Jagged alpine snow cap */
            int ch = ph / 3;
            int cl = lw / 3, cr = rw / 3;
            sp_tri(px - cl, top + ch + 4, px, top + ch - 2, px, top, RGB(214, 228, 240));
            sp_tri(px - cl / 2, top + ch + 7, px, top + ch, px, top, RGB(214, 228, 240));
            sp_tri(px, top + ch - 2, px + cr, top + ch + 5, px, top, RGB(252, 248, 232));
            sp_tri(px, top + ch, px + cr / 2, top + ch + 8, px, top, RGB(252, 248, 232));
        }

        /* Mid-ground rolling emerald hills with miniature pines & clearly visible farmhouse/windmill */
        static const int16_t hx0[4] = { 34, 96, 162, 222 };
        static const int16_t hr0[4] = { 38, 36, 38, 34 };
        /* Pick the hill crest with the cleanest sightline above foreground terrain for the farmhouse! */
        int farm_i = (W->height[162] >= W->height[34]) ? 2 : 0;
        for (int i = 0; i < 4; i++) {
            int hx = hx0[i] + ho2;
            int hy = 192 + (i & 1) * 5 + vo2;
            int hr = hr0[i] + (int)(sp_hash(sd + (uint32_t)i * 19u) & 5u);
            sp_ellipse(hx, hy, 66, hr, RGB(132, 186, 90));
            sp_ellipse(hx - 2, hy + 4, 65, hr - 2, RGB(78, 142, 74));
            sp_ellipse(hx - 3, hy + 11, 64, hr - 5, RGB(58, 114, 66));

            int ty = hy - hr + 5;
            if (i == farm_i) {
                draw_farm_windmill(hx + (i == 0 ? 4 : -4), ty - 1, anim_t);
                draw_bg_pine(hx + (i == 0 ? -18 : 18), ty + 5, 10, RGB(44, 88, 56), RGB(84, 138, 68), false);
            } else {
                draw_bg_pine(hx - 15, ty + 4, 9, RGB(44, 88, 56), RGB(84, 138, 68), false);
                draw_bg_pine(hx - 5,  ty + 2, 12, RGB(38, 78, 52), RGB(76, 132, 64), false);
                draw_bg_pine(hx + 14, ty + 5, 8, RGB(44, 88, 56), RGB(84, 138, 68), false);
            }
        }
    } else if (g_mode == 1) {
        /* ---- DESERT: Canyon twilight, radiant setting sun, terracotta mesas & saguaro ridges ---- */
        int sx = 178 + ho2, sy = 104 + vo2;

        /* Subtle warm twilight sunbeams */
        for (int r = 0; r < 4; r++) {
            float a = -2.52f + (float)r * 0.54f;
            for (int w = -2; w <= 2; w += 2) {
                float wa = a + (float)w * 0.015f;
                sp_line_add(sx, sy,
                            sx + (int)lroundf(cosf(wa) * 185.0f),
                            sy + (int)lroundf(sinf(wa) * 185.0f),
                            RGB(11, 6, 3));
            }
        }

        /* Silky multi-ring setting sun glow */
        sp_disc_add(sx, sy, 44, RGB(20, 9, 3));
        sp_disc_add(sx, sy, 31, RGB(28, 13, 4));
        sp_disc_add(sx, sy, 20, RGB(46, 22, 6));
        sp_disc(sx, sy, 13, RGB(255, 224, 126));
        sp_disc(sx, sy - 1, 8, RGB(255, 250, 210));

        /* Dramatic rose-apricot twilight clouds */
        for (int i = 0; i < N_CLOUDS; i++) {
            draw_vol_cloud((int)lroundf(W->clouds[i].x) + ho2,
                           (int)lroundf(W->clouds[i].y) + vo2,
                           W->clouds[i].rx, W->clouds[i].ry, W->clouds[i].seed,
                           bm->cloud_hi, bm->cloud_mid, bm->cloud_sh);
        }

        /* Far sunlit terracotta mesas & red-rock Monument Valley buttes */
        int base_y = 204 + vo2;
        static const struct { int16_t cx, top_w, h; } mesas[4] = {
            { 32, 32, 66 }, { 102, 22, 56 }, { 164, 40, 48 }, { 222, 26, 68 }
        };
        for (int i = 0; i < 4; i++) {
            uint32_t hsh = sp_hash(sd + (uint32_t)i * 43u);
            int cx = mesas[i].cx + (int)(hsh & 7u) - 3 + ho2;
            int tw = mesas[i].top_w + (int)((hsh >> 3) & 7u);
            int mh = mesas[i].h + (int)((hsh >> 6) & 11u);
            int ty = base_y - mh;
            int bw = tw + 28;
            sp_tri(cx - bw / 2, base_y, cx - tw / 2, base_y, cx - tw / 2, ty, RGB(126, 54, 62));
            sp_fill(cx - tw / 2, ty, tw, mh, RGB(178, 86, 62));
            sp_tri(cx + tw / 2, base_y, cx + bw / 2, base_y, cx + tw / 2, ty, RGB(222, 126, 76));
            /* Stepped spire shoulder on alternating buttes */
            if (i == 0 || i == 3) {
                int spx = cx + (i == 0 ? tw / 2 + 4 : -tw / 2 - 8);
                sp_fill(spx, ty + 14, 7, mh - 14, RGB(166, 78, 58));
                sp_fill(spx, ty + 14, 7, 2, RGB(248, 174, 102));
            }
            /* Sunlit golden plateau rim & horizontal sandstone strata */
            sp_fill(cx - tw / 2, ty, tw + 1, 2, RGB(254, 190, 114));
            sp_fill(cx - tw / 2 + 2, ty + 10, tw - 3, 2, RGB(152, 66, 54));
            sp_fill(cx - tw / 2 - 2, ty + 22, tw + 4, 2, RGB(198, 104, 68));
            if (mh > 52)
                sp_fill(cx - tw / 2 - 5, ty + 35, tw + 10, 2, RGB(142, 60, 52));
        }

        /* Mid-ground red-rock canyon benches & distant saguaro silhouettes */
        static const struct { int16_t cx, w, h; } benches[3] = {
            { 48, 74, 34 }, { 134, 66, 28 }, { 208, 70, 38 }
        };
        for (int i = 0; i < 3; i++) {
            int cx = benches[i].cx + ho2;
            int w = benches[i].w;
            int by = 202 + vo2 - benches[i].h;
            sp_tri(cx - w / 2 - 14, 208 + vo2, cx - w / 2, 208 + vo2, cx - w / 2, by, RGB(96, 40, 46));
            sp_fill(cx - w / 2, by, w, 208 + vo2 - by, RGB(134, 58, 48));
            sp_tri(cx + w / 2, 208 + vo2, cx + w / 2 + 14, 208 + vo2, cx + w / 2, by, RGB(174, 82, 56));
            sp_fill(cx - w / 2, by, w, 2, RGB(224, 128, 74));
            draw_bg_saguaro(cx - w / 4, by, 10 + (i & 1) * 3, RGB(78, 34, 40));
            draw_bg_saguaro(cx + w / 5, by, 8 + ((i + 1) & 1) * 3, RGB(78, 34, 40));
        }
    } else {
        /* ---- WINTER: Deep alpine twilight, aurora ribbons, twinkling stars, frost moon & snow peaks ---- */
        for (int i = 0; i < N_STARS; i++) {
            int sx = W->star_x[i];
            int sy = W->star_y[i];
            if (sy >= sky_bot_y - 10) continue;
            int tw = 128 + (int)(sp_sin(anim_t * 2.8f + (float)W->star_p[i] * 0.08f) * 115.0f);
            px_t sc = (i % 4 == 0) ? RGB(196, 236, 255) : RGB(240, 246, 255);
            sp_px(sx, sy, sp_scale(sc, tw));
            if ((i & 7) == 0 && tw > 215) {
                px_t dim = sp_scale(sc, 110);
                sp_px(sx - 1, sy, dim); sp_px(sx + 1, sy, dim);
                sp_px(sx, sy - 1, dim); sp_px(sx, sy + 1, dim);
            }
        }

        /* Shimmering multi-band northern-lights aurora ribbons (6px columns for silky speed!) */
        for (int ax = 0; ax < SP_W; ax += 6) {
            float fx = (float)ax;
            float w1 = sp_sin(fx * 0.028f + anim_t * 0.85f) * 10.0f + sp_cos(fx * 0.052f - anim_t * 0.45f) * 4.0f;
            float w2 = sp_cos(fx * 0.022f - anim_t * 0.62f) * 8.0f;
            int ay1 = 62 + (int)lroundf(w1) + vo2;
            int ay2 = 52 + (int)lroundf(w2) + vo2;
            int shimmer = 165 + (int)(sp_sin(fx * 0.07f + anim_t * 2.2f) * 60.0f);
            sp_fill_add(ax, ay1 - 4, 6, 17, sp_scale(RGB(8, 36, 36), shimmer));
            sp_fill_add(ax, ay1 + 2, 6, 6,  sp_scale(RGB(18, 74, 58), shimmer));
            sp_fill_add(ax, ay2,     6, 11, sp_scale(RGB(28, 16, 54), shimmer));
        }

        /* Cratered frost moon with silky multi-ring icy halo */
        int mx = 52 + ho2, my = 66 + vo2;
        sp_disc_add(mx, my, 32, RGB(12, 18, 34));
        sp_disc_add(mx, my, 22, RGB(20, 30, 52));
        sp_disc_add(mx, my, 15, RGB(32, 46, 72));
        sp_disc(mx, my, 11, RGB(236, 246, 255));
        sp_disc(mx - 1, my - 1, 9, RGB(248, 252, 255));
        sp_disc(mx - 3, my - 2, 3, RGB(192, 212, 232));
        sp_disc(mx + 4, my + 3, 2, RGB(192, 212, 232));
        sp_px(mx + 2, my - 4, RGB(202, 220, 238));

        /* Moonlit twilight clouds */
        for (int i = 0; i < N_CLOUDS; i++) {
            draw_vol_cloud((int)lroundf(W->clouds[i].x) + ho2,
                           (int)lroundf(W->clouds[i].y) + vo2,
                           W->clouds[i].rx, W->clouds[i].ry, W->clouds[i].seed,
                           bm->cloud_hi, bm->cloud_mid, bm->cloud_sh);
        }

        /* Jagged snow-capped alpine peaks with varied asymmetric ridges & serrated glacier caps */
        int base_y = 204 + vo2;
        static const struct { int16_t x, lw, rw, h; } apk[5] = {
            { 16, 36, 46, 78 }, { 70, 48, 38, 92 }, { 126, 40, 48, 82 },
            { 184, 50, 42, 96 }, { 232, 38, 34, 72 }
        };
        for (int i = 0; i < 5; i++) {
            uint32_t hsh = sp_hash(sd + (uint32_t)i * 37u);
            int px = apk[i].x + (int)(hsh & 7u) - 3 + ho2;
            int ph = apk[i].h + (int)((hsh >> 4) & 15u) - 7;
            int lw = apk[i].lw, rw = apk[i].rw;
            int top = base_y - ph;
            sp_tri(px - lw, base_y, px, base_y, px, top, RGB(134, 166, 204));
            sp_tri(px, base_y, px + rw, base_y, px, top, RGB(46, 68, 106));
            /* Serrated snow cap glacier */
            int ch = ph * 2 / 5;
            int cl = lw * 2 / 5, cr = rw * 2 / 5;
            sp_tri(px - cl, top + ch + 4, px, top + ch - 4, px, top, RGB(244, 250, 255));
            sp_tri(px - cl / 2, top + ch + 9, px, top + ch - 1, px, top, RGB(244, 250, 255));
            sp_tri(px, top + ch - 4, px + cr, top + ch + 5, px, top, RGB(144, 178, 214));
            sp_tri(px, top + ch - 1, px + cr / 2, top + ch + 10, px, top, RGB(144, 178, 214));
        }

        /* Mid-ground snowy ridges with staggered snow-dusted pine silhouettes */
        static const int16_t rx0[4] = { 26, 94, 162, 222 };
        for (int i = 0; i < 4; i++) {
            int rx = rx0[i] + ho2;
            int ry = 198 + (i & 1) * 5 + vo2;
            int hr = 28 + (i & 1) * 6;
            sp_ellipse(rx, ry, 58, hr, RGB(166, 198, 228));
            sp_ellipse(rx + 2, ry + 4, 57, hr - 2, RGB(52, 76, 114));
            int ty = ry - hr + 5;
            draw_bg_pine(rx - 18, ty + 5, 11, RGB(24, 48, 68), RGB(58, 96, 122), true);
            draw_bg_pine(rx - 5,  ty + 2, 14, RGB(20, 42, 62), RGB(52, 88, 116), true);
            draw_bg_pine(rx + 9,  ty + 4, 10, RGB(24, 48, 68), RGB(58, 96, 122), true);
            draw_bg_pine(rx + 21, ty + 7, 9,  RGB(22, 44, 64), RGB(54, 90, 118), true);
        }
    }
}

/* ---- organic layered destructible cross-section terrain --------------------- */
static void draw_terrain(int ox, int oy)
{
    const biome_t *bm = &biomes[g_mode];

    typedef struct { int16_t h; int8_t wv; uint8_t sd, sc, em; } col_t_t;
    col_t_t ct[SP_W];
    int y_min = SP_H;

    for (int sx = 0; sx < SP_W; sx++) {
        int tx = sx - ox;
        if (tx < 0) tx = 0; else if (tx >= SP_W) tx = SP_W - 1;
        int h = (int)W->height[tx] + oy;
        ct[sx].h = (int16_t)h;
        ct[sx].wv = W->strata_wv[tx];
        ct[sx].sd = W->soil_d[tx];
        ct[sx].sc = W->scorch[tx];
        ct[sx].em = W->ember[tx];
        if (h < y_min) y_min = h;
    }
    if (y_min < 0) y_min = 0;

    px_t cap_hi = bm->cap_hi, cap_mid = bm->cap_mid, cap_lo = bm->cap_lo;
    px_t soil_hi = bm->soil_hi, soil_mid = bm->soil_mid, soil_lo = bm->soil_lo;
    px_t sc_hi = bm->scorch_hi, sc_mid = bm->scorch_mid, sc_lo = bm->scorch_lo;
    const px_t *lut = W->strata_lut;
    bool is_desert = (g_mode == 1);
    int ember_pulse = 180 + (int)(sp_sin(anim_t * 14.0f) * 55.0f);

    /* Fast cache-friendly row-major layered geological cross-section:
     * Split into upper crust/soil zone and branchless solid-bedrock zone! */
    int solid_y = 0;
    for (int sx = 0; sx < SP_W; sx++) {
        int se = ct[sx].h + (int)ct[sx].sd + 1;
        if (se > solid_y) solid_y = se;
    }
    if (solid_y > SP_H) solid_y = SP_H;

    for (int y = y_min; y < solid_y; y++) {
        px_t *row = sp_fb + y * SP_W;
        const px_t *lut_y = lut + y + 16;
        for (int sx = 0; sx < SP_W; sx++) {
            int d = y - ct[sx].h;
            if (d < 0) continue;
            if (d > (int)ct[sx].sd) {
                row[sx] = lut_y[ct[sx].wv];
                continue;
            }
            uint8_t sc = ct[sx].sc;
            uint8_t em = ct[sx].em;
            px_t col;
            if (d == 0) {
                if (sc > 70) {
                    col = em > 16 ? sp_mix(sc_lo, RGB(255, 158, 42), ((int)em * ember_pulse) >> 8) : sc_lo;
                } else {
                    col = (is_desert && (((sx + (int)ct[sx].wv) & 7) < 2)) ? cap_mid : cap_hi;
                }
            } else if (d <= 2) {
                if (sc > 110) {
                    col = (d == 1 && em > 36) ? sp_mix(sc_lo, RGB(236, 94, 26), ((int)em * 180) >> 8) : sc_lo;
                } else if (sc > 45) {
                    col = sc_mid;
                } else {
                    col = cap_mid;
                }
            } else if (d == 3) {
                col = sc > 130 ? sc_mid : cap_lo;
            } else if (d == 4 && sc == 0 && !is_desert && (((sx * 5 + (int)ct[sx].wv) & 7) < 3)) {
                col = cap_lo;
            } else if (d <= 6 && sc > 180) {
                col = sc_hi;
            } else if (d == (int)ct[sx].sd) {
                col = soil_lo;
            } else if (is_desert) {
                int sb = (y + ((int)ct[sx].wv + 16) / 2) & 7;
                col = (sb < 2) ? soil_hi : (sb < 5 ? soil_mid : soil_lo);
            } else {
                col = (d < 8) ? soil_hi : (d < (int)ct[sx].sd - 2 ? soil_mid : soil_lo);
            }
            row[sx] = col;
        }
    }

    /* Ultra-fast branchless solid bedrock loop below deepest soil line */
    for (int y = solid_y; y < SP_H; y++) {
        px_t *row = sp_fb + y * SP_W;
        const px_t *lut_y = lut + y + 16;
        for (int sx = 0; sx < SP_W; sx++)
            row[sx] = lut_y[ct[sx].wv];
    }

    /* Sparse sculptural subsurface details: pebbles, roots, fossils, ice pockets, rock veins */
    uint32_t sd = W->bg_seed;
    for (int sx = 10; sx < SP_W - 10; sx += 15) {
        int tx = sx - ox;
        if (tx < 0) tx = 0; else if (tx >= SP_W) tx = SP_W - 1;
        uint32_t hsh = sp_hash(sd + (uint32_t)tx * 29u);
        int h = ct[sx].h;
        int soil_end = h + (int)ct[sx].sd;

        /* Soil/sandstone/permafrost details */
        if (ct[sx].sc < 80 && soil_end < 245) {
            int py = h + 6 + (int)(hsh % (uint32_t)(ct[sx].sd > 8 ? ct[sx].sd - 7 : 1));
            if (g_mode == 0) {
                if ((hsh & 3u) == 0u) {
                    /* Delicate root tendril dangling from topsoil */
                    sp_line(sx, h + 4, sx + ((hsh & 4u) ? 2 : -2), h + 9, RGB(72, 44, 26));
                } else {
                    /* Embedded rounded river pebble */
                    sp_fill(sx - 1, py, 3, 2, RGB(76, 52, 36));
                    sp_px(sx - 1, py, RGB(158, 134, 108));
                }
            } else if (g_mode == 1) {
                if ((hsh & 7u) == 0u) {
                    /* Tiny pale fossil / desert shell embedded in sandstone */
                    sp_fill(sx - 1, py, 3, 2, RGB(236, 214, 172));
                    sp_px(sx, py + 1, RGB(156, 98, 62));
                } else {
                    sp_fill(sx - 1, py, 4, 2, RGB(128, 64, 38));
                    sp_px(sx, py, RGB(214, 146, 86));
                }
            } else {
                /* Sparkling cyan frost crystal & icicle fringe along snow cap */
                if ((hsh & 1u) == 0u) {
                    int ilen = 3 + (int)((hsh >> 3) & 3u);
                    sp_line(sx, h + 3, sx, h + 3 + ilen, RGB(178, 228, 252));
                    sp_px(sx, h + 3, SP_WHITE);
                }
                sp_fill(sx - 1, py, 3, 2, RGB(64, 96, 134));
                sp_px(sx - 1, py, RGB(182, 228, 252));
            }
        }

        /* Embedded deep bedrock boulders & mineral glints */
        int ry = soil_end + 10 + (int)((hsh >> 6) % 44u);
        if (ry < 242) {
            int rw = 3 + (int)((hsh >> 12) & 3u);
            sp_ellipse(sx, ry, rw, 2, bm->rock_lo);
            sp_fill(sx - rw + 1, ry - 1, rw, 1, bm->rock_hi);
        }
    }

    /* Crisp surface micro-props sitting cleanly on undisturbed crust */
    int sway = (int)lroundf(sp_sin(anim_t * 3.0f) * 1.1f);
    for (int sx = 4; sx < SP_W - 4; sx++) {
        int tx = sx - ox;
        if (tx < 0) tx = 0; else if (tx >= SP_W) tx = SP_W - 1;
        uint8_t dec = W->decor[tx];
        int h = ct[sx].h;
        if (!dec || ct[sx].sc != 0 || h <= 46 || h >= 235) continue;

        if (g_mode == 0) {
            /* Grass tufts & bright meadow wildflowers */
            sp_px(sx, h - 1, bm->decor_a);
            sp_px(sx - 1, h - 2, bm->cap_hi);
            sp_px(sx + 1, h - 2, bm->decor_a);
            if (dec == 2) {
                /* Tiny white daisy with gold center */
                int fx = sx + sway, fy = h - 4;
                sp_px(sx, h - 2, bm->cap_lo);
                sp_px(fx - 1, fy, bm->decor_c);
                sp_px(fx + 1, fy, bm->decor_c);
                sp_px(fx, fy - 1, bm->decor_c);
                sp_px(fx, fy, bm->decor_b);
            } else if (dec == 3) {
                /* Tiny pink-gold wildflower */
                sp_px(sx, h - 2, bm->cap_lo);
                sp_fill(sx + sway, h - 4, 2, 2, RGB(255, 134, 152));
                sp_px(sx + sway, h - 4, bm->decor_b);
            }
        } else if (g_mode == 1) {
            if (dec == 1) {
                /* Sculpted desert boulder */
                sp_fill(sx - 2, h - 2, 5, 2, RGB(94, 58, 44));
                sp_fill(sx - 1, h - 3, 3, 2, bm->decor_a);
                sp_px(sx - 1, h - 3, bm->cap_mid);
            } else if (dec == 2) {
                /* Miniature saguaro cactus with sunlit edge */
                sp_fill(sx, h - 8, 2, 8, bm->decor_b);
                sp_fill(sx, h - 8, 1, 7, bm->decor_c);
                sp_fill(sx - 2, h - 5, 2, 1, bm->decor_b);
                sp_fill(sx - 2, h - 7, 1, 3, bm->decor_c);
                sp_fill(sx + 2, h - 4, 2, 1, bm->decor_b);
                sp_fill(sx + 3, h - 6, 1, 3, bm->decor_b);
            } else {
                /* Dry desert scrub tuft */
                sp_px(sx - 1, h - 1, RGB(156, 118, 68));
                sp_px(sx + 1, h - 1, RGB(156, 118, 68));
                sp_px(sx, h - 2, RGB(184, 146, 84));
            }
        } else {
            if (dec == 1) {
                /* Snow-dusted alpine spruce */
                sp_fill(sx, h - 9, 2, 9, RGB(68, 48, 38));
                sp_tri(sx - 4, h - 2, sx + 5, h - 2, sx, h - 6, bm->decor_a);
                sp_tri(sx - 3, h - 5, sx + 4, h - 5, sx, h - 9, bm->decor_a);
                sp_tri(sx - 2, h - 8, sx + 3, h - 8, sx, h - 11, bm->decor_a);
                sp_fill(sx - 1, h - 10, 3, 1, bm->decor_b);
                sp_fill(sx - 2, h - 6, 4, 1, bm->decor_b);
                sp_px(sx - 2, h - 3, bm->decor_c);
                sp_px(sx + 2, h - 3, bm->decor_b);
            } else if (dec == 2) {
                /* Glittering snow drift */
                sp_fill(sx - 2, h - 1, 5, 1, bm->cap_mid);
                sp_fill(sx - 1, h - 2, 3, 1, bm->cap_hi);
            } else {
                /* Frost boulder */
                sp_fill(sx - 2, h - 2, 5, 2, RGB(74, 88, 112));
                sp_fill(sx - 1, h - 3, 3, 1, bm->cap_hi);
            }
        }
    }
}

/* ---- upgraded miniature tracked tank (~35% richer & punchier!) -------------- */
static void draw_tank_sprite(int cx, int cy, int idx, float deg, float recoil,
                             bool dead, bool flash, bool muzzle, float t_anim)
{
    /* Colors:
     *   P1: Olive-Drab + Gold star/trim
     *   P2: Desert-Sand / Crimson + crisp Ivory stripe */
    px_t out_c   = RGB(18, 20, 20);
    px_t hull_h  = idx == 0 ? RGB(154, 190, 94)  : RGB(242, 204, 144);
    px_t hull_m  = idx == 0 ? RGB(92, 126, 56)   : RGB(196, 62, 66);
    px_t hull_d  = idx == 0 ? RGB(48, 68, 30)    : RGB(114, 30, 38);
    px_t skirt_c = idx == 0 ? RGB(72, 100, 44)   : RGB(176, 132, 78);
    px_t trim_c  = idx == 0 ? RGB(252, 206, 58)  : RGB(248, 242, 224);
    px_t trim_hi = idx == 0 ? RGB(255, 244, 172) : RGB(255, 254, 246);
    px_t gun_m   = idx == 0 ? RGB(104, 134, 66)  : RGB(176, 132, 78);
    px_t gun_h   = idx == 0 ? RGB(164, 198, 108) : RGB(238, 206, 148);

    if (dead) {
        hull_h  = RGB(86, 80, 76);
        hull_m  = RGB(54, 50, 48);
        hull_d  = RGB(30, 28, 28);
        skirt_c = RGB(44, 40, 40);
        trim_c  = RGB(118, 62, 42);
        trim_hi = RGB(148, 84, 54);
        gun_m   = RGB(58, 54, 52);
        gun_h   = RGB(86, 80, 76);
    } else if (flash) {
        hull_h = hull_m = skirt_c = gun_m = gun_h = SP_WHITE;
        hull_d = RGB(224, 228, 232);
        trim_c = SP_GOLD;
    }

    /* Soft ground contact shadow */
    sp_shadow_ellipse(cx, cy + 1, 13, 2, 145);

    /* Thin whipping radio antenna + tiny fluttering pennant on rear of turret */
    if (!dead) {
        int dir_back = (idx == 0) ? -1 : 1;
        int ax0 = cx + dir_back * 5;
        int ay0 = cy - 14;
        float bend = (float)wind * 0.42f + (float)dir_back * recoil * 4.5f
                     + sp_sin(t_anim * 6.8f + (float)idx * 2.1f) * 1.1f;
        int ax1 = ax0 + (int)lroundf(bend * 0.45f);
        int ay1 = ay0 - 5;
        int ax2 = ax0 + (int)lroundf(bend);
        int ay2 = ay0 - 10;
        sp_line(ax0, ay0, ax1, ay1, RGB(34, 38, 42));
        sp_line(ax1, ay1, ax2, ay2, RGB(66, 72, 78));
        /* Tiny fluttering pennant at antenna tip */
        int pdir = wind > 0 ? 1 : (wind < 0 ? -1 : -dir_back);
        int pwave = (int)lroundf(sp_sin(t_anim * 13.0f + (float)idx) * 1.2f);
        sp_line(ax2, ay2, ax2 + pdir * 4, ay2 + pwave, trim_c);
        sp_line(ax2, ay2 + 1, ax2 + pdir * 3, ay2 + 1 + pwave, idx == 0 ? RGB(224, 152, 34) : RGB(214, 52, 58));
    }

    /* Recoiling cannon barrel with sculpted muzzle brake (drawn behind turret dome) */
    if (!dead) {
        float rad = tank_world_rad(idx, deg);
        float c = cosf(rad), s = sinf(rad);
        float rc = recoil * 3.8f;
        float bx0 = (float)cx + c * (2.5f - rc);
        float by0 = (float)(cy - 11) + s * (2.5f - rc);
        float bx1 = (float)cx + c * (15.5f - rc);
        float by1 = (float)(cy - 11) + s * (15.5f - rc);
        float px = -s, py = c;

        /* Crisp dark ink outline + cylindrical shaded barrel */
        sp_line((int)lroundf(bx0 + px * 1.8f), (int)lroundf(by0 + py * 1.8f),
                (int)lroundf(bx1 + px * 1.8f), (int)lroundf(by1 + py * 1.8f), out_c);
        sp_line((int)lroundf(bx0 - px * 1.8f), (int)lroundf(by0 - py * 1.8f),
                (int)lroundf(bx1 - px * 1.8f), (int)lroundf(by1 - py * 1.8f), out_c);
        sp_line((int)lroundf(bx0 + px * 0.7f), (int)lroundf(by0 + py * 0.7f),
                (int)lroundf(bx1 + px * 0.7f), (int)lroundf(by1 + py * 0.7f), hull_d);
        sp_line((int)lroundf(bx0), (int)lroundf(by0),
                (int)lroundf(bx1), (int)lroundf(by1), gun_m);
        sp_line((int)lroundf(bx0 - px * 0.8f), (int)lroundf(by0 - py * 0.8f),
                (int)lroundf(bx1 - px * 0.8f), (int)lroundf(by1 - py * 0.8f), gun_h);

        /* Sculpted muzzle brake baffle at barrel tip */
        int mx = (int)lroundf(bx1), my = (int)lroundf(by1);
        int mbx0 = (int)lroundf(bx1 + px * 2.4f), mby0 = (int)lroundf(by1 + py * 2.4f);
        int mbx1 = (int)lroundf(bx1 - px * 2.4f), mby1 = (int)lroundf(by1 - py * 2.4f);
        sp_disc(mx, my, 2, out_c);
        sp_line(mbx0, mby0, mbx1, mby1, out_c);
        sp_px(mx, my, gun_h);
        sp_px((int)lroundf(bx1 - px * 1.2f), (int)lroundf(by1 - py * 1.2f), trim_hi);

        /* Dramatic multi-layered muzzle flash + smoke ring! */
        if (muzzle) {
            float fx = bx1 + c * 5.0f, fy = by1 + s * 5.0f;
            int ifx = (int)lroundf(fx), ify = (int)lroundf(fy);
            sp_disc_add(ifx, ify, 8, RGB(255, 136, 26));
            sp_tri(mx, my,
                   (int)lroundf(bx1 + c * 11.0f + px * 3.0f), (int)lroundf(by1 + s * 11.0f + py * 3.0f),
                   (int)lroundf(bx1 + c * 11.0f - px * 3.0f), (int)lroundf(by1 + s * 11.0f - py * 3.0f),
                   RGB(255, 214, 72));
            sp_disc(ifx, ify, 4, RGB(255, 250, 212));
            sp_circle_add((int)lroundf(bx1 + c * 3.0f), (int)lroundf(by1 + s * 3.0f), 4, RGB(148, 140, 128));
        }
    }

    /* Rugged caterpillar track loop, 5 visible road wheels + front/rear drive sprockets */
    sp_rrect(cx - 12, cy - 5, 24, 6, 3, out_c);
    sp_rrect(cx - 11, cy - 4, 22, 4, 2, RGB(38, 42, 44));
    /* Elevated front & rear toothed drive sprockets */
    sp_fill(cx - 10, cy - 4, 2, 2, RGB(126, 134, 130));
    sp_px(cx - 10, cy - 4, RGB(210, 218, 214));
    sp_fill(cx + 9, cy - 4, 2, 2, RGB(126, 134, 130));
    sp_px(cx + 9, cy - 4, RGB(210, 218, 214));
    /* 5 crisp metallic road wheels */
    for (int w = 0; w < 5; w++) {
        int wx = cx - 7 + w * 3 + (w >= 3 ? 1 : 0);
        sp_fill(wx, cy - 3, 2, 2, RGB(144, 152, 148));
        sp_px(wx, cy - 3, RGB(224, 232, 226));
    }

    /* Armored track skirt / fender overhang with panel rivets */
    sp_fill(cx - 11, cy - 6, 22, 2, out_c);
    sp_fill(cx - 10, cy - 6, 20, 1, skirt_c);
    for (int r = -8; r <= 8; r += 4)
        sp_px(cx + r, cy - 6, hull_h);

    /* Beveled sloped glacis armored hull */
    sp_fill(cx - 11, cy - 9, 22, 3, out_c);
    sp_fill(cx - 9, cy - 10, 18, 2, out_c);
    /* Sloped front/rear glacis outline triangles */
    sp_tri(cx - 11, cy - 7, cx - 9, cy - 7, cx - 9, cy - 10, out_c);
    sp_tri(cx + 11, cy - 7, cx + 9, cy - 7, cx + 9, cy - 10, out_c);
    /* Armored hull fill with top metallic highlight & lower bevel */
    sp_fill(cx - 10, cy - 8, 20, 2, hull_m);
    sp_fill(cx - 8, cy - 9, 16, 1, hull_h);
    sp_fill(cx - 10, cy - 7, 20, 1, hull_d);
    /* Glacis metallic specular edge */
    sp_fill(cx - 7, cy - 9, 11, 1, idx == 0 ? RGB(178, 212, 118) : RGB(250, 222, 174));

    /* Faction hull insignia: P1 gold star / P2 crisp ivory tactical stripe */
    if (idx == 0) {
        sp_px(cx, cy - 9, trim_hi);
        sp_fill(cx - 1, cy - 8, 3, 1, trim_c);
        sp_px(cx, cy - 7, trim_c);
    } else {
        sp_fill(cx - 2, cy - 9, 3, 3, trim_c);
        sp_fill(cx - 2, cy - 9, 1, 3, trim_hi);
        sp_fill(cx + 2, cy - 9, 1, 3, trim_c);
    }

    /* Rounded rotating turret cupola */
    sp_rrect(cx - 7, cy - 15, 14, 6, 2, out_c);
    sp_rrect(cx - 6, cy - 14, 12, 4, 1, hull_m);
    sp_fill(cx - 5, cy - 14, 10, 1, hull_h);
    sp_fill(cx - 6, cy - 11, 12, 1, hull_d);
    /* Turret tactical trim band */
    int tx_tr = (idx == 0) ? (cx - 4) : (cx + 1);
    sp_fill(tx_tr, cy - 13, 3, 2, trim_c);
    sp_px(tx_tr, cy - 13, trim_hi);

    /* Commander hatch cupola + periscope glint */
    int hx = cx + (idx == 0 ? -3 : 0);
    sp_fill(hx, cy - 17, 4, 2, out_c);
    sp_fill(hx + 1, cy - 16, 2, 1, trim_c);
    sp_px(hx + 1, cy - 16, trim_hi);

    /* Fiery ember glow inside destroyed tank hatch */
    if (dead && sp_sin(t_anim * 18.0f + (float)idx) > -0.25f) {
        sp_disc_add(cx, cy - 12, 4, RGB(255, 118, 28));
        sp_disc(cx, cy - 13, 2, RGB(255, 242, 168));
    }
}

/* ---- adorable animated red-and-white windsock / pennant pole ---------------- */
static void draw_wind_vane(int cx, int top_y)
{
    /* Pole mounting base, shaded metal mast & golden brass finial */
    sp_fill(cx - 3, top_y + 15, 7, 2, RGB(32, 36, 42));
    sp_fill(cx - 2, top_y + 15, 5, 1, RGB(148, 156, 168));
    sp_fill(cx - 1, top_y + 1, 2, 15, RGB(36, 40, 48));
    sp_fill(cx, top_y + 1, 1, 14, RGB(212, 220, 232));
    sp_disc(cx, top_y, 2, RGB(178, 134, 52));
    sp_px(cx - 1, top_y - 1, RGB(255, 236, 154));

    int dir = wind > 0 ? 1 : (wind < 0 ? -1 : 0);
    int mag = abs(wind);

    if (dir == 0) {
        /* Calm drooping striped windsock hanging softly beside pole */
        for (int i = 0; i < 9; i++) {
            int sway = (int)lroundf(sp_sin(anim_t * 2.5f - (float)i * 0.4f) * 0.6f);
            int w = 5 - i / 3;
            px_t c = ((i / 2) & 1) ? RGB(248, 244, 234) : RGB(228, 54, 62);
            px_t sh = ((i / 2) & 1) ? RGB(182, 178, 172) : RGB(154, 28, 36);
            sp_fill(cx + 2 + sway, top_y + 3 + i, w, 1, c);
            sp_px(cx + 2 + sway + w - 1, top_y + 3 + i, sh);
        }
        sp_line(cx + 1, top_y + 2, cx + 3, top_y + 3, RGB(186, 194, 206));
        return;
    }

    /* Mounting swivel ring & open windsock throat */
    sp_line(cx + dir, top_y + 2, cx + dir * 2, top_y + 3, RGB(186, 194, 206));
    sp_fill(cx + dir * 2, top_y + 2, 1, 6, RGB(44, 34, 36));

    /* Tapered 3D-shaded billowing red-and-white windsock */
    int len = 10 + mag * 2;
    for (int i = 1; i <= len; i++) {
        int fx = cx + dir * (i + 2);
        float frac = (float)i / (float)len;
        float droop = (float)(9 - mag) * 0.42f * frac * frac;
        float wave = sp_sin(anim_t * (5.5f + (float)mag * 1.25f) - (float)i * 0.34f)
                     * (0.55f + (float)mag * 0.14f) * frac;
        int fy = top_y + 2 + (int)lroundf(droop + wave);
        int h = 6 - (i * 3) / len;
        if (h < 3) h = 3;

        bool red = (((i - 1) / 3) & 1) == 0;
        px_t hi = red ? RGB(255, 118, 112) : SP_WHITE;
        px_t md = red ? RGB(228, 48, 56)   : RGB(244, 240, 228);
        px_t lo = red ? RGB(152, 24, 34)   : RGB(176, 174, 168);

        sp_fill(fx, fy, 1, h, md);
        sp_px(fx, fy, hi);
        sp_px(fx, fy + h - 1, lo);
    }
}

/* ---- sleek rounded dark-metal & brass artillery HUD strip ------------------- */
static void draw_weapon_icon(int x, int y, int wpn)
{
    if (wpn == WPN_SHELL) {
        sp_fill(x, y + 2, 5, 3, RGB(214, 188, 112));
        sp_px(x + 5, y + 3, SP_GOLD);
        sp_px(x + 1, y + 2, SP_WHITE);
    } else if (wpn == WPN_HEAVY) {
        sp_disc(x + 3, y + 3, 3, RGB(236, 116, 42));
        sp_px(x + 2, y + 2, RGB(255, 232, 148));
        sp_px(x, y + 1, SP_RED);
    } else {
        sp_disc(x + 1, y + 4, 1, SP_CYAN);
        sp_disc(x + 4, y + 2, 1, SP_CYAN);
        sp_disc(x + 5, y + 5, 1, SP_CYAN);
        sp_px(x + 4, y + 2, SP_WHITE);
    }
}

static void draw_bottom_hud(void)
{
    /* Sleek rounded dark-metal & brass artillery instrument strip:
     * x = 42..197, y = 247..269 (w = 156, h = 23) -- 100% corner-safe! */
    const int bx = 42, by = 247, bw = 156, bh = 23;
    const tank_t *act = &tk[turn];

    /* Soft shadow + beveled brass outer housing */
    sp_rrect(bx + 1, by + 2, bw, bh - 1, 5, RGB(8, 10, 14));
    sp_rrect(bx, by, bw, bh, 5, RGB(174, 136, 68));
    sp_fill(bx + 5, by, bw - 10, 1, RGB(246, 216, 134));
    sp_fill(bx + 5, by + bh - 1, bw - 10, 1, RGB(94, 70, 36));

    /* Recessed brushed dark-gunmetal faceplate */
    sp_rrect(bx + 1, by + 1, bw - 2, bh - 2, 4, RGB(22, 26, 32));
    sp_vgrad(bx + 4, by + 2, bw - 8, bh - 4, RGB(34, 40, 50), RGB(15, 19, 25));
    /* Subtle horizontal divider groove */
    sp_fill(bx + 5, by + 11, bw - 10, 1, RGB(44, 52, 64));

    /* Four tiny brass corner rivets */
    px_t riv = RGB(236, 198, 112);
    sp_px(bx + 3, by + 3, riv);
    sp_px(bx + bw - 4, by + 3, riv);
    sp_px(bx + 3, by + bh - 4, riv);
    sp_px(bx + bw - 4, by + bh - 4, riv);

    /* Top line: faction LED pip + turn label (left), weapon icon + tag (right) */
    bool my_turn = (mp_role < 0) ? (turn == 0) : (turn == mp_role);
    px_t led_c = (turn == 0) ? RGB(148, 224, 86) : RGB(242, 86, 86);
    sp_disc(bx + 8, by + 6, 2, led_c);
    sp_px(bx + 7, by + 5, SP_WHITE);

    const char *t_str;
    if (g_state == ST_OVER) t_str = (winner == 1) ? "P1 VICTORY!" : "P2 VICTORY!";
    else if (g_state == ST_FLIGHT) t_str = "INCOMING!";
    else if (my_turn) t_str = "YOUR TURN";
    else t_str = (mp_role < 0) ? "CPU AIMING" : (turn == 0 ? "P1 TURN" : "P2 TURN");
    sp_text(SP_F_S, bx + 13, by + 2, t_str, my_turn ? SP_GOLD : SP_TEXT);

    const char *w_str = act->weapon == WPN_SHELL ? "SHL" :
                        (act->weapon == WPN_HEAVY ? sp_fmt("HVY:%d", act->ammo[WPN_HEAVY]) :
                                                    sp_fmt("CLU:%d", act->ammo[WPN_CLUSTER]));
    px_t wc = act->weapon == WPN_HEAVY ? SP_ORANGE : (act->weapon == WPN_CLUSTER ? SP_CYAN : RGB(236, 226, 198));
    int ww = sp_text_w(SP_F_S, w_str);
    draw_weapon_icon(bx + bw - 14 - ww, by + 3, act->weapon);
    sp_text_r(SP_F_S, bx + bw - 6, by + 2, w_str, wc);

    /* Bottom line: ANG readout + cleanly spaced beveled segmented PWR bar + % */
    sp_text(SP_F_S, bx + 6, by + 12, sp_fmt("ANG %02d", (int)lroundf(act->ang)), SP_TEXT);
    sp_text(SP_F_S, bx + 47, by + 12, "PWR", RGB(172, 184, 198));

    /* Custom beveled brass-framed power gauge */
    int gx = bx + 72, gy = by + 13, gw = 48, gh = 6;
    sp_frame(gx - 1, gy - 1, gw + 2, gh + 2, RGB(148, 118, 64));
    sp_fill(gx, gy, gw, gh, RGB(12, 16, 22));
    float frac = sp_clampf((act->pwr - 20.0f) / 80.0f, 0.0f, 1.0f);
    int fw = (int)lroundf(frac * (float)gw);
    if (fw > 0) {
        for (int i = 0; i < fw; i++) {
            float u = (float)i / (float)gw;
            px_t pc = (u < 0.55f) ? sp_mix(RGB(94, 214, 82), RGB(250, 206, 56), (int)(u / 0.55f * 256.0f))
                                  : sp_mix(RGB(250, 206, 56), RGB(246, 76, 48), (int)((u - 0.55f) / 0.45f * 256.0f));
            sp_fill(gx + i, gy, 1, gh, pc);
            sp_px(gx + i, gy, sp_mix(pc, SP_WHITE, 96));
            sp_px(gx + i, gy + gh - 1, sp_scale(pc, 150));
        }
    }
    /* Subtle 25% tick notches on power gauge */
    for (int t = 1; t <= 3; t++)
        sp_fill(gx + (gw * t) / 4, gy, 1, gh, RGB(20, 24, 30));

    sp_text_r(SP_F_S, bx + bw - 6, by + 12, sp_fmt("%d%%", (int)lroundf(act->pwr)), SP_TEXT);
}

/* ---- main frame draw -------------------------------------------------------- */
static void draw(void)
{
    if (!W) {
        sp_clear(SP_BLACK);
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }

    int ox = 0, oy = 0;
    if (shake_t > 0.0f) {
        ox = (int)lroundf(sp_sin(anim_t * 68.0f) * shake_amp * (shake_t / 0.36f));
        oy = (int)lroundf(sp_cos(anim_t * 54.0f) * shake_amp * (shake_t / 0.36f));
    }

    draw_backdrop(ox, oy);

    /* Ambient drifting particles behind terrain (snowflakes in WINTER, warm dust motes in DESERT) */
    for (int i = 0; i < N_FLAKES; i++) {
        int fx = (int)lroundf(W->flakes[i].x);
        int fy = (int)lroundf(W->flakes[i].y);
        if (g_mode == 2) {
            if (W->flakes[i].sz > 1) sp_fill(fx, fy, 2, 2, RGB(240, 248, 255));
            else sp_px(fx, fy, RGB(218, 236, 255));
        } else if (g_mode == 1) {
            sp_px(fx, fy, (i & 1) ? RGB(255, 212, 136) : RGB(244, 168, 96));
        } else if ((i & 1) == 0) {
            sp_px(fx, fy, RGB(255, 248, 206));
        }
    }

    draw_terrain(ox, oy);

    /* Faint previous-shot aiming dots for the active player during aiming */
    if (g_state == ST_AIM && W->prev_trail_n[turn] > 0) {
        px_t dot_c = turn == 0 ? RGB(248, 232, 132) : RGB(255, 174, 158);
        for (int i = 0; i < W->prev_trail_n[turn]; i += 2) {
            int px = W->prev_trail[turn][i].x + ox;
            int py = W->prev_trail[turn][i].y + oy;
            sp_px(px, py, dot_c);
            sp_px(px + 1, py, sp_scale(dot_c, 160));
        }
    }

    /* Current flight dotted trajectory trail */
    if (g_state == ST_FLIGHT || g_state == ST_SETTLE) {
        for (int i = 0; i < W->cur_trail_n; i++) {
            int px = W->cur_trail[i].x + ox;
            int py = W->cur_trail[i].y + oy;
            sp_fill(px, py, 2, 2, RGB(252, 246, 230));
        }
    }

    /* Short muzzle aiming stub (crisp golden dashes) when local player is aiming */
    if (g_state == ST_AIM && (mp_role < 0 ? (turn == 0) : (turn == mp_role))) {
        float mx, my;
        muzzle_pos(turn, &mx, &my);
        float rad = tank_world_rad(turn, tk[turn].ang);
        float c = cosf(rad), s = sinf(rad);
        int dots = 3 + (int)(tk[turn].pwr / 28.0f);
        for (int d = 1; d <= dots; d++) {
            float dist = (float)d * 5.2f;
            int dx = (int)lroundf(mx + c * dist) + ox;
            int dy = (int)lroundf(my + s * dist) + oy;
            sp_disc(dx, dy, 1, RGB(26, 24, 20));
            sp_px(dx, dy, SP_GOLD);
        }
    }

    /* Detailed Miniature Tracked Tanks + sleek floating HP bars */
    for (int i = 0; i < 2; i++) {
        int tx = (int)lroundf(tk[i].x) + ox;
        int ty = (int)lroundf(tk[i].y) + oy;
        draw_tank_sprite(tx, ty, i, tk[i].ang, tk[i].recoil,
                         tk[i].dead, tk[i].flash_t > 0.0f, tk[i].muzzle_t > 0.0f, anim_t);

        /* Clean segmented floating HP bar nestled just under tank treads */
        if (!tk[i].dead) {
            int hy = ty + 4;
            if (hy > 239) hy = 239;
            int hx = tx - 11;
            sp_fill(hx, hy, 23, 5, RGB(18, 20, 24));
            sp_fill(hx + 1, hy + 1, 21, 3, RGB(40, 44, 52));
            int w = (tk[i].hp * 21 + MAX_HP - 1) / MAX_HP;
            px_t hc = tk[i].hp > 60 ? RGB(92, 224, 96)
                    : (tk[i].hp > 30 ? RGB(252, 198, 52) : RGB(246, 62, 66));
            if (w > 0) {
                sp_fill(hx + 1, hy + 1, w, 3, hc);
                sp_fill(hx + 1, hy + 1, w, 1, sp_mix(hc, SP_WHITE, 85));
            }
            /* Crisp 25-HP pip dividers */
            for (int p = 1; p <= 3; p++)
                sp_fill(hx + 1 + p * 5, hy + 1, 1, 3, RGB(22, 24, 30));
        }

        /* Active turn bobbing chevron indicator */
        if (g_state == ST_AIM && i == turn && !tk[i].dead) {
            int bob = (int)lroundf(sp_sin(anim_t * 7.0f) * 2.5f);
            int ay = ty - 27 + bob;
            px_t ac = i == 0 ? RGB(252, 214, 66) : RGB(255, 92, 98);
            sp_tri(tx - 5, ay - 5, tx + 5, ay - 5, tx, ay + 1, RGB(20, 22, 24));
            sp_tri(tx - 3, ay - 4, tx + 3, ay - 4, tx, ay - 1, ac);
        }
    }

    /* Flying artillery shells */
    for (int s = 0; s < MAX_SHELLS; s++) {
        const shell_t *sh = &W->shells[s];
        if (!sh->active) continue;
        int sx = (int)lroundf(sh->x) + ox;
        int sy = (int)lroundf(sh->y) + oy;
        int r = sh->weapon == WPN_HEAVY ? 3 : 2;
        sp_disc_add(sx, sy, r + 3, RGB(255, 152, 36));
        sp_disc(sx, sy, r, RGB(30, 32, 38));
        sp_px(sx - 1, sy - 1, SP_WHITE);
    }

    /* Pass 1: Rising dark smoke plumes & flying dirt clods behind blazing fireballs */
    for (int i = 0; i < MAX_PARTS; i++) {
        const part_t *p = &W->parts[i];
        if (p->life <= 0.0f || p->kind >= 2) continue;
        float k = p->life / p->max_life;
        int px = (int)lroundf(p->x) + ox;
        int py = (int)lroundf(p->y) + oy;
        int r = (int)p->sz;
        if (p->kind == 1) {
            int sr = r + (int)((1.0f - k) * 2.5f);
            sp_disc(px, py, sr, p->col);
            sp_px(px - 1, py - 1, sp_mix(p->col, SP_WHITE, 48));
        } else {
            sp_fill(px, py, r, r, p->col);
        }
    }

    /* Pass 2: Multi-layered fireball explosions & shockwave rings (pop vividly over smoke!) */
    for (int i = 0; i < MAX_BLASTS; i++) {
        const blast_t *b = &W->blasts[i];
        if (b->dur <= 0.0f || b->t >= b->dur) continue;
        float u = b->t / b->dur;
        int bx = (int)lroundf(b->x) + ox;
        int by = (int)lroundf(b->y) + oy;

        /* Crisp expanding shockwave ring */
        if (u < 0.55f) {
            int sr = (int)lroundf(b->max_r * (0.45f + u * 1.45f));
            int alpha = (int)((1.0f - u / 0.55f) * 210.0f);
            sp_circle_add(bx, by, sr, sp_scale(RGB(255, 206, 98), alpha));
        }

        /* Billowing crimson-orange fireballs rising slightly */
        float grow = u < 0.28f ? (u / 0.28f) : (1.0f - (u - 0.28f) / 0.72f);
        if (grow > 0.0f) {
            int r = (int)lroundf(b->max_r * (0.35f + 0.65f * grow));
            int rise = (int)lroundf(u * 8.0f);
            int spread = r / 2;
            sp_disc(bx - spread, by - rise + 1, r * 3 / 4, RGB(196, 52, 26));
            sp_disc(bx + spread, by - rise + 1, r * 3 / 4, RGB(214, 66, 28));
            sp_disc(bx, by - rise - 2, r, RGB(242, 108, 32));
            sp_disc(bx, by - rise - 1, r * 2 / 3, RGB(255, 194, 54));
            if (u < 0.52f) {
                int cr = (int)lroundf((float)r * (1.0f - u / 0.52f) * 0.78f);
                if (cr >= 1) {
                    sp_disc_add(bx, by - rise, cr + 4, RGB(255, 224, 128));
                    sp_disc(bx, by - rise, cr, RGB(255, 252, 228));
                }
            }
        }
    }

    /* Pass 3: Additive bright sparks & glowing arc debris on top */
    for (int i = 0; i < MAX_PARTS; i++) {
        const part_t *p = &W->parts[i];
        if (p->life <= 0.0f || p->kind < 2) continue;
        float k = p->life / p->max_life;
        int px = (int)lroundf(p->x) + ox;
        int py = (int)lroundf(p->y) + oy;
        int r = (int)p->sz;
        if (p->kind == 2) {
            sp_disc_add(px, py, r, sp_scale(p->col, (int)(k * 255.0f)));
        } else {
            px_t c = sp_scale(p->col, (int)(k * 255.0f));
            sp_line_add(px, py, px - (int)lroundf(p->vx * 0.035f), py - (int)lroundf(p->vy * 0.035f), c);
            sp_disc_add(px, py, 1, c);
        }
    }

    /* Subtle impact flash */
    if (flash_t > 0.0f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(255, 224, 164), (int)(flash_t * 360.0f)));

    /* Floating damage popups */
    for (int i = 0; i < MAX_POPUPS; i++) {
        if (W->popups[i].life > 0.0f) {
            int px = (int)lroundf(W->popups[i].x);
            int py = (int)lroundf(W->popups[i].y);
            sp_text_ink(SP_F_M, px - sp_text_w(SP_F_M, W->popups[i].txt) / 2 + 1, py + 1,
                        W->popups[i].txt, SP_BLACK);
            sp_text_c(SP_F_M, px, py, W->popups[i].txt, W->popups[i].col);
        }
    }

    /* Top HUD row (opaque SP_UI_BLOCK boxes, crisp over bright daylight sky!) */
    const char *p1_lbl = (mp_role == 0) ? "YOU" : "P1";
    const char *p2_lbl = (mp_role == 1) ? "YOU" : (mp_role < 0 ? "CPU" : "P2");
    const char *w_val = wind == 0 ? "CALM" : (wind > 0 ? sp_fmt("> %d", wind) : sp_fmt("< %d", -wind));
    int hy = sp_hud_row(p1_lbl, sp_fmt("%d HP", tk[0].hp),
                        "WIND", w_val,
                        p2_lbl, sp_fmt("%d HP", tk[1].hp));

    /* Detailed animated red-and-white windsock right under center HUD box */
    draw_wind_vane(SP_W / 2, hy + 1);

    /* Sleek rounded dark-metal & brass artillery instrument strip (x = 42..197, y = 247..269) */
    draw_bottom_hud();

    /* Intro / Over center banners */
    if (g_state == ST_INTRO) {
        sp_banner(SP_W / 2, 108, "TANK RIDGE", sp_th.bright);
        const char *sub = (mp_role == 0) ? "YOU ARE P1 (LEFT)" :
                          (mp_role == 1) ? "YOU ARE P2 (RIGHT)" : "YOUR TURN FIRST!";
        sp_banner(SP_W / 2, 130, sub, SP_GOLD);
    } else if (g_state == ST_OVER) {
        bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
        const char *msg = i_won ? "VICTORY!" : (winner == 1 ? "P1 WINS!" : (mp_role < 0 ? "DEFEATED!" : "P2 WINS!"));
        sp_banner(SP_W / 2, 114, msg, i_won ? SP_GREEN : SP_RED);
    }
}

static int32_t score(void)
{
    int me = (mp_role == 1) ? 1 : 0;
    return tk[me].hp;
}

static const char *verdict(void)
{
    if (winner == 0) return "DRAW BATTLE";
    if (mp_role < 0) return winner == 1 ? "RIDGE SECURED!" : "TANK DESTROYED";
    bool i_won = (winner == 1 && mp_role == 0) || (winner == 2 && mp_role == 1);
    return i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
}

/* ---- launcher icon: strictly inside [cx-99..cx+99, cy-49..cy+49] ------------ */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const biome_t *bm = &biomes[m];

    int x0 = cx - 99, y0 = cy - 48, w = 198, h = 96;
    int x1 = x0 + w - 1, y1 = y0 + h - 1;

    /* 3-stop atmospheric sky gradient */
    sp_vgrad(x0, y0, w, 34, bm->sky_top, bm->sky_mid);
    sp_vgrad(x0, y0 + 34, w, h - 34, bm->sky_mid, bm->sky_bot);

    if (m == 0) {
        /* HILLS: warm afternoon sun, subtle rays, volumetric cloud, distant peaks & emerald hills */
        int sx = x0 + 166, sy = y0 + 18;
        for (int r = 0; r < 3; r++) {
            int ex = sx - 45 - r * 26;
            sp_line_add(sx, sy, ex, y0 + 72, RGB(12, 10, 4));
            sp_line_add(sx, sy + 1, ex + 2, y0 + 72, RGB(10, 8, 4));
        }
        sp_disc_add(sx, sy, 14, RGB(44, 34, 12));
        sp_disc(sx, sy, 7, RGB(255, 244, 188));
        sp_disc(sx - 1, sy - 1, 4, RGB(255, 254, 238));

        /* Clipped volumetric cloud */
        int c1x = x0 + 26 + ((int)(t * 7.0f) % 128);
        if (c1x > x0 + 20 && c1x < x1 - 20)
            draw_vol_cloud(c1x, y0 + 16, 15, 5, 3, bm->cloud_hi, bm->cloud_mid, bm->cloud_sh);

        /* Distant faceted mountains clipped strictly inside card */
        static const int16_t pk[3] = { 34, 98, 158 };
        static const int16_t ph[3] = { 34, 42, 32 };
        for (int i = 0; i < 3; i++) {
            int px = x0 + pk[i], base = y0 + 68, top = base - ph[i];
            int l = px - 34 < x0 ? x0 : px - 34;
            int r = px + 34 > x1 ? x1 : px + 34;
            sp_tri(l, base, px, base, px, top, RGB(122, 152, 182));
            sp_tri(px, base, r, base, px, top, RGB(178, 198, 208));
            sp_tri(px - 10, top + 12, px, top + 10, px, top, RGB(214, 226, 238));
            sp_tri(px, top + 10, px + 10, top + 12, px, top, RGB(252, 248, 232));
        }
        /* Rolling emerald mid-ground ridge + tiny windmill */
        for (int i = 0; i < w; i++) {
            int my = y0 + 52 + (int)lroundf(sinf((float)i * 0.045f + 0.8f) * 6.0f);
            for (int y = my; y <= y1; y++)
                sp_fb[y * SP_W + (x0 + i)] = (y - my < 2) ? RGB(128, 182, 88) : RGB(76, 138, 72);
        }
        draw_farm_windmill(x0 + 114, y0 + 47, t);
    } else if (m == 1) {
        /* DESERT: glowing twilight sun, terracotta mesas & red-rock silhouettes */
        int sx = x0 + 150, sy = y0 + 30;
        sp_disc_add(sx, sy, 18, RGB(58, 26, 8));
        sp_disc(sx, sy, 9, RGB(255, 224, 126));
        sp_disc(sx, sy - 1, 5, RGB(255, 250, 212));

        int c1x = x0 + 26 + ((int)(t * 7.0f) % 128);
        if (c1x > x0 + 20 && c1x < x1 - 20)
            draw_vol_cloud(c1x, y0 + 15, 16, 5, 5, bm->cloud_hi, bm->cloud_mid, bm->cloud_sh);

        /* Layered terracotta mesas strictly inside card */
        static const struct { int16_t cx, tw, h; } im[3] = { { 42, 28, 34 }, { 104, 24, 30 }, { 164, 26, 36 } };
        for (int i = 0; i < 3; i++) {
            int mx = x0 + im[i].cx, tw = im[i].tw, ty = y0 + 68 - im[i].h;
            int lx = mx - tw / 2 - 10; if (lx < x0) lx = x0;
            int rx = mx + tw / 2 + 10; if (rx > x1) rx = x1;
            sp_tri(lx, y0 + 68, mx - tw / 2, y0 + 68, mx - tw / 2, ty, RGB(126, 54, 62));
            sp_fill(mx - tw / 2, ty, tw, im[i].h, RGB(178, 86, 62));
            sp_tri(mx + tw / 2, y0 + 68, rx, y0 + 68, mx + tw / 2, ty, RGB(218, 122, 74));
            sp_fill(mx - tw / 2, ty, tw, 2, RGB(252, 184, 108));
        }
        draw_bg_saguaro(x0 + 74, y0 + 60, 8, RGB(78, 34, 40));
    } else {
        /* WINTER: stars, northern-lights aurora ribbons, cratered frost moon & alpine peaks */
        for (int i = 0; i < 16; i++) {
            uint32_t hsh = sp_hash((uint32_t)i * 83u + 7u);
            int sx = x0 + 4 + (int)(hsh % (uint32_t)(w - 8));
            int sy = y0 + 3 + (int)((hsh >> 8) % 36u);
            int tw = 140 + (int)(sp_sin(t * 3.0f + (float)i) * 100.0f);
            sp_px(sx, sy, sp_scale(RGB(236, 246, 255), tw));
        }
        for (int i = 2; i < w - 4; i += 4) {
            int ay = y0 + 16 + (int)lroundf(sp_sin((float)i * 0.042f + t * 1.1f) * 6.0f);
            sp_fill_add(x0 + i, ay, 4, 9, RGB(10, 44, 38));
            sp_fill_add(x0 + i, ay + 3, 4, 4, RGB(18, 72, 58));
            sp_fill_add(x0 + i, ay - 3, 4, 5, RGB(24, 14, 46));
        }
        int mx = x0 + 32, my = y0 + 18;
        sp_disc_add(mx, my, 13, RGB(24, 38, 62));
        sp_disc(mx, my, 7, RGB(238, 248, 255));
        sp_disc(mx - 2, my - 1, 2, RGB(192, 212, 232));

        static const int16_t wp[4] = { 34, 86, 136, 174 };
        static const int16_t wh[4] = { 34, 42, 38, 30 };
        for (int i = 0; i < 4; i++) {
            int px = x0 + wp[i], base = y0 + 68, top = base - wh[i];
            int l = px - 28 < x0 ? x0 : px - 28;
            int r = px + 28 > x1 ? x1 : px + 28;
            sp_tri(l, base, px, base, px, top, RGB(134, 166, 204));
            sp_tri(px, base, r, base, px, top, RGB(46, 68, 106));
            sp_tri(px - 10, top + 14, px, top + 11, px, top, RGB(246, 252, 255));
            sp_tri(px, top + 11, px + 10, top + 14, px, top, RGB(144, 178, 214));
        }
    }

    /* Organic layered geological cross-section hillside */
    int p1y = y0 + 64, p2y = y0 + 62;
    for (int i = 0; i < w; i++) {
        int sx = x0 + i;
        float d = ((float)i - 99.0f) / 34.0f;
        int gh = y0 + 67 - (int)lroundf(20.0f * expf(-d * d)) + (int)lroundf(sinf((float)i * 0.055f) * 3.5f);
        if (i > 20 && i < 50) gh = (gh + y0 + 64) / 2;
        if (i > 148 && i < 178) gh = (gh + y0 + 62) / 2;
        if (i == 35) p1y = gh;
        if (i == 163) p2y = gh;

        int sw = (int)lroundf(sinf((float)i * 0.045f) * 4.0f);
        for (int y = gh; y <= y1; y++) {
            int dp = y - gh;
            px_t c;
            if (dp == 0) c = bm->cap_hi;
            else if (dp <= 2) c = bm->cap_mid;
            else if (dp == 3) c = bm->cap_lo;
            else if (dp <= 11) c = (dp < 7) ? bm->soil_hi : bm->soil_mid;
            else {
                int band = (y + sw) % 12;
                c = band < 4 ? bm->rock_hi : (band < 8 ? bm->rock_mid : bm->rock_lo);
                if (y > y1 - 8) c = sp_mix(c, bm->rock_deep, 130);
            }
            sp_fb[y * SP_W + sx] = c;
        }
        /* Tiny mode-specific surface accent on central ridge */
        if (i == 92 || i == 106) {
            if (m == 0) { sp_px(sx, gh - 1, bm->decor_a); sp_px(sx, gh - 2, bm->decor_b); }
            else if (m == 1 && i == 106) { sp_fill(sx, gh - 6, 2, 6, bm->decor_b); sp_px(sx - 1, gh - 4, bm->decor_c); }
            else if (m == 2) { sp_tri(sx - 3, gh - 1, sx + 3, gh - 1, sx, gh - 7, bm->decor_a); sp_px(sx, gh - 7, bm->decor_b); }
        }
    }

    /* Both upgraded detailed tracked tanks facing off cleanly inside card */
    draw_tank_sprite(x0 + 35, p1y, 0, 52.0f, 0.0f, false, false, false, t);
    draw_tank_sprite(x0 + 163, p2y, 1, 48.0f, 0.0f, false, false, false, t);

    /* Animated artillery arc & multi-layer burst strictly clipped inside card */
    float cyc = fmodf(t * 0.65f, 1.45f);
    if (cyc < 1.0f) {
        for (int d = 0; d < 12; d++) {
            float u = (float)d / 12.0f;
            if (u > cyc) break;
            int px = x0 + 48 + (int)lroundf(u * 102.0f);
            int py = p1y - 18 - (int)lroundf(sinf(u * SP_PI) * 28.0f) - (int)lroundf(u * 2.0f);
            if (py > y0 + 2 && py < y1 - 2)
                sp_px(px, py, RGB(252, 246, 214));
        }
        int sx = x0 + 48 + (int)lroundf(cyc * 102.0f);
        int sy = p1y - 18 - (int)lroundf(sinf(cyc * SP_PI) * 28.0f) - (int)lroundf(cyc * 2.0f);
        if (sy > y0 + 4 && sy < y1 - 4) {
            sp_disc_add(sx, sy, 4, RGB(255, 168, 42));
            sp_disc(sx, sy, 2, SP_WHITE);
        }
    } else {
        float k = 1.0f - (cyc - 1.0f) / 0.45f;
        int ex = x0 + 150, ey = p2y - 12;
        if (ey > y0 + 12 && ey < y1 - 12) {
            sp_disc_add(ex, ey, (int)(3.0f + k * 9.0f), sp_scale(RGB(255, 138, 32), (int)(k * 230.0f)));
            sp_disc(ex, ey, (int)(2.0f + k * 5.0f), RGB(255, 198, 58));
            sp_disc(ex, ey, (int)(1.0f + k * 3.0f), RGB(255, 250, 212));
        }
    }
}

/* ---- boot parade mascot: detailed olive-drab tracked tank rolling right ----- */
static void mascot(int x, int y, float t)
{
    int bob = (int)(fabsf(sp_sin(t * 11.0f)) * 1.4f);
    int cy = y - 1 - bob;
    float deg = 24.0f + sp_sin(t * 4.0f) * 8.0f;

    px_t out_c  = RGB(18, 20, 20);
    px_t hull_h = RGB(154, 190, 94);
    px_t hull_m = RGB(92, 126, 56);
    px_t hull_d = RGB(48, 68, 30);
    px_t gold   = RGB(252, 206, 58);

    /* Whipping radio antenna + fluttering gold pennant */
    int bend = (int)lroundf(-2.5f + sp_sin(t * 9.0f) * 1.5f);
    sp_line(x - 6, cy - 15, x - 6 + bend, cy - 25, RGB(46, 52, 54));
    sp_line(x - 6 + bend, cy - 25, x - 11 + bend, cy - 24, gold);
    sp_line(x - 6 + bend, cy - 24, x - 10 + bend, cy - 23, RGB(224, 152, 34));

    /* Treads + 5 spinning road wheels + drive sprockets */
    sp_rrect(x - 13, y - 6, 26, 6, 3, out_c);
    sp_rrect(x - 12, y - 5, 24, 4, 2, RGB(38, 42, 44));
    sp_fill(x - 11, y - 5, 2, 2, RGB(134, 142, 138));
    sp_fill(x + 10, y - 5, 2, 2, RGB(134, 142, 138));
    int shift = ((int)(t * 14.0f)) & 1;
    for (int w = 0; w < 5; w++) {
        int wx = x - 8 + w * 4 + shift;
        sp_fill(wx, y - 4, 2, 2, RGB(154, 162, 156));
        sp_px(wx, y - 4, RGB(226, 232, 226));
    }

    /* Armored track skirt */
    sp_fill(x - 12, cy - 7, 24, 2, out_c);
    sp_fill(x - 11, cy - 7, 22, 1, RGB(72, 100, 44));

    /* Olive-drab beveled sloped hull with gold star emblem */
    sp_fill(x - 11, cy - 10, 22, 4, out_c);
    sp_fill(x - 10, cy - 9, 20, 3, hull_m);
    sp_fill(x - 9, cy - 10, 18, 1, hull_h);
    sp_fill(x - 10, cy - 7, 20, 1, hull_d);
    sp_px(x, cy - 10, RGB(255, 244, 172));
    sp_fill(x - 1, cy - 9, 3, 1, gold);
    sp_px(x, cy - 8, gold);

    /* Cannon barrel with sculpted muzzle brake */
    float rad = -deg * (SP_PI / 180.0f);
    float c = cosf(rad), s = sinf(rad);
    int bx0 = x + 3, by0 = cy - 12;
    int bx1 = x + 3 + (int)lroundf(c * 15.0f);
    int by1 = cy - 12 + (int)lroundf(s * 15.0f);
    sp_line(bx0, by0 - 2, bx1, by1 - 2, out_c);
    sp_line(bx0, by0 + 1, bx1, by1 + 1, out_c);
    sp_line(bx0, by0, bx1, by1, hull_m);
    sp_line(bx0, by0 - 1, bx1, by1 - 1, hull_h);
    sp_disc(bx1, by1, 2, out_c);
    sp_px(bx1, by1, hull_h);

    /* Rounded turret cupola & commander hatch */
    sp_rrect(x - 7, cy - 16, 14, 6, 2, out_c);
    sp_rrect(x - 6, cy - 15, 12, 4, 1, hull_m);
    sp_fill(x - 5, cy - 15, 10, 1, hull_h);
    sp_fill(x - 4, cy - 18, 4, 2, out_c);
    sp_fill(x - 3, cy - 17, 2, 1, gold);

    /* Periodic billowing muzzle smoke puff */
    float p = fmodf(t * 1.4f, 1.0f);
    if (p < 0.42f) {
        int px = bx1 + 2 + (int)(p * 16.0f);
        int py = by1 - 1 - (int)(p * 11.0f);
        sp_disc(px, py, 2 + (int)(p * 3.0f), RGB(232, 232, 224));
        sp_px(px - 1, py - 1, SP_WHITE);
    }
}

/* ---- original 16-bar military artillery march (64.00 quarter notes / voice) - */
static const sp_song_t song = {
    .bpm = 126, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 9 },
    .ch = {
        "l8 o4 d4 a a f4 d f | g4 f e d4 r4 | e4 g b- a4 g f | e4 c+ e a4 r4 |"
        " d4 a a >d4< a f | b-4 a g f4 e d | e4 g f e4 c+ e | d4 a a d4 r4 |"
        " f4 >c c< a4 f a | b-4 a g f4 r4 | g4 b- >d< c4 b- a | g4 e g a4 r4 |"
        " >d4< a a f4 d f | g4 b- a g4 f e | d4 f a g4 e c+ | d4 <a a> d4 r4",
        "l8 o3 d r a r d r a r | g r d r d r a r | e r g r a r e r | a r e r a4 r4 |"
        " d r a r d r f r | b- r f r d r a r | a r e r a r e r | d r a r d4 r4 |"
        " f r c r f r c r | b- r f r f r c r | g r d r c r g r | e r c r a4 r4 |"
        " d r a r d r f r | g r d r a r e r | d r f r a r e r | d r a r d4 r4",
    },
};

const sp_game_t game_tankridge = {
    .name = "TANK RIDGE", .sub = "ARTILLERY TERRAIN DUEL",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "U/D: ANGLE   L/R: POWER", "A: WEAPON    B: FIRE!", "DESTROY THE RIVAL TANK!" },
    .unit = " HP", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "HILLS", "DESERT", "WINTER" },
    .start_mp = start_mp, .update_mp = update_mp,
};
