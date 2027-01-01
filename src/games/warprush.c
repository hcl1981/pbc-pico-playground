/* warprush.c -- GEARSHAFT: DOWN THE BRASS SHAFT (SPARKADE's WARPRUSH).
 *
 * Steampunk: a twelve-sided shaft of riveted brass rushes past; the stick
 * turns it, and the steam capsule at the bottom must slip through the gaps
 * of turning gear wheels. Every wheel passed counts; the speed climbs with
 * the time survived. The rules are WARPRUSH's.
 */
#include <math.h>
#include "../sp.h"

#define SIDES     12
#define SECTOR    (SP_TAU / SIDES)
#define Z_FAR     26.0f
#define Z_PLAYER  1.25f
#define RING_STEP 1.3f
#define NRING     20                /* ceil(Z_FAR / RING_STEP) */
#define FILL_Z    8.0f              /* nearer slices are chequered quads, farther ones discs */
#define FOCAL     134.0f            /* 0.56 * 240, as the page's 0.56 * min(w, h) */
#define CX        120
#define CY        158
#define R_IN      0.42f             /* inner radius of a barrier */
#define PAD_ANG   0.08f             /* forgiving angular margin */
#define MAXG      10
#define NPART     44
#define NSTREAK   36
#define DIE_TIME  0.8f

typedef struct {
    float base, max, ramp, roll, spacing, rot, curve;
    float bpm, jitter, flicker;
    uint16_t zap;                   /* pitch of the gate sound, percent */
    uint8_t wall_a[3], wall_b[3];   /* the plates, two in turn */
    uint8_t seam[3], rivet[3];
    uint8_t gear[3], gear_rim[3];
    uint8_t lamp[3];                /* the capsule's light */
} cfg_t;

static const cfg_t CFG[3] = {
    { 6.2f, 13.8f, 0.28f, 4.5f, 7.2f, 0.36f, 0.010f, 136, 2.4f, 16, 100,
      { 96, 66, 28 }, { 78, 52, 22 }, { 38, 22, 10 }, { 138, 98, 48 },       /* calm dark antique bronze shaft */
      { 122, 132, 152 }, { 255, 208, 78 }, { 255, 214, 120 } },              /* bright steel gear + gold rim */
    { 9.8f, 19.5f, 0.17f, 4.6f, 6.2f, 0.60f, 0.014f, 148, 3.4f, 24, 114,
      { 92, 40, 24 }, { 72, 30, 18 }, { 34, 14, 8 }, { 142, 76, 46 },        /* calm smoked dark copper shaft */
      { 130, 126, 142 }, { 255, 194, 82 }, { 255, 240, 170 } },              /* silver-iron gear + amber rim */
    { 13.8f, 25.5f, 0.24f, 5.1f, 5.3f, 1.12f, 0.019f, 160, 4.4f, 34, 130,
      { 34, 72, 62 }, { 26, 56, 48 }, { 10, 26, 22 }, { 70, 124, 104 },      /* calm deep patina verdigris shaft */
      { 214, 124, 54 }, { 255, 226, 132 }, { 255, 190, 90 } },               /* burnished copper gear + pale gold rim */
};

/* the blocked arcs of the five kinds of barrier: start and span, radians */
typedef struct { uint8_t n; float a[3][2]; } kind_t;
static const kind_t KIND[5] = {
    { 1, { { 0, SP_PI } } },                                            /* half wall */
    { 1, { { 0, SP_TAU * 0.61f } } },                                   /* arch doorway */
    { 2, { { 0, SP_PI * 0.44f }, { SP_PI, SP_PI * 0.44f } } },          /* twin blades */
    { 3, { { 0, SP_TAU * 0.14f }, { SP_TAU / 3, SP_TAU * 0.14f },
           { SP_TAU * 2 / 3, SP_TAU * 0.14f } } },                      /* turbine */
    { 1, { { 0, SP_TAU * 0.69f } } },                                   /* narrow slit */
};

typedef struct { float z, ang, rot, focus; uint16_t id; uint8_t kind, on, cleared; } gate_t;
typedef struct { float x, y, vx, vy, life; uint8_t size, white; } part_t;
typedef struct { float ang, z; } streak_t;

static const cfg_t *cfg;
static gate_t gates[MAXG];
static part_t parts[NPART];
static streak_t streaks[NSTREAK];
static int16_t pt[NRING + 2][SIDES][2];     /* the rings, projected */

static float elapsed, ambient, phase, roll, speed;
static float beat_acc, pulse, orb_zap, flash, shake, dying, banner_t, hint_t;
static int ring_base, beat_step, cleared, banner_n, mode_now;
static uint16_t next_id;
static bool dead;

/* set by draw() for proj() */
static float bend_x, bend_y;
static int off_x, off_y;

static float norm_ang(float a)
{
    a = fmodf(a, SP_TAU);
    return a < 0 ? a + SP_TAU : a;
}

static px_t scale_f(px_t c, float f)
{
    int t = (int)(f * 256.0f);
    return sp_scale(c, sp_clampi(t, 0, 256));
}

/* ---- the barriers ----------------------------------------------------------- */
static void spawn_gate(float z)
{
    for (int i = 0; i < MAXG; i++) {
        gate_t *g = &gates[i];
        if (g->on)
            continue;
        g->on = 1;
        g->cleared = 0;
        g->focus = 0.0f;
        g->id = next_id++;
        g->z = z;
        /* In NORMAL mode, ease in for the first few wheels, then ramp rotation & narrow slits up */
        int n_kinds = (mode_now == 0 && cleared < 5) ? 4 : 5;
        g->kind = (uint8_t)sp_rnd(n_kinds);
        g->ang = sp_rndf() * SP_TAU;
        float dir = sp_rndf() < 0.5f ? 1.0f : -1.0f;
        float prog = sp_clampf((float)cleared / 18.0f, 0.0f, 1.0f);
        float turn_p = (mode_now == 0) ? (g->id <= 3 ? 0.0f : sp_lerp(0.42f, 0.70f, prog)) : 0.65f;
        float rot_mul = (mode_now == 0) ? sp_lerp(0.45f, 1.15f, prog) : 1.0f;
        float turn = sp_rndf() < turn_p ? 1.0f : 0.0f;
        g->rot = turn * cfg->rot * rot_mul * (0.65f + sp_rndf() * 0.7f) * dir;
        return;
    }
}

static void start(int mode)
{
    mode_now = sp_clampi(mode, 0, 2);
    cfg = &CFG[mode_now];
    elapsed = 0;
    phase = 0;
    ring_base = 0;
    roll = 0;
    cleared = 0;
    beat_acc = 0;
    beat_step = 0;
    pulse = 0.8f;
    orb_zap = 0;
    flash = 0.28f;
    shake = 0;
    dying = 0;
    dead = false;
    banner_t = 0;
    banner_n = 0;
    hint_t = 2.8f;
    speed = cfg->base;
    next_id = 1;
    for (int i = 0; i < MAXG; i++)
        gates[i].on = 0;
    for (int i = 0; i < NPART; i++)
        parts[i].life = 0;
    for (int i = 0; i < NSTREAK; i++) {
        streaks[i].ang = sp_rndf() * SP_TAU;
        streaks[i].z = 1.5f + sp_rndf() * (Z_FAR - 2);
    }
    for (float z = 11; z <= Z_FAR + 6; z += cfg->spacing)
        spawn_gate(z);
    sp_voice(SP_WV_PULSE);                  /* brassy and nasal */
    sp_sweep(1050, 1400, 50);               /* the whistle: off we go */
    sp_tone(1400, 80);
}

