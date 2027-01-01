/* scopeduel.c -- SCOPE DUEL: CRT OSCILLOSCOPE SPACEWAR DUEL.
 *
 * Authentic Vectrex / Analog Oscilloscope 2-player gravity & thrust ship duel
 * across three vintage phosphor CRT tube styles:
 *   0 P31     -- Classic Tektronix P31 green phosphor + central Gravity Star
 *   1 VECTREX -- Crisp cool-white/cyan vector CRT + 3 drifting wireframe asteroids
 *   2 AMBER   -- Warm vintage P3 amber phosphor + Gravity Star & 2 orbiting probes
 */
#include "../sp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Playfield inside curved CRT bezel (strictly clear of 42px round corners) */
#define FX0         12
#define FY0         48
#define FX1         227
#define FY1         258
#define FW          (FX1 - FX0 + 1)     /* 216 */
#define FH          (FY1 - FY0 + 1)     /* 211 */
#define FCX         ((float)(FX0 + FX1) * 0.5f)
#define FCY         ((float)(FY0 + FY1) * 0.5f)

#define KILL_GOAL   5
#define MAX_HP      2
#define MAX_BOLTS   10
#define MAX_PER_SH  4
#define MAX_ROIDS   3
#define MAX_DEBRIS  44
#define MAX_RINGS   8
#define TRAIL_N     10

typedef struct {
    float x, y, vx, vy;
    float ang;
    int hp;
    int kills;
    float fire_cd;
    float shld_t;                       /* active deflector pulse (>0) */
    float shld_cd;                      /* deflector cooldown */
    float inv_t;                        /* post-hit / respawn invuln */
    float dead_t;                       /* respawn timer */
    float flash_t;
    bool thrusting;
    int turn_dir;
    float tx[TRAIL_N], ty[TRAIL_N];
    uint8_t ta[TRAIL_N];
    int t_head;
    float t_acc;
    float ai_t;
    int ai_strafe;
} ship_t;

typedef struct {
    float x, y, vx, vy;
    float life;
    uint8_t owner;                      /* 0 = P1, 1 = P2 */
    uint8_t bounced;
} bolt_t;

typedef struct {
    float x, y, vx, vy;
    float ang, spin;
    float r;
    float vr[7];                        /* irregular 7-vertex radii */
} roid_t;

typedef struct {
    float x, y, vx, vy;
    float ang, spin;
    float len;
    float life, max_life;
    uint8_t team;                       /* 0 = P1, 1 = P2, 2 = hazard/neutral */
} debris_t;

typedef struct {
    float x, y;
    float r, max_r;
    float life, max_life;
    uint8_t team;
} ring_t;

typedef struct {
    ship_t sh[2];
    bolt_t bolts[MAX_BOLTS];
    roid_t roids[MAX_ROIDS];
    debris_t deb[MAX_DEBRIS];
    ring_t rings[MAX_RINGS];
    float sat_ang;
} scope_t;

/* Compact static state (< 64 bytes; arena holds scope_t) */
static scope_t *S;
static int mode_cur;
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host(P1), 1 Join(P2) */
static int winner;                      /* 0 none, 1 P1, 2 P2 */
static float anim_t;
static float over_t;
static float shake_t;

/* ---- CRT phosphor color sets ------------------------------------------------ */
typedef struct {
    px_t tube_in, tube_out;
    px_t bezel, bezel_hi, bezel_lo;
    px_t grid, axis, cal;
    px_t p1_core, p1_glow, p1_halo;
    px_t p2_core, p2_glow, p2_halo;
    px_t haz_core, haz_glow, haz_halo;
} crt_pal_t;

static const crt_pal_t CRT[3] = {
    { /* 0: P31 Analog Oscilloscope Green */
        .tube_in  = RGB(5, 22, 12),   .tube_out = RGB(1, 8, 4),
        .bezel    = RGB(20, 34, 24),  .bezel_hi = RGB(48, 84, 58),  .bezel_lo = RGB(6, 14, 9),
        .grid     = RGB(10, 42, 22),  .axis     = RGB(20, 74, 38),  .cal      = RGB(36, 132, 66),
        .p1_core  = RGB(224, 255, 232), .p1_glow = RGB(46, 252, 114), .p1_halo = RGB(14, 72, 34),
        .p2_core  = RGB(236, 255, 198), .p2_glow = RGB(138, 255, 74), .p2_halo = RGB(36, 76, 18),
        .haz_core = RGB(196, 255, 212), .haz_glow = RGB(36, 218, 124), .haz_halo = RGB(10, 56, 30),
    },
    { /* 1: VECTREX Cool-White / Ice-Blue CRT */
        .tube_in  = RGB(6, 13, 28),   .tube_out = RGB(2, 5, 12),
        .bezel    = RGB(24, 30, 44),  .bezel_hi = RGB(64, 82, 112), .bezel_lo = RGB(8, 10, 18),
        .grid     = RGB(14, 28, 52),  .axis     = RGB(28, 54, 94),  .cal      = RGB(68, 118, 178),
        .p1_core  = RGB(246, 252, 255), .p1_glow = RGB(96, 206, 255), .p1_halo = RGB(22, 60, 96),
        .p2_core  = RGB(232, 240, 255), .p2_glow = RGB(148, 152, 255), .p2_halo = RGB(36, 36, 92),
        .haz_core = RGB(218, 244, 255), .haz_glow = RGB(88, 178, 232), .haz_halo = RGB(18, 46, 74),
    },
    { /* 2: AMBER Vintage P3 Terminal Phosphor */
        .tube_in  = RGB(22, 11, 2),   .tube_out = RGB(8, 4, 1),
        .bezel    = RGB(40, 28, 16),  .bezel_hi = RGB(92, 64, 34),  .bezel_lo = RGB(14, 8, 4),
        .grid     = RGB(46, 24, 6),   .axis     = RGB(82, 44, 10),  .cal      = RGB(148, 86, 22),
        .p1_core  = RGB(255, 244, 206), .p1_glow = RGB(255, 178, 42), .p1_halo = RGB(84, 46, 8),
        .p2_core  = RGB(255, 224, 178), .p2_glow = RGB(255, 112, 34), .p2_halo = RGB(82, 28, 8),
        .haz_core = RGB(255, 234, 186), .haz_glow = RGB(244, 154, 38), .haz_halo = RGB(74, 38, 8),
    },
};

/* ---- clipped vector drawing (keeps every beam strictly inside CRT glass) ---- */
static bool clip_seg(float *x0, float *y0, float *x1, float *y1,
                     float xmin, float ymin, float xmax, float ymax)
{
    int c0 = (*x0 < xmin ? 1 : (*x0 > xmax ? 2 : 0)) | (*y0 < ymin ? 4 : (*y0 > ymax ? 8 : 0));
    int c1 = (*x1 < xmin ? 1 : (*x1 > xmax ? 2 : 0)) | (*y1 < ymin ? 4 : (*y1 > ymax ? 8 : 0));
    for (int iter = 0; iter < 8; iter++) {
        if (!(c0 | c1)) return true;
        if (c0 & c1) return false;
        int c = c0 ? c0 : c1;
        float x = 0.0f, y = 0.0f;
        float dx = *x1 - *x0, dy = *y1 - *y0;
        if (c & 8)      { y = ymax; x = *x0 + dx * (ymax - *y0) / dy; }
        else if (c & 4) { y = ymin; x = *x0 + dx * (ymin - *y0) / dy; }
        else if (c & 2) { x = xmax; y = *y0 + dy * (xmax - *x0) / dx; }
        else            { x = xmin; y = *y0 + dy * (xmin - *x0) / dx; }
        if (c == c0) {
            *x0 = x; *y0 = y;
            c0 = (*x0 < xmin ? 1 : (*x0 > xmax ? 2 : 0)) | (*y0 < ymin ? 4 : (*y0 > ymax ? 8 : 0));
        } else {
            *x1 = x; *y1 = y;
            c1 = (*x1 < xmin ? 1 : (*x1 > xmax ? 2 : 0)) | (*y1 < ymin ? 4 : (*y1 > ymax ? 8 : 0));
        }
    }
    return false;
}

static void vec_line_box(float x0, float y0, float x1, float y1,
                         px_t halo, px_t glow, px_t core,
                         float xmin, float ymin, float xmax, float ymax)
{
    if (!clip_seg(&x0, &y0, &x1, &y1, xmin, ymin, xmax, ymax)) return;
    int ix0 = (int)lroundf(x0), iy0 = (int)lroundf(y0);
    int ix1 = (int)lroundf(x1), iy1 = (int)lroundf(y1);
    if (halo) {
        int adx = ix1 - ix0; if (adx < 0) adx = -adx;
        int ady = iy1 - iy0; if (ady < 0) ady = -ady;
        if (adx >= ady) {
            if (iy0 - 1 >= (int)ymin && iy1 - 1 >= (int)ymin)
                sp_line_add(ix0, iy0 - 1, ix1, iy1 - 1, halo);
            if (iy0 + 1 <= (int)ymax && iy1 + 1 <= (int)ymax)
                sp_line_add(ix0, iy0 + 1, ix1, iy1 + 1, halo);
        } else {
            if (ix0 - 1 >= (int)xmin && ix1 - 1 >= (int)xmin)
                sp_line_add(ix0 - 1, iy0, ix1 - 1, iy1, halo);
            if (ix0 + 1 <= (int)xmax && ix1 + 1 <= (int)xmax)
                sp_line_add(ix0 + 1, iy0, ix1 + 1, iy1, halo);
        }
    }
    if (glow) sp_line_add(ix0, iy0, ix1, iy1, glow);
    if (core) sp_line(ix0, iy0, ix1, iy1, core);
}

