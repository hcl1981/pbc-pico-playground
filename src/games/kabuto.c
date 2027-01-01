/* kabuto.c -- KABUTO RING: BEETLE SUMO DOHYO.
 *
 * A 2-player USB-C Link & 1P-vs-CPU Japanese Beetle Sumo Arena for PICO PLAYGROUND.
 * Emerald Rhinoceros Beetle (P1) vs Ruby Stag Beetle (P2) across 3 handcrafted arenas:
 * DOHYO (temple sand & drifting sakura), GLACIER (slippery shrinking ice floe), and
 * VOLCANO (molten magma slab with explosive knockback). Best of 5 rounds (first to 3).
 */
#include "../sp.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define ACX      120
#define ACY      152
#define BASE_R   84.0f
#define MIN_R    48.0f
#define BEETLE_R 13.5f
#define WIN_RNDS 3

#define MAX_SPARK 80
#define MAX_WAVE  8
#define MAX_AMBI  28
#define MAX_SHARD 16

enum { ST_INTRO, ST_FIGHT, ST_RINGOUT, ST_MATCH_END };

typedef struct {
    float x, y;
    float vx, vy;
    float ang;                          /* facing angle in radians */
    float leg_t;
    float charge;                       /* 0..1 while holding B */
    uint8_t charging;
    float ram_t;                        /* active ram duration remaining */
    float ram_pow;                      /* strength of current ram */
    float juke_t;                       /* active sidestep duration */
    float juke_cd;                      /* sidestep cooldown */
    float juke_ax, juke_ay;             /* afterimage position */
    float flash_t;
    uint8_t out;                        /* ring-out state */
    float fall_t;                       /* tumble progress 0..1 */
    float fall_spin;
} beetle_t;

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t sz;
    uint8_t add;
} spark_t;

typedef struct {
    float x, y, r, max_r;
    float life, max_life;
    px_t col;
} wave_t;

typedef struct {
    float x, y, vx, vy, ph, sz;
} ambi_t;

typedef struct {
    float x, y, vx, vy, life;
    uint8_t sz;
} shard_t;

typedef struct {
    spark_t sparks[MAX_SPARK];
    wave_t waves[MAX_WAVE];
    ambi_t ambi[MAX_AMBI];
    shard_t shards[MAX_SHARD];
} fx_t;

static fx_t *F;
static beetle_t bt[2];

static int g_mode;                      /* 0 DOHYO, 1 GLACIER, 2 VOLCANO */
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host(P1), 1 Join(P2) */
static int g_state;
static int round_no;
static int wins[2];
static int round_winner;                /* 0 draw, 1 P1, 2 P2 */
static int match_winner;
static float g_time;
static float round_t;
static float state_t_rem;
static float arena_r;
static float hitstop_t;
static float shake_t;
static float flash_a;
static px_t flash_col;
static float crack_t;

/* AI state */
static float ai_charge_goal;
static float ai_think_t;
static uint8_t ai_charging;

/* ---- palettes --------------------------------------------------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 246, 186,  62 }, { 255, 240, 204 }, { 24, 15, 10 }, { 48, 30, 20 } }, /* 0 DOHYO: cedar temple */
    { {  72, 224, 255 }, { 224, 250, 255 }, {  6, 18, 38 }, { 14, 38, 68 } }, /* 1 GLACIER: arctic ocean */
    { { 255,  96,  36 }, { 255, 232, 168 }, { 22,  8,  6 }, { 48, 18, 12 } }, /* 2 VOLCANO: basalt & magma */
};

/* ---- sound effects ---------------------------------------------------------- */
static void sfx_ram(float charge)
{
    sp_voice(SP_WV_PULSE);
    unsigned f0 = (unsigned)(160 + (int)(charge * 120.0f));
    sp_sweep(f0, f0 + 260, 75);
}

static void sfx_juke(void)
{
    sp_voice(SP_WV_TRI);
    sp_sweep(420, 720, 50);
}

static void sfx_clash(float power)
{
    sp_voice(SP_WV_SAW);
    sp_noise(power > 1.2f ? 70 : 40);
    sp_sweep((unsigned)(480 + (int)(power * 160.0f)), 140, 65);
}

static void sfx_ringout(int mode)
{
    sp_voice(SP_WV_SAW);
    if (mode == 1) {
        sp_noise(90);
        sp_sweep(340, 110, 140);
    } else if (mode == 2) {
        sp_noise(110);
        sp_sweep(260, 65, 180);
    } else {
        sp_sweep(380, 90, 190);
    }
}

static void sfx_gong(void)
{
    sp_voice(SP_WV_TRI);
    sp_tone(294, 70);
    sp_tone(440, 120);
}

/* ---- VFX helpers ------------------------------------------------------------ */
static void spawn_spark(float x, float y, float vx, float vy, float life, px_t col, int sz, int add)
{
    for (int i = 0; i < MAX_SPARK; i++) {
        spark_t *s = &F->sparks[i];
        if (s->life <= 0.0f) {
            s->x = x; s->y = y; s->vx = vx; s->vy = vy;
            s->life = life; s->max_life = life;
            s->col = col; s->sz = (uint8_t)sz; s->add = (uint8_t)add;
            return;
        }
    }
}

static void spawn_wave(float x, float y, float max_r, float life, px_t col)
{
    for (int i = 0; i < MAX_WAVE; i++) {
        wave_t *w = &F->waves[i];
        if (w->life <= 0.0f) {
            w->x = x; w->y = y; w->r = 4.0f; w->max_r = max_r;
            w->life = life; w->max_life = life;
            w->col = col;
            return;
        }
    }
}

static void burst_clash(float x, float y, int n, px_t c1, px_t c2, float spd)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU;
        float v = spd * (0.35f + sp_rndf() * 0.85f);
        spawn_spark(x, y, sp_cos(a) * v, sp_sin(a) * v,
                    0.18f + sp_rndf() * 0.24f, (i & 1) ? c1 : c2,
                    1 + (sp_rnd(3) == 0 ? 1 : 0), 1);
    }
}

static float wrap_angle(float a)
{
    while (a > SP_PI) a -= SP_TAU;
    while (a < -SP_PI) a += SP_TAU;
    return a;
}

/* ---- round setup ------------------------------------------------------------ */
static void init_round(void)
{
    memset(bt, 0, sizeof bt);
    bt[0].x = (float)ACX - 38.0f;
    bt[0].y = (float)ACY;
    bt[0].ang = 0.0f;

    bt[1].x = (float)ACX + 38.0f;
    bt[1].y = (float)ACY;
    bt[1].ang = SP_PI;

    arena_r = BASE_R;
    round_t = 0.0f;
    hitstop_t = 0.0f;
    crack_t = 0.0f;
    round_winner = 0;
    ai_charging = 0;
    ai_charge_goal = 0.55f;
    ai_think_t = 0.2f;

    memset(F->sparks, 0, sizeof F->sparks);
    memset(F->waves, 0, sizeof F->waves);
    memset(F->shards, 0, sizeof F->shards);

    g_state = ST_INTRO;
    state_t_rem = 1.05f;
    sfx_gong();
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    g_mode = sp_clampi(mode, 0, 2);
    mp_role = role;
    F = (fx_t *)sp_alloc(sizeof *F);
    if (!F)
        return;

    for (int i = 0; i < MAX_AMBI; i++) {
        F->ambi[i].x = sp_rndf() * (float)SP_W;
        F->ambi[i].y = sp_rndf() * (float)SP_H;
        F->ambi[i].ph = sp_rndf() * SP_TAU;
        if (g_mode == 0) {
            /* drifting pink sakura petals */
            F->ambi[i].vx = sp_rnd_range(-16.0f, -6.0f);
            F->ambi[i].vy = sp_rnd_range(10.0f, 22.0f);
            F->ambi[i].sz = sp_rnd_range(1.5f, 2.6f);
        } else if (g_mode == 1) {
            /* cold arctic snowflakes */
            F->ambi[i].vx = sp_rnd_range(-12.0f, 12.0f);
            F->ambi[i].vy = sp_rnd_range(8.0f, 18.0f);
            F->ambi[i].sz = sp_rnd_range(1.0f, 2.0f);
        } else {
            /* rising volcanic embers */
            F->ambi[i].vx = sp_rnd_range(-10.0f, 10.0f);
            F->ambi[i].vy = sp_rnd_range(-28.0f, -12.0f);
            F->ambi[i].sz = sp_rnd_range(1.2f, 2.4f);
        }
    }

    g_time = 0.0f;
    wins[0] = wins[1] = 0;
    round_no = 1;
    match_winner = 0;
    shake_t = 0.0f;
    flash_a = 0.0f;
    init_round();
}

static void start(int mode)
{
    start_mp(mode, -1, sp_rand() ^ 0xA47C192Bu);
}