static void crash(void)
{
    dead = true;
    dying = DIE_TIME;
    flash = 0.82f;
    shake = 0.42f;
    sp_snd_flush();
    sp_noise(70);                           /* crunch, and the gears grind to a halt */
    sp_sweep(260, 150, 60);
    sp_sweep(200, 110, 70);
    sp_sweep(150, 55, 220);
    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        float a = sp_rndf() * SP_TAU, v = 60 + sp_rndf() * 190;
        p->x = CX;
        p->y = CY + 0.84f * FOCAL / Z_PLAYER;
        p->vx = sp_cos(a) * v;
        p->vy = sp_sin(a) * v;
        p->life = 0.45f + sp_rndf() * 0.45f;
        p->size = (uint8_t)(1 + sp_rnd(3));
        p->white = (uint8_t)(i & 1);
    }
}

static bool update(const sp_in_t *in, float dt)
{
    ambient += dt;
    pulse = fmaxf(0, pulse - dt * 4.5f);
    orb_zap = fmaxf(0, orb_zap - dt * 6.5f);
    flash = fmaxf(0, flash - dt * 2.2f);
    shake = fmaxf(0, shake - dt);
    if (banner_t > 0) banner_t -= dt;
    if (hint_t > 0) hint_t -= dt;

    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        float k = fmaxf(0, 1 - 3.7f * dt);      /* 0.94 per frame at 60 Hz */
        p->vx *= k;
        p->vy *= k;
        p->life -= dt;
    }

    speed = dead ? 5.5f : fminf(cfg->max, cfg->base + elapsed * cfg->ramp);
    phase += speed * dt;
    while (phase >= RING_STEP) {
        phase -= RING_STEP;
        ring_base++;
    }
    for (int i = 0; i < NSTREAK; i++) {
        streak_t *s = &streaks[i];
        s->z -= speed * 1.35f * dt;
        if (s->z < 0.8f) {
            s->z = Z_FAR;
            s->ang = sp_rndf() * SP_TAU;
        }
    }

    if (dead) {                             /* the wreck drifts on for a moment */
        roll = norm_ang(roll + dt * 0.25f);
        dying -= dt;
        return dying > 0;
    }

    elapsed += dt;

    /* the beat: the furnace and the lamp breathe with it (the march keeps the pace) */
    float step = 60.0f / cfg->bpm / 4;
    beat_acc += dt;
    while (beat_acc >= step) {
        beat_acc -= step;
        if (beat_step % 4 == 0)
            pulse = 1.0f;
        beat_step++;
    }

    /* rolling: stick, or A = left and B = right */
    int dir = in->dx;
    if (!dir)
        dir = ((in->held & SP_B) ? 1 : 0) - ((in->held & SP_A) ? 1 : 0);
    roll = norm_ang(roll + (float)dir * cfg->roll * dt);

    /* the orb sits at the bottom: PI/2 on the screen */
    float me = norm_ang(SP_PI * 0.5f + roll);
    float farthest = 0;
    for (int i = 0; i < MAXG; i++) {
        gate_t *g = &gates[i];
        if (!g->on)
            continue;
        float prev = g->z;
        g->z -= speed * dt;
        g->ang = norm_ang(g->ang + g->rot * dt);
        if (g->z > farthest)
            farthest = g->z;

        if (!g->cleared && prev >= Z_PLAYER && g->z < Z_PLAYER) {
            const kind_t *k = &KIND[g->kind];
            float pad = (mode_now == 0) ? 0.115f : PAD_ANG;
            bool hit = false;
            for (int a = 0; a < k->n; a++) {
                float rel = norm_ang(me - (g->ang + k->a[a][0]));
                if (rel > pad && rel < k->a[a][1] - pad) {
                    hit = true;
                    break;
                }
            }
            if (hit) {
                crash();
                return true;
            }
            g->cleared = 1;
            cleared++;
            orb_zap = 1.0f;
            unsigned m = cfg->zap;
            sp_noise(7);                    /* clank: past a wheel */
            sp_tone(620 * m / 100, 16);
            sp_tone(415 * m / 100, 28);
            if (cleared % 25 == 0) {
                sp_sweep(990, 1320, 45); sp_tone(1320, 60);     /* two toots of the whistle */
                sp_quiet(25);
                sp_sweep(990, 1320, 45); sp_tone(1320, 100);
                flash = 0.4f;
                banner_t = 1.4f;
                banner_n = cleared;
            }
        }
        if (g->z < 0.16f)
            g->on = 0;
    }
    if (farthest < Z_FAR + 2) {
        float sp = (mode_now == 0)
            ? sp_lerp(7.4f, 6.4f, sp_clampf((speed - cfg->base) / (cfg->max - cfg->base), 0.0f, 1.0f))
            : cfg->spacing * (0.95f + speed / cfg->base * 0.16f);
        spawn_gate(fmaxf(Z_FAR, farthest + sp));
    }
    /* smooth, snappy cross-fade of focus lights onto the next active gear */
    int next_idx = -1;
    for (int i = 0; i < MAXG; i++)
        if (gates[i].on && !gates[i].cleared && gates[i].z >= Z_PLAYER - 0.1f &&
            (next_idx < 0 || gates[i].z < gates[next_idx].z))
            next_idx = i;
    for (int i = 0; i < MAXG; i++) {
        if (!gates[i].on)
            continue;
        float tgt = i == next_idx ? 1.0f : 0.0f;
        if (gates[i].focus < tgt)
            gates[i].focus = fminf(tgt, gates[i].focus + dt * 7.5f);
        else if (gates[i].focus > tgt)
            gates[i].focus = fmaxf(tgt, gates[i].focus - dt * 6.0f);
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* The look: a shaft of riveted brass plates with a furnace glowing at its
 * far end. The barriers are iron gear wheels with teeth, the player a small
 * brass steam capsule seen from behind. The wheels are spoked: only their
 * tyre is solid, between the spokes one sees the next wheel coming. */
static px_t rgb3(const uint8_t *c, int sh)      /* a colour of the tables, sh = 0 .. 256 .. */
{
    return RGB(sp_clampi(c[0] * sh >> 8, 0, 255), sp_clampi(c[1] * sh >> 8, 0, 255),
               sp_clampi(c[2] * sh >> 8, 0, 255));
}

/* a point of the shaft: (c, s) = cosine and sine of its angle on the screen */
static void proj(float c, float s, float r, float z, int16_t *o)
{
    float cz = z < 0.14f ? 0.14f : z;
    float k = FOCAL / cz;
    float x = (float)(CX + off_x) + (c * r + bend_x * cz * cz) * k;
    float y = (float)(CY + off_y) + (s * r + bend_y * cz * cz) * k;
    o[0] = (int16_t)sp_clampf(x, -4000, 4000);
    o[1] = (int16_t)sp_clampf(y, -4000, 4000);
}

static bool quad_off(const int16_t *q)
{
    return (q[0] < 0 && q[2] < 0 && q[4] < 0 && q[6] < 0) ||
           (q[0] >= SP_W && q[2] >= SP_W && q[4] >= SP_W && q[6] >= SP_W) ||
           (q[1] < 0 && q[3] < 0 && q[5] < 0 && q[7] < 0) ||
           (q[1] >= SP_H && q[3] >= SP_H && q[5] >= SP_H && q[7] >= SP_H);
}

/* smoothly fading doorway guide rail + beacon lamp (fi = 0 .. 256) */
static void rail_glow(int x0, int y0, int x1, int y1, px_t rim, px_t glow, int fi)
{
    if (fi >= 242) {
        sp_glow_line(x0, y0, x1, y1, glow);
        return;
    }
    sp_line(x0, y0, x1, y1, sp_mix(rim, glow, fi));
    if (fi > 8) {
        int dx = x1 - x0, dy = y1 - y0;
        int nx = (dy > 0 ? 1 : dy < 0 ? -1 : 0);
        int ny = (dx > 0 ? -1 : dx < 0 ? 1 : 0);
        px_t h = sp_scale(glow, (fi * 105) >> 8);
        sp_line_add(x0, y0, x1, y1, sp_scale(glow, (fi * 150) >> 8));
        sp_line_add(x0 + nx, y0 + ny, x1 + nx, y1 + ny, h);
        sp_line_add(x0 - nx, y0 - ny, x1 - nx, y1 - ny, h);
    }
}

static void beacon_lamp(int x, int y, int br, px_t glow, int fi)
{
    if (fi <= 6)
        return;
    sp_disc_add(x, y, br + 2, sp_scale(glow, (fi * 68) >> 8));
    sp_disc_add(x, y, br + 1, sp_scale(glow, (fi * 140) >> 8));
    sp_disc_add(x, y, br, sp_scale(SP_WHITE, fi));
}

/* A gear: each blocked arc is a piece of a spoked iron & brass wheel from
 * the wall to R_IN. The active next obstacle smoothly fades its lighting,
 * glowing gap-framing guide rails and beacon lamps in/out (`g->focus`). */
static void draw_gate(const gate_t *g)
{
    if (g->z < 0.16f || g->z > Z_FAR)
        return;
    float fog = sp_clampf(1 - g->z / Z_FAR, 0, 1);
    float foc = g->focus;
    int fi = sp_clampi((int)(foc * 256.0f + 0.5f), 0, 256);
    const kind_t *k = &KIND[g->kind];
    bool far_simple = foc < 0.05f && g->z > 10.5f;
    bool near = g->z < 5.5f || (foc > 0.2f && g->z < 8.5f);
    bool teeth = !far_simple && (foc > 0.05f ? g->z < 16.0f : g->z < 10.0f);
    float per = g->z > 11 ? SP_TAU / 8 : g->z > 4.5f ? SP_TAU / 10 : SP_TAU / 14;

    /* clear depth hierarchy with smooth focus cross-fade */
    int f_lo = sp_clampi(28 + (int)(fog * 124.0f), 28, 152);
    int f_hi = sp_clampi(118 + (int)(fog * 155.0f), 118, 256);
    int f = f_lo + (((f_hi - f_lo) * fi) >> 8);
    px_t soot = sp_scale(sp_th.bg, 150);
    px_t body = sp_mix(soot, rgb3(cfg->gear, 256), f);
    px_t dark = sp_mix(soot, rgb3(cfg->gear, 145), f);
    px_t deep = sp_mix(soot, rgb3(cfg->gear, 78), f);
    int rim_lo_f = f * 3 / 4, rim_hi_f = sp_clampi(f + 26, 0, 256);
    px_t rim = sp_mix(soot, rgb3(cfg->gear_rim, 256), rim_lo_f + (((rim_hi_f - rim_lo_f) * fi) >> 8));
    px_t rim_lo = sp_mix(soot, rgb3(cfg->gear_rim, 145), f);
    px_t hi = sp_mix(rim, SP_WHITE, (140 * fi) >> 8);
    px_t gate_glow = mode_now == 2 ? RGB(140, 255, 210) : RGB(255, 224, 104);

    for (int a = 0; a < k->n; a++) {
        float a0 = g->ang + k->a[a][0] - roll, span = k->a[a][1];
        int segs = (int)ceilf(span / per);
        if (segs < 2) segs = 2;
        if (segs > 13) segs = 13;
        int16_t out[14][2], in[14][2], tip[14][2], mid[14][2], hub[14][2];
        for (int i = 0; i <= segs; i++) {
            float w = a0 + span * (float)i / (float)segs;
            float c = sp_cos(w), s = sp_sin(w);
            proj(c, s, 1.0f, g->z, out[i]);
            proj(c, s, R_IN, g->z, in[i]);
            proj(c, s, R_IN + (1.0f - R_IN) * 0.32f, g->z, mid[i]);
            proj(c, s, R_IN + (1.0f - R_IN) * 0.13f, g->z, hub[i]);
            if (teeth)
                proj(c, s, R_IN - 0.095f, g->z, tip[i]);
        }
        for (int i = 0; i < segs; i++) {
            int16_t q[8] = { out[i][0], out[i][1], out[i + 1][0], out[i + 1][1],
                             teeth ? tip[i + 1][0] : in[i + 1][0], teeth ? tip[i + 1][1] : in[i + 1][1],
                             teeth ? tip[i][0] : in[i][0],         teeth ? tip[i][1] : in[i][1] };
            if (quad_off(q))
                continue;
            int16_t ty[8] = { mid[i][0], mid[i][1], mid[i + 1][0], mid[i + 1][1],
                              in[i + 1][0], in[i + 1][1], in[i][0], in[i][1] };
            /* beveled metallic tyre */
            sp_poly_fill(ty, 4, (i & 1) ? dark : body);
            /* simplified far background gears skip noisy spokes & teeth */
            if (!far_simple) {
                int16_t sx1 = (int16_t)((out[i][0] * 2 + out[i + 1][0]) / 3);
                int16_t sy1 = (int16_t)((out[i][1] * 2 + out[i + 1][1]) / 3);
                int16_t mx1 = (int16_t)((mid[i][0] * 2 + mid[i + 1][0]) / 3);
                int16_t my1 = (int16_t)((mid[i][1] * 2 + mid[i + 1][1]) / 3);
                int16_t sk[8] = { out[i][0], out[i][1], sx1, sy1, mx1, my1, mid[i][0], mid[i][1] };
                sp_poly_fill(sk, 4, (i & 1) ? body : dark);
                sp_line(out[i][0], out[i][1], mid[i][0], mid[i][1], rim);
                sp_line(out[i][0], out[i][1], out[i + 1][0], out[i + 1][1], deep);
                if (near) {
                    sp_line(mid[i][0], mid[i][1], mid[i + 1][0], mid[i + 1][1], deep);
                    sp_line(hub[i][0], hub[i][1], hub[i + 1][0], hub[i + 1][1], rim_lo);
                    sp_line(sx1, sy1, mx1, my1, deep);
                }
            }
            /* beveled gear teeth with sunlit highlight tip */
            if (teeth && !(i & 1)) {
                int16_t t0x = (int16_t)((tip[i][0] * 3 + tip[i + 1][0]) / 4);
                int16_t t0y = (int16_t)((tip[i][1] * 3 + tip[i + 1][1]) / 4);
                int16_t t1x = (int16_t)((tip[i + 1][0] * 3 + tip[i][0]) / 4);
                int16_t t1y = (int16_t)((tip[i + 1][1] * 3 + tip[i][1]) / 4);
                int16_t t[8] = { in[i][0], in[i][1], in[i + 1][0], in[i + 1][1], t1x, t1y, t0x, t0y };
                sp_poly_fill(t, 4, rim);
                if (near)
                    sp_line(t0x, t0y, t1x, t1y, hi);
            }
            /* bright highlight on inner tyre rim */
            sp_line(in[i][0], in[i][1], in[i + 1][0], in[i + 1][1], hi);
            if (near) {
                int rx = (mid[i][0] + mid[i + 1][0] + in[i][0] + in[i + 1][0]) / 4;
                int ry = (mid[i][1] + mid[i + 1][1] + in[i][1] + in[i + 1][1]) / 4;
                int rs = g->z < 3.0f ? 4 : 2;
                sp_fill(rx - rs / 2, ry - rs / 2 + 1, rs, rs, deep);
                sp_fill(rx - rs / 2, ry - rs / 2, rs, rs, rim);
                sp_px(rx - rs / 2, ry - rs / 2, hi);
            }
        }
        /* luminous doorway cut edges framing the safe open gap (smoothly faded) */
        if (fi > 4) {
            rail_glow(out[0][0], out[0][1], in[0][0], in[0][1], rim, gate_glow, fi);
            rail_glow(out[segs][0], out[segs][1], in[segs][0], in[segs][1], rim, gate_glow, fi);
            int br = g->z < 5.0f ? 3 : 2;
            beacon_lamp(in[0][0], in[0][1], br, gate_glow, fi);
            beacon_lamp(in[segs][0], in[segs][1], br, gate_glow, fi);
            if (g->z < 9.5f) {
                int mx0 = (out[0][0] + mid[0][0]) / 2, my0 = (out[0][1] + mid[0][1]) / 2;
                int mx1 = (out[segs][0] + mid[segs][0]) / 2, my1 = (out[segs][1] + mid[segs][1]) / 2;
                int mb = br - 1 > 1 ? br - 1 : 1;
                beacon_lamp(mx0, my0, mb, gate_glow, (fi * 210) >> 8);
                beacon_lamp(mx1, my1, mb, gate_glow, (fi * 210) >> 8);
            }
        } else if (fog > 0.18f) {
            sp_line(out[0][0], out[0][1], in[0][0], in[0][1], rim);
            sp_line(out[segs][0], out[segs][1], in[segs][0], in[segs][1], rim);
        }
    }
}

/* a layered warm-white puff of steam */
static void puff(int x, int y, int r, int age)  /* age 0 .. 256 */
{
    px_t c = sp_mix(RGB(252, 248, 238), RGB(144, 132, 122), age);
    px_t lo = sp_mix(c, RGB(60, 44, 34), 85);
    sp_disc(x, y + 1, r, lo);
    sp_disc(x, y, r > 2 ? r - 1 : 1, c);
    if (r >= 3 && age < 140)
        sp_px(x - 1, y - 1, SP_WHITE);
}

/* gleaming riveted copper-and-brass bathysphere steam capsule from behind */
static void capsule(int x, int y, float s, px_t lamp, float t, float burst)
{
    int r = (int)(9.5f * s);
    px_t brass = RGB(224, 168, 56), shade = RGB(126, 78, 22), deep = RGB(74, 42, 12);
    px_t lite = RGB(255, 232, 150), copper = RGB(188, 92, 42), cop_hi = RGB(238, 144, 86);
    /* animated steam exhaust puffs curling up from the brass funnel */
    for (int i = 0; i < 4; i++) {
        float u = fmodf(t * 1.85f + (float)i * 0.25f, 1.0f);
        int px_ = x + (int)(sp_sin(t * 3.2f + (float)i * 1.9f) * (2.5f + 3.0f * u));
        int py_ = y - r - 6 - (int)(u * 19 * s);
        puff(px_, py_, 2 + (int)(u * 4.0f * s), (int)(u * 256));
    }
    if (burst > 0.05f) {                    /* twin side steam vents hiss after clearing a gear */
        int d = r + 5 + (int)((1 - burst) * 14);
        puff(x - d, y + 1, 2 + (int)(burst * 4), (int)((1 - burst) * 256));
        puff(x + d, y + 1, 2 + (int)(burst * 4), (int)((1 - burst) * 256));
    }
    /* riveted brass/copper stabilizer fins */
    sp_tri(x - r - 6, y + r, x - r + 2, y, x - r + 3, y + r, copper);
    sp_line(x - r - 6, y + r, x - r + 2, y, cop_hi);
    sp_tri(x + r + 6, y + r, x + r - 2, y, x + r - 3, y + r, copper);
    sp_line(x + r + 6, y + r, x + r - 2, y, cop_hi);
    /* brass exhaust funnel with flared copper collar */
    sp_fill(x - 2, y - r - 5, 5, 7, deep);
    sp_fill(x - 1, y - r - 5, 2, 7, brass);
    sp_bevel(x - 3, y - r - 6, 7, 3, copper, 75);
    /* shaded curved bathysphere dome */
    sp_disc(x, y, r, deep);
    sp_disc(x, y, r - 1, shade);
    sp_disc(x - 1, y - 1, r - 2, brass);
    /* bright metallic specular crescent & equator rivets */
    sp_fill(x - r / 2 - 1, y - r / 2 - 1, 4, 2, lite);
    sp_px(x - r / 2, y - r / 2 - 2, SP_WHITE);
    sp_px(x - r + 2, y + 1, lite);
    sp_px(x + r - 3, y + 1, lite);
    /* bolted copper bezel & glowing cyan/glass porthole with specular glint */
    int pr = r / 2 + 1;
    sp_disc(x, y + 1, pr + 1, deep);
    sp_disc(x, y + 1, pr, copper);
    px_t glass = sp_mix(RGB(72, 224, 244), lamp, 105);
    sp_disc(x, y + 1, pr - 1 > 1 ? pr - 1 : 1, glass);
    sp_disc(x - 1, y, pr - 2 > 1 ? pr - 2 : 1, sp_mix(glass, SP_WHITE, 120));
    sp_px(x - 2, y - 1, SP_WHITE);
}

static void draw(void)
{
    const uint8_t *wa = cfg->wall_a, *wb = cfg->wall_b;

    bend_x = (sp_sin(ambient * 0.42f) + sp_sin(ambient * 0.19f) * 0.5f) * cfg->curve;
    bend_y = sp_cos(ambient * 0.31f) * cfg->curve * 0.8f;
    off_x = off_y = 0;
    if (shake > 0) {
        float m = 7.0f * shake / 0.42f;
        off_x = (int)sp_rnd_range(-m, m);
        off_y = (int)sp_rnd_range(-m, m);
    }

    sp_clear(sp_th.bg);

    /* the rings: boundary k lies at z = k * RING_STEP - phase */
    float cs[SIDES], sn[SIDES], fogk[NRING + 2];
    for (int s = 0; s < SIDES; s++) {
        cs[s] = sp_cos((float)s * SECTOR - roll);
        sn[s] = sp_sin((float)s * SECTOR - roll);
    }
    for (int k = 0; k <= NRING + 1; k++) {
        float z = fmaxf(0.4f, (float)k * RING_STEP - phase);
        fogk[k] = sp_clampf(1 - z / Z_FAR, 0, 1);
        for (int s = 0; s < SIDES; s++)
            proj(cs[s], sn[s], 1.0f, z, pt[k][s]);
    }

    /* Radial shaded brass-and-copper shaft plates with metallic sheen */
    for (int r = 0; r <= NRING; r++) {
        float z = fmaxf(0.4f, (float)r * RING_STEP - phase);
        float fog = fogk[r];
        if (fog <= 0.01f)
            break;
        int sh = (int)((0.16f + fog * fog * 1.02f) * 256.0f);
        if (z < FILL_Z) {
            for (int s = 0; s < SIDES; s++) {
                int s1 = s + 1 == SIDES ? 0 : s + 1;
                const uint8_t *w = ((s + ring_base + r) & 1) ? wb : wa;
                int16_t q[8] = { pt[r + 1][s][0], pt[r + 1][s][1], pt[r + 1][s1][0], pt[r + 1][s1][1],
                                 pt[r][s1][0], pt[r][s1][1], pt[r][s][0], pt[r][s][1] };
                if (quad_off(q))
                    continue;
                /* warm light from capsule below + subtle metallic sheen on upper-left plates */
                float ny = (sn[s] + sn[s1]) * 0.5f;
                float sheen = ny < -0.35f ? 0.14f : ny > 0.35f ? 0.16f : 0.0f;
                int lite = sh + (int)((ny * 0.11f + sheen) * (float)sh);
                sp_poly_fill(q, 4, rgb3(w, lite));
            }
        } else {
            const uint8_t *w = ((ring_base + r) & 1) ? wb : wa;
            sp_poly_fill(&pt[r][0][0], SIDES, rgb3(w, sh));
        }
    }
    sp_poly_fill(&pt[NRING + 1][0][0], SIDES, sp_scale(sp_th.bg, 95));

    /* deep warm furnace/boiler glow radiating from the central vanishing point */
    {
        int16_t h[2];
        proj(0, 0, 0, Z_FAR, h);
        px_t fire_out = mode_now == 2 ? RGB(110, 210, 150) : RGB(255, 96, 20);
        px_t fire_mid = mode_now == 2 ? RGB(180, 255, 200) : RGB(255, 168, 44);
        sp_disc_add(h[0], h[1], 24, sp_scale(fire_out, 42 + (int)(pulse * 26)));
        sp_disc_add(h[0], h[1], 12, sp_scale(fire_mid, 105 + (int)(pulse * 55)));
        sp_disc_add(h[0], h[1], 5, sp_scale(RGB(255, 246, 206), 160 + (int)(pulse * 65)));
    }

    /* dark panel seams, subtle metallic rim sheen, and riveted bolt dots */
    for (int k = 12; k >= 1; k--) {
        float fog = fogk[k];
        if (fog <= 0.08f)
            continue;
        int sh = (int)((0.16f + fog * fog) * 256.0f);
        px_t c = rgb3(cfg->seam, sh);
        if (pt[k][0][0] != pt[k][SIDES / 2][0] || pt[k][0][1] != pt[k][SIDES / 2][1])
            sp_poly(&pt[k][0][0], SIDES, c);
        if (fog > 0.50f)
            for (int s = 0; s < SIDES; s++)
                sp_line(pt[k][s][0], pt[k][s][1], pt[k - 1][s][0], pt[k - 1][s][1], c);
        if (fog > 0.72f) {
            px_t rv = rgb3(cfg->rivet, sh), rs = rgb3(cfg->seam, sh * 3 / 4);
            int big = fog > 0.88f ? 3 : 2;
            for (int s = 0; s < SIDES; s++) {
                int s1 = s + 1 == SIDES ? 0 : s + 1;
                for (int j = 1; j <= 2; j++) {
                    int ex = (pt[k][s][0] * (3 - j) + pt[k][s1][0] * j) / 3;
                    int ey = (pt[k][s][1] * (3 - j) + pt[k][s1][1] * j) / 3;
                    int fx = (pt[k - 1][s][0] * (3 - j) + pt[k - 1][s1][0] * j) / 3;
                    int fy = (pt[k - 1][s][1] * (3 - j) + pt[k - 1][s1][1] * j) / 3;
                    int x = ex + (fx - ex) / 7, y = ey + (fy - ey) / 7;
                    if (x < -3 || x > SP_W || y < -3 || y > SP_H)
                        continue;
                    sp_fill(x, y + 1, big, big, rs);
                    sp_fill(x, y, big, big - 1 > 0 ? big - 1 : 1, rv);
                }
            }
        }
    }

    /* gears, far to near */
    {
        uint8_t done[MAXG] = { 0 };
        for (;;) {
            int best = -1;
            for (int i = 0; i < MAXG; i++)
                if (gates[i].on && !done[i] && (best < 0 || gates[i].z > gates[best].z))
                    best = i;
            if (best < 0)
                break;
            done[best] = 1;
            draw_gate(&gates[best]);
        }
    }

    /* subtle rising/rushing steam wisps along the brass walls */
    for (int i = 0; i < NSTREAK; i++) {
        const streak_t *s = &streaks[i];
        float c = sp_cos(s->ang - roll), n = sp_sin(s->ang - roll);
        int16_t p0[2], p1[2];
        proj(c, n, 0.88f, s->z, p0);
        proj(c, n, 0.88f, fmaxf(0.4f, s->z - 1.3f), p1);
        float a = (1 - s->z / Z_FAR) * 0.55f;
        sp_line_add(p0[0], p0[1], p1[0], p1[1], scale_f(RGB(255, 240, 214), a));
        if ((i & 7) == 0 && s->z < 9.0f)
            sp_disc_add(p1[0], p1[1], 3, scale_f(RGB(220, 200, 180), a * 0.45f));
    }

    /* the bathysphere steam capsule */
    if (!dead) {
        int16_t o[2];
        proj(0, 1, 0.84f, Z_PLAYER, o);
        sp_disc_add(o[0], o[1], (int)(17 + pulse * 3), sp_scale(rgb3(cfg->lamp, 256), 38));
        capsule(o[0], o[1], 1.0f, rgb3(cfg->lamp, 205 + (int)(pulse * 50)), ambient, orb_zap);
    }

    /* what flies off in a crash: bits of brass and bolts */
    for (int i = 0; i < NPART; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        int sz = p->size + 1;
        px_t c = p->white ? RGB(255, 232, 150) : RGB(200, 110, 50);
        sp_fill((int)p->x + off_x, (int)p->y + off_y, sz, sz, sp_mix(sp_th.bg, c, sp_clampi((int)(p->life * 500), 0, 256)));
    }

    if (flash > 0.008f)
        sp_fill_add(0, 0, SP_W, SP_H, scale_f(RGB(255, 240, 214), flash));

    int tenths = (int)(speed / cfg->base * 10.0f + 0.5f);
    if (dead)
        tenths = (int)(fminf(cfg->max, cfg->base + elapsed * cfg->ramp) / cfg->base * 10.0f + 0.5f);
    sp_hud_row("GEARS", sp_fmt("%d", cleared), "STEAM", sp_fmt("%d.%dx", tenths / 10, tenths % 10), NULL, NULL);
    if (banner_t > 0)
        sp_banner(SP_W / 2, 48, sp_fmt("%d GEARS!", banner_n), SP_WHITE);
    else if (hint_t > 0 && !dead)
        sp_banner(SP_W / 2, 48, "< TURN THE SHAFT >", sp_th.bright);
}

static int32_t score(void) { return cleared; }
static const char *verdict(void) { return "JAMMED!"; }

/* clip a convex polygon to [x0, x1] x [y0, y1] for the 200 x 100 launcher card */
static int icon_clip(const int16_t *in, int n, int x0, int y0, int x1, int y1, int16_t *out)
{
    int16_t buf[2][2 * 24];
    if (n > 20) n = 20;
    for (int i = 0; i < 2 * n; i++) buf[0][i] = in[i];
    int cur = 0;
    for (int pass = 0; pass < 4 && n >= 3; pass++) {
        const int16_t *src = buf[cur];
        int16_t *dst = buf[cur ^ 1];
        int lim = pass == 0 ? y0 : pass == 1 ? y1 : pass == 2 ? x0 : x1;
        bool horiz = pass >= 2, hi = (pass & 1) != 0;
        int m = 0;
        for (int i = 0; i < n && m < 23; i++) {
            int ax = src[2 * i], ay = src[2 * i + 1];
            int bx = src[2 * ((i + 1) % n)], by = src[2 * ((i + 1) % n) + 1];
            int av = horiz ? ax : ay, bv = horiz ? bx : by;
            bool ain = hi ? av <= lim : av >= lim, bin = hi ? bv <= lim : bv >= lim;
            if (ain) { dst[2 * m] = (int16_t)ax; dst[2 * m + 1] = (int16_t)ay; m++; }
            if (ain != bin && bv != av && m < 23) {
                int ix, iy;
                if (horiz) { ix = lim; iy = ay + (by - ay) * (lim - ax) / (bx - ax); }
                else       { iy = lim; ix = ax + (bx - ax) * (lim - ay) / (by - ay); }
                dst[2 * m] = (int16_t)ix; dst[2 * m + 1] = (int16_t)iy; m++;
            }
        }
        n = m;
        cur ^= 1;
    }
    for (int i = 0; i < 2 * n; i++) out[i] = buf[cur][i];
    return n;
}

/* clip a segment to [x0, x1] x [y0, y1] (Liang-Barsky) */
static bool icon_clip_line(int *ax, int *ay, int *bx, int *by, int x0, int y0, int x1, int y1)
{
    float t0 = 0.0f, t1 = 1.0f;
    float dx = (float)(*bx - *ax), dy = (float)(*by - *ay);
    float p[4] = { -dx, dx, -dy, dy };
    float q[4] = { (float)(*ax - x0), (float)(x1 - *ax), (float)(*ay - y0), (float)(y1 - *ay) };
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0.0f) {
            if (q[i] < 0.0f) return false;
        } else {
            float r = q[i] / p[i];
            if (p[i] < 0.0f) { if (r > t1) return false; if (r > t0) t0 = r; }
            else             { if (r < t0) return false; if (r < t1) t1 = r; }
        }
    }
    int nx0 = *ax + (int)(dx * t0), ny0 = *ay + (int)(dy * t0);
    int nx1 = *ax + (int)(dx * t1), ny1 = *ay + (int)(dy * t1);
    *ax = nx0; *ay = ny0; *bx = nx1; *by = ny1;
    return true;
}