static void scope_vec(float x0, float y0, float x1, float y1, px_t halo, px_t glow, px_t core)
{
    vec_line_box(x0, y0, x1, y1, halo, glow, core,
                 (float)(FX0 + 2), (float)(FY0 + 2), (float)(FX1 - 2), (float)(FY1 - 2));
}

static void scope_ring(float cx, float cy, float r, int segs, px_t halo, px_t glow, px_t core,
                       float phase, bool dashed)
{
    float step = SP_TAU / (float)segs;
    for (int i = 0; i < segs; i++) {
        if (dashed && (i & 1)) continue;
        float a0 = phase + (float)i * step;
        float a1 = a0 + step * (dashed ? 0.85f : 1.0f);
        scope_vec(cx + sp_cos(a0) * r, cy + sp_sin(a0) * r,
                  cx + sp_cos(a1) * r, cy + sp_sin(a1) * r, halo, glow, core);
    }
}

/* ---- wrap-around math ------------------------------------------------------- */
static float wrap_x(float x)
{
    while (x < (float)FX0) x += (float)FW;
    while (x > (float)FX1) x -= (float)FW;
    return x;
}

static float wrap_y(float y)
{
    while (y < (float)FY0) y += (float)FH;
    while (y > (float)FY1) y -= (float)FH;
    return y;
}

static float wrap_dx(float from, float to)
{
    float d = to - from;
    if (d > (float)FW * 0.5f) d -= (float)FW;
    if (d < -(float)FW * 0.5f) d += (float)FW;
    return d;
}

static float wrap_dy(float from, float to)
{
    float d = to - from;
    if (d > (float)FH * 0.5f) d -= (float)FH;
    if (d < -(float)FH * 0.5f) d += (float)FH;
    return d;
}

static float wrap_ang(float a)
{
    while (a > SP_PI) a -= SP_TAU;
    while (a < -SP_PI) a += SP_TAU;
    return a;
}

static bool has_star(int m) { return m == 0 || m == 2; }

/* ---- effects ---------------------------------------------------------------- */
static void spawn_debris(float x, float y, int count, float spd_lo, float spd_hi,
                         float len_lo, float len_hi, uint8_t team)
{
    int made = 0;
    for (int i = 0; i < MAX_DEBRIS && made < count; i++) {
        if (S->deb[i].life <= 0.0f) {
            float a = sp_rndf() * SP_TAU;
            float spd = spd_lo + sp_rndf() * (spd_hi - spd_lo);
            float life = 0.34f + sp_rndf() * 0.52f;
            S->deb[i] = (debris_t){
                x, y, cosf(a) * spd, sinf(a) * spd,
                sp_rndf() * SP_TAU, (sp_rndf() - 0.5f) * 14.0f,
                len_lo + sp_rndf() * (len_hi - len_lo),
                life, life, team
            };
            made++;
        }
    }
}

static void spawn_ring(float x, float y, float max_r, float life, uint8_t team)
{
    for (int i = 0; i < MAX_RINGS; i++) {
        if (S->rings[i].life <= 0.0f) {
            S->rings[i] = (ring_t){ x, y, 3.0f, max_r, life, life, team };
            return;
        }
    }
}

/* ---- spawn & init ----------------------------------------------------------- */
static void spawn_ship(int idx, bool first)
{
    ship_t *p = &S->sh[idx];
    int kills = p->kills;
    memset(p, 0, sizeof *p);
    p->kills = kills;
    p->hp = MAX_HP;
    if (first) {
        p->x = idx == 0 ? (float)(FX0 + 44) : (float)(FX1 - 44);
        p->y = idx == 0 ? (float)(FY1 - 44) : (float)(FY0 + 44);
        p->ang = idx == 0 ? -0.78f : 2.36f;
        p->inv_t = 0.9f;
    } else {
        /* Respawn opposite rival and safely clear of central Gravity Star */
        const ship_t *rv = &S->sh[1 - idx];
        float rx = rv->x < FCX ? (float)(FX1 - 40) : (float)(FX0 + 40);
        float ry = rv->y < FCY ? (float)(FY1 - 40) : (float)(FY0 + 40);
        p->x = wrap_x(rx + (sp_rndf() - 0.5f) * 26.0f);
        p->y = wrap_y(ry + (sp_rndf() - 0.5f) * 26.0f);
        p->ang = atan2f(wrap_dy(p->y, rv->y), wrap_dx(p->x, rv->x));
        p->inv_t = 1.65f;
    }
    p->ai_strafe = idx == 0 ? 1 : -1;
}

static void init_hazards(void)
{
    S->sat_ang = 0.4f;
    if (mode_cur == 1) {
        static const float rx[MAX_ROIDS] = { 120.0f, 52.0f, 188.0f };
        static const float ry[MAX_ROIDS] = { 153.0f, 92.0f, 214.0f };
        static const float vx[MAX_ROIDS] = { 16.0f, -19.0f, 14.0f };
        static const float vy[MAX_ROIDS] = { -13.0f, 15.0f, 18.0f };
        static const float rad[MAX_ROIDS] = { 15.0f, 12.5f, 13.5f };
        for (int i = 0; i < MAX_ROIDS; i++) {
            roid_t *a = &S->roids[i];
            a->x = rx[i]; a->y = ry[i];
            a->vx = vx[i]; a->vy = vy[i];
            a->ang = sp_rndf() * SP_TAU;
            a->spin = (i & 1 ? -1.0f : 1.0f) * (0.75f + 0.25f * (float)i);
            a->r = rad[i];
            for (int v = 0; v < 7; v++)
                a->vr[v] = a->r * (0.74f + sp_rndf() * 0.40f);
        }
    }
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    mode_cur = sp_clampi(mode, 0, 2);
    mp_role = role;
    S = (scope_t *)sp_alloc(sizeof *S);
    if (!S) return;
    init_hazards();
    spawn_ship(0, true);
    spawn_ship(1, true);
    winner = 0;
    anim_t = 0.0f;
    over_t = 0.0f;
    shake_t = 0.0f;
}

static void start(int mode)
{
    start_mp(mode, -1, 1u);
}

/* ---- damage & kills --------------------------------------------------------- */
static void kill_ship(int idx, int killer)
{
    ship_t *p = &S->sh[idx];
    if (p->dead_t > 0.0f) return;
    p->hp = 0;
    p->dead_t = 1.25f;
    spawn_debris(p->x, p->y, 16, 28.0f, 118.0f, 5.0f, 12.0f, (uint8_t)idx);
    spawn_ring(p->x, p->y, 38.0f, 0.55f, (uint8_t)idx);
    shake_t = 0.26f;
    sp_sfx_hit();

    if (killer >= 0 && killer != idx) {
        S->sh[killer].kills++;
        if (S->sh[killer].kills >= KILL_GOAL && winner == 0) {
            winner = killer + 1;
            over_t = 1.75f;
            bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
            if (i_won) sp_sfx_win(); else sp_sfx_bad();
        }
    } else if (mp_role < 0 ? (idx == 0) : (idx == mp_role)) {
        sp_sfx_bad();
    }
}

static void hit_ship(int idx, int attacker)
{
    ship_t *p = &S->sh[idx];
    if (p->dead_t > 0.0f || p->inv_t > 0.0f) return;
    p->hp--;
    p->flash_t = 0.16f;
    if (p->hp <= 0) {
        kill_ship(idx, attacker);
    } else {
        p->inv_t = 0.65f;
        spawn_debris(p->x, p->y, 9, 26.0f, 82.0f, 3.5f, 7.0f, (uint8_t)idx);
        spawn_ring(p->x, p->y, 22.0f, 0.30f, (uint8_t)idx);
        shake_t = 0.12f;
        sp_sfx_zap();
    }
}