/* ---- smart CPU AI (drives P2 when role == -1) ------------------------------- */
static void ai_drive(sp_in_t *out, float dt)
{
    memset(out, 0, sizeof *out);
    const beetle_t *me = &bt[1];
    const beetle_t *foe = &bt[0];
    if (me->out)
        return;

    float cx = (float)ACX, cy = (float)ACY;
    float mx = me->x - cx, my = me->y - cy;
    float r_me = sqrtf(mx * mx + my * my);
    float to_fx = foe->x - me->x, to_fy = foe->y - me->y;
    float dist = sqrtf(to_fx * to_fx + to_fy * to_fy);
    if (dist < 1.0f) dist = 1.0f;

    /* 1. Dodge incoming ram with clutch sidestep (A) */
    if (foe->ram_t > 0.04f && me->juke_cd <= 0.0f && dist < 66.0f) {
        float fspd = sqrtf(foe->vx * foe->vx + foe->vy * foe->vy);
        if (fspd > 80.0f) {
            float nx = foe->vx / fspd, ny = foe->vy / fspd;
            float rx = me->x - foe->x, ry = me->y - foe->y;
            float proj = rx * nx + ry * ny;
            float perp = fabsf(rx * (-ny) + ry * nx);
            if (proj > 0.0f && perp < 24.0f) {
                ai_charging = 0;
                out->pressed |= SP_A;
                /* steer sideways toward center */
                out->dx = mx > 6.0f ? -1 : (mx < -6.0f ? 1 : 0);
                out->dy = my > 6.0f ? -1 : (my < -6.0f ? 1 : 0);
                return;
            }
        }
    }

    /* 2. Urgent edge recovery if near rim and moving outward */
    if (r_me > arena_r - 20.0f) {
        float out_v = (r_me > 1.0f) ? (me->vx * mx + me->vy * my) / r_me : 0.0f;
        out->dx = mx > 4.0f ? -1 : (mx < -4.0f ? 1 : 0);
        out->dy = my > 4.0f ? -1 : (my < -4.0f ? 1 : 0);
        if (out_v > 55.0f && me->juke_cd <= 0.0f && r_me > arena_r - 13.0f)
            out->pressed |= SP_A;
        if (ai_charging) {
            ai_charging = 0;
            out->released |= SP_B;
        }
        return;
    }

    /* 3. Aim toward opponent (slightly offset behind them to push them out) */
    float aim_x = to_fx / dist;
    float aim_y = to_fy / dist;
    /* bias slightly toward arena center so CPU controls the ring */
    if (r_me > arena_r * 0.48f) {
        aim_x -= (mx / (r_me + 1.0f)) * 0.45f;
        aim_y -= (my / (r_me + 1.0f)) * 0.45f;
    }

    out->dx = aim_x > 0.30f ? 1 : (aim_x < -0.30f ? -1 : 0);
    out->dy = aim_y > 0.30f ? 1 : (aim_y < -0.30f ? -1 : 0);

    /* 4. Charge & release Sumo Ram when well aligned */
    float ang_to = atan2f(to_fy, to_fx);
    float ang_err = fabsf(wrap_angle(ang_to - me->ang));

    ai_think_t -= dt;
    if (!ai_charging) {
        if (me->ram_t <= 0.0f && dist < 82.0f && ang_err < 0.55f && ai_think_t <= 0.0f) {
            ai_charging = 1;
            ai_charge_goal = 0.35f + sp_rndf() * 0.45f;
            out->pressed |= SP_B;
            out->held |= SP_B;
        }
    } else {
        if (me->charge >= ai_charge_goal || (dist < 32.0f && me->charge > 0.22f) || ang_err > 1.15f) {
            ai_charging = 0;
            ai_think_t = 0.30f + sp_rndf() * 0.25f;
            out->released |= SP_B;
        } else {
            out->held |= SP_B;
        }
    }
}

/* ---- beetle physics & sumo clashes ------------------------------------------ */
static void step_beetle(int idx, const sp_in_t *in, float dt)
{
    beetle_t *b = &bt[idx];
    if (b->flash_t > 0.0f) b->flash_t = b->flash_t > dt ? b->flash_t - dt : 0.0f;
    if (b->juke_cd > 0.0f) b->juke_cd = b->juke_cd > dt ? b->juke_cd - dt : 0.0f;

    if (b->out) {
        b->fall_t += dt * 1.15f;
        b->ang += b->fall_spin * dt;
        b->x += b->vx * dt * 0.45f;
        b->y += b->vy * dt * 0.45f;
        b->vx *= (1.0f - 1.6f * dt);
        b->vy *= (1.0f - 1.6f * dt);
        return;
    }

    /* arena surface tuning */
    const float drag  = g_mode == 0 ? 4.8f : g_mode == 1 ? 2.05f : 3.9f;
    const float accel = g_mode == 0 ? 430.0f : g_mode == 1 ? 245.0f : 400.0f;

    float ix = (float)in->dx, iy = (float)in->dy;
    float ilen = sqrtf(ix * ix + iy * iy);
    if (ilen > 0.01f) { ix /= ilen; iy /= ilen; }

    /* Quick Sidestep / Juke (A) */
    if ((in->pressed & SP_A) && b->juke_cd <= 0.0f) {
        b->charging = 0;
        b->charge = 0.0f;
        b->ram_t = 0.0f;
        b->juke_t = 0.16f;
        b->juke_cd = 1.8f;
        b->juke_ax = b->x;
        b->juke_ay = b->y;

        /* perpendicular left/right vector relative to facing */
        float px = -sp_sin(b->ang), py = sp_cos(b->ang);
        float side = 1.0f;
        if (ilen > 0.1f) {
            side = (ix * px + iy * py) >= 0.0f ? 1.0f : -1.0f;
        } else {
            /* dodge toward arena center when stick is neutral */
            float tcx = (float)ACX - b->x, tcy = (float)ACY - b->y;
            side = (tcx * px + tcy * py) >= 0.0f ? 1.0f : -1.0f;
        }
        b->vx = px * side * 255.0f;
        b->vy = py * side * 255.0f;
        sfx_juke();
        burst_clash(b->x, b->y, 7, SP_WHITE, idx == 0 ? SP_GREEN : SP_RED, 68.0f);
    }

    /* Charge & Release Sumo Ram (B) */
    if (b->juke_t <= 0.0f) {
        if ((in->held & SP_B) && b->ram_t <= 0.0f) {
            b->charging = 1;
            b->charge = sp_clampf(b->charge + dt / 0.85f, 0.0f, 1.0f);
            if (sp_rnd(4) == 0) {
                float bx = b->x - sp_cos(b->ang) * 10.0f;
                float by = b->y - sp_sin(b->ang) * 10.0f;
                px_t dc = g_mode == 1 ? SP_CYAN : g_mode == 2 ? SP_ORANGE : SP_GOLD;
                spawn_spark(bx, by, -sp_cos(b->ang) * 30.0f + sp_rnd_range(-18.0f, 18.0f),
                            -sp_sin(b->ang) * 30.0f + sp_rnd_range(-18.0f, 18.0f),
                            0.18f, dc, 1, 1);
            }
        } else if (b->charging) {
            float ch = b->charge < 0.30f ? 0.30f : b->charge;
            b->charging = 0;
            b->charge = 0.0f;
            b->ram_t = 0.21f + 0.14f * ch;
            b->ram_pow = 0.75f + 1.45f * ch;
            float boost = 165.0f + 215.0f * ch;
            b->vx = sp_cos(b->ang) * boost;
            b->vy = sp_sin(b->ang) * boost;
            sfx_ram(ch);
            spawn_wave(b->x, b->y, 18.0f + 12.0f * ch, 0.20f, idx == 0 ? SP_GREEN : RGB(255, 84, 112));
        } else if (in->pressed & SP_B) {
            /* start charging immediately on press */
            b->charging = 1;
            b->charge = 0.08f;
        }
    }

    if (b->ram_t > 0.0f) {
        b->ram_t -= dt;
        if (sp_rnd(2) == 0) {
            spawn_spark(b->x - sp_cos(b->ang) * 11.0f, b->y - sp_sin(b->ang) * 11.0f,
                        sp_rnd_range(-20.0f, 20.0f), sp_rnd_range(-20.0f, 20.0f),
                        0.15f, SP_GOLD, 1, 1);
        }
    }
    if (b->juke_t > 0.0f)
        b->juke_t -= dt;

    /* steering & acceleration */
    if (ilen > 0.1f) {
        float target = atan2f(iy, ix);
        float diff = wrap_angle(target - b->ang);
        float turn_rate = b->ram_t > 0.0f ? 3.2f : b->charging ? 9.5f : 11.5f;
        float max_d = turn_rate * dt;
        b->ang = wrap_angle(b->ang + sp_clampf(diff, -max_d, max_d));

        if (b->ram_t <= 0.0f && b->juke_t <= 0.0f) {
            float mult = b->charging ? 0.30f : 1.0f;
            b->vx += ix * accel * mult * dt;
            b->vy += iy * accel * mult * dt;
        }
    }

    /* friction */
    float damp = expf(-drag * dt);
    if (b->ram_t > 0.0f) damp = expf(-drag * 0.42f * dt);
    else if (b->juke_t > 0.0f) damp = expf(-drag * 0.55f * dt);
    b->vx *= damp;
    b->vy *= damp;

    b->x += b->vx * dt;
    b->y += b->vy * dt;

    float spd = sqrtf(b->vx * b->vx + b->vy * b->vy);
    b->leg_t += dt * (4.0f + spd * 0.14f + (b->charging ? 14.0f : 0.0f));
}