static void icon_line(int x0, int y0, int x1, int y1, int lx0, int ly0, int lx1, int ly1, px_t c, bool glow)
{
    if (!icon_clip_line(&x0, &y0, &x1, &y1, lx0, ly0, lx1, ly1))
        return;
    if (glow) sp_glow_line(x0, y0, x1, y1, c);
    else      sp_line(x0, y0, x1, y1, c);
}

static void icon_rail(int x0, int y0, int x1, int y1, int lx0, int ly0, int lx1, int ly1,
                      px_t rim, px_t glow, int fi)
{
    int pad = fi > 8 ? 2 : 0;
    if (!icon_clip_line(&x0, &y0, &x1, &y1, lx0 + pad, ly0 + pad, lx1 - pad, ly1 - pad))
        return;
    rail_glow(x0, y0, x1, y1, rim, glow, fi);
}

static const sp_pal_t pal[3];

/* draw one clipped gear wheel inside the 200 x 100 launcher card — exact gameplay styling */
static void icon_gear(int vx, int vy, int x0, int y0, int x1, int y1, float focal,
                      float z, float ang, int kind_i, float foc, const cfg_t *cf, int m)
{
    if (z < 0.16f || z > 18.0f)
        return;
    float r = focal / z;
    float fog = sp_clampf(1.0f - z / 18.0f, 0.0f, 1.0f);
    int fi = sp_clampi((int)(foc * 256.0f + 0.5f), 0, 256);
    bool far_simple = foc < 0.05f && z > 8.5f;
    bool near = z < 5.5f || (foc > 0.2f && z < 6.5f);
    int f_lo = sp_clampi(28 + (int)(fog * 124.0f), 28, 152);
    int f_hi = sp_clampi(118 + (int)(fog * 155.0f), 118, 256);
    int f = f_lo + (((f_hi - f_lo) * fi) >> 8);
    px_t soot = sp_scale(sp_th.bg, 150);
    px_t body = sp_mix(soot, rgb3(cf->gear, 256), f);
    px_t dark = sp_mix(soot, rgb3(cf->gear, 145), f);
    px_t deep = sp_mix(soot, rgb3(cf->gear, 78), f);
    int rim_lo_f = f * 3 / 4, rim_hi_f = sp_clampi(f + 26, 0, 256);
    px_t rim = sp_mix(soot, rgb3(cf->gear_rim, 256), rim_lo_f + (((rim_hi_f - rim_lo_f) * fi) >> 8));
    px_t hi = sp_mix(rim, SP_WHITE, (140 * fi) >> 8);
    px_t glow = m == 2 ? RGB(140, 255, 210) : RGB(255, 224, 104);

    const kind_t *kd = &KIND[kind_i % 5];
    int16_t o[14][2], md_[14][2], in[14][2], tip[14][2], q[2 * 24];
    for (int a = 0; a < kd->n; a++) {
        float a0 = ang + kd->a[a][0], span = kd->a[a][1];
        int segs = span > SP_PI * 1.1f ? 10 : span > SP_PI * 0.6f ? 8 : 4;
        for (int i = 0; i <= segs; i++) {
            float w = a0 + span * (float)i / (float)segs;
            float c = sp_cos(w), s = sp_sin(w);
            o[i][0] = (int16_t)((float)vx + c * r);
            o[i][1] = (int16_t)((float)vy + s * r);
            md_[i][0] = (int16_t)((float)vx + c * r * (R_IN + (1.0f - R_IN) * 0.32f));
            md_[i][1] = (int16_t)((float)vy + s * r * (R_IN + (1.0f - R_IN) * 0.32f));
            in[i][0] = (int16_t)((float)vx + c * r * R_IN);
            in[i][1] = (int16_t)((float)vy + s * r * R_IN);
            tip[i][0] = (int16_t)((float)vx + c * r * (R_IN - 0.095f));
            tip[i][1] = (int16_t)((float)vy + s * r * (R_IN - 0.095f));
        }
        for (int i = 0; i < segs; i++) {
            int16_t ty[8] = { md_[i][0], md_[i][1], md_[i + 1][0], md_[i + 1][1],
                              in[i + 1][0], in[i + 1][1], in[i][0], in[i][1] };
            int mc = icon_clip(ty, 4, x0, y0, x1, y1, q);
            if (mc >= 3)
                sp_poly_fill(q, mc, (i & 1) ? dark : body);
            if (!far_simple) {
                int16_t sx1 = (int16_t)((o[i][0] * 2 + o[i + 1][0]) / 3);
                int16_t sy1 = (int16_t)((o[i][1] * 2 + o[i + 1][1]) / 3);
                int16_t mx1 = (int16_t)((md_[i][0] * 2 + md_[i + 1][0]) / 3);
                int16_t my1 = (int16_t)((md_[i][1] * 2 + md_[i + 1][1]) / 3);
                int16_t sk[8] = { o[i][0], o[i][1], sx1, sy1, mx1, my1, md_[i][0], md_[i][1] };
                mc = icon_clip(sk, 4, x0, y0, x1, y1, q);
                if (mc >= 3)
                    sp_poly_fill(q, mc, (i & 1) ? body : dark);
                icon_line(o[i][0], o[i][1], md_[i][0], md_[i][1], x0, y0, x1, y1, rim, false);
                icon_line(o[i][0], o[i][1], o[i + 1][0], o[i + 1][1], x0, y0, x1, y1, deep, false);
                if (near) {
                    icon_line(md_[i][0], md_[i][1], md_[i + 1][0], md_[i + 1][1], x0, y0, x1, y1, deep, false);
                    icon_line(sx1, sy1, mx1, my1, x0, y0, x1, y1, deep, false);
                }
                if (!(i & 1)) {
                    int16_t t0x = (int16_t)((tip[i][0] * 3 + tip[i + 1][0]) / 4);
                    int16_t t0y = (int16_t)((tip[i][1] * 3 + tip[i + 1][1]) / 4);
                    int16_t t1x = (int16_t)((tip[i + 1][0] * 3 + tip[i][0]) / 4);
                    int16_t t1y = (int16_t)((tip[i + 1][1] * 3 + tip[i][1]) / 4);
                    int16_t tb[8] = { in[i][0], in[i][1], in[i + 1][0], in[i + 1][1], t1x, t1y, t0x, t0y };
                    mc = icon_clip(tb, 4, x0, y0, x1, y1, q);
                    if (mc >= 3)
                        sp_poly_fill(q, mc, rim);
                    if (near)
                        icon_line(t0x, t0y, t1x, t1y, x0, y0, x1, y1, hi, false);
                }
            }
            icon_line(in[i][0], in[i][1], in[i + 1][0], in[i + 1][1], x0, y0, x1, y1, hi, false);
            if (near) {
                int rx = (md_[i][0] + md_[i + 1][0] + in[i][0] + in[i + 1][0]) / 4;
                int ry = (md_[i][1] + md_[i + 1][1] + in[i][1] + in[i + 1][1]) / 4;
                if (rx >= x0 + 2 && rx <= x1 - 2 && ry >= y0 + 2 && ry <= y1 - 2) {
                    sp_fill(rx - 1, ry - 1, 2, 2, rim);
                    sp_px(rx - 1, ry - 1, hi);
                }
            }
        }
        /* luminous doorway cut rails + beacon lamps framing the safe open gap (smoothly faded) */
        if (fi > 4) {
            icon_rail(o[0][0], o[0][1], in[0][0], in[0][1], x0, y0, x1, y1, rim, glow, fi);
            icon_rail(o[segs][0], o[segs][1], in[segs][0], in[segs][1], x0, y0, x1, y1, rim, glow, fi);
            int br = z < 3.6f ? 2 : 1;
            int pad = br + 3;
            for (int e = 0; e <= segs; e += segs)
                if (in[e][0] >= x0 + pad && in[e][0] <= x1 - pad && in[e][1] >= y0 + pad && in[e][1] <= y1 - pad)
                    beacon_lamp(in[e][0], in[e][1], br, glow, fi);
        } else if (fog > 0.16f) {
            icon_line(o[0][0], o[0][1], in[0][0], in[0][1], x0, y0, x1, y1, rim, false);
            icon_line(o[segs][0], o[segs][1], in[segs][0], in[segs][1], x0, y0, x1, y1, rim, false);
        }
    }
}