/* ---- smart deterministic CPU pilot (drives P2 when mp_role < 0) ------------- */
static void compute_ai(ship_t *ai, const ship_t *tgt, sp_in_t *out, float dt)
{
    memset(out, 0, sizeof *out);
    if (ai->dead_t > 0.0f) return;

    ai->ai_t -= dt;
    if (ai->ai_t <= 0.0f) {
        ai->ai_t = 1.5f + sp_rndf() * 1.6f;
        ai->ai_strafe = sp_rnd(2) ? 1 : -1;
    }

    /* Check if an enemy plasma bolt is about to strike -> trigger deflector pulse! */
    if (ai->shld_cd <= 0.0f && ai->shld_t <= 0.0f) {
        for (int i = 0; i < MAX_BOLTS; i++) {
            const bolt_t *b = &S->bolts[i];
            if (b->life <= 0.0f || b->owner == 1) continue;
            float dx = wrap_dx(b->x, ai->x);
            float dy = wrap_dy(b->y, ai->y);
            float d2 = dx * dx + dy * dy;
            if (d2 < 30.0f * 30.0f && (dx * b->vx + dy * b->vy) > 0.0f) {
                out->held |= SP_DOWN;
                out->pressed |= SP_DOWN;
                break;
            }
        }
    }

    float want = ai->ang;
    bool thrust = false;
    bool danger = false;

    /* 1. Keep safe distance from Gravity Star */
    if (has_star(mode_cur)) {
        float sdx = wrap_dx(FCX, ai->x);
        float sdy = wrap_dy(FCY, ai->y);
        float sd = sqrtf(sdx * sdx + sdy * sdy);
        if (sd < 46.0f) {
            /* Tangential escape vector */
            want = atan2f(sdy, sdx) + (float)ai->ai_strafe * 0.55f;
            thrust = true;
            danger = true;
        }
    }

    /* 2. Dodge close asteroids in VECTREX mode */
    if (!danger && mode_cur == 1) {
        for (int i = 0; i < MAX_ROIDS; i++) {
            float adx = wrap_dx(S->roids[i].x, ai->x);
            float ady = wrap_dy(S->roids[i].y, ai->y);
            float ad = sqrtf(adx * adx + ady * ady);
            if (ad < S->roids[i].r + 24.0f) {
                want = atan2f(ady, adx);
                thrust = true;
                danger = true;
                break;
            }
        }
    }

    /* 3. Hunt & lead rival ship */
    float dx = wrap_dx(ai->x, tgt->x);
    float dy = wrap_dy(ai->y, tgt->y);
    float dist = sqrtf(dx * dx + dy * dy);
    if (!danger && tgt->dead_t <= 0.0f) {
        float lead = sp_clampf(dist / 230.0f, 0.05f, 0.50f);
        float lx = wrap_dx(ai->x, wrap_x(tgt->x + tgt->vx * lead));
        float ly = wrap_dy(ai->y, wrap_y(tgt->y + tgt->vy * lead));
        want = atan2f(ly, lx);
        if (dist > 82.0f) thrust = true;
        else if (dist < 42.0f) {
            want = atan2f(-dy, -dx) + (float)ai->ai_strafe * 0.8f;
            thrust = true;
        }
    }

    float diff = wrap_ang(want - ai->ang);
    if (diff < -0.10f) { out->dx = -1; out->held |= SP_LEFT; }
    else if (diff > 0.10f) { out->dx = 1; out->held |= SP_RIGHT; }

    if (thrust && fabsf(diff) < 1.15f)
        out->held |= SP_UP;

    /* Fire when aimed near rival */
    if (!danger && tgt->dead_t <= 0.0f && fabsf(diff) < 0.22f && dist < 145.0f) {
        out->held |= SP_B;
        out->pressed |= SP_B;
    }
}

/* ---- simulation step -------------------------------------------------------- */
static int count_ship_bolts(int idx)
{
    int n = 0;
    for (int i = 0; i < MAX_BOLTS; i++)
        if (S->bolts[i].life > 0.0f && S->bolts[i].owner == (uint8_t)idx)
            n++;
    return n;
}