static void resolve_collision(void)
{
    if (bt[0].out || bt[1].out)
        return;

    float dx = bt[1].x - bt[0].x;
    float dy = bt[1].y - bt[0].y;
    float dist = sqrtf(dx * dx + dy * dy);
    const float min_d = BEETLE_R * 2.0f;
    if (dist >= min_d)
        return;

    float nx = dist > 0.01f ? dx / dist : 1.0f;
    float ny = dist > 0.01f ? dy / dist : 0.0f;

    /* push apart symmetrically */
    float overlap = (min_d - dist) * 0.52f;
    bt[0].x -= nx * overlap;
    bt[0].y -= ny * overlap;
    bt[1].x += nx * overlap;
    bt[1].y += ny * overlap;

    /* relative velocity along normal */
    float rvx = bt[1].vx - bt[0].vx;
    float rvy = bt[1].vy - bt[0].vy;
    float rel_n = rvx * nx + rvy * ny;

    /* horn/pincer alignment bonuses */
    float align0 = sp_cos(bt[0].ang) * nx + sp_sin(bt[0].ang) * ny;
    float align1 = sp_cos(bt[1].ang) * (-nx) + sp_sin(bt[1].ang) * (-ny);
    float pow0 = (bt[0].ram_t > 0.0f && align0 > 0.25f) ? bt[0].ram_pow * (0.6f + 0.4f * align0) : 0.0f;
    float pow1 = (bt[1].ram_t > 0.0f && align1 > 0.25f) ? bt[1].ram_pow * (0.6f + 0.4f * align1) : 0.0f;

    if (rel_n > 0.0f && pow0 <= 0.0f && pow1 <= 0.0f)
        return;

    /* arena knockback multiplier (VOLCANO hits hardest!) */
    const float kb_mul = g_mode == 0 ? 1.05f : g_mode == 1 ? 1.15f : 1.42f;

    float base_imp = (-rel_n > 20.0f ? -rel_n * 0.92f : 55.0f) * kb_mul;
    float imp_on_1 = base_imp + pow0 * 145.0f * kb_mul - pow1 * 55.0f;
    float imp_on_0 = base_imp + pow1 * 145.0f * kb_mul - pow0 * 55.0f;
    if (imp_on_1 < 42.0f) imp_on_1 = 42.0f;
    if (imp_on_0 < 42.0f) imp_on_0 = 42.0f;

    /* head-on equal clash sends both rebounding dramatically */
    if (pow0 > 0.6f && pow1 > 0.6f) {
        imp_on_0 += 65.0f * kb_mul;
        imp_on_1 += 65.0f * kb_mul;
    }

    bt[0].vx -= nx * imp_on_0;
    bt[0].vy -= ny * imp_on_0;
    bt[1].vx += nx * imp_on_1;
    bt[1].vy += ny * imp_on_1;

    /* disrupt charging if struck hard */
    if (pow0 > 0.4f && bt[1].charging) { bt[1].charging = 0; bt[1].charge *= 0.25f; }
    if (pow1 > 0.4f && bt[0].charging) { bt[0].charging = 0; bt[0].charge *= 0.25f; }

    bt[0].ram_t = 0.0f;
    bt[1].ram_t = 0.0f;
    bt[0].flash_t = 0.14f;
    bt[1].flash_t = 0.14f;

    float mx = (bt[0].x + bt[1].x) * 0.5f;
    float my = (bt[0].y + bt[1].y) * 0.5f;
    float total_p = (pow0 + pow1) + (-rel_n * 0.004f);

    int sparks = total_p > 1.3f ? 20 : 12;
    burst_clash(mx, my, sparks, SP_GOLD, SP_WHITE, 115.0f + total_p * 35.0f);
    spawn_wave(mx, my, 24.0f + total_p * 12.0f, 0.24f, SP_GOLD);
    if (total_p > 1.1f) {
        spawn_wave(mx, my, 36.0f, 0.30f, SP_WHITE);
        hitstop_t = 0.045f;
        flash_a = 0.18f;
        flash_col = SP_GOLD;
    }
    shake_t = sp_clampf(0.12f + total_p * 0.09f, 0.12f, 0.30f);
    sfx_clash(total_p);
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!F)
        return false;
    g_time += dt;
    if (shake_t > 0.0f) shake_t = shake_t > dt ? shake_t - dt : 0.0f;
    if (flash_a > 0.0f) flash_a = flash_a > dt * 1.1f ? flash_a - dt * 1.1f : 0.0f;

    /* update ambient petals / snow / volcanic embers */
    for (int i = 0; i < MAX_AMBI; i++) {
        ambi_t *a = &F->ambi[i];
        a->x += (a->vx + sp_sin(g_time * 1.8f + a->ph) * 9.0f) * dt;
        a->y += a->vy * dt;
        if (a->x < -6.0f) a->x = (float)SP_W + 5.0f;
        if (a->x > (float)SP_W + 6.0f) a->x = -5.0f;
        if (a->y > (float)SP_H + 6.0f) { a->y = -5.0f; a->x = sp_rndf() * (float)SP_W; }
        if (a->y < -6.0f) { a->y = (float)SP_H + 5.0f; a->x = sp_rndf() * (float)SP_W; }
    }

    /* update sparks, shockwaves, ice shards */
    for (int i = 0; i < MAX_SPARK; i++) {
        spark_t *s = &F->sparks[i];
        if (s->life <= 0.0f) continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= (1.0f - 3.2f * dt);
        s->vy *= (1.0f - 3.2f * dt);
        s->life -= dt;
    }
    for (int i = 0; i < MAX_WAVE; i++) {
        wave_t *w = &F->waves[i];
        if (w->life <= 0.0f) continue;
        w->life -= dt;
        float p = 1.0f - sp_clampf(w->life / w->max_life, 0.0f, 1.0f);
        w->r = 4.0f + (w->max_r - 4.0f) * p;
    }
    for (int i = 0; i < MAX_SHARD; i++) {
        shard_t *sh = &F->shards[i];
        if (sh->life <= 0.0f) continue;
        sh->x += sh->vx * dt; sh->y += sh->vy * dt;
        sh->life -= dt;
    }

    if (hitstop_t > 0.0f) {
        hitstop_t -= dt;
        return true;
    }

    if (g_state == ST_INTRO) {
        state_t_rem -= dt;
        if (state_t_rem <= 0.0f)
            g_state = ST_FIGHT;
        return true;
    }

    if (g_state == ST_MATCH_END) {
        state_t_rem -= dt;
        return state_t_rem > 0.0f;
    }

    if (g_state == ST_RINGOUT) {
        for (int i = 0; i < 2; i++) {
            static const sp_in_t z;
            step_beetle(i, &z, dt);
        }
        state_t_rem -= dt;
        if (state_t_rem <= 0.0f) {
            if (wins[0] >= WIN_RNDS || wins[1] >= WIN_RNDS) {
                match_winner = wins[0] >= WIN_RNDS ? 1 : 2;
                g_state = ST_MATCH_END;
                state_t_rem = 2.0f;
            } else {
                round_no++;
                init_round();
            }
        }
        return true;
    }

    /* ---- ST_FIGHT ---- */
    round_t += dt;

    /* GLACIER slowly cracks & shrinks after 5s! */
    if (g_mode == 1 && round_t > 5.0f && arena_r > MIN_R) {
        arena_r -= 1.05f * dt;
        if (arena_r < MIN_R) arena_r = MIN_R;
        crack_t += dt;
        if (crack_t > 0.45f) {
            crack_t = 0.0f;
            float a = sp_rndf() * SP_TAU;
            for (int i = 0; i < MAX_SHARD; i++) {
                if (F->shards[i].life <= 0.0f) {
                    F->shards[i].x = (float)ACX + sp_cos(a) * (arena_r + 2.0f);
                    F->shards[i].y = (float)ACY + sp_sin(a) * (arena_r + 2.0f);
                    F->shards[i].vx = sp_cos(a) * sp_rnd_range(12.0f, 26.0f);
                    F->shards[i].vy = sp_sin(a) * sp_rnd_range(12.0f, 26.0f);
                    F->shards[i].life = 1.4f;
                    F->shards[i].sz = (uint8_t)(2 + sp_rnd(3));
                    break;
                }
            }
        }
    }

    sp_in_t ai_in;
    const sp_in_t *in2 = p2;
    if (mp_role < 0) {
        ai_drive(&ai_in, dt);
        in2 = &ai_in;
    }

    step_beetle(0, p1, dt);
    step_beetle(1, in2, dt);
    resolve_collision();

    /* check ring-out (crossing outside circular edge) */
    bool newly_out[2] = { false, false };
    for (int i = 0; i < 2; i++) {
        float dx = bt[i].x - (float)ACX;
        float dy = bt[i].y - (float)ACY;
        float d = sqrtf(dx * dx + dy * dy);
        if (d > arena_r + 4.0f) {
            bt[i].out = 1;
            bt[i].fall_t = 0.01f;
            bt[i].fall_spin = (i == 0 ? 11.0f : -11.0f);
            newly_out[i] = true;
            px_t pc1 = g_mode == 1 ? SP_CYAN : g_mode == 2 ? SP_ORANGE : SP_GOLD;
            px_t pc2 = g_mode == 1 ? SP_WHITE : g_mode == 2 ? SP_GOLD : RGB(255, 190, 210);
            burst_clash(bt[i].x, bt[i].y, 18, pc1, pc2, 95.0f);
            spawn_wave(bt[i].x, bt[i].y, 30.0f, 0.42f, pc1);
        }
    }

    if (newly_out[0] || newly_out[1]) {
        shake_t = 0.28f;
        sfx_ringout(g_mode);
        if (newly_out[0] && newly_out[1]) {
            round_winner = 0;
        } else if (newly_out[1]) {
            round_winner = 1;
            wins[0]++;
            sp_sfx_win();
        } else {
            round_winner = 2;
            wins[1]++;
            sp_sfx_win();
        }
        g_state = ST_RINGOUT;
        state_t_rem = 1.45f;
    }

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    static const sp_in_t zero;
    return update_mp(in, &zero, dt);
}