/* the card: exact miniature of live GEARSHAFT gameplay, smoothly steering into
 * every glowing doorway gap so the steam pod ALWAYS slips cleanly through! */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const cfg_t *cf = &CFG[m];
    const int x0 = cx - 99, y0 = cy - 49, x1 = cx + 99, y1 = cy + 49;
    const int vx = cx, vy = cy - 6;
    const float focal = 72.0f;                  /* proportional to gameplay FOCAL=134 */
    const float spacing = 6.0f;

    sp_fill(x0, y0, x1 - x0 + 1, y1 - y0 + 1, sp_th.bg);

    /* seamless cycle: each gear approaches from z = 7.25 -> 1.25 (Z_PLAYER),
     * then glides past from 1.25 -> 0.5 while the next gear promotes seamlessly! */
    float rate = 0.56f;
    float u = fmodf(t * rate, 1.0f);
    int cyc = (int)floorf(t * rate);

    /* gap center angle inside each KIND[0..3] so we can align the open doorway
     * squarely to straight-down (+PI/2) before every pass — zero collisions ever! */
    static const float gap_mid[4] = {
        1.50f * SP_PI,                          /* KIND 0: open [PI, 2PI] */
        0.805f * SP_TAU,                        /* KIND 1: open [0.61*TAU, TAU] */
        0.72f * SP_PI,                          /* KIND 2: open [0.44*PI, PI] */
        0.2367f * SP_TAU,                       /* KIND 3: open [0.14*TAU, 0.333*TAU] */
    };
    static const uint8_t seq_k[4] = { 1, 2, 0, 3 };
    static const float seq_off[4] = { 0.55f, -0.52f, 0.44f, -0.58f };

    float prev_off = seq_off[(cyc + 3) & 3];
    float cur_off  = seq_off[cyc & 3];
    float next_off = seq_off[(cyc + 1) & 3];
    /* smooth steering: aligns open doorway to +PI/2 by u = 0.58, well before capsule! */
    float st = sp_clampf(u / 0.58f, 0.0f, 1.0f);
    st = st * st * (3.0f - 2.0f * st);
    float cam_roll = prev_off + (cur_off - prev_off) * st;

    /* 12-sided perspective shaft identical to gameplay draw() */
    float zstep = 1.3f;
    float fphase = fmodf(t * rate * spacing, zstep);
    int rbase = (int)floorf(t * rate * spacing / zstep);
    enum { IR = 14 };
    int16_t ring[IR + 1][SIDES][2], q[2 * 24];
    float rz[IR + 1], cs[SIDES], sn[SIDES];
    for (int s = 0; s < SIDES; s++) {
        cs[s] = sp_cos((float)s * SECTOR - cam_roll);
        sn[s] = sp_sin((float)s * SECTOR - cam_roll);
    }
    for (int k = 0; k <= IR; k++) {
        float z = fmaxf(0.45f, (float)k * zstep - fphase);
        rz[k] = z;
        float r = focal / z;
        for (int s = 0; s < SIDES; s++) {
            ring[k][s][0] = (int16_t)((float)vx + cs[s] * r);
            ring[k][s][1] = (int16_t)((float)vy + sn[s] * r);
        }
    }
    for (int k = 0; k < IR; k++) {
        float fog = sp_clampf(1.0f - rz[k] / 18.0f, 0.0f, 1.0f);
        if (fog <= 0.01f) break;
        int sh = (int)((0.16f + fog * fog * 1.02f) * 256.0f);
        for (int s = 0; s < SIDES; s++) {
            int s1 = s + 1 == SIDES ? 0 : s + 1;
            const uint8_t *wp = ((s + rbase + k) & 1) ? cf->wall_b : cf->wall_a;
            int16_t quad[8] = { ring[k + 1][s][0], ring[k + 1][s][1], ring[k + 1][s1][0], ring[k + 1][s1][1],
                                ring[k][s1][0], ring[k][s1][1], ring[k][s][0], ring[k][s][1] };
            int mc = icon_clip(quad, 4, x0, y0, x1, y1, q);
            if (mc >= 3) {
                float ny = (sn[s] + sn[s1]) * 0.5f;
                float sheen = ny < -0.35f ? 0.14f : ny > 0.35f ? 0.16f : 0.0f;
                int lite = sh + (int)((ny * 0.11f + sheen) * (float)sh);
                sp_poly_fill(q, mc, rgb3(wp, lite > 256 ? 256 : lite));
            }
        }
    }
    /* compact warm furnace glow at the far vanishing point (matching gameplay proportions) */
    sp_disc(vx, vy, 5, sp_scale(sp_th.bg, 95));
    px_t fout = m == 2 ? RGB(110, 210, 150) : RGB(255, 96, 20);
    px_t fmid = m == 2 ? RGB(180, 255, 200) : RGB(255, 168, 44);
    sp_disc_add(vx, vy, 14, sp_scale(fout, 46));
    sp_disc_add(vx, vy, 7, sp_scale(fmid, 115));
    sp_disc_add(vx, vy, 3, RGB(255, 246, 206));

    /* panel seams + subtle rivets on nearest rings */
    for (int k = 10; k >= 1; k--) {
        float fog = sp_clampf(1.0f - rz[k] / 18.0f, 0.0f, 1.0f);
        if (fog <= 0.10f) continue;
        int sh = (int)((0.16f + fog * fog) * 256.0f);
        px_t sc = rgb3(cf->seam, sh);
        for (int s = 0; s < SIDES; s++) {
            int s1 = s + 1 == SIDES ? 0 : s + 1;
            icon_line(ring[k][s][0], ring[k][s][1], ring[k][s1][0], ring[k][s1][1], x0, y0, x1, y1, sc, false);
            if (fog > 0.45f)
                icon_line(ring[k][s][0], ring[k][s][1], ring[k - 1][s][0], ring[k - 1][s][1], x0, y0, x1, y1, sc, false);
            if (fog > 0.72f) {
                int rx = (ring[k][s][0] + ring[k][s1][0]) / 2;
                int ry = (ring[k][s][1] + ring[k][s1][1]) / 2;
                if (rx >= x0 + 2 && rx <= x1 - 2 && ry >= y0 + 2 && ry <= y1 - 2)
                    sp_fill(rx, ry, 2, 1, rgb3(cf->rivet, sh));
            }
        }
    }

    /* gears drawn far to near:
     * g_far (z = 13.25 -> 7.25): muted upcoming gear behind
     * g_cur (z =  7.25 -> 1.25): active next gear with glowing doorway aligned to +PI/2!
     * g_pass (z = 1.25 -> 0.45): just-cleared gear gliding smoothly past camera edges! */
    int kp = seq_k[(cyc + 3) & 3], k0 = seq_k[cyc & 3], k1 = seq_k[(cyc + 1) & 3];
    float ap = SP_PI * 0.5f + prev_off - gap_mid[kp] - cam_roll;
    float a0 = SP_PI * 0.5f + cur_off  - gap_mid[k0] - cam_roll;
    float a1 = SP_PI * 0.5f + next_off - gap_mid[k1] - cam_roll;
    float z_cur  = Z_PLAYER + (1.0f - u) * spacing;
    float z_far  = z_cur + spacing;
    float z_pass = z_cur - spacing;

    /* smooth fast cross-fade of focus lights as one gear clears and the next takes over */
    float fc = sp_clampf(u / 0.11f, 0.0f, 1.0f);
    float foc_cur = fc * fc * (3.0f - 2.0f * fc);
    float fp = sp_clampf(1.0f - u / 0.12f, 0.0f, 1.0f);
    float foc_pass = fp * fp * (3.0f - 2.0f * fp);

    icon_gear(vx, vy, x0, y0, x1, y1, focal, z_far, a1, k1, 0.0f, cf, m);
    icon_gear(vx, vy, x0, y0, x1, y1, focal, z_cur, a0, k0, foc_cur, cf, m);
    if (z_pass > 0.16f)
        icon_gear(vx, vy, x0, y0, x1, y1, focal, z_pass, ap, kp, foc_pass, cf, m);

    /* rushing speed streaks */
    for (int i = 0; i < 8; i++) {
        uint32_t h = sp_hash((uint32_t)i * 7919u + 13u);
        float ang = (float)(h & 255) * (SP_TAU / 256.0f) - cam_roll;
        float sz = 14.0f - fmodf(t * 6.5f + (float)i * 1.7f, 13.0f);
        float c = sp_cos(ang), s = sp_sin(ang);
        int sx0 = vx + (int)(c * (focal * 0.88f / sz)), sy0 = vy + (int)(s * (focal * 0.88f / sz));
        int sx1 = vx + (int)(c * (focal * 0.88f / fmaxf(0.55f, sz - 1.2f)));
        int sy1 = vy + (int)(s * (focal * 0.88f / fmaxf(0.55f, sz - 1.2f)));
        icon_line(sx0, sy0, sx1, sy1, x0, y0, x1, y1,
                  sp_scale(RGB(255, 240, 214), (int)((1.0f - sz / 15.0f) * 140.0f)), false);
    }

    /* gleaming gameplay steam capsule at bottom + side steam vent hiss right after passing a gear! */
    int pod_y = vy + (int)(0.74f * focal / Z_PLAYER);
    float hiss = u < 0.22f ? (1.0f - u / 0.22f) : 0.0f;
    sp_disc_add(vx, pod_y, 12, sp_scale(rgb3(cf->lamp, 256), 36));
    capsule(vx, pod_y, 0.72f, rgb3(cf->lamp, 225), t, hiss);
}