static void step_ship(int idx, ship_t *p, const sp_in_t *in, float dt)
{
    if (p->dead_t > 0.0f) {
        p->dead_t -= dt;
        if (p->dead_t <= 0.0f && winner == 0)
            spawn_ship(idx, false);
        return;
    }

    if (p->inv_t > 0.0f) p->inv_t -= dt;
    if (p->flash_t > 0.0f) p->flash_t -= dt;
    if (p->fire_cd > 0.0f) p->fire_cd -= dt;
    if (p->shld_t > 0.0f) p->shld_t -= dt;
    if (p->shld_cd > 0.0f) p->shld_cd -= dt;

    /* Rotation (L/R) */
    int td = in->dx;
    if (td == 0) {
        if (in->held & SP_LEFT) td = -1;
        else if (in->held & SP_RIGHT) td = 1;
    }
    p->turn_dir = td;
    p->ang = wrap_ang(p->ang + (float)td * 4.45f * dt);

    /* Main thrust (UP or A) */
    p->thrusting = ((in->held & (SP_UP | SP_A)) != 0);
    if (p->thrusting) {
        p->vx += cosf(p->ang) * 168.0f * dt;
        p->vy += sinf(p->ang) * 168.0f * dt;
    }

    /* Gentle central Gravity Star pull (modes P31 & AMBER) */
    if (has_star(mode_cur)) {
        float gx = FCX - p->x;
        float gy = FCY - p->y;
        float d2 = gx * gx + gy * gy;
        if (d2 > 144.0f) {
            float d = sqrtf(d2);
            float pull = sp_clampf(62000.0f / (d2 + 380.0f), 0.0f, 62.0f);
            p->vx += (gx / d) * pull * dt;
            p->vy += (gy / d) * pull * dt;
        }
    }

    /* Subtle space drag for tight arcade feel + speed cap */
    float drag = expf(-0.78f * dt);
    p->vx *= drag;
    p->vy *= drag;
    float spd = sqrtf(p->vx * p->vx + p->vy * p->vy);
    if (spd > 148.0f) {
        p->vx *= 148.0f / spd;
        p->vy *= 148.0f / spd;
    }

    p->x = wrap_x(p->x + p->vx * dt);
    p->y = wrap_y(p->y + p->vy * dt);

    /* Dashed wake trail */
    p->t_acc -= dt;
    if (p->t_acc <= 0.0f) {
        p->t_acc = 0.048f;
        p->t_head = (p->t_head + 1) % TRAIL_N;
        p->tx[p->t_head] = wrap_x(p->x - cosf(p->ang) * 8.0f);
        p->ty[p->t_head] = wrap_y(p->y - sinf(p->ang) * 8.0f);
        p->ta[p->t_head] = (p->thrusting || spd > 36.0f) ? 1 : 0;
    }

    /* Deflector Shield Pulse (DOWN) */
    if ((in->pressed & SP_DOWN) && p->shld_cd <= 0.0f && p->shld_t <= 0.0f) {
        p->shld_t = 0.38f;
        p->shld_cd = 2.45f;
        spawn_ring(p->x, p->y, 18.0f, 0.25f, (uint8_t)idx);
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_sweep(340, 880, 90);
    }

    /* Fire glowing vector plasma bolt (B) */
    if ((in->pressed & SP_B) && p->fire_cd <= 0.0f && count_ship_bolts(idx) < MAX_PER_SH) {
        p->fire_cd = 0.20f;
        float fx = cosf(p->ang), fy = sinf(p->ang);
        for (int i = 0; i < MAX_BOLTS; i++) {
            if (S->bolts[i].life <= 0.0f) {
                S->bolts[i] = (bolt_t){
                    wrap_x(p->x + fx * 11.0f),
                    wrap_y(p->y + fy * 11.0f),
                    fx * 228.0f + p->vx * 0.35f,
                    fy * 228.0f + p->vy * 0.35f,
                    1.30f, (uint8_t)idx, 0
                };
                break;
            }
        }
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_sweep(idx == 0 ? 1120 : 940, idx == 0 ? 520 : 440, 46);
    }

    /* Central Gravity Star core collision */
    if (has_star(mode_cur) && p->inv_t <= 0.0f) {
        float sx = p->x - FCX, sy = p->y - FCY;
        if (sx * sx + sy * sy <= 13.5f * 13.5f) {
            kill_ship(idx, 1 - idx);
            return;
        }
    }

    /* Mode 2 orbiting wireframe satellites collision */
    if (mode_cur == 2 && p->inv_t <= 0.0f) {
        for (int k = 0; k < 2; k++) {
            float sa = S->sat_ang + (float)k * SP_PI;
            float ox = FCX + sp_cos(sa) * 48.0f;
            float oy = FCY + sp_sin(sa) * 48.0f;
            float dx = wrap_dx(ox, p->x), dy = wrap_dy(oy, p->y);
            float d2 = dx * dx + dy * dy;
            if (d2 <= 12.0f * 12.0f) {
                float d = sqrtf(d2); if (d < 0.1f) d = 0.1f;
                p->vx = (dx / d) * 115.0f;
                p->vy = (dy / d) * 115.0f;
                if (p->shld_t <= 0.0f) hit_ship(idx, 1 - idx);
                else sp_sfx_ui();
                break;
            }
        }
    }

    /* Mode 1 drifting wireframe asteroids collision */
    if (mode_cur == 1) {
        for (int i = 0; i < MAX_ROIDS; i++) {
            roid_t *a = &S->roids[i];
            float dx = wrap_dx(a->x, p->x), dy = wrap_dy(a->y, p->y);
            float hit_r = a->r + 6.5f;
            float d2 = dx * dx + dy * dy;
            if (d2 <= hit_r * hit_r) {
                float d = sqrtf(d2); if (d < 0.1f) d = 0.1f;
                float nx = dx / d, ny = dy / d;
                p->x = wrap_x(a->x + nx * (hit_r + 1.0f));
                p->y = wrap_y(a->y + ny * (hit_r + 1.0f));
                p->vx = nx * 108.0f;
                p->vy = ny * 108.0f;
                if (p->inv_t <= 0.0f && p->shld_t <= 0.0f)
                    hit_ship(idx, 1 - idx);
                else
                    sp_sfx_ui();
            }
        }
    }
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!S) return false;
    anim_t += dt;
    if (shake_t > 0.0f) shake_t -= dt;
    S->sat_ang = wrap_ang(S->sat_ang + 1.05f * dt);

    /* Drift & rotate VECTREX wireframe asteroids */
    if (mode_cur == 1) {
        for (int i = 0; i < MAX_ROIDS; i++) {
            roid_t *a = &S->roids[i];
            a->x = wrap_x(a->x + a->vx * dt);
            a->y = wrap_y(a->y + a->vy * dt);
            a->ang = wrap_ang(a->ang + a->spin * dt);
        }
    }

    /* Update vector debris & shockwave rings */
    for (int i = 0; i < MAX_DEBRIS; i++) {
        debris_t *d = &S->deb[i];
        if (d->life > 0.0f) {
            d->life -= dt;
            d->x = wrap_x(d->x + d->vx * dt);
            d->y = wrap_y(d->y + d->vy * dt);
            d->ang += d->spin * dt;
            d->vx *= expf(-1.2f * dt);
            d->vy *= expf(-1.2f * dt);
        }
    }
    for (int i = 0; i < MAX_RINGS; i++) {
        ring_t *r = &S->rings[i];
        if (r->life > 0.0f) {
            r->life -= dt;
            float frac = 1.0f - sp_clampf(r->life / r->max_life, 0.0f, 1.0f);
            r->r = 4.0f + frac * r->max_r;
        }
    }

    if (winner == 0) {
        sp_in_t ai_in;
        const sp_in_t *in2 = p2;
        if (mp_role < 0) {
            compute_ai(&S->sh[1], &S->sh[0], &ai_in, dt);
            in2 = &ai_in;
        }
        step_ship(0, &S->sh[0], p1, dt);
        step_ship(1, &S->sh[1], in2, dt);

        /* Ship-to-ship collision bounce */
        if (S->sh[0].dead_t <= 0.0f && S->sh[1].dead_t <= 0.0f) {
            float dx = wrap_dx(S->sh[0].x, S->sh[1].x);
            float dy = wrap_dy(S->sh[0].y, S->sh[1].y);
            float d2 = dx * dx + dy * dy;
            if (d2 < 14.0f * 14.0f && d2 > 0.01f) {
                float d = sqrtf(d2);
                float nx = dx / d, ny = dy / d;
                S->sh[0].vx = -nx * 96.0f; S->sh[0].vy = -ny * 96.0f;
                S->sh[1].vx =  nx * 96.0f; S->sh[1].vy =  ny * 96.0f;
                spawn_debris(wrap_x(S->sh[0].x + dx * 0.5f), wrap_y(S->sh[0].y + dy * 0.5f),
                             6, 30.0f, 75.0f, 3.0f, 6.0f, 2);
                sp_sfx_zap();
            }
        }

        /* Update plasma bolts */
        for (int i = 0; i < MAX_BOLTS; i++) {
            bolt_t *b = &S->bolts[i];
            if (b->life <= 0.0f) continue;
            b->life -= dt;

            /* Subtle slingshot curve around Gravity Star */
            if (has_star(mode_cur)) {
                float gx = FCX - b->x, gy = FCY - b->y;
                float d2 = gx * gx + gy * gy;
                if (d2 <= 9.0f * 9.0f) {
                    spawn_debris(b->x, b->y, 4, 24.0f, 62.0f, 2.5f, 5.0f, 2);
                    b->life = 0.0f;
                    continue;
                }
                float d = sqrtf(d2);
                float pull = sp_clampf(36000.0f / (d2 + 420.0f), 0.0f, 38.0f);
                b->vx += (gx / d) * pull * dt;
                b->vy += (gy / d) * pull * dt;
            }

            b->x = wrap_x(b->x + b->vx * dt);
            b->y = wrap_y(b->y + b->vy * dt);

            /* Mode 1 asteroid deflection */
            if (mode_cur == 1) {
                for (int r = 0; r < MAX_ROIDS; r++) {
                    roid_t *a = &S->roids[r];
                    float dx = wrap_dx(a->x, b->x), dy = wrap_dy(a->y, b->y);
                    float d2 = dx * dx + dy * dy;
                    if (d2 <= a->r * a->r) {
                        float d = sqrtf(d2); if (d < 0.1f) d = 0.1f;
                        float nx = dx / d, ny = dy / d;
                        float vn = b->vx * nx + b->vy * ny;
                        if (vn < 0.0f && !b->bounced) {
                            b->vx -= 2.0f * vn * nx;
                            b->vy -= 2.0f * vn * ny;
                            b->x = wrap_x(a->x + nx * (a->r + 1.5f));
                            b->y = wrap_y(a->y + ny * (a->r + 1.5f));
                            b->bounced = 1;
                            a->vx -= nx * 6.0f;
                            a->vy -= ny * 6.0f;
                            spawn_debris(b->x, b->y, 4, 24.0f, 58.0f, 2.5f, 4.5f, 2);
                            sp_tone(540, 18);
                        } else {
                            b->life = 0.0f;
                        }
                        break;
                    }
                }
                if (b->life <= 0.0f) continue;
            }

            /* Mode 2 satellite spark absorption */
            if (mode_cur == 2) {
                for (int k = 0; k < 2; k++) {
                    float sa = S->sat_ang + (float)k * SP_PI;
                    float ox = FCX + sp_cos(sa) * 48.0f;
                    float oy = FCY + sp_sin(sa) * 48.0f;
                    float dx = wrap_dx(ox, b->x), dy = wrap_dy(oy, b->y);
                    if (dx * dx + dy * dy <= 7.0f * 7.0f) {
                        spawn_debris(b->x, b->y, 4, 20.0f, 55.0f, 2.0f, 4.5f, 2);
                        b->life = 0.0f;
                        break;
                    }
                }
                if (b->life <= 0.0f) continue;
            }

            /* Rival ship hit or Deflector Shield reflection! */
            int ti = 1 - b->owner;
            ship_t *t = &S->sh[ti];
            if (t->dead_t <= 0.0f) {
                float dx = wrap_dx(t->x, b->x), dy = wrap_dy(t->y, b->y);
                float d2 = dx * dx + dy * dy;
                if (t->shld_t > 0.0f && d2 <= 15.0f * 15.0f) {
                    /* Deflect plasma bolt back as the defender's own bolt! */
                    b->vx = -b->vx * 1.12f;
                    b->vy = -b->vy * 1.12f;
                    b->owner = (uint8_t)ti;
                    b->life = 1.15f;
                    spawn_ring(t->x, t->y, 20.0f, 0.22f, (uint8_t)ti);
                    sp_sweep(640, 1480, 65);
                } else if (t->inv_t <= 0.0f && d2 <= 9.5f * 9.5f) {
                    b->life = 0.0f;
                    hit_ship(ti, b->owner);
                }
            }
        }
    } else {
        over_t -= dt;
        if (over_t <= 0.0f)
            return false;
    }

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    sp_in_t empty;
    memset(&empty, 0, sizeof empty);
    return update_mp(in, &empty, dt);
}