/* ---- beetle renderer (Emerald Rhinoceros P1 & Ruby Stag P2) ----------------- */
static void draw_beetle(float bx, float by, float ang, int pid, float leg_t,
                        float charge, bool ramming, bool flashing, float scale)
{
    if (scale <= 0.12f)
        return;

    float ca = sp_cos(ang), sa = sp_sin(ang);
    float rx = -sa, ry = ca;            /* right perpendicular */

    int cx = (int)lroundf(bx), cy = (int)lroundf(by);

    /* ground shadow */
    if (scale > 0.85f)
        sp_shadow_ellipse(cx + 2, cy + 4, (int)(12.0f * scale), (int)(10.0f * scale), 125);

    /* charging aura ring */
    if (charge > 0.02f && scale > 0.85f) {
        int ar = (int)(15.0f + charge * 8.0f);
        px_t ac = pid == 0 ? RGB(58, 255, 148) : RGB(255, 76, 114);
        sp_circle_add(cx, cy, ar, sp_scale(ac, 140 + (int)(charge * 110.0f)));
        if (charge > 0.72f)
            sp_circle_add(cx, cy, ar - 2, sp_scale(SP_GOLD, 160));
    }

    /* colors */
    px_t dark, body, hi, trim, leg_c;
    if (pid == 0) {
        /* Emerald Japanese Rhinoceros Beetle */
        dark  = RGB( 10,  72,  40);
        body  = RGB( 24, 166,  86);
        hi    = RGB(112, 252, 168);
        trim  = RGB(246, 198,  68);
        leg_c = RGB( 14,  58,  34);
    } else {
        /* Ruby Japanese Stag Beetle */
        dark  = RGB(104,  14,  34);
        body  = RGB(214,  32,  66);
        hi    = RGB(255, 134, 158);
        trim  = RGB(248, 232, 194);
        leg_c = RGB( 82,  16,  28);
    }
    if (flashing) {
        body = SP_WHITE;
        hi = SP_WHITE;
    }

    /* 6 animated jointed chitin legs (3 per side) */
    for (int side = -1; side <= 1; side += 2) {
        for (int k = 0; k < 3; k++) {
            float fwd = (float)(k - 1) * 5.2f * scale;
            float swing = sp_sin(leg_t + (float)(k * 2 + (side > 0 ? 1 : 0)) * 1.4f) * 3.0f * scale;
            float sx0 = bx + ca * fwd + rx * ((float)side * 7.5f * scale);
            float sy0 = by + sa * fwd + ry * ((float)side * 7.5f * scale);
            float kx  = bx + ca * (fwd + swing * 0.6f) + rx * ((float)side * 12.0f * scale);
            float ky  = by + sa * (fwd + swing * 0.6f) + ry * ((float)side * 12.0f * scale);
            float fx  = bx + ca * (fwd + swing * 1.3f) + rx * ((float)side * 15.0f * scale);
            float fy  = by + sa * (fwd + swing * 1.3f) + ry * ((float)side * 15.0f * scale);
            sp_line((int)sx0, (int)sy0, (int)kx, (int)ky, leg_c);
            sp_line((int)kx, (int)ky, (int)fx, (int)fy, dark);
        }
    }

    /* rear elytra (abdomen) + pronotum (thorax) */
    float ax = bx - ca * (3.5f * scale), ay = by - sa * (3.5f * scale);
    float tx = bx + ca * (4.5f * scale), ty = by + sa * (4.5f * scale);
    int r_ab = (int)(9.5f * scale);
    int r_th = (int)(7.0f * scale);
    if (r_ab < 2) r_ab = 2;
    if (r_th < 2) r_th = 2;

    sp_disc((int)ax, (int)ay, r_ab, dark);
    sp_disc((int)ax, (int)ay, r_ab - 1, body);
    /* glossy specular streak & center wing seam */
    sp_disc((int)(ax - rx * 2.5f * scale - ca * 1.5f * scale),
            (int)(ay - ry * 2.5f * scale - sa * 1.5f * scale),
            r_ab / 2, hi);
    sp_line((int)(ax - ca * (float)(r_ab - 1)), (int)(ay - sa * (float)(r_ab - 1)),
            (int)(ax + ca * (float)(r_ab - 2)), (int)(ay + sa * (float)(r_ab - 2)), dark);

    /* armored thorax with gold/ivory trim */
    sp_disc((int)tx, (int)ty, r_th, dark);
    sp_disc((int)tx, (int)ty, r_th - 1, body);
    sp_circle((int)tx, (int)ty, r_th - 1, trim);
    sp_disc((int)(tx - rx * 1.8f * scale), (int)(ty - ry * 1.8f * scale), r_th / 2, hi);

    /* signature headgear: Rhinoceros Horn (P1) vs Twin Stag Pincers (P2) */
    float hx = bx + ca * (10.0f * scale);
    float hy = by + sa * (10.0f * scale);
    px_t horn_c = ramming ? SP_WHITE : trim;

    if (pid == 0) {
        /* curved upward Y-tipped Rhinoceros horn */
        float lunge = ramming ? 3.5f : 0.0f;
        float tipx = bx + ca * ((19.5f + lunge) * scale);
        float tipy = by + sa * ((19.5f + lunge) * scale);
        sp_line((int)hx, (int)hy, (int)tipx, (int)tipy, dark);
        sp_line((int)(hx + rx), (int)(hy + ry), (int)tipx, (int)tipy, horn_c);
        sp_line((int)(hx - rx), (int)(hy - ry), (int)tipx, (int)tipy, horn_c);
        /* forked Y-tip */
        sp_line((int)tipx, (int)tipy, (int)(tipx + ca * 3.0f * scale + rx * 3.2f * scale),
                (int)(tipy + sa * 3.0f * scale + ry * 3.2f * scale), horn_c);
        sp_line((int)tipx, (int)tipy, (int)(tipx + ca * 3.0f * scale - rx * 3.2f * scale),
                (int)(tipy + sa * 3.0f * scale - ry * 3.2f * scale), horn_c);
        sp_px((int)tipx, (int)tipy, SP_WHITE);
    } else {
        /* twin curved serrated Stag Beetle mandibles / pincers */
        float spread = ramming ? 2.4f : (4.8f + charge * 2.4f);
        for (int s = -1; s <= 1; s += 2) {
            float b0x = hx + rx * ((float)s * 3.5f * scale);
            float b0y = hy + ry * ((float)s * 3.5f * scale);
            float midx = bx + ca * (15.5f * scale) + rx * ((float)s * (spread + 1.8f) * scale);
            float midy = by + sa * (15.5f * scale) + ry * ((float)s * (spread + 1.8f) * scale);
            float tpx = bx + ca * (20.5f * scale) + rx * ((float)s * (spread - 1.6f) * scale);
            float tpy = by + sa * (20.5f * scale) + ry * ((float)s * (spread - 1.6f) * scale);
            sp_line((int)b0x, (int)b0y, (int)midx, (int)midy, dark);
            sp_line((int)b0x, (int)b0y, (int)midx, (int)midy, horn_c);
            sp_line((int)midx, (int)midy, (int)tpx, (int)tpy, horn_c);
            /* inner mandible tooth */
            sp_line((int)midx, (int)midy, (int)(midx - rx * ((float)s * 2.4f * scale)),
                    (int)(midy - ry * ((float)s * 2.4f * scale)), SP_WHITE);
        }
    }

    /* gleaming beetle eyes */
    int e1x = (int)(hx + rx * 3.5f * scale), e1y = (int)(hy + ry * 3.5f * scale);
    int e2x = (int)(hx - rx * 3.5f * scale), e2y = (int)(hy - ry * 3.5f * scale);
    sp_px(e1x, e1y, SP_WHITE);
    sp_px(e2x, e2y, SP_WHITE);
}