/* for the start parade: gleaming brass steam pod chugging right with steam puffs (no sp_th) */
static void mascot(int x, int y, float t)
{
    int bob = (int)(sp_sin(t * 7.0f) * 2.0f);
    int cy = y - 16 + bob;
    px_t brass = RGB(226, 170, 58), shade = RGB(126, 78, 22), deep = RGB(72, 42, 12);
    px_t lite = RGB(255, 232, 152), copper = RGB(188, 92, 42);
    /* steam puffs trailing up and left */
    for (int i = 0; i < 3; i++) {
        float u = fmodf(t * 2.0f + (float)i * 0.33f, 1.0f);
        puff(x - 4 - (int)(u * 18), cy - 16 - (int)(u * 12), 2 + (int)(u * 3.5f), (int)(u * 256));
    }
    /* brass smokestack on top */
    sp_fill(x - 4, cy - 15, 5, 7, shade);
    sp_fill(x - 3, cy - 15, 2, 7, brass);
    sp_bevel(x - 5, cy - 17, 7, 3, copper, 75);
    /* rear exhaust thruster & copper lower skid */
    sp_fill(x - 13, cy - 3, 4, 6, copper);
    sp_fill(x - 10, cy + 9, 20, 3, deep);
    sp_fill(x - 9, cy + 9, 18, 1, brass);
    /* gleaming riveted spherical brass pod */
    sp_disc(x, cy, 10, deep);
    sp_disc(x, cy, 9, shade);
    sp_disc(x + 1, cy - 1, 8, brass);
    sp_fill(x - 3, cy - 7, 5, 2, lite);
    sp_px(x - 2, cy - 8, SP_WHITE);
    /* glowing cyan glass porthole facing forward-right */
    sp_disc(x + 4, cy - 1, 5, copper);
    sp_disc(x + 4, cy - 1, 3, RGB(78, 226, 248));
    sp_px(x + 5, cy - 2, SP_WHITE);
    /* brass rivets */
    sp_px(x - 5, cy, lite);
    sp_px(x - 4, cy + 4, lite);
}