/* ---- vector art helpers (shared between live game, icon & mascot) ----------- */
static void draw_ship_vec(float x, float y, float ang, int team, bool thrust, int turn_dir,
                          int hp, float shld_t, float t,
                          px_t halo, px_t glow, px_t core,
                          float xmin, float ymin, float xmax, float ymax)
{
    float ca = cosf(ang), sa = sinf(ang);
    float px[6], py[6];

    if (team == 0) {
        /* P1: Sleek Spacewar Arrowhead Interceptor */
        static const float lx[5] = {  10.5f, -7.5f, -4.0f, -7.5f,  10.5f };
        static const float ly[5] = {   0.0f, -7.0f,  0.0f,  7.0f,   0.0f };
        for (int i = 0; i < 5; i++) {
            px[i] = x + lx[i] * ca - ly[i] * sa;
            py[i] = y + lx[i] * sa + ly[i] * ca;
        }
        for (int i = 0; i < 4; i++)
            vec_line_box(px[i], py[i], px[i + 1], py[i + 1], halo, glow, core, xmin, ymin, xmax, ymax);
        /* Cockpit vector rib + incandescent nose beam-dwell bloom */
        vec_line_box(x + 4.0f * ca, y + 4.0f * sa, x - 3.5f * ca, y - 3.5f * sa,
                     0, halo, glow, xmin, ymin, xmax, ymax);
        if (px[0] >= xmin + 2.0f && px[0] <= xmax - 2.0f && py[0] >= ymin + 2.0f && py[0] <= ymax - 2.0f)
            sp_disc_add((int)lroundf(px[0]), (int)lroundf(py[0]), 2, halo);
    } else {
        /* P2: Distinct Twin-Prong Delta Fighter */
        static const float lx[6] = {   9.0f,  3.5f, -7.5f, -4.5f, -7.5f,  3.5f };
        static const float ly[6] = {  -4.2f, -6.5f, -7.2f,  0.0f,  7.2f,  6.5f };
        for (int i = 0; i < 6; i++) {
            px[i] = x + lx[i] * ca - ly[i] * sa;
            py[i] = y + lx[i] * sa + ly[i] * ca;
        }
        /* Twin forward prongs & outer hull */
        float n1x = x + 9.0f * ca - 4.2f * sa, n1y = y + 9.0f * sa + 4.2f * ca;
        float c0x = x + 2.5f * ca,             c0y = y + 2.5f * sa;
        vec_line_box(px[0], py[0], c0x, c0y, halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(n1x, n1y, c0x, c0y, halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(px[0], py[0], px[1], py[1], halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(px[1], py[1], px[2], py[2], halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(px[2], py[2], px[3], py[3], halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(px[3], py[3], px[4], py[4], halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(px[4], py[4], px[5], py[5], halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(px[5], py[5], n1x, n1y, halo, glow, core, xmin, ymin, xmax, ymax);
        if (px[0] >= xmin + 2.0f && px[0] <= xmax - 2.0f && py[0] >= ymin + 2.0f && py[0] <= ymax - 2.0f)
            sp_disc_add((int)lroundf(px[0]), (int)lroundf(py[0]), 2, halo);
        if (n1x >= xmin + 2.0f && n1x <= xmax - 2.0f && n1y >= ymin + 2.0f && n1y <= ymax - 2.0f)
            sp_disc_add((int)lroundf(n1x), (int)lroundf(n1y), 2, halo);
    }

    /* Flickering triangular thrust plume */
    if (thrust) {
        float fl = 9.5f + 4.5f * sp_sin(t * 58.0f);
        float tx = x - fl * ca, ty = y - fl * sa;
        float b1x = x - 5.2f * ca - 2.6f * sa, b1y = y - 5.2f * sa + 2.6f * ca;
        float b2x = x - 5.2f * ca + 2.6f * sa, b2y = y - 5.2f * sa - 2.6f * ca;
        vec_line_box(b1x, b1y, tx, ty, halo, glow, core, xmin, ymin, xmax, ymax);
        vec_line_box(b2x, b2y, tx, ty, halo, glow, core, xmin, ymin, xmax, ymax);
    }

    /* Tiny RCS wingtip thruster puff while rotating */
    if (turn_dir != 0 && ((int)(t * 36.0f) & 1)) {
        float sgn = turn_dir > 0 ? -1.0f : 1.0f;
        float wx = x - 4.5f * ca - (sgn * 6.5f) * sa;
        float wy = y - 4.5f * sa + (sgn * 6.5f) * ca;
        float ex = wx + (sgn * 4.0f) * ca;
        float ey = wy + (sgn * 4.0f) * sa;
        vec_line_box(wx, wy, ex, ey, 0, glow, core, xmin, ymin, xmax, ymax);
    }

    /* HP = 2 crisp outer vector shield ring (vanishes on HP = 1) */
    if (hp >= 2) {
        float ph = t * (team == 0 ? 1.6f : -1.6f);
        const int segs = 12;
        float step = SP_TAU / (float)segs;
        for (int i = 0; i < segs; i += 2) {
            float a0 = ph + (float)i * step;
            float a1 = a0 + step * 0.78f;
            vec_line_box(x + sp_cos(a0) * 12.0f, y + sp_sin(a0) * 12.0f,
                         x + sp_cos(a1) * 12.0f, y + sp_sin(a1) * 12.0f,
                         0, halo, glow, xmin, ymin, xmax, ymax);
        }
    }

    /* Active Deflector Pulse hexagonal vector bubble */
    if (shld_t > 0.0f) {
        float ph = t * 9.0f;
        const int segs = 6;
        float step = SP_TAU / (float)segs;
        for (int i = 0; i < segs; i++) {
            float a0 = ph + (float)i * step;
            float a1 = a0 + step;
            vec_line_box(x + sp_cos(a0) * 14.5f, y + sp_sin(a0) * 14.5f,
                         x + sp_cos(a1) * 14.5f, y + sp_sin(a1) * 14.5f,
                         halo, glow, core, xmin, ymin, xmax, ymax);
        }
    }
}

static void draw_gravity_star(float cx, float cy, float t, const crt_pal_t *c,
                              float xmin, float ymin, float xmax, float ymax)
{
    /* Faint concentric gravity well field rings */
    float pulse = 0.5f + 0.5f * sp_sin(t * 4.5f);
    for (int ring = 0; ring < 2; ring++) {
        float rr = (ring == 0 ? 24.0f : 42.0f) - pulse * 2.5f;
        int segs = ring == 0 ? 16 : 24;
        float step = SP_TAU / (float)segs;
        float ph = t * (ring == 0 ? -0.55f : 0.35f);
        for (int i = 0; i < segs; i += 2) {
            float a0 = ph + (float)i * step;
            float a1 = a0 + step * 0.65f;
            vec_line_box(cx + sp_cos(a0) * rr, cy + sp_sin(a0) * rr,
                         cx + sp_cos(a1) * rr, cy + sp_sin(a1) * rr,
                         0, 0, ring == 0 ? c->axis : c->grid, xmin, ymin, xmax, ymax);
        }
    }

    /* Soft 2-tier phosphor core bloom at gravity star center */
    if (cx >= xmin + 8.0f && cx <= xmax - 8.0f && cy >= ymin + 8.0f && cy <= ymax - 8.0f) {
        sp_disc_add((int)lroundf(cx), (int)lroundf(cy), 8, sp_scale(c->haz_halo, 145));
        sp_disc_add((int)lroundf(cx), (int)lroundf(cy), 3, sp_scale(c->haz_glow, 130));
    }

    /* Spinning 8-ray Spacewar starburst */
    for (int i = 0; i < 8; i++) {
        float a = t * 1.4f + (float)i * (SP_PI * 0.25f);
        float len = (i & 1) ? (6.5f + pulse * 3.0f) : (10.5f + pulse * 2.5f);
        vec_line_box(cx, cy, cx + sp_cos(a) * len, cy + sp_sin(a) * len,
                     c->haz_halo, c->haz_glow, c->haz_core, xmin, ymin, xmax, ymax);
    }
    /* Rotating inner diamond core */
    float dr = 4.2f;
    for (int i = 0; i < 4; i++) {
        float a0 = -t * 2.6f + (float)i * (SP_PI * 0.5f);
        float a1 = a0 + SP_PI * 0.5f;
        vec_line_box(cx + sp_cos(a0) * dr, cy + sp_sin(a0) * dr,
                     cx + sp_cos(a1) * dr, cy + sp_sin(a1) * dr,
                     0, c->haz_glow, c->haz_core, xmin, ymin, xmax, ymax);
    }
}

/* ---- tiny metallic slotted bezel screw & curved glass specular arc ---------- */
static void draw_bezel_screw(int sx, int sy, const crt_pal_t *c)
{
    px_t rim = sp_mix(c->bezel_hi, SP_WHITE, 70);
    sp_disc(sx, sy, 2, c->bezel_lo);
    sp_disc(sx, sy, 1, c->bezel_hi);
    sp_px(sx - 1, sy - 1, rim);
    sp_line(sx - 1, sy + 1, sx + 1, sy - 1, c->bezel_lo);
}

static void draw_glass_reflection(int x0, int y0, const crt_pal_t *c)
{
    /* Delicate curved specular glass sheen in the upper-left CRT corner */
    px_t sheen_hi = sp_scale(c->p1_core, 52);
    px_t sheen_lo = sp_scale(c->p1_core, 26);
    static const int8_t arc_x[8] = { 4, 5, 7, 10, 15, 22, 31, 42 };
    static const int8_t arc_y[8] = { 30, 21, 14, 9,  6,  4,  3,  3 };
    for (int i = 0; i < 7; i++) {
        sp_line_add(x0 + arc_x[i],     y0 + arc_y[i],     x0 + arc_x[i + 1],     y0 + arc_y[i + 1],     sheen_hi);
        sp_line_add(x0 + arc_x[i] + 1, y0 + arc_y[i] + 1, x0 + arc_x[i + 1] + 1, y0 + arc_y[i + 1] + 1, sheen_lo);
        sp_line_add(x0 + arc_x[i] + 2, y0 + arc_y[i] + 2, x0 + arc_x[i + 1] + 2, y0 + arc_y[i + 1] + 2, sheen_lo);
    }
}

/* ---- CRT oscilloscope tube background + anodized instrument bezel ----------- */
static void draw_crt_tube(const crt_pal_t *c, int m, float t)
{
    /* Dark-anodized outer instrument chassis */
    sp_clear(c->tube_out);

    /* Dark-anodized sculpted oscilloscope bezel housing */
    px_t an_dk = sp_mix(c->tube_out, c->bezel, 110);
    px_t an_hi = sp_mix(c->bezel, c->bezel_hi, 175);
    sp_rrect(FX0 - 6, FY0 - 5, FW + 12, FH + 10, 13, an_dk);
    sp_rrect_frame(FX0 - 6, FY0 - 5, FW + 12, FH + 10, 13, an_hi);
    sp_rrect_frame(FX0 - 4, FY0 - 3, FW + 8, FH + 6, 11, c->bezel_lo);
    sp_rrect_frame(FX0 - 2, FY0 - 1, FW + 4, FH + 2, 10, SP_BLACK);

    /* Subtle metallic channel scale markers along left & right anodized bezel rails */
    for (int gy = FY0 + 24; gy <= FY1 - 24; gy += 26) {
        sp_fill(FX0 - 5, gy, 3, 1, c->bezel_hi);
        sp_fill(FX1 + 3, gy, 3, 1, c->bezel_hi);
    }

    /* Subtle green/cyan/amber LED power pilot dot on upper-right bezel rail */
    float led_p = 0.80f + 0.20f * sp_sin(t * 4.5f);
    sp_disc_add(FX1 - 18, FY0 - 3, 4, sp_scale(c->p1_halo, (int)(180.0f * led_p)));
    sp_fill(FX1 - 19, FY0 - 4, 3, 2, c->p1_glow);
    sp_px(FX1 - 18, FY0 - 4, c->p1_core);
    /* Tiny horizontal bezel index ticks next to power pilot */
    sp_fill(FX1 - 26, FY0 - 3, 4, 1, c->bezel_hi);
    sp_fill(FX0 + 18, FY0 - 3, 16, 1, c->bezel_hi);

    /* Phosphor glass fill + soft CRT curved edge hood shadow */
    sp_rrect(FX0, FY0, FW, FH, 10, c->tube_in);
    sp_rrect_frame(FX0 + 1, FY0 + 1, FW - 2, FH - 2, 9, c->tube_out);
    sp_rrect_frame(FX0 + 3, FY0 + 3, FW - 6, FH - 6, 8, sp_mix(c->tube_out, c->tube_in, 120));

    /* 4 tiny metallic corner mounting screws in the anodized bezel corner pockets */
    draw_bezel_screw(FX0 + 1, FY0 + 1, c);
    draw_bezel_screw(FX1 - 1, FY0 + 1, c);
    draw_bezel_screw(FX0 + 1, FY1 - 1, c);
    draw_bezel_screw(FX1 - 1, FY1 - 1, c);

    /* Etched oscilloscope graticule: 8 x 8 major divisions (26px) */
    int cx = (FX0 + FX1) / 2;
    int cy = (FY0 + FY1) / 2;
    for (int d = -3; d <= 3; d++) {
        int gx = cx + d * 26;
        if (gx > FX0 + 6 && gx < FX1 - 6)
            sp_line(gx, FY0 + 4, gx, FY1 - 4, d == 0 ? c->axis : c->grid);
        int gy = cy + d * 26;
        if (gy > FY0 + 6 && gy < FY1 - 6)
            sp_line(FX0 + 4, gy, FX1 - 4, gy, d == 0 ? c->axis : c->grid);
    }

    /* Fine oscilloscope axis graduation ticks along X & Y centerlines */
    for (int gx = FX0 + 8; gx <= FX1 - 8; gx += 6)
        sp_line(gx, cy - 2, gx, cy + 2, c->axis);
    for (int gy = FY0 + 8; gy <= FY1 - 8; gy += 6)
        sp_line(cx - 2, gy, cx + 2, gy, c->axis);

    /* Tiny corner calibration markings etched inside CRT glass */
    static const char *const cal_l[3] = { "10ms/DIV", "XY-VEC", "P3-50V" };
    static const char *const cal_r[3] = { "2V/DIV",   "60HZ",   "SWEEP"  };
    px_t cal_lo = sp_mix(c->grid, c->cal, 130);
    sp_text(SP_F_S, FX0 + 9, FY0 + 6, cal_l[m], c->cal);
    sp_text_r(SP_F_S, FX1 - 9, FY0 + 6, cal_r[m], c->cal);
    sp_text(SP_F_S, FX0 + 9, FY1 - 13, "TRIG:AUTO", cal_lo);
    sp_text_r(SP_F_S, FX1 - 9, FY1 - 13, m == 0 ? "CH1+2" : (m == 1 ? "VEC-II" : "ORB-2"), cal_lo);

    /* Crisp recessed inner glass rim + curved upper-left glass specular reflection arc */
    sp_rrect_frame(FX0, FY0, FW, FH, 10, c->bezel_lo);
    draw_glass_reflection(FX0, FY0, c);
}

/* ---- main draw -------------------------------------------------------------- */
static void draw(void)
{
    if (!S) {
        sp_clear(SP_BLACK);
        sp_text_c(SP_F_M, SP_W / 2, SP_H / 2, "OUT OF RAM", SP_RED);
        return;
    }

    const crt_pal_t *c = &CRT[mode_cur];
    draw_crt_tube(c, mode_cur, anim_t);

    /* Subtle impact tremor offset */
    float ox = 0.0f, oy = 0.0f;
    if (shake_t > 0.0f) {
        float amp = shake_t * 10.0f;
        ox = sp_sin(anim_t * 74.0f) * amp;
        oy = sp_cos(anim_t * 89.0f) * amp;
    }

    /* Arena hazards */
    if (has_star(mode_cur)) {
        draw_gravity_star(FCX + ox, FCY + oy, anim_t, c,
                          (float)(FX0 + 2), (float)(FY0 + 2), (float)(FX1 - 2), (float)(FY1 - 2));
    }
    if (mode_cur == 2) {
        /* Faint orbital path dots + 2 rotating wireframe satellites */
        for (int d = 0; d < 24; d++) {
            float a = (float)d * (SP_TAU / 24.0f);
            int px = (int)lroundf(FCX + ox + sp_cos(a) * 48.0f);
            int py = (int)lroundf(FCY + oy + sp_sin(a) * 48.0f);
            sp_px(px, py, c->axis);
        }
        for (int k = 0; k < 2; k++) {
            float sa = S->sat_ang + (float)k * SP_PI;
            float sx = FCX + ox + sp_cos(sa) * 48.0f;
            float sy = FCY + oy + sp_sin(sa) * 48.0f;
            float rot = anim_t * 2.8f + (float)k * 1.5f;
            for (int v = 0; v < 4; v++) {
                float a0 = rot + (float)v * (SP_PI * 0.5f);
                float a1 = a0 + SP_PI * 0.5f;
                scope_vec(sx + sp_cos(a0) * 6.5f, sy + sp_sin(a0) * 6.5f,
                          sx + sp_cos(a1) * 6.5f, sy + sp_sin(a1) * 6.5f,
                          c->haz_halo, c->haz_glow, c->haz_core);
            }
            /* Antenna crossbar */
            scope_vec(sx - sp_cos(rot) * 9.5f, sy - sp_sin(rot) * 9.5f,
                      sx + sp_cos(rot) * 9.5f, sy + sp_sin(rot) * 9.5f,
                      0, c->haz_halo, c->haz_glow);
        }
    }
    if (mode_cur == 1) {
        /* 3 rotating wireframe vector asteroids */
        for (int i = 0; i < MAX_ROIDS; i++) {
            const roid_t *a = &S->roids[i];
            for (int v = 0; v < 7; v++) {
                int vn = (v + 1) % 7;
                float a0 = a->ang + (float)v * (SP_TAU / 7.0f);
                float a1 = a->ang + (float)vn * (SP_TAU / 7.0f);
                scope_vec(a->x + ox + sp_cos(a0) * a->vr[v],  a->y + oy + sp_sin(a0) * a->vr[v],
                          a->x + ox + sp_cos(a1) * a->vr[vn], a->y + oy + sp_sin(a1) * a->vr[vn],
                          c->haz_halo, c->haz_glow, c->haz_core);
            }
        }
    }

    /* Expanding phosphor shockwave rings */
    for (int i = 0; i < MAX_RINGS; i++) {
        const ring_t *r = &S->rings[i];
        if (r->life <= 0.0f) continue;
        px_t gl = r->team == 0 ? c->p1_glow : (r->team == 1 ? c->p2_glow : c->haz_glow);
        px_t ha = r->team == 0 ? c->p1_halo : (r->team == 1 ? c->p2_halo : c->haz_halo);
        scope_ring(r->x + ox, r->y + oy, r->r, 16, 0, ha, gl, anim_t * 3.0f, true);
    }

    /* Dashed vector trails behind ships */
    for (int s = 0; s < 2; s++) {
        const ship_t *p = &S->sh[s];
        px_t tc = s == 0 ? c->p1_halo : c->p2_halo;
        for (int i = 0; i < TRAIL_N - 1; i++) {
            int i0 = (p->t_head - i + TRAIL_N) % TRAIL_N;
            int i1 = (p->t_head - i - 1 + TRAIL_N) % TRAIL_N;
            if (!p->ta[i0] || !p->ta[i1]) continue;
            if (s == 1 && (i & 1)) continue; /* extra crisp dashed look for P2 */
            float dx = p->tx[i0] - p->tx[i1], dy = p->ty[i0] - p->ty[i1];
            if (dx * dx + dy * dy < 36.0f * 36.0f)
                scope_vec(p->tx[i0] + ox, p->ty[i0] + oy, p->tx[i1] + ox, p->ty[i1] + oy, 0, tc, 0);
        }
    }

    /* Shattered vector debris segments with 2-tier phosphor glow */
    for (int i = 0; i < MAX_DEBRIS; i++) {
        const debris_t *d = &S->deb[i];
        if (d->life <= 0.0f) continue;
        float hl = d->len * 0.5f;
        float ca = sp_cos(d->ang), sa = sp_sin(d->ang);
        px_t ha = d->team == 0 ? c->p1_halo : (d->team == 1 ? c->p2_halo : c->haz_halo);
        px_t gl = d->team == 0 ? c->p1_glow : (d->team == 1 ? c->p2_glow : c->haz_glow);
        px_t cr = d->team == 0 ? c->p1_core : (d->team == 1 ? c->p2_core : c->haz_core);
        float fade = sp_clampf(d->life / d->max_life, 0.0f, 1.0f);
        scope_vec(d->x + ox - ca * hl, d->y + oy - sa * hl,
                  d->x + ox + ca * hl, d->y + oy + sa * hl,
                  fade > 0.35f ? sp_scale(ha, (int)(fade * 255.0f)) : 0,
                  sp_scale(gl, (int)(fade * 255.0f)),
                  fade > 0.45f ? cr : 0);
    }

    /* Glowing vector plasma bolts */
    for (int i = 0; i < MAX_BOLTS; i++) {
        const bolt_t *b = &S->bolts[i];
        if (b->life <= 0.0f) continue;
        px_t ha = b->owner == 0 ? c->p1_halo : c->p2_halo;
        px_t gl = b->owner == 0 ? c->p1_glow : c->p2_glow;
        px_t cr = b->owner == 0 ? c->p1_core : c->p2_core;
        float bx = b->x + ox, by = b->y + oy;
        float tail_x = bx - b->vx * 0.032f;
        float tail_y = by - b->vy * 0.032f;
        scope_vec(tail_x, tail_y, bx, by, ha, gl, cr);
        int ix = (int)lroundf(bx), iy = (int)lroundf(by);
        if (ix >= FX0 + 3 && ix <= FX1 - 3 && iy >= FY0 + 3 && iy <= FY1 - 3) {
            sp_disc_add(ix, iy, 3, ha);
            sp_disc(ix, iy, 1, cr);
        }
    }

    /* Player vector ships */
    for (int s = 0; s < 2; s++) {
        const ship_t *p = &S->sh[s];
        if (p->dead_t > 0.0f) continue;
        if (p->inv_t > 0.0f && (((int)(anim_t * 18.0f)) & 1)) continue;
        px_t ha = s == 0 ? c->p1_halo : c->p2_halo;
        px_t gl = p->flash_t > 0.0f ? SP_WHITE : (s == 0 ? c->p1_glow : c->p2_glow);
        px_t cr = p->flash_t > 0.0f ? SP_WHITE : (s == 0 ? c->p1_core : c->p2_core);
        draw_ship_vec(p->x + ox, p->y + oy, p->ang, s, p->thrusting, p->turn_dir,
                      p->hp, p->shld_t, anim_t, ha, gl, cr,
                      (float)(FX0 + 2), (float)(FY0 + 2), (float)(FX1 - 2), (float)(FY1 - 2));
    }

    /* Ultra-subtle alternating CRT phosphor scanline dimming (fast 7/8 RGB565 tint) */
    for (int sy = FY0 + 3; sy <= FY1 - 3; sy += 2) {
        px_t *row = sp_fb + sy * SP_W;
        for (int sx = FX0 + 4; sx <= FX1 - 4; sx++) {
            px_t px = row[sx];
            row[sx] = (px_t)(px - ((px >> 3) & 0x18E3u));
        }
    }

    /* Top HUD row (separate snprintf buffers!) */
    char s1[12], s2[12];
    snprintf(s1, sizeof s1, "%d", S->sh[0].kills);
    snprintf(s2, sizeof s2, "%d", S->sh[1].kills);
    sp_hud_row(mp_role == 0 ? "P1*" : "P1", s1,
               mp_role == 1 ? "P2*" : (mp_role < 0 ? "CPU" : "P2"), s2,
               "GOAL", "5");

    /* Compact instrument status strip below CRT bezel (strictly inside bottom safe span) */
    int my_i = (mp_role == 1) ? 1 : 0;
    const ship_t *me = &S->sh[my_i];
    const int bx = 46, by = 263, bw = 148, bh = 11;
    sp_fill(bx, by, bw, bh, c->tube_out);
    sp_frame(bx, by, bw, bh, c->bezel_hi);
    /* Hull/Shield pips */
    sp_text(SP_F_S, bx + 4, by + 1, "HP", c->cal);
    for (int h = 0; h < MAX_HP; h++) {
        px_t pc = (h < me->hp) ? (my_i == 0 ? c->p1_glow : c->p2_glow) : c->grid;
        sp_fill(bx + 22 + h * 9, by + 3, 6, 5, pc);
    }
    /* Deflector pulse charge bar */
    float sh_rdy = 1.0f - sp_clampf(me->shld_cd / 2.45f, 0.0f, 1.0f);
    sp_text(SP_F_S, bx + 48, by + 1, "DEF", sh_rdy >= 0.99f ? c->p1_core : c->cal);
    sp_bar(bx + 73, by + 3, 46, 5, sh_rdy,
           me->shld_t > 0.0f ? SP_WHITE : (sh_rdy >= 0.99f ? c->p1_glow : c->cal));
    /* Live oscilloscope trigger LED */
    bool trig = ((int)(anim_t * 6.0f) & 1) == 0;
    sp_disc(bx + 132, by + 5, 2, trig ? c->p1_glow : c->grid);
    sp_px(bx + 131, by + 4, trig ? c->p1_core : c->axis);

    /* Victory banner */
    if (winner != 0) {
        bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
        const char *msg = i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
        sp_banner(SP_W / 2, 138, msg, i_won ? c->p1_core : c->p2_glow);
    }
}

/* ---- score & verdict -------------------------------------------------------- */
static int32_t score(void)
{
    if (!S) return 0;
    int my_i = (mp_role == 1) ? 1 : 0;
    bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
    return (int32_t)(S->sh[my_i].kills * 200 + (i_won ? 500 : 0) + S->sh[my_i].hp * 50);
}

static const char *verdict(void)
{
    if (mp_role >= 0) {
        bool i_won = (winner == mp_role + 1);
        return i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
    }
    return winner == 1 ? "SCOPE ACE!" : "SIGNAL LOST!";
}

/* ---- palettes, launcher icon, boot mascot & 16-bar retro-synth music -------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { {  46, 252, 114 }, { 216, 255, 228 }, {  3, 14,  8 }, {  8, 28, 16 } }, /* P31 green */
    { { 104, 208, 255 }, { 238, 248, 255 }, {  4,  8, 18 }, { 10, 20, 38 } }, /* VECTREX ice */
    { { 255, 176,  42 }, { 255, 238, 194 }, { 16,  8,  2 }, { 34, 18,  6 } }, /* AMBER P3 */
};

/* Mode-aware launcher card icon strictly clipped inside [cx-99..cx+99, cy-49..cy+49] */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;

    const crt_pal_t *c = &CRT[m];
    const int x0 = cx - 99, y0 = cy - 49, w = 198, h = 98;
    const int x1 = x0 + w - 1, y1 = y0 + h - 1;
    const float xmin = (float)(x0 + 3), ymin = (float)(y0 + 3);
    const float xmax = (float)(x1 - 3), ymax = (float)(y1 - 3);

    /* Dark-anodized oscilloscope instrument bezel + recessed CRT glass */
    sp_fill(x0, y0, w, h, sp_mix(c->tube_out, c->bezel, 110));
    sp_frame(x0, y0, w, h, c->bezel_hi);
    sp_rrect(x0 + 5, y0 + 4, w - 10, h - 8, 8, c->tube_in);
    sp_rrect_frame(x0 + 5, y0 + 4, w - 10, h - 8, 8, c->bezel_lo);
    sp_rrect_frame(x0 + 6, y0 + 5, w - 12, h - 10, 7, c->tube_out);
    draw_bezel_screw(x0 + 5, y0 + 4, c);
    draw_bezel_screw(x1 - 5, y0 + 4, c);
    draw_bezel_screw(x0 + 5, y1 - 4, c);
    draw_bezel_screw(x1 - 5, y1 - 4, c);
    /* Glowing power pilot LED on upper-right bezel */
    sp_fill(x1 - 18, y0 + 1, 3, 2, c->p1_glow);
    sp_px(x1 - 17, y0 + 1, c->p1_core);

    /* Etched oscilloscope graticule & graduation ticks */
    for (int gx = cx - 72; gx <= cx + 72; gx += 24)
        sp_line(gx, y0 + 6, gx, y1 - 6, gx == cx ? c->axis : c->grid);
    for (int gy = cy - 24; gy <= cy + 24; gy += 24)
        sp_line(x0 + 7, gy, x1 - 7, gy, gy == cy ? c->axis : c->grid);
    for (int gx = x0 + 9; gx <= x1 - 9; gx += 6)
        sp_line(gx, cy - 2, gx, cy + 2, c->axis);
    for (int gy = y0 + 7; gy <= y1 - 7; gy += 6)
        sp_line(cx - 2, gy, cx + 2, gy, c->axis);

    sp_text(SP_F_S, x0 + 11, y0 + 7, m == 0 ? "10ms/DIV" : (m == 1 ? "XY-VEC" : "P3-50V"), c->cal);
    draw_glass_reflection(x0 + 5, y0 + 4, c);

    /* Mode-specific center hazard */
    if (m == 0 || m == 2) {
        draw_gravity_star((float)cx, (float)cy, t, c, xmin, ymin, xmax, ymax);
        if (m == 2) {
            for (int k = 0; k < 2; k++) {
                float a = t * 1.4f + (float)k * SP_PI;
                float sx = (float)cx + sp_cos(a) * 32.0f;
                float sy = (float)cy + sp_sin(a) * 26.0f;
                for (int v = 0; v < 4; v++) {
                    float a0 = t * 2.5f + (float)v * (SP_PI * 0.5f);
                    float a1 = a0 + SP_PI * 0.5f;
                    vec_line_box(sx + sp_cos(a0) * 5.0f, sy + sp_sin(a0) * 5.0f,
                                 sx + sp_cos(a1) * 5.0f, sy + sp_sin(a1) * 5.0f,
                                 c->haz_halo, c->haz_glow, c->haz_core, xmin, ymin, xmax, ymax);
                }
            }
        }
    } else {
        /* 2 rotating wireframe asteroids for VECTREX */
        static const float ax[2] = { -6.0f, 18.0f };
        static const float ay[2] = { -16.0f, 18.0f };
        static const float ar[2] = { 12.0f, 10.0f };
        for (int k = 0; k < 2; k++) {
            float rx = (float)cx + ax[k] + sp_sin(t * 0.7f + (float)k * 2.0f) * 8.0f;
            float ry = (float)cy + ay[k] + sp_cos(t * 0.6f + (float)k * 2.0f) * 5.0f;
            for (int v = 0; v < 7; v++) {
                int vn = (v + 1) % 7;
                float r0 = ar[k] * (0.82f + 0.24f * (float)((v * 3 + k) % 3) * 0.5f);
                float r1 = ar[k] * (0.82f + 0.24f * (float)((vn * 3 + k) % 3) * 0.5f);
                float a0 = t * (k ? -0.9f : 0.8f) + (float)v * (SP_TAU / 7.0f);
                float a1 = t * (k ? -0.9f : 0.8f) + (float)vn * (SP_TAU / 7.0f);
                vec_line_box(rx + sp_cos(a0) * r0, ry + sp_sin(a0) * r0,
                             rx + sp_cos(a1) * r1, ry + sp_sin(a1) * r1,
                             c->haz_halo, c->haz_glow, c->haz_core, xmin, ymin, xmax, ymax);
            }
        }
    }

    /* Orbiting P1 & P2 vector ships exchanging plasma bolts */
    float a1 = t * 1.15f;
    float s1x = (float)(cx - 52) + sp_cos(a1) * 18.0f;
    float s1y = (float)(cy + 6)  + sp_sin(a1) * 16.0f;
    float h1  = atan2f(sp_cos(a1) * 16.0f, -sp_sin(a1) * 18.0f);

    float a2 = a1 + SP_PI;
    float s2x = (float)(cx + 52) + sp_cos(a2) * 18.0f;
    float s2y = (float)(cy - 4)  + sp_sin(a2) * 16.0f;
    float h2  = atan2f(sp_cos(a2) * 16.0f, -sp_sin(a2) * 18.0f);

    /* Bright glowing plasma bolt flying across */
    float bf = fmodf(t * 1.4f, 1.0f);
    float bx = sp_lerp(s1x + sp_cos(h1) * 12.0f, s2x, bf);
    float by = sp_lerp(s1y + sp_sin(h1) * 12.0f, s2y, bf);
    vec_line_box(bx - (s2x - s1x) * 0.08f, by - (s2y - s1y) * 0.08f, bx, by,
                 c->p1_halo, c->p1_glow, c->p1_core, xmin, ymin, xmax, ymax);

    draw_ship_vec(s1x, s1y, h1, 0, true, 0, 2, 0.0f, t,
                  c->p1_halo, c->p1_glow, c->p1_core, xmin, ymin, xmax, ymax);
    draw_ship_vec(s2x, s2y, h2, 1, true, 0, 1, (fmodf(t, 2.2f) < 0.35f) ? 0.2f : 0.0f, t,
                  c->p2_halo, c->p2_glow, c->p2_core, xmin, ymin, xmax, ymax);

    /* Subtle CRT scanline texture inside icon glass (fast 7/8 RGB565 tint) */
    for (int sy = y0 + 6; sy <= y1 - 6; sy += 2) {
        if ((unsigned)sy >= SP_H) continue;
        px_t *row = sp_fb + sy * SP_W;
        int sx0 = x0 + 7; if (sx0 < 0) sx0 = 0;
        int sx1 = x1 - 7; if (sx1 >= SP_W) sx1 = SP_W - 1;
        for (int sx = sx0; sx <= sx1; sx++) {
            px_t px = row[sx];
            row[sx] = (px_t)(px - ((px >> 3) & 0x18E3u));
        }
    }
}

/* Boot parade mascot: glowing emerald oscilloscope vector ship flying right (fixed RGB!) */
static void mascot(int x, int y, float t)
{
    float fy = (float)(y - 24) + sp_sin(t * 3.8f) * 3.5f;
    px_t halo = RGB(14, 72, 34);
    px_t glow = RGB(46, 252, 114);
    px_t core = RGB(224, 255, 232);

    /* Phosphor beam echo dots behind engine */
    for (int k = 1; k <= 3; k++) {
        int ex = x - 14 - k * 6;
        int ey = (int)lroundf(fy + sp_sin(t * 7.0f - (float)k) * 1.5f);
        sp_disc_add(ex, ey, 2, halo);
        sp_px(ex, ey, glow);
    }

    draw_ship_vec((float)x, fy, 0.0f, 0, true, 0, 2, 0.0f, t,
                  halo, glow, core, 0.0f, 0.0f, (float)(SP_W - 1), (float)(SP_H - 1));
}

/* 16-bar analog sci-fi vector synth loop: exact 64.00 quarter notes per voice */
static const sp_song_t song = {
    .bpm = 132, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 9 },
    .ch = {
        /* Voice 0: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o4 e g b >e< b g e r | d f+ a >d< a f+ d r |"
        " c e g >c< g e c r | <b >d f+ b f+ d <b r |"
        " o5 e4 d c <b4 g4 | a4 b >c< b4 r4 | g4 f+ e d4 f+4 | e4 r4 e4 r4 |"
        " o4 e b >e< b g b >e< b | d a >d< a f+ a >d< a |"
        " c g >c< g e g >c< g | <b f+ b f+ >d< b f+ r |"
        " o5 g4 f+ e d4 c4 | <b4 >c d e4 r4 | f+4 d4 <b4 >d4 | e4 r4 r2",
        /* Voice 1: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o2 e r e r b r e r | d r d r a r d r |"
        " c r c r g r c r | <b r b r >f+ r <b r |"
        " o3 e r e r g r g r | a r a r b r b r | g r g r d r d r | e r b r e r r4 |"
        " o2 e r b r e r b r | d r a r d r a r |"
        " c r g r c r g r | <b r >f+ r <b r >f+ r |"
        " o3 c r c r d r d r | e r e r g r g r | a r a r b r b r | e r <b r e4 r4",
    },
};

const sp_game_t game_scopeduel = {
    .name = "SCOPE DUEL", .sub = "CRT OSCILLOSCOPE DUEL",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "L/R: TURN   UP/A: THRUST", "B: PLASMA   DOWN: SHIELD", "FIRST TO 5 KILLS WINS" },
    .unit = " PTS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "P31", "VECTREX", "AMBER" },
    .start_mp = start_mp, .update_mp = update_mp,
};