/* ---- sculpted stone Toro temple lantern (DOHYO mode) ----------------------- */
static void draw_toro_lantern(int lx, int ly, float fl)
{
    /* warm golden glow pool cast onto the cedar deck */
    sp_disc_add(lx, ly, 25, sp_scale(RGB(255, 152, 36), (int)(44.0f * fl)));
    sp_disc_add(lx, ly, 14, sp_scale(RGB(255, 198, 72), (int)(58.0f * fl)));

    /* ground cast shadow */
    sp_shadow_ellipse(lx + 1, ly + 10, 8, 3, 128);

    const px_t st_dk = RGB(56, 54, 52);
    const px_t st_md = RGB(96, 92, 86);
    const px_t st_hi = RGB(144, 138, 128);

    /* carved stone pedestal (kiso), post (sao), and lotus platform (chudai) */
    sp_fill(lx - 6, ly + 8, 13, 3, st_dk);
    sp_fill(lx - 5, ly + 8, 11, 1, st_md);
    sp_fill(lx - 3, ly + 5, 7, 3, st_md);
    sp_fill(lx - 3, ly + 5, 2, 3, st_hi);
    sp_fill(lx - 6, ly + 3, 13, 2, st_md);
    sp_fill(lx - 6, ly + 3, 13, 1, st_hi);

    /* firebox (hibukuro): carved stone outer posts + warm glowing shoji paper */
    sp_fill(lx - 5, ly - 4, 11, 7, st_dk);
    sp_fill(lx - 5, ly - 4, 2, 7, st_md);
    sp_fill(lx + 4, ly - 4, 2, 7, st_md);
    sp_px(lx - 5, ly - 3, st_hi);
    sp_fill(lx - 3, ly - 3, 7, 5, RGB(255, 192, 68));
    sp_fill(lx - 2, ly - 2, 5, 3, RGB(255, 232, 136));
    sp_fill(lx - 1, ly - 1, 3, 2, SP_WHITE);
    /* delicate shoji paper window lattice crossbars */
    sp_fill(lx, ly - 3, 1, 5, RGB(154, 98, 34));
    sp_fill(lx - 3, ly - 1, 7, 1, RGB(154, 98, 34));
    sp_px(lx, ly - 1, RGB(255, 224, 124));

    /* curved pagoda stone roof (kasa) with upturned eaves + lotus finial (hoju) */
    sp_fill(lx - 8, ly - 6, 17, 2, st_dk);
    sp_fill(lx - 8, ly - 6, 17, 1, st_md);
    sp_px(lx - 9, ly - 7, st_md);
    sp_px(lx + 9, ly - 7, st_md);
    sp_px(lx - 8, ly - 7, st_hi);
    sp_fill(lx - 6, ly - 8, 13, 2, st_md);
    sp_fill(lx - 5, ly - 8, 6, 1, st_hi);
    sp_fill(lx - 4, ly - 10, 9, 2, st_md);
    sp_fill(lx - 3, ly - 10, 4, 1, st_hi);
    sp_fill(lx - 1, ly - 12, 3, 2, st_hi);
    sp_px(lx, ly - 13, RGB(196, 190, 178));
}