#ifdef SP_HOST
/* for the self-playing test: the roll, the speed, and the next barrier */
bool warprush_peek(float *roll_out, float *speed_out, float *rollspeed, float *z, float *ang, float *rot, int *kind)
{
    const gate_t *best = NULL;
    for (int i = 0; i < MAXG; i++)
        if (gates[i].on && !gates[i].cleared && gates[i].z >= Z_PLAYER && (!best || gates[i].z < best->z))
            best = &gates[i];
    *roll_out = roll;
    *speed_out = speed;
    *rollspeed = cfg ? cfg->roll : 1;
    if (!best || dead)
        return false;
    *z = best->z - Z_PLAYER;
    *ang = best->ang;
    *rot = best->rot;
    *kind = best->kind;
    return true;
}
#endif

/* polished brass, copper in the furnace's glow, old shafts green with verdigris */
static const sp_pal_t pal[3] = {
    /* accent            bright             bg              bg2 */
    { { 232, 172, 62 },  { 255, 234, 176 }, { 20, 12, 5 },  { 54, 34, 14 } },
    { { 240, 112, 52 },  { 255, 216, 184 }, { 22, 8, 4 },   { 62, 24, 12 } },
    { { 96, 204, 166 },  { 206, 255, 234 }, { 5, 15, 13 },  { 16, 46, 40 } },
};

/* a clockwork march in A minor: the bass ticks and tocks (8 bars) */
static const sp_song_t song = {
    .bpm = 136, .wave = { SP_WV_PULSE, SP_WV_THIN }, .vol = { 9, 8 },
    .ch = {
        "l8 o4 a4 >c e< a4 >c e< | b4 >d f< b4 >d4< | >c4 e g e4 c4< | b4 g+ b >e2< |"
        " a4 >c e< a4 >c e< | >f4 e d c4 <b4 | a4 >c< b a4 g+4 | a2 r4 >e4<",
        "l8 o3 a r >e< r a r >e< r | e r b r e r b r | c r g r c r g r | e r b r e r g+ r |"
        " a r >e< r a r >e< r | d r a r d r a r | a r >e< r e r b r | a r >e< r a4 r4",
    },
};

const sp_game_t game_warprush = {
    .name = "GEARSHAFT", .sub = "DOWN THE BRASS SHAFT",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "STICK LEFT/RIGHT: TURN SHAFT", "OR A = LEFT, B = RIGHT", "SLIP THROUGH THE GEARS" },
    .unit = " GEARS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