/* ---- arena backgrounds & rings ---------------------------------------------- */
static void draw_arena(int mode, int acx, int acy, float ar, float t)
{
    int r = (int)lroundf(ar);

    if (mode == 0) {
        /* 0: DOHYO -- Japanese temple cedar deck planks & warm raked sand ring */
        sp_vgrad(0, 0, SP_W, SP_H, RGB(58, 34, 20), RGB(34, 19, 11));

        /* horizontal cedar deck planks with woodgrain, seams & corner pegs */
        for (int row = 0; row * 16 < SP_H; row++) {
            int py = row * 16;
            uint32_t h = sp_hash((uint32_t)(row * 37 + 11));
            int shade = (int)(h & 7u) - 3;
            px_t plank = RGB(52 + shade * 2, 31 + shade, 18 + shade);
            px_t grain = RGB(42 + shade * 2, 24 + shade, 14 + shade);
            px_t hi    = RGB(74 + shade * 2, 46 + shade, 28 + shade);
            sp_fill(0, py, SP_W, 15, plank);
            /* warm top edge highlight & dark recessed plank seam */
            sp_fill(0, py, SP_W, 1, hi);
            sp_fill(0, py + 15, SP_W, 1, RGB(18, 10, 6));
            /* subtle horizontal cedar woodgrain streaks */
            sp_fill(0, py + 4 + (int)((h >> 4) & 3u), SP_W, 1, grain);
            sp_fill(0, py + 10 + (int)((h >> 7) & 3u), SP_W, 1, grain);
            /* staggered vertical plank butt-joint + paired wooden corner pegs */
            int jx = 26 + ((row * 73 + 41) % 184);
            sp_fill(jx, py + 1, 1, 14, RGB(20, 11, 7));
            sp_fill(jx + 1, py + 1, 1, 14, hi);
            /* wooden joinery pegs flanking the butt-joint */
            sp_fill(jx - 4, py + 3, 2, 2, RGB(24, 14, 9));
            sp_fill(jx - 4, py + 11, 2, 2, RGB(24, 14, 9));
            sp_fill(jx + 3, py + 3, 2, 2, RGB(24, 14, 9));
            sp_fill(jx + 3, py + 11, 2, 2, RGB(24, 14, 9));
        }

        /* 4 sculpted stone Toro temple lanterns in the safe corners outside ring */
        static const int16_t lant[4][2] = { { 34, 68 }, { 206, 68 }, { 34, 230 }, { 206, 230 } };
        for (int i = 0; i < 4; i++) {
            float fl = 0.80f + 0.20f * sp_sin(t * 7.5f + (float)i * 1.7f);
            draw_toro_lantern(lant[i][0], lant[i][1], fl);
        }

        /* raised earthen clay plinth shadow & beveled platform edge */
        sp_disc(acx, acy + 6, r + 9, RGB(14, 8, 5));
        sp_disc(acx, acy + 3, r + 6, RGB(94, 68, 42));
        sp_circle(acx, acy + 2, r + 5, RGB(128, 96, 62));

        /* warm raked sand interior */
        sp_disc(acx, acy, r, RGB(214, 182, 122));
        sp_disc(acx, acy, r - 4, RGB(234, 206, 148));
        sp_disc(acx - 10, acy - 10, r / 2, RGB(242, 218, 166));

        /* subtle concentric Zen raked-sand grooves (shadow + sunlit ridge pairs) */
        for (int gr = r - 12; gr >= 16; gr -= 12) {
            sp_circle(acx, acy, gr, RGB(210, 178, 118));
            sp_circle(acx, acy, gr - 1, RGB(242, 218, 164));
        }

        /* dark inner edge shadow cast inside the braided Tawara rope */
        sp_circle(acx, acy, r - 2, RGB(124, 90, 48));
        sp_circle(acx, acy, r - 3, RGB(162, 126, 74));

        /* traditional sumo starting lines (shikiri-sen) */
        sp_fill(acx - 20, acy - 16, 3, 32, RGB(248, 242, 226));
        sp_fill(acx + 17, acy - 16, 3, 32, RGB(248, 242, 226));
        sp_frame(acx - 20, acy - 16, 3, 32, RGB(178, 142, 92));
        sp_frame(acx + 17, acy - 16, 3, 32, RGB(178, 142, 92));

        /* braided golden-straw Tawara rope border with deep outer shadow */
        sp_circle(acx, acy, r + 4, RGB(64, 42, 18));
        for (int k = 0; k < 36; k++) {
            float a = (float)k * (SP_TAU / 36.0f);
            int rx = acx + (int)lroundf(sp_cos(a) * (float)(r + 1));
            int ry = acy + (int)lroundf(sp_sin(a) * (float)(r + 1));
            px_t rc = (k & 1) ? RGB(236, 188, 74) : RGB(180, 130, 44);
            sp_disc(rx, ry + 1, 4, RGB(88, 56, 18));
            sp_disc(rx, ry, 3, rc);
            if ((k & 1) == 0) sp_px(rx - 1, ry - 1, RGB(255, 238, 168));
        }
    } else if (mode == 1) {
        /* 1: GLACIER -- layered rolling arctic ocean waves & faceted turquoise ice floe */
        sp_vgrad(0, 0, SP_W, SP_H, RGB(8, 34, 72), RGB(4, 14, 36));

        /* layered rolling curved ocean waves & white foam crests */
        for (int row = 0; row < 15; row++) {
            int wy = 42 + row * 16;
            int drift = (int)(t * (row & 1 ? 18.0f : -14.0f) + (float)row * 17.0f) % 42;
            for (int x = -42 + drift; x < SP_W + 20; x += 42) {
                /* dark curved wave trough */
                sp_fill(x + 2, wy + 3, 24, 2, RGB(4, 15, 38));
                /* layered rolling swell arch (stepped curve) */
                sp_fill(x + 2, wy + 1, 24, 2, RGB(14, 54, 98));
                sp_fill(x + 5, wy,     18, 2, RGB(24, 82, 136));
                sp_fill(x + 9, wy - 1, 10, 1, RGB(42, 118, 174));
                /* crisp arched white-cyan foam crest */
                sp_fill(x + 7, wy - 1, 14, 1, RGB(154, 228, 250));
                sp_fill(x + 10, wy - 2, 8, 1, SP_WHITE);
                sp_px(x + 6, wy, RGB(180, 236, 255));
                sp_px(x + 21, wy, RGB(180, 236, 255));
            }
        }

        /* underwater ice shelf & animated arctic surf halo */
        int surf_r = r + 9 + (int)(sp_sin(t * 3.0f) * 2.0f);
        sp_disc(acx, acy + 5, r + 6, RGB(12, 68, 110));
        sp_circle_add(acx, acy, surf_r, RGB(24, 86, 128));
        sp_circle_add(acx, acy, surf_r - 3, RGB(42, 124, 168));

        /* gleaming raised vertical ice-cliff edge below floe */
        sp_disc(acx, acy + 4, r + 1, RGB(38, 134, 178));
        sp_disc(acx, acy + 2, r + 1, RGB(78, 184, 222));

        /* crystalline turquoise ice floe body with faceted polygonal crystal sheen */
        sp_disc(acx, acy, r, RGB(122, 214, 242));
        sp_disc(acx, acy, r - 4, RGB(164, 232, 250));
        /* crisp faceted crystalline planes catching arctic light */
        int fr = r - 7;
        sp_tri(acx - fr * 7 / 10, acy - fr / 5,
               acx + fr / 5,      acy - fr * 7 / 10,
               acx + fr * 2 / 3,  acy - fr / 4, RGB(196, 244, 255));
        sp_tri(acx - fr * 7 / 10, acy - fr / 5,
               acx + fr * 2 / 3,  acy - fr / 4,
               acx - fr / 4,      acy + fr * 2 / 3, RGB(186, 240, 254));
        sp_tri(acx - fr * 3 / 5,  acy - fr * 2 / 5,
               acx + fr / 10,     acy - fr * 3 / 5,
               acx - fr / 5,      acy + fr / 6, RGB(220, 252, 255));
        sp_tri(acx + fr / 6,      acy + fr / 10,
               acx + fr * 3 / 5,  acy - fr / 6,
               acx + fr * 2 / 5,  acy + fr * 3 / 5, RGB(144, 222, 246));

        /* crisp branching frost cracks across the ice floe */
        for (int k = 0; k < 6; k++) {
            float a = (float)k * (SP_TAU / 6.0f) + 0.35f;
            float r0 = (float)(r - 3);
            float r1 = (float)r * 0.64f;
            float r2 = (float)r * 0.38f;
            int x0 = acx + (int)(sp_cos(a) * r0);
            int y0 = acy + (int)(sp_sin(a) * r0);
            int xm = acx + (int)(sp_cos(a + 0.10f) * r1);
            int ym = acy + (int)(sp_sin(a + 0.10f) * r1);
            int x2 = acx + (int)(sp_cos(a - 0.06f) * r2);
            int y2 = acy + (int)(sp_sin(a - 0.06f) * r2);
            /* secondary forked frost branch */
            int xb = acx + (int)(sp_cos(a + 0.28f) * (r1 - 12.0f));
            int yb = acy + (int)(sp_sin(a + 0.28f) * (r1 - 12.0f));
            sp_line(x0, y0, xm, ym, RGB(68, 162, 206));
            sp_line(x0 + 1, y0, xm + 1, ym, SP_WHITE);
            sp_line(xm, ym, x2, y2, RGB(88, 182, 222));
            sp_line(xm + 1, ym, x2 + 1, y2, RGB(236, 252, 255));
            sp_line(xm, ym, xb, yb, RGB(78, 174, 214));
            sp_line(xm + 1, ym, xb + 1, yb, SP_WHITE);
        }

        /* gleaming raised icy rim (flashes bright white when shrinking) */
        px_t rim = (round_t > 5.0f && sp_sin(t * 14.0f) > 0.2f) ? SP_WHITE : RGB(84, 218, 252);
        sp_circle(acx, acy, r, rim);
        sp_circle(acx, acy, r - 1, SP_WHITE);
        sp_circle(acx, acy, r - 2, RGB(188, 244, 255));
        sp_circle(acx, acy, r - 3, RGB(94, 194, 228));
    } else {
        /* 2: VOLCANO -- flowing molten lava rivers, basalt crust islands & fissured ring */
        sp_vgrad(0, 0, SP_W, SP_H, RGB(126, 24, 6), RGB(66, 12, 6));

        /* glowing flowing lava rivers winding across the magma pool */
        for (int rv = 0; rv < 4; rv++) {
            float base_y = 54.0f + (float)rv * 62.0f;
            float ph = t * (rv & 1 ? 1.4f : -1.2f) + (float)rv * 1.3f;
            int px0 = 0, py0 = (int)(base_y + sp_sin(ph) * 14.0f);
            for (int x = 20; x <= SP_W; x += 20) {
                float s = sp_sin((float)x * 0.036f + ph) * 14.0f + sp_cos((float)x * 0.018f - ph * 0.7f) * 6.0f;
                int py1 = (int)(base_y + s);
                /* molten orange river + bright yellow-orange molten core */
                sp_line(px0, py0 - 1, x, py1 - 1, RGB(236, 92, 14));
                sp_line(px0, py0 + 1, x, py1 + 1, RGB(236, 92, 14));
                sp_line(px0, py0, x, py1, RGB(255, 206, 64));
                px0 = x; py0 = py1;
            }
        }

        /* dark cooled basalt crust islands around the outer magma pool */
        static const int16_t isl[6][3] = {
            { 28,  72, 14 }, { 212,  76, 15 }, { 22, 158, 12 },
            { 218, 162, 13 }, { 34, 234, 15 }, { 206, 232, 14 }
        };
        for (int i = 0; i < 6; i++) {
            int ix = isl[i][0], iy = isl[i][1], ir = isl[i][2];
            sp_disc(ix, iy, ir + 2, RGB(214, 68, 14));
            sp_disc(ix, iy, ir, RGB(34, 24, 24));
            sp_disc(ix + 5, iy - 3, ir - 5, RGB(26, 18, 18));
            sp_disc(ix - 3, iy + 2, ir - 6, RGB(46, 34, 34));
            sp_px(ix - 2, iy - 2, RGB(72, 54, 52));
        }

        /* bubbling molten vents orbiting the slab */
        for (int i = 0; i < 8; i++) {
            float a = t * 0.45f + (float)i * (SP_TAU / 8.0f);
            int mx = acx + (int)(sp_cos(a) * (ar + 15.0f + sp_sin(t * 2.0f + (float)i) * 5.0f));
            int my = acy + (int)(sp_sin(a) * (ar + 15.0f + sp_cos(t * 1.7f + (float)i) * 5.0f));
            sp_disc_add(mx, my, 10, RGB(150, 44, 8));
            sp_disc(mx, my, 3 + (int)(fabsf(sp_sin(t * 3.0f + (float)i)) * 2.5f), RGB(255, 146, 28));
            sp_px(mx, my, SP_WHITE);
        }

        /* scorching multi-tier rim glow under dark basalt arena */
        sp_disc_add(acx, acy, r + 13, RGB(130, 32, 6));
        sp_disc_add(acx, acy, r + 7, RGB(214, 72, 14));
        sp_disc(acx, acy + 4, r + 4, RGB(20, 10, 10));

        /* dark basalt arena slab */
        sp_disc(acx, acy, r, RGB(54, 42, 42));
        sp_disc(acx, acy, r - 4, RGB(38, 30, 32));
        sp_disc(acx - 10, acy - 10, r / 2, RGB(46, 36, 38));

        /* glowing cracked magma fissures branching across the dark basalt ring */
        float glow_p = 0.78f + 0.22f * sp_sin(t * 5.2f);
        px_t f_halo = sp_scale(RGB(255, 84, 16), (int)(170.0f * glow_p));
        px_t f_core = sp_scale(RGB(255, 206, 68), (int)(255.0f * glow_p));
        for (int k = 0; k < 8; k++) {
            float a = (float)k * (SP_TAU / 8.0f) + 0.18f;
            float r1 = (float)(r - 2);
            float rm = (float)r * 0.66f;
            float r2 = (float)r * ((k & 1) ? 0.34f : 0.46f);
            int x1 = acx + (int)(sp_cos(a) * r1);
            int y1 = acy + (int)(sp_sin(a) * r1);
            int xm = acx + (int)(sp_cos(a + 0.11f) * rm);
            int ym = acy + (int)(sp_sin(a + 0.11f) * rm);
            int x2 = acx + (int)(sp_cos(a - 0.07f) * r2);
            int y2 = acy + (int)(sp_sin(a - 0.07f) * r2);
            int xb = acx + (int)(sp_cos(a + 0.26f) * (rm - 12.0f));
            int yb = acy + (int)(sp_sin(a + 0.26f) * (rm - 12.0f));
            /* outer heat glow + hot yellow-orange magma core */
            sp_line_add(x1, y1 + 1, xm, ym + 1, f_halo);
            sp_line(x1, y1, xm, ym, f_core);
            sp_line_add(xm, ym + 1, x2, y2 + 1, f_halo);
            sp_line(xm, ym, x2, y2, RGB(255, 134, 28));
            sp_line(xm, ym, xb, yb, RGB(242, 102, 20));
            sp_px(xm, ym, SP_WHITE);
        }

        /* inner scorched sumo circle & scorching rim glow */
        sp_circle(acx, acy, r - 18, RGB(96, 48, 32));
        sp_circle_add(acx, acy, r + 1, RGB(255, 112, 24));
        sp_circle(acx, acy, r, RGB(255, 174, 48));
        sp_circle(acx, acy, r - 1, RGB(255, 96, 22));
        sp_circle(acx, acy, r - 3, RGB(108, 46, 26));
    }
}

static void draw(void)
{
    if (!F) {
        sp_clear(SP_BLACK);
        sp_text_c(SP_F_M, SP_W / 2, SP_H / 2, "OUT OF MEMORY", SP_RED);
        return;
    }

    int sx = 0, sy = 0;
    if (shake_t > 0.0f) {
        int mag = (int)(shake_t * 15.0f) + 1;
        sx = sp_rnd(mag * 2 + 1) - mag;
        sy = sp_rnd(mag * 2 + 1) - mag;
    }

    draw_arena(g_mode, ACX + sx, ACY + sy, arena_r, g_time);

    /* drifting ice shards (GLACIER) */
    for (int i = 0; i < MAX_SHARD; i++) {
        const shard_t *sh = &F->shards[i];
        if (sh->life <= 0.0f) continue;
        int a = (int)(255.0f * sp_clampf(sh->life / 1.4f, 0.0f, 1.0f));
        sp_fill((int)sh->x + sx, (int)sh->y + sy, sh->sz, sh->sz, sp_scale(RGB(186, 242, 255), a));
    }

    /* sidestep afterimages */
    for (int i = 0; i < 2; i++) {
        if (bt[i].juke_t > 0.0f && !bt[i].out) {
            px_t ac = i == 0 ? RGB(36, 148, 86) : RGB(158, 32, 60);
            sp_disc_add((int)bt[i].juke_ax + sx, (int)bt[i].juke_ay + sy, 10, ac);
        }
    }

    /* draw beetles (fallen beetle underneath if tumbling) */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 2; i++) {
            bool is_out = bt[i].out != 0;
            if ((pass == 0 && !is_out) || (pass == 1 && is_out))
                continue;
            float sc = is_out ? sp_clampf(1.0f - bt[i].fall_t * 0.92f, 0.0f, 1.0f) : 1.0f;
            float jx = bt[i].charging ? sp_sin(g_time * 48.0f) * (1.2f * bt[i].charge) : 0.0f;
            float jy = bt[i].charging ? sp_cos(g_time * 44.0f) * (1.2f * bt[i].charge) : 0.0f;
            draw_beetle(bt[i].x + (float)sx + jx, bt[i].y + (float)sy + jy,
                        bt[i].ang, i, bt[i].leg_t, bt[i].charge,
                        bt[i].ram_t > 0.0f, bt[i].flash_t > 0.0f, sc);
        }
    }

    /* shockwave rings */
    for (int i = 0; i < MAX_WAVE; i++) {
        const wave_t *w = &F->waves[i];
        if (w->life <= 0.0f) continue;
        int a = (int)(255.0f * (w->life / w->max_life));
        sp_circle_add((int)w->x + sx, (int)w->y + sy, (int)w->r, sp_scale(w->col, a));
        if (w->r > 4.0f)
            sp_circle_add((int)w->x + sx, (int)w->y + sy, (int)w->r - 1, sp_scale(w->col, a / 2));
    }

    /* clash sparks */
    for (int i = 0; i < MAX_SPARK; i++) {
        const spark_t *s = &F->sparks[i];
        if (s->life <= 0.0f) continue;
        int a = (int)(255.0f * (s->life / s->max_life));
        px_t c = sp_scale(s->col, a);
        if (s->add) sp_fill_add((int)s->x + sx, (int)s->y + sy, s->sz, s->sz, c);
        else sp_fill((int)s->x + sx, (int)s->y + sy, s->sz, s->sz, c);
    }

    /* drifting sakura petals / snowflakes / volcanic embers */
    for (int i = 0; i < MAX_AMBI; i++) {
        const ambi_t *a = &F->ambi[i];
        int ax = (int)a->x, ay = (int)a->y;
        if (g_mode == 0) {
            /* soft pink sakura petal */
            sp_fill(ax, ay, 3, 2, RGB(255, 174, 206));
            sp_px(ax + 1, ay, RGB(255, 224, 238));
        } else if (g_mode == 1) {
            sp_px_add(ax, ay, RGB(180, 236, 255));
        } else {
            sp_disc_add(ax, ay, 2, RGB(255, 118, 24));
            sp_px(ax, ay, SP_GOLD);
        }
    }

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 210.0f)));

    /* HUD */
    char v1[8], v2[8], vr[8];
    strcpy(v1, sp_fmt("%d", wins[0]));
    strcpy(v2, sp_fmt("%d", wins[1]));
    strcpy(vr, sp_fmt("%d", round_no));
    sp_hud_row(mp_role == 0 ? "P1*" : "P1", v1,
               mp_role == 1 ? "P2*" : (mp_role < 0 ? "CPU" : "P2"), v2,
               "RND", vr);

    /* emerald & ruby beetle pips inside P1 & P2 HUD boxes */
    sp_disc(70, 30, 4, RGB(24, 166, 86));
    sp_px(70, 28, SP_GOLD);
    sp_disc(140, 30, 4, RGB(214, 32, 66));
    sp_px(139, 28, SP_WHITE);
    sp_px(141, 28, SP_WHITE);

    /* bottom charge & sidestep bars (safely clear of 42px corners: x = 42..198, y = 252..266) */
    {
        int by = 254;
        /* P1 (left) */
        sp_text(SP_F_S, 42, by - 9, "RAM", RGB(112, 252, 168));
        sp_bar(42, by, 64, 5, bt[0].charge, RGB(54, 240, 134));
        float j1 = 1.0f - sp_clampf(bt[0].juke_cd / 1.8f, 0.0f, 1.0f);
        sp_bar(42, by + 7, 64, 3, j1, j1 >= 0.99f ? SP_GOLD : SP_MUTED);

        /* P2 (right) */
        sp_text_r(SP_F_S, 198, by - 9, "RAM", RGB(255, 134, 158));
        sp_bar(134, by, 64, 5, bt[1].charge, RGB(246, 62, 96));
        float j2 = 1.0f - sp_clampf(bt[1].juke_cd / 1.8f, 0.0f, 1.0f);
        sp_bar(134, by + 7, 64, 3, j2, j2 >= 0.99f ? SP_GOLD : SP_MUTED);
    }

    /* banners */
    if (g_state == ST_INTRO) {
        sp_banner(SP_W / 2, 130, sp_fmt("BOUT %d - HAKKEYOI!", round_no), sp_th.bright);
        if (mp_role >= 0)
            sp_banner(SP_W / 2, 154, mp_role == 0 ? "YOU ARE P1 (EMERALD)" : "YOU ARE P2 (RUBY)",
                      mp_role == 0 ? SP_GREEN : RGB(255, 96, 126));
        else
            sp_banner(SP_W / 2, 154, "HOLD B: RAM  A: EVADE", SP_GOLD);
    } else if (g_state == ST_RINGOUT) {
        const char *msg = round_winner == 0 ? "DOUBLE RING-OUT!" :
                          round_winner == 1 ? (mp_role == 0 ? "RING-OUT! YOU SCORE!" : "P1 RING-OUT!") :
                                              (mp_role == 1 ? "RING-OUT! YOU SCORE!" : (mp_role < 0 ? "CPU RING-OUT!" : "P2 RING-OUT!"));
        px_t col = round_winner == 0 ? SP_GOLD : round_winner == 1 ? SP_GREEN : RGB(255, 96, 126);
        sp_banner(SP_W / 2, 142, msg, col);
    } else if (g_state == ST_MATCH_END) {
        bool i_won = (match_winner == 1 && mp_role <= 0) || (match_winner == 2 && mp_role == 1);
        const char *msg = i_won ? "YOU WIN!" : (match_winner == 1 ? "P1 WINS!" : (mp_role < 0 ? "CPU WINS!" : "P2 WINS!"));
        sp_banner(SP_W / 2, 132, msg, i_won ? SP_GREEN : SP_RED);
        sp_banner(SP_W / 2, 156, sp_fmt("%d - %d", wins[0], wins[1]), SP_TEXT);
    }
}

static int32_t score(void)
{
    return mp_role == 1 ? wins[1] : wins[0];
}

static const char *verdict(void)
{
    if (match_winner == 0) return "DRAW BOUT";
    if (mp_role < 0) return match_winner == 1 ? "YOKOZUNA!" : "RINGED OUT";
    bool i_won = (match_winner == 1 && mp_role == 0) || (match_winner == 2 && mp_role == 1);
    return i_won ? "YOU WIN!" : (match_winner == 1 ? "P1 WINS!" : "P2 WINS!");
}

/* ---- launcher icon: strictly clipped to [cx-99..cx+99, cy-49..cy+49] -------- */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;

    const int x0 = cx - 98, y0 = cy - 48, w = 196, h = 96;
    if (m == 0) {
        /* Warm temple cedar deck planks with seams & butt-joints */
        for (int row = 0; row * 12 < h; row++) {
            int py = y0 + row * 12;
            int ph = (py + 12 <= y0 + h) ? 12 : (y0 + h - py);
            int sh = (row & 1) ? 3 : -2;
            sp_fill(x0, py, w, ph, RGB(52 + sh * 2, 31 + sh, 18 + sh));
            sp_fill(x0, py, w, 1, RGB(74 + sh * 2, 46 + sh, 28 + sh));
            if (ph >= 12) sp_fill(x0, py + 11, w, 1, RGB(18, 10, 6));
            int jx = x0 + 22 + ((row * 67 + 19) % (w - 44));
            sp_fill(jx, py + 1, 1, ph - 2, RGB(20, 11, 7));
        }
        /* Sculpted miniature stone Toro lanterns flanking the Dohyo */
        float fl = 0.84f + 0.16f * sp_sin(t * 7.0f);
        draw_toro_lantern(cx - 72, cy - 16, fl);
        draw_toro_lantern(cx + 72, cy + 16, fl);
        /* Miniature raked-sand Dohyo with dark inner shadow & braided Tawara rope */
        sp_disc(cx, cy + 3, 43, RGB(16, 9, 6));
        sp_disc(cx, cy, 40, RGB(230, 200, 140));
        sp_circle(cx, cy, 32, RGB(210, 178, 118));
        sp_circle(cx, cy, 24, RGB(210, 178, 118));
        sp_circle(cx, cy, 16, RGB(210, 178, 118));
        sp_circle(cx, cy, 38, RGB(134, 98, 54));
        for (int k = 0; k < 32; k++) {
            float a = (float)k * (SP_TAU / 32.0f);
            int rx = cx + (int)lroundf(sp_cos(a) * 41.0f);
            int ry = cy + (int)lroundf(sp_sin(a) * 41.0f);
            sp_disc(rx, ry, 2, (k & 1) ? RGB(236, 188, 74) : RGB(174, 124, 38));
        }
    } else if (m == 1) {
        /* Arctic ocean with rolling waves & crisp white foam crests */
        sp_vgrad(x0, y0, w, h, RGB(8, 32, 68), RGB(4, 14, 34));
        for (int row = 0; row < 6; row++) {
            int wy = y0 + 8 + row * 15;
            int off = (int)(t * (row & 1 ? 14.0f : -12.0f)) % 36;
            for (int wx = x0 + 6 + off; wx < x0 + w - 18; wx += 36) {
                int rx = wx < x0 + 2 ? x0 + 2 : wx;
                int rw = 16;
                if (rx + rw > x0 + w - 2) rw = x0 + w - 2 - rx;
                if (rw > 4) {
                    sp_fill(rx, wy + 1, rw, 2, RGB(18, 66, 112));
                    sp_fill(rx + 2, wy, rw / 2, 1, RGB(188, 240, 255));
                }
            }
        }
        /* Faceted turquoise ice floe with branching frost cracks & gleaming rim */
        sp_disc(cx, cy + 3, 41, RGB(32, 116, 160));
        sp_disc(cx, cy, 39, RGB(158, 232, 252));
        sp_disc(cx - 10, cy - 10, 18, RGB(220, 252, 255));
        for (int k = 0; k < 5; k++) {
            float a = (float)k * (SP_TAU / 5.0f) + 0.4f;
            int x1 = cx + (int)(sp_cos(a) * 37.0f), y1 = cy + (int)(sp_sin(a) * 37.0f);
            int xm = cx + (int)(sp_cos(a + 0.14f) * 24.0f), ym = cy + (int)(sp_sin(a + 0.14f) * 24.0f);
            int xb = cx + (int)(sp_cos(a - 0.12f) * 16.0f), yb = cy + (int)(sp_sin(a - 0.12f) * 16.0f);
            sp_line(x1, y1, xm, ym, RGB(72, 166, 208));
            sp_line(xm, ym, xb, yb, SP_WHITE);
        }
        sp_circle(cx, cy, 39, SP_WHITE);
        sp_circle(cx, cy, 38, RGB(94, 218, 252));
    } else {
        /* Flowing molten lava rivers & dark basalt crust islands */
        sp_vgrad(x0, y0, w, h, RGB(122, 24, 6), RGB(62, 10, 6));
        for (int rv = 0; rv < 3; rv++) {
            int by = y0 + 16 + rv * 30;
            float ph = t * (rv & 1 ? 1.5f : -1.3f) + (float)rv * 1.4f;
            int px0 = x0 + 2, py0 = by + (int)(sp_sin(ph) * 7.0f);
            for (int x = x0 + 14; x <= x0 + w - 2; x += 12) {
                int py1 = by + (int)(sp_sin((float)x * 0.05f + ph) * 7.0f);
                sp_line(px0, py0 - 1, x, py1 - 1, RGB(236, 94, 14));
                sp_line(px0, py0, x, py1, RGB(255, 208, 66));
                px0 = x; py0 = py1;
            }
        }
        /* Cooled dark basalt islands at left & right */
        sp_disc(cx - 72, cy - 18, 12, RGB(204, 64, 14));
        sp_disc(cx - 72, cy - 18, 10, RGB(34, 24, 24));
        sp_disc(cx + 74, cy + 16, 12, RGB(204, 64, 14));
        sp_disc(cx + 74, cy + 16, 10, RGB(34, 24, 24));
        /* Fissured dark basalt slab with scorching rim glow */
        sp_disc_add(cx, cy, 44, RGB(172, 54, 10));
        sp_disc(cx, cy, 39, RGB(44, 34, 36));
        for (int k = 0; k < 6; k++) {
            float a = (float)k * (SP_TAU / 6.0f) + 0.25f;
            int x1 = cx + (int)(sp_cos(a) * 38.0f), y1 = cy + (int)(sp_sin(a) * 38.0f);
            int x2 = cx + (int)(sp_cos(a + 0.14f) * 22.0f), y2 = cy + (int)(sp_sin(a + 0.14f) * 22.0f);
            sp_line(x1, y1, x2, y2, RGB(255, 174, 42));
        }
        sp_circle(cx, cy, 39, RGB(255, 168, 44));
        sp_circle(cx, cy, 38, RGB(255, 92, 20));
        sp_circle(cx, cy, 26, RGB(94, 48, 34));
    }

    /* animated horn clash in the center! */
    float clash = fabsf(sp_sin(t * 3.4f));
    float sep = 15.0f + clash * 14.0f;
    draw_beetle((float)cx - sep, (float)cy + 1.0f, 0.0f, 0, t * 14.0f, 0.0f, clash < 0.25f, false, 0.82f);
    draw_beetle((float)cx + sep, (float)cy - 1.0f, SP_PI, 1, t * 14.0f + 1.2f, 0.0f, clash < 0.25f, false, 0.82f);

    /* golden impact sparks when horns meet */
    if (clash < 0.30f) {
        int rad = (int)((0.30f - clash) * 52.0f) + 4;
        sp_circle_add(cx, cy, rad, SP_GOLD);
        for (int k = 0; k < 8; k++) {
            float a = (float)k * (SP_TAU / 8.0f) + t * 2.0f;
            int sx = cx + (int)(sp_cos(a) * (float)(rad + 3));
            int sy = cy + (int)(sp_sin(a) * (float)(rad + 3));
            if (sx >= x0 + 2 && sx <= x0 + w - 3 && sy >= y0 + 2 && sy <= y0 + h - 3)
                sp_fill_add(sx, sy, 2, 2, SP_WHITE);
        }
    }

    /* drifting sakura petals / snowflakes / embers strictly inside frame */
    for (int i = 0; i < 6; i++) {
        int px = x0 + 8 + ((int)(t * 22.0f + (float)i * 37.0f) % (w - 16));
        int py = y0 + 6 + ((int)(t * 14.0f + (float)i * 23.0f) % (h - 12));
        px_t pc = m == 0 ? RGB(255, 178, 210) : m == 1 ? RGB(200, 246, 255) : SP_ORANGE;
        sp_fill(px, py, 2, 2, pc);
    }
}

/* ---- boot parade mascot: emerald rhinoceros beetle marching right ----------- */
static void mascot(int x, int y, float t)
{
    /* own fixed RGB colors only (never sp_th) */
    int bob = (int)(fabsf(sp_sin(t * 11.0f)) * 1.8f);
    int cy = y - 10 - bob;

    /* 3 scuttling jointed emerald-dark legs facing right */
    for (int k = 0; k < 3; k++) {
        int lx = x - 7 + k * 6;
        int sw = (int)(sp_sin(t * 12.0f + (float)k * 2.1f) * 3.0f);
        sp_line(lx, cy + 4, lx + sw, y - 1, RGB(12, 62, 34));
        sp_line(lx + 1, cy + 4, lx + sw + 1, y - 1, RGB(24, 128, 68));
    }

    /* glossy domed emerald shell */
    sp_ellipse(x - 3, cy, 11, 7, RGB(10, 72, 40));
    sp_ellipse(x - 3, cy, 10, 6, RGB(24, 166, 86));
    sp_ellipse(x - 5, cy - 2, 5, 3, RGB(112, 252, 168));
    sp_fill(x - 8, cy - 4, 4, 1, SP_WHITE);

    /* armored head/thorax with gold collar */
    sp_disc(x + 7, cy + 1, 5, RGB(10, 72, 40));
    sp_disc(x + 7, cy + 1, 4, RGB(24, 166, 86));
    sp_line(x + 3, cy - 4, x + 3, cy + 5, RGB(246, 198, 68));
    sp_px(x + 9, cy - 1, SP_WHITE);               /* gleaming eye */

    /* proud upward-curving golden rhinoceros horn! */
    sp_line(x + 10, cy + 1, x + 16, cy - 3, RGB(246, 198, 68));
    sp_line(x + 10, cy + 2, x + 16, cy - 2, RGB(180, 132, 32));
    sp_line(x + 16, cy - 3, x + 18, cy - 8, RGB(255, 224, 110));
    sp_line(x + 16, cy - 3, x + 20, cy - 6, RGB(255, 224, 110));
    sp_px(x + 18, cy - 8, SP_WHITE);
}

/* ---- original Japanese festival taiko & shamisen groove (64.0 q per voice) -- */
static const sp_song_t song = {
    .bpm = 144, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 9 },
    .ch = {
        "l8 o5 d r d e g r e d | e r d <b a4> r4 | d r e g a r b a | g e d e d4 r4 |"
        " a r a b >d r< b a | g r e d e4 r4 | g r a b >d r< a g | e d e g a4 r4 |"
        " >d r d< b a r g e | g r a b a4 r4 | >d r e d< b r a g | e r g e d4 r4 |"
        " d e g a b r a g | e g a b >d4< r4 | >e d< b a g e d e | d4 <a4> d4 r4",
        "l8 o3 d r d r a r d r | e r a r a4 r4 | d r d r g r d r | a r e r d4 r4 |"
        " d r a r d r a r | e r b r e4 r4 | g r d r g r d r | a r e r a4 r4 |"
        " d r a r g r d r | e r b r a4 r4 | d r a r g r d r | a r e r d4 r4 |"
        " g r d r g r d r | a r e r d4 r4 | g r a r e r a r | d r a r d4 r4",
    },
};

const sp_game_t game_kabuto = {
    .name = "KABUTO RING", .sub = "BEETLE SUMO DOHYO",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: STEER  B: HOLD RAM", "A: QUICK SIDESTEP EVADE", "FIRST TO 3 RING-OUTS WINS!" },
    .unit = " WINS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "DOHYO", "GLACIER", "VOLCANO" },
    .start_mp = start_mp, .update_mp = update_mp,
};
