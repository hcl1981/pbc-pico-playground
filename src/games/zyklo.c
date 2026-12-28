/* zyklo.c -- BUZZ HIVE: HONEYCOMB DODGER (SPARKADE's ZYKLO in a beehive).
 *
 * A bee circles the heart of the comb and slips through the gaps of the wax
 * walls that close in. The whole picture turns, tilts and pulses with the
 * beat. The score is the time survived. All lengths are the web page's
 * "virtual" units (core 46, orbit 62, walls appear at 540); only the drawing
 * scales them down.
 *
 * The three modes are one hive at noon, at sunset and by night.
 */
#include "../sp.h"
#include <math.h>

#define SIDES     6
#define SECTOR    (SP_TAU / SIDES)
#define CENTER_R  46.0f
#define PLAYER_R  62.0f
#define SPAWN_R   540.0f
#define BASE_SC   (240.0f / 560.0f)
#define CX        (SP_W / 2)
#define CY        158

typedef struct {
    float wall_speed, max_wall_speed, speed_ramp;
    float rot_speed, max_rot_speed;
    float player_speed, pattern_gap;
    float bpm, hit_r;
    float flip_min, flip_range, rot_smooth, rot_ramp, tight;
    float jitter_mult, flicker_hz, core_jitter;
    uint8_t segs, core_segs, branches;
    px_t orb_a, orb_b;          /* (SPARKADE's orb; the bee has its own colours) */
} cfg_t;

static const cfg_t cfgs[3] = {
    { 160, 255, 1.35f, 0.42f, 0.90f, 7.0f, 235, 128, 3.2f, 4.5f, 3.5f, 3.0f, 0.008f, 0.0f,
      0.9f, 14, 3.2f, 4, 3, 0, RGB(255, 209, 102), RGB(255, 224, 102) },
    { 255, 375, 2.35f, 0.90f, 1.60f, 7.5f, 182, 146, 3.8f, 3.4f, 3.2f, 3.8f, 0.010f, 0.45f,
      1.45f, 23, 5.2f, 5, 4, 2, RGB(77, 243, 255), RGB(114, 248, 255) },
    { 365, 500, 3.3f, 1.45f, 2.35f, 8.1f, 152, 160, 4.5f, 2.6f, 3.2f, 4.5f, 0.012f, 1.0f,
      1.9f, 34, 7.4f, 6, 4, 3, RGB(0, 245, 212), RGB(255, 224, 102) },
};

static const char *const mode_names[3] = { "NORMAL", "FAST", "EXTREME" };
static const int rank_time[6] = { 0, 10, 20, 30, 45, 60 };
static const char *const rank_name[6] = { "SCOUT", "GUARD", "LANCER", "WARDEN", "APEX", "MONARCH" };
static const char *const rank_msg[6] = { "", "GUARD - 10s!", "LANCER - 20s!", "WARDEN - 30s!",
                                         "APEX - 45s!", "MONARCH - 60s!" };
static const char *const rank_verdict[6] = { "RANK: SCOUT", "RANK: GUARD", "RANK: LANCER",
                                             "RANK: WARDEN", "RANK: APEX", "RANK: MONARCH" };

typedef struct { float dist, thick; uint16_t id; uint8_t lane, ring; } wall_t;
typedef struct { float angle, r, speed, swirl; uint8_t alpha; } vortex_t;
typedef struct { float x, y, vx, vy, life; uint8_t white, big; } spark_t;
typedef struct { float x0, y0, x1, y1, life; uint32_t seed; } dbolt_t;

#define MAX_WALLS  96
#define N_VORTEX   56
#define N_SPARKS   32
#define N_DBOLTS   8
#define TRAIL      16

#ifdef SP_HOST                  /* the test's player looks at these */
#define VIS
#else
#define VIS static
#endif
VIS wall_t zy_walls[MAX_WALLS];
VIS int zy_nwalls;
VIS float zy_angle;             /* the player's, in the turning world */
VIS bool zy_dead;
#define walls  zy_walls
#define nwalls zy_nwalls

static const cfg_t *cfg;
static int mode_i;
static uint16_t next_id;
static float elapsed, ambient, pal_t;
static float world, rot_dir, target_rot, flip_t;
static float trail[TRAIL];
static int trail_n;
static vortex_t vortex[N_VORTEX];
static spark_t sparks[N_SPARKS];
static dbolt_t dbolts[N_DBOLTS];
static float radar;
static float beat_acc, pulse, flash, shake_t, zap, dead_t, banner_t;
static int beat_step, rank, last_type;

static float norm_angle(float a)
{
    a = fmodf(a, SP_TAU);
    return a < 0 ? a + SP_TAU : a;
}

static int lane_of(float a) { return (int)(norm_angle(a) / SECTOR) % SIDES; }

static void new_vortex(vortex_t *v, bool edge)
{
    v->angle = sp_rndf() * SP_TAU;
    v->r = edge ? 460 + sp_rndf() * 140 : CENTER_R + 20 + sp_rndf() * 520;
    v->speed = 75 + sp_rndf() * 115;
    v->swirl = (0.45f + sp_rndf() * 0.85f) * (sp_rnd(2) ? 1.0f : -1.0f);
    v->alpha = (uint8_t)(64 + sp_rnd(140));
}

/* ---- the patterns: every one can be passed ---------------------------------- */
static void add_wall(int lane, float dist, float thick, bool ring)
{
    if (nwalls >= MAX_WALLS)
        return;
    wall_t *w = &walls[nwalls++];
    w->dist = dist;
    w->thick = thick;
    w->lane = (uint8_t)lane;
    w->ring = ring;
    w->id = next_id++;
}

static void spawn_ring(float dist, unsigned open, float thick)
{
    for (int lane = 0; lane < SIDES; lane++)
        if (!(open & (1u << lane)))
            add_wall(lane, dist, thick, true);
}

static float wall_speed(void)
{
    float s = cfg->wall_speed + elapsed * cfg->speed_ramp;
    return s > cfg->max_wall_speed ? cfg->max_wall_speed : s;
}

static float mix(float a, float b) { return a + (b - a) * cfg->tight; }
static float maxf(float a, float b) { return a > b ? a : b; }

static void spawn_pattern(float start)
{
    float dps = wall_speed() * SECTOR / cfg->player_speed;      /* distance per sector */
    int max_types = (mode_i == SP_NORMAL && elapsed < 12) ? 5 : 6;
    float t = cfg->tight;
    int type;
    do
        type = sp_rnd(max_types);
    while (type == last_type);
    last_type = type;

    int base = sp_rnd(SIDES);
    int dir = sp_rnd(2) ? 1 : -1;

    if (type == 0) {                                            /* spiral */
        int steps = (t >= 0.9f ? 4 : 3) + sp_rnd(3);
        float thick = roundf(mix(16, 18));
        float step = thick + maxf(mix(96, 68), dps * mix(2.35f, 1.8f));
        for (int i = 0; i < steps; i++)
            spawn_ring(start + (float)i * step, 1u << ((base + i * dir + SIDES * 10) % SIDES), thick);
    } else if (type == 1) {                                     /* alternating teeth */
        int waves = 3 + sp_rnd(2);
        float thick = roundf(mix(16, 20));
        float step = thick + maxf(mix(108, 82), dps * mix(2.45f, 2.0f));
        for (int i = 0; i < waves; i++)
            spawn_ring(start + (float)i * step, 0x15u << (i % 2), thick);
    } else if (type == 2) {                                     /* zigzag */
        int waves = 3 + (mode_i == SP_NORMAL ? 0 : 1);
        int jump = (mode_i == SP_NORMAL || sp_rndf() < mix(0.65f, 0.5f)) ? 1 : 2;
        float thick = roundf(mix(16, 20));
        float clear = maxf(jump == 1 ? mix(112, 86) : mix(165, 132),
                           (float)jump * dps * mix(2.4f, 1.9f) + mix(38, 26));
        float step = thick + clear;
        for (int i = 0; i < waves; i++) {
            int open = i % 2 == 0 ? base : (base + jump * dir + SIDES) % SIDES;
            spawn_ring(start + (float)i * step, 1u << open, thick);
        }
    } else if (type == 3) {                                     /* half flip */
        int waves = 3 + (t >= 0.9f ? sp_rnd(2) : 0);
        float thick = roundf(mix(18, 22));
        float step = thick + maxf(mix(130, 106), dps * mix(2.35f, 1.9f) + mix(40, 30));
        for (int i = 0; i < waves; i++) {
            int o = (base + (i % 2) * 3) % SIDES;
            spawn_ring(start + (float)i * step,
                       (1u << o) | (1u << ((o + 1) % SIDES)) | (1u << ((o + 2) % SIDES)), thick);
        }
    } else if (type == 4) {                                     /* twin opposing gaps */
        float thick = roundf(mix(16, 20));
        float step = thick + maxf(mix(102, 76), dps * mix(2.3f, 1.85f));
        for (int i = 0; i < 4; i++) {
            int a = (base + i * dir + SIDES * 10) % SIDES;
            spawn_ring(start + (float)i * step, (1u << a) | (1u << ((a + 3) % SIDES)), thick);
        }
    } else {                                                    /* tunnel squeeze */
        float thick = roundf(mix(16, 20));
        float tunnel = roundf(mix(48, 58));
        spawn_ring(start, 1u << base, thick);
        float ts = start + thick;
        add_wall((base - 1 + SIDES) % SIDES, ts, tunnel, false);
        add_wall((base + 1) % SIDES, ts, tunnel, false);
        int jump = (mode_i == SP_NORMAL || sp_rndf() < mix(0.65f, 0.5f)) ? 1 : 2;
        float clear = maxf(jump == 1 ? mix(120, 95) : mix(172, 145),
                           (float)jump * dps * mix(2.4f, 1.95f) + mix(44, 34));
        spawn_ring(ts + tunnel + clear, 1u << ((base + dir * jump + SIDES) % SIDES), thick);
    }
}

/* ---- sound ------------------------------------------------------------------ */
/* The tune is the song's now; the effects are a bee's: thin and buzzing. */
static void snd_gap(void)                                       /* bzz-ding: through a gap */
{
    unsigned pm = mode_i == SP_EXTREME ? 132 : mode_i == SP_FAST ? 115 : 100;
    sp_sweep(440 * pm / 100, 700 * pm / 100, 24);
    sp_tone(1568 * pm / 100, 22);
}

static void snd_rank(void)
{
    sp_snd_flush();
    sp_tone(784, 45); sp_tone(988, 45); sp_tone(1175, 45); sp_tone(1568, 90);
}

static void snd_bump(void)                                      /* into the wax: the buzz winds down */
{
    sp_snd_flush();
    sp_noise(30);
    for (unsigned i = 0; i < 8; i++) {
        sp_tone(330 - i * 28, 20);
        sp_tone(262 - i * 22, 20);
    }
}

/* ---- a new game ------------------------------------------------------------- */
static void start(int mode)
{
    mode_i = sp_clampi(mode, 0, 2);
    cfg = &cfgs[mode_i];
    elapsed = 0;
    ambient = 0;
    pal_t = 0;
    nwalls = 0;
    next_id = 1;
    zap = 0;
    for (int i = 0; i < N_SPARKS; i++) sparks[i].life = 0;
    for (int i = 0; i < N_DBOLTS; i++) dbolts[i].life = 0;
    for (int i = 0; i < N_VORTEX; i++) new_vortex(&vortex[i], false);
    trail_n = 0;
    zy_angle = SECTOR * 0.5f;
    world = 0;
    rot_dir = sp_rnd(2) ? 1.0f : -1.0f;
    target_rot = rot_dir;
    flip_t = 3.5f + sp_rndf() * 2.5f;
    beat_acc = 0;
    beat_step = 0;
    pulse = 0.8f;
    flash = 0.28f;
    shake_t = 0;
    rank = 0;
    last_type = -1;
    radar = 0;
    zy_dead = false;
    dead_t = 0;
    banner_t = 0;
    sp_voice(SP_WV_THIN);
    sp_sweep(196, 392, 60); sp_tone(587, 40); sp_tone(784, 70);          /* the bee takes off */
    spawn_pattern(SPAWN_R);
}

static void die(void)
{
    zy_dead = true;
    dead_t = 0;
    snd_bump();
    flash = 0.78f;
    shake_t = 0.4f;
    float px = sp_cos(zy_angle) * PLAYER_R, py = sp_sin(zy_angle) * PLAYER_R;
    for (int i = 0; i < N_SPARKS; i++) {
        spark_t *p = &sparks[i];
        float a = sp_rndf() * SP_TAU, spd = 95 + sp_rndf() * 290;
        p->x = px;
        p->y = py;
        p->vx = sp_cos(a) * spd;
        p->vy = sp_sin(a) * spd;
        p->life = 0.45f + sp_rndf() * 0.45f;
        p->white = (i & 1) == 0;
        p->big = sp_rnd(3) == 0;
    }
    for (int i = 0; i < N_DBOLTS; i++) {
        dbolt_t *b = &dbolts[i];
        float a = (float)i / N_DBOLTS * SP_TAU + (sp_rndf() - 0.5f) * 0.4f;
        float d = 65 + sp_rndf() * 95;
        b->x0 = px;
        b->y0 = py;
        b->x1 = px + sp_cos(a) * d;
        b->y1 = py + sp_sin(a) * d;
        b->life = 0.42f;
        b->seed = sp_rand();
    }
}

/* ---- one step of the game: false when a wall was hit ------------------------- */
static bool step(int move, float dt)
{
    elapsed += dt;

    int r = 0;
    for (int i = 0; i < 6; i++)
        if (elapsed >= (float)rank_time[i]) r = i;
    if (r > rank) {
        rank = r;
        flash = 0.5f;
        pulse = 1.0f;
        banner_t = 1.4f;
        snd_rank();
    }

    float interval = 60.0f / cfg->bpm / 4;
    beat_acc += dt;
    while (beat_acc >= interval) {
        beat_acc -= interval;
        if (beat_step % 4 == 0)
            pulse = 1.0f;
        beat_step++;
    }

    flip_t -= dt;
    if (flip_t <= 0) {
        target_rot = -target_rot;
        flip_t = cfg->flip_min + sp_rndf() * cfg->flip_range;
    }
    rot_dir += (target_rot - rot_dir) * sp_clampf(dt * cfg->rot_smooth, 0, 1);
    float rs = cfg->rot_speed + elapsed * cfg->rot_ramp;
    if (rs > cfg->max_rot_speed) rs = cfg->max_rot_speed;
    world = norm_angle(world + rot_dir * rs * dt);

    /* the player slides along the side of a wall instead of dying on it */
    float hr = cfg->hit_r;
    if (move) {
        int prev_lane = lane_of(zy_angle);
        float next = norm_angle(zy_angle + (float)move * cfg->player_speed * dt);
        int next_lane = lane_of(next);
        bool blocked = false;
        if (next_lane != prev_lane)
            for (int i = 0; i < nwalls; i++) {
                const wall_t *w = &walls[i];
                if (w->lane == next_lane && w->dist <= PLAYER_R + hr && w->dist + w->thick >= PLAYER_R - hr) {
                    blocked = true;
                    break;
                }
            }
        if (blocked)
            zy_angle = norm_angle(move > 0 ? (float)(prev_lane + 1) * SECTOR - 0.008f
                                           : (float)prev_lane * SECTOR + 0.008f);
        else
            zy_angle = next;
    }

    float ws = wall_speed();
    int lane = lane_of(zy_angle);
    bool hit = false, passed = false;
    float farthest = 0;
    for (int i = nwalls - 1; i >= 0; i--) {
        wall_t *w = &walls[i];
        float prev = w->dist;
        w->dist -= ws * dt;
        if (w->lane == lane && w->dist <= PLAYER_R + hr && w->dist + w->thick >= PLAYER_R - hr)
            hit = true;
        if (w->ring && prev >= PLAYER_R && w->dist < PLAYER_R)
            passed = true;
        if (w->dist + w->thick <= CENTER_R) {
            walls[i] = walls[--nwalls];
            continue;
        }
        if (w->dist + w->thick > farthest) farthest = w->dist + w->thick;
    }
    if (hit)
        return false;
    if (passed) {
        snd_gap();
        zap = 1.0f;
    }
    if (farthest < SPAWN_R) {
        float dps = ws * SECTOR / cfg->player_speed, t = cfg->tight;
        float spacing = maxf(cfg->pattern_gap, 3 * dps * (1.95f - 0.40f * t) + (50 - 15 * t));
        spawn_pattern(maxf(SPAWN_R, farthest + spacing));
    }
    return true;
}

static void update_vortex(float dt, float mult)
{
    radar = fmodf(radar - dt * 55 * mult + 90, 90);
    for (int i = 0; i < N_VORTEX; i++) {
        vortex_t *v = &vortex[i];
        float prox = 1 + maxf(0, (320 - v->r) / 180);
        v->r -= v->speed * mult * prox * dt;
        v->angle += v->swirl * (0.6f + prox * 0.55f) * dt;
        if (v->angle > SP_TAU) v->angle -= SP_TAU;
        if (v->angle < 0) v->angle += SP_TAU;
        if (v->r <= CENTER_R)
            new_vortex(v, true);
    }
}

static bool update(const sp_in_t *in, float dt)
{
    ambient += dt;
    pal_t += dt;
    pulse = maxf(0, pulse - dt * 4.5f);
    zap = maxf(0, zap - dt * 6.5f);
    flash = maxf(0, flash - dt * 2.4f);
    shake_t = maxf(0, shake_t - dt);
    banner_t = maxf(0, banner_t - dt);

    float drag = maxf(0, 1 - 3.1f * dt);
    for (int i = 0; i < N_SPARKS; i++) {
        spark_t *p = &sparks[i];
        if (p->life <= 0) continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->vx *= drag;
        p->vy *= drag;
        p->life -= dt;
    }
    for (int i = 0; i < N_DBOLTS; i++)
        if (dbolts[i].life > 0) dbolts[i].life -= dt;

    if (zy_dead) {                              /* let the discharge be seen, then end */
        world = norm_angle(world + dt * 0.35f);
        update_vortex(dt, 0.7f);
        dead_t += dt;
        return dead_t < 0.7f;
    }

    update_vortex(dt, 1.0f + sp_clampf(elapsed * 0.015f, 0, 1.1f));

    int move = in->dx;
    if (in->held & SP_B) move++;
    if (in->held & SP_A) move--;
    move = sp_clampi(move, -1, 1);

    /* small steps, so that a fast wall cannot jump over the player */
    int n = (int)(dt / 0.0171f) + 1;
    for (int i = 0; i < n; i++)
        if (!step(move, dt / (float)n)) {
            die();
            break;
        }

    if (trail_n == TRAIL) {
        for (int i = 1; i < TRAIL; i++) trail[i - 1] = trail[i];
        trail_n--;
    }
    trail[trail_n++] = zy_angle;
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* Mature dramatic amber & obsidian geometric hive in three rich palettes:
 * molten amber/obsidian, fiery copper/mahogany, royal amethyst/burnished gold. */
typedef struct {
    px_t bg, bg_mid;            /* deep obsidian-amber backdrop gradient */
    px_t comb;                  /* warm glowing honeycomb edges */
    px_t cell, cell_hi;         /* shaded dark-wax / amber-filled cells */
    px_t wax, wax_lo, wax_hi;   /* 3D beveled molten-gold/bronze barriers */
    px_t core, core_in, core_lo;/* faceted crystalline royal-amber core */
    px_t pollen, trail;
} look_t;

static const look_t looks[3] = {
    /* NORMAL: Molten Amber & Obsidian */
    { RGB(14, 8, 4), RGB(34, 18, 6), RGB(84, 48, 12),
      RGB(54, 30, 8), RGB(196, 134, 34),
      RGB(218, 138, 22), RGB(76, 38, 6), RGB(255, 232, 134),
      RGB(224, 140, 18), RGB(255, 206, 68), RGB(112, 54, 8),
      RGB(255, 222, 118), RGB(255, 196, 56) },
    /* FAST: Fiery Copper & Volcanic Mahogany */
    { RGB(18, 6, 5), RGB(44, 14, 10), RGB(104, 38, 18),
      RGB(64, 22, 12), RGB(224, 104, 46),
      RGB(234, 96, 36), RGB(82, 22, 10), RGB(255, 214, 136),
      RGB(238, 112, 34), RGB(255, 194, 88), RGB(116, 34, 12),
      RGB(255, 204, 140), RGB(255, 144, 58) },
    /* EXTREME: Royal Obsidian & Amethyst-Gold */
    { RGB(10, 7, 22), RGB(26, 18, 52), RGB(76, 54, 116),
      RGB(46, 30, 68), RGB(188, 144, 62),
      RGB(238, 178, 46), RGB(86, 46, 16), RGB(255, 242, 172),
      RGB(232, 164, 38), RGB(255, 228, 124), RGB(104, 54, 24),
      RGB(246, 226, 152), RGB(255, 208, 90) },
};

#define HORN_GOLD   RGB(255, 196, 38)
#define HORN_HI     RGB(255, 240, 156)
#define HORN_OBS    RGB(24, 18, 16)
#define HORN_WING   RGB(190, 216, 242)

static float d_cx, d_cy, d_sx, d_sy;            /* centre and scale of this frame */
static float lane_x[SIDES + 1], lane_y[SIDES + 1];      /* the six rays, scaled */
static float bee_face = 1;

static void pol(float ang, float r, int *x, int *y)     /* world polar -> screen */
{
    *x = (int)lroundf(d_cx + sp_cos(ang + world) * r * d_sx);
    *y = (int)lroundf(d_cy + sp_sin(ang + world) * r * d_sy);
}

static void w2s(float vx, float vy, int *x, int *y)     /* world x, y -> screen */
{
    float c = sp_cos(world), s = sp_sin(world);
    *x = (int)lroundf(d_cx + (vx * c - vy * s) * d_sx);
    *y = (int)lroundf(d_cy + (vx * s + vy * c) * d_sy);
}

static void corner(int lane, float r, int *x, int *y)
{
    *x = (int)lroundf(d_cx + lane_x[lane] * r);
    *y = (int)lroundf(d_cy + lane_y[lane] * r);
}

/* Sleek, sharp black-and-gold stylized hornet/wasp at (x, y) facing unit (hx, hy) */
static void draw_hornet(int x, int y, float hx, float hy, bool flap)
{
    float nx = -hy, ny = hx;
#define HX(a, b) (x + (int)lroundf(hx * (float)(a) + nx * (float)(b)))
#define HY(a, b) (y + (int)lroundf(hy * (float)(a) + ny * (float)(b)))
    /* translucent swept buzzing wings (additive shimmer + crisp leading vein) */
    float ws = flap ? 9.5f : 7.0f;
    float wb = flap ? -4.5f : -6.0f;
    int16_t w1[6] = { (int16_t)HX(1, 1), (int16_t)HY(1, 1),
                      (int16_t)HX(wb, ws), (int16_t)HY(wb, ws),
                      (int16_t)HX(wb - 3.0f, ws * 0.55f), (int16_t)HY(wb - 3.0f, ws * 0.55f) };
    int16_t w2[6] = { (int16_t)HX(1, -1), (int16_t)HY(1, -1),
                      (int16_t)HX(wb, -ws), (int16_t)HY(wb, -ws),
                      (int16_t)HX(wb - 3.0f, -ws * 0.55f), (int16_t)HY(wb - 3.0f, -ws * 0.55f) };
    sp_poly_fill(w1, 3, sp_scale(HORN_WING, 150));
    sp_poly_fill(w2, 3, sp_scale(HORN_WING, 150));
    sp_line_add(w1[0], w1[1], w1[2], w1[3], SP_WHITE);
    sp_line_add(w2[0], w2[1], w2[2], w2[3], SP_WHITE);

    /* razor stinger & tapered obsidian abdomen */
    sp_line(HX(-6, 0), HY(-6, 0), HX(-10, 0), HY(-10, 0), HORN_HI);
    int16_t abd[8] = { (int16_t)HX(-8, 0), (int16_t)HY(-8, 0),
                       (int16_t)HX(-3, 3.2f), (int16_t)HY(-3, 3.2f),
                       (int16_t)HX(1, 1.5f), (int16_t)HY(1, 1.5f),
                       (int16_t)HX(-3, -3.2f), (int16_t)HY(-3, -3.2f) };
    sp_poly_fill(abd, 4, HORN_OBS);
    /* crisp metallic gold armor bands across abdomen */
    sp_line(HX(-5, -2), HY(-5, -2), HX(-5, 2), HY(-5, 2), HORN_GOLD);
    sp_line(HX(-3, -3), HY(-3, -3), HX(-3, 3), HY(-3, 3), HORN_HI);
    sp_line(HX(-1, -2), HY(-1, -2), HX(-1, 2), HY(-1, 2), HORN_GOLD);

    /* sculpted metallic gold thorax */
    int16_t thx[8] = { (int16_t)HX(0, 0), (int16_t)HY(0, 0),
                       (int16_t)HX(2.5f, 2.8f), (int16_t)HY(2.5f, 2.8f),
                       (int16_t)HX(5.0f, 0), (int16_t)HY(5.0f, 0),
                       (int16_t)HX(2.5f, -2.8f), (int16_t)HY(2.5f, -2.8f) };
    sp_poly_fill(thx, 4, HORN_GOLD);
    sp_line(HX(1, 0), HY(1, 0), HX(4, 0), HY(4, 0), HORN_OBS);

    /* sharp angular obsidian head, glowing amber eyes & swept antennae */
    sp_tri(HX(4, -2), HY(4, -2), HX(4, 2), HY(4, 2), HX(8, 0), HY(8, 0), HORN_OBS);
    sp_px(HX(6, 1), HY(6, 1), HORN_HI);
    sp_px(HX(6, -1), HY(6, -1), HORN_HI);
    sp_line(HX(7, 1), HY(7, 1), HX(10, 3), HY(10, 3), HORN_GOLD);
    sp_line(HX(7, -1), HY(7, -1), HX(10, -3), HY(10, -3), HORN_GOLD);
#undef HX
#undef HY
}

/* Volumetric deep roasted-amber & obsidian hexagonal honeycomb depth-field */
static void draw_comb(const look_t *L)
{
    float vx[4], vy[4];
    for (int k = 0; k < 3; k++) {
        vx[k] = lane_x[k] * CENTER_R;
        vy[k] = lane_y[k] * CENTER_R;
    }
    vx[3] = -vx[0];
    vy[3] = -vy[0];
    float a1x = vx[0] + vx[1], a1y = vy[0] + vy[1];
    float a2x = vx[1] + vx[2], a2y = vy[1] + vy[2];
    int p_boost = (int)(pulse * 64.0f);
    for (int i = -7; i <= 7; i++)
        for (int j = -11; j <= 11; j++) {
            float cx = d_cx + (float)i * a1x + (float)j * a2x;
            float cy = d_cy + (float)i * a1y + (float)j * a2y;
            if (cx < -22 || cx > SP_W + 22 || cy < -22 || cy > SP_H + 22)
                continue;
            float dist2 = (cx - d_cx) * (cx - d_cx) + (cy - d_cy) * (cy - d_cy);
            int rad_sh = sp_clampi(256 - (int)(dist2 * 0.0042f) + p_boost, 78, 256);
            int px[4], py[4];
            for (int k = 0; k < 4; k++) {
                px[k] = (int)lroundf(cx + vx[k]);
                py[k] = (int)lroundf(cy + vy[k]);
            }
            uint32_t h = sp_hash((uint32_t)(i * 37 + j * 101 + 5000));
            if ((i || j) && (h % 4) == 0) {
                int16_t q[12];
                for (int k = 0; k < 3; k++) {
                    q[2 * k] = (int16_t)lroundf(cx + vx[k] * 0.78f);
                    q[2 * k + 1] = (int16_t)lroundf(cy + vy[k] * 0.78f);
                    q[2 * k + 6] = (int16_t)lroundf(cx - vx[k] * 0.78f);
                    q[2 * k + 7] = (int16_t)lroundf(cy - vy[k] * 0.78f);
                }
                sp_poly_fill(q, 6, sp_scale(L->cell, rad_sh));
                if ((h & 4) == 0) {             /* subtle honey-gold glint inside amber cell */
                    sp_line(q[0], q[1], q[2], q[3], sp_scale(L->cell_hi, rad_sh * 3 / 4));
                    sp_px((int)cx - 3, (int)cy - 4, sp_scale(L->cell_hi, rad_sh));
                }
            }
            px_t ec = sp_scale(L->comb, rad_sh);
            for (int k = 0; k < 3; k++)
                sp_line(px[k], py[k], px[k + 1], py[k + 1], ec);
        }
}

/* 3D-beveled molten-gold & burnished-bronze trapezoidal hex barriers */
static void draw_wall(const wall_t *w, const look_t *L)
{
    float r0 = maxf(CENTER_R, w->dist), r1 = maxf(CENTER_R, w->dist + w->thick);
    if (r1 <= r0 || r0 * d_sx > 232)
        return;
    int a = w->lane, b = w->lane + 1;
    int16_t q[8];
    int x, y;
    corner(a, r0, &x, &y); q[0] = (int16_t)x; q[1] = (int16_t)y;
    corner(b, r0, &x, &y); q[2] = (int16_t)x; q[3] = (int16_t)y;
    corner(b, r1, &x, &y); q[4] = (int16_t)x; q[5] = (int16_t)y;
    corner(a, r1, &x, &y); q[6] = (int16_t)x; q[7] = (int16_t)y;

    float thick_px = (r1 - r0) * d_sx;
    /* base burnished-bronze body */
    sp_poly_fill(q, 4, L->wax);

    /* shadowed back bevel strip on the far outer edge */
    if (thick_px > 5) {
        float rb = r1 - 2.6f / d_sx;
        int16_t bk[8];
        bk[0] = q[6]; bk[1] = q[7]; bk[2] = q[4]; bk[3] = q[5];
        corner(b, rb, &x, &y); bk[4] = (int16_t)x; bk[5] = (int16_t)y;
        corner(a, rb, &x, &y); bk[6] = (int16_t)x; bk[7] = (int16_t)y;
        sp_poly_fill(bk, 4, L->wax_lo);
    }

    /* beveled inner molten-gold facet along the approaching leading edge */
    if (thick_px > 4) {
        float rf = r0 + 2.4f / d_sx;
        int16_t fr[8];
        fr[0] = q[0]; fr[1] = q[1]; fr[2] = q[2]; fr[3] = q[3];
        corner(b, rf, &x, &y); fr[4] = (int16_t)x; fr[5] = (int16_t)y;
        corner(a, rf, &x, &y); fr[6] = (int16_t)x; fr[7] = (int16_t)y;
        sp_poly_fill(fr, 4, sp_mix(L->wax, L->wax_hi, 125));
    }

    /* embossed geometric hex-cell indents along the mid-band */
    if (thick_px > 7) {
        float rm = (r0 + r1) * 0.5f;
        int mx0, my0, mx1, my1;
        corner(a, rm, &mx0, &my0);
        corner(b, rm, &mx1, &my1);
        int ddx = mx1 - mx0, ddy = my1 - my0;
        int n = (int)(rm * d_sx) / 11;
        for (int i = 0; i < n; i++) {
            int t = (2 * i + 1) * 128 / (n + 1);
            if (t > 248) break;
            sp_fill(mx0 + ddx * t / 256 - 1, my0 + ddy * t / 256 - 1, 2, 2, L->wax_lo);
        }
    }

    /* crisp dark outer & side borders, razor-bright incandescent leading edge */
    sp_line(q[6], q[7], q[4], q[5], L->wax_lo);
    sp_line(q[0], q[1], q[6], q[7], L->wax_lo);
    sp_line(q[2], q[3], q[4], q[5], L->wax_lo);
    sp_line(q[0], q[1], q[2], q[3], L->wax_hi);
    sp_line_add(q[0], q[1], q[2], q[3], sp_scale(SP_WHITE, 120));
}

static void hexagon(float r, int16_t *hx)
{
    for (int i = 0; i < SIDES; i++) {
        int x, y;
        corner(i, r, &x, &y);
        hx[2 * i] = (int16_t)x;
        hx[2 * i + 1] = (int16_t)y;
    }
}

static void sparkle(int x, int y, int r, px_t c)
{
    sp_fill_add(x - r, y, 2 * r + 1, 1, c);
    sp_fill_add(x, y - r, 1, 2 * r + 1, c);
}

static void draw_player(const look_t *L)
{
    /* glowing golden energy wake behind the hornet */
    int lx = 0, ly = 0;
    for (int i = 0; i < trail_n; i++) {
        int x, y;
        pol(trail[i], PLAYER_R, &x, &y);
        if (i > 0) {
            int al = 30 + i * 180 / TRAIL;
            sp_line_add(lx, ly, x, y, sp_scale(L->trail, al));
        }
        lx = x; ly = y;
    }
    if (trail_n >= 2) {
        float d = zy_angle - trail[trail_n - 2];
        if (d > SP_PI) d -= SP_TAU;
        if (d < -SP_PI) d += SP_TAU;
        if (d > 0.0005f) bee_face = 1;
        if (d < -0.0005f) bee_face = -1;
    }
    int px, py;
    pol(zy_angle, PLAYER_R, &px, &py);
    float hx = sp_cos(zy_angle + world), hy = sp_sin(zy_angle + world);

    sp_disc_add(px, py, 9, sp_scale(L->trail, 36));
    if (zap > 0.04f) {                          /* golden energy burst clearing a gap */
        float out = 12 + (1 - zap) * 14;
        int r = zap > 0.5f ? 3 : 2;
        sparkle(px + (int)(-hy * out), py + (int)(hx * out), r, SP_WHITE);
        sparkle(px - (int)(-hy * out), py - (int)(hx * out), r, SP_WHITE);
        sparkle(px - (int)(hx * out), py - (int)(hy * out), r, L->pollen);
    }
    draw_hornet(px, py, hx, hy, ((int)(ambient * 28) & 1) != 0);
}

static void draw(void)
{
    const look_t *L = &looks[mode_i];
    sp_vgrad(0, 0, SP_W, CY, L->bg, L->bg_mid);
    sp_vgrad(0, CY, SP_W, SP_H - CY, L->bg_mid, L->bg);

    d_cx = CX;
    d_cy = CY;
    if (shake_t > 0) {
        float m = 7.0f * (shake_t / 0.4f);
        d_cx += (sp_rndf() * 2 - 1) * m;
        d_cy += (sp_rndf() * 2 - 1) * m;
    }
    float tilt = zy_dead ? 0.03f : fabsf(sp_sin(elapsed * 1.9f)) * 0.075f;
    d_sx = BASE_SC * (1 + pulse * 0.045f);
    d_sy = d_sx * (1 - tilt);
    for (int i = 0; i <= SIDES; i++) {
        lane_x[i] = sp_cos((float)i * SECTOR + world) * d_sx;
        lane_y[i] = sp_sin((float)i * SECTOR + world) * d_sy;
    }

    draw_comb(L);

    /* luminous golden amber embers drifting into the hive core */
    for (int i = 0; i < N_VORTEX; i++) {
        const vortex_t *v = &vortex[i];
        if (v->r * d_sx > 215 || v->r < CENTER_R + 8)
            continue;
        int x, y;
        pol(v->angle, v->r, &x, &y);
        px_t pc = sp_scale(L->pollen, v->alpha + 60);
        if (v->alpha > 135) sp_fill_add(x, y, 2, 2, pc);
        else                sp_px_add(x, y, pc);
    }

    for (int i = 0; i < nwalls; i++)
        draw_wall(&walls[i], L);

    /* faceted glowing royal-amber crystalline hexagon core */
    float hr = CENTER_R * (1 + pulse * 0.06f);
    int16_t hx[12], hi[12];
    sp_disc_add((int)d_cx, (int)d_cy, (int)(hr * d_sx) + 12, sp_scale(L->core, 42 + (int)(pulse * 32)));
    hexagon(hr, hx);
    sp_poly_fill(hx, SIDES, L->wax_lo);
    hexagon(hr - 2.4f / d_sx, hx);
    hexagon(hr * 0.54f, hi);
    for (int i = 0; i < SIDES; i++) {
        int j = (i + 1) % SIDES;
        px_t fc = (i == 4 || i == 5) ? L->core_in : (i == 1 || i == 2) ? L->core_lo : L->core;
        int16_t q[8] = { hi[2 * i], hi[2 * i + 1], hi[2 * j], hi[2 * j + 1],
                         hx[2 * j], hx[2 * j + 1], hx[2 * i], hx[2 * i + 1] };
        sp_poly_fill(q, 4, fc);
        sp_line(hi[2 * i], hi[2 * i + 1], hx[2 * i], hx[2 * i + 1], L->wax_lo);
    }
    sp_poly_fill(hi, SIDES, L->core_in);
    sp_poly(hi, SIDES, L->wax_hi);
    sp_poly(hx, SIDES, L->wax_hi);
    /* crystalline crown specular glint */
    sp_fill((int)d_cx - 4, (int)d_cy - 5, 5, 2, SP_WHITE);
    sp_fill((int)d_cx - 5, (int)d_cy - 3, 2, 2, L->wax_hi);

    if (!zy_dead) {
        draw_player(L);
    } else {                                    /* tumbles off the barrier */
        int px, py;
        pol(zy_angle, PLAYER_R - dead_t * 14, &px, &py);
        float sa = dead_t * 16 * bee_face;
        draw_hornet(px, py, sp_cos(sa), sp_sin(sa), false);
    }

    /* impact sparks and golden arcs */
    for (int i = 0; i < N_DBOLTS; i++) {
        const dbolt_t *b = &dbolts[i];
        if (b->life <= 0) continue;
        float f = 1 - b->life / 0.42f, f0 = 0.25f + 0.5f * f, f1 = 0.5f + 0.5f * f;
        int x0, y0, x1, y1;
        w2s(sp_lerp(b->x0, b->x1, f0), sp_lerp(b->y0, b->y1, f0), &x0, &y0);
        w2s(sp_lerp(b->x0, b->x1, f1), sp_lerp(b->y0, b->y1, f1), &x1, &y1);
        sp_line_add(x0, y0, x1, y1, L->wax_hi);
    }
    for (int i = 0; i < N_SPARKS; i++) {
        const spark_t *p = &sparks[i];
        if (p->life <= 0) continue;
        int x, y;
        w2s(p->x, p->y, &x, &y);
        px_t c = p->white ? L->pollen : L->wax;
        if (p->life < 0.15f)  sp_px_add(x, y, c);
        else if (p->big)      sp_fill_add(x - 1, y - 1, 3, 3, c);
        else                  sp_fill_add(x, y, 2, 2, c);
    }

    if (flash > 0.02f) {
        int f = (int)(flash * 160.0f);
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(L->wax_hi, f));
    }

    /* two boxes: mode and rank, time */
    int cs = (int)(elapsed * 100);
    sp_hud(18, 14, 84, mode_names[mode_i], rank_name[rank]);
    sp_hud(108, 14, 64, "TIME", sp_fmt("%d.%02d", cs / 100, cs % 100));

    if (banner_t > 0)
        sp_banner(CX, 50, rank_msg[rank], SP_WHITE);
    else if (elapsed < 2.4f && !zy_dead)
        sp_banner(CX, 236, "<  FLY LEFT / RIGHT  >", SP_TEXT);
}

static int32_t score(void) { return (int32_t)(elapsed * 100); }

static const char *verdict(void) { return rank_verdict[rank]; }

/* ---- the card in the launcher: obsidian-amber comb, 3D gold barriers, hornet -- */
static int icon_gap(int n) { return (int)(sp_hash((uint32_t)n * 2654435761u) % SIDES); }

static void icon_cell(int cx, int cy, int r, bool full)
{
    int16_t q[12];
    int h = r * 7 / 8;
    q[0] = (int16_t)(cx + r);     q[1] = (int16_t)cy;
    q[2] = (int16_t)(cx + r / 2); q[3] = (int16_t)(cy + h);
    q[4] = (int16_t)(cx - r / 2); q[5] = (int16_t)(cy + h);
    q[6] = (int16_t)(cx - r);     q[7] = (int16_t)cy;
    q[8] = (int16_t)(cx - r / 2); q[9] = (int16_t)(cy - h);
    q[10] = (int16_t)(cx + r / 2); q[11] = (int16_t)(cy - h);
    if (full) {
        sp_poly_fill(q, 6, sp_scale(sp_th.accent, 90));
        sp_line(q[0], q[1], q[2], q[3], sp_scale(sp_th.bright, 140));
    }
    sp_poly(q, 6, sp_scale(sp_th.accent, full ? 170 : 85));
}

static void icon(int cx, int cy, float t)
{
    const float spacing = 22, inner = 13, outer = 47, orbit = 25;
    float rot = t * 0.6f;
    float prog = t * 17;
    int n0 = (int)(prog / spacing);
    float ph = prog - (float)n0 * spacing;
    float ux[SIDES + 1], uy[SIDES + 1];

    /* dark volumetric comb flanking the arena */
    static const int8_t cells[10][3] = {
        { -86, -14, 1 }, { -86, 14, 0 }, { -65, 0, 0 }, { -65, 28, 1 }, { -65, -28, 0 },
        { 86, 14, 1 }, { 86, -14, 0 }, { 65, 0, 1 }, { 65, -28, 0 }, { 65, 28, 0 },
    };
    for (int i = 0; i < 10; i++)
        icon_cell(cx + cells[i][0], cy + cells[i][1], 13, cells[i][2]);

    for (int i = 0; i <= SIDES; i++) {
        ux[i] = sp_cos((float)i * SECTOR + rot);
        uy[i] = sp_sin((float)i * SECTOR + rot);
    }
    px_t fill = sp_mix(sp_th.accent, RGB(140, 74, 10), 90);
    px_t dark = RGB(58, 28, 6);
    for (int k = 0; k < 2; k++) {
        float r0 = orbit + (float)k * spacing + (spacing - ph) - 14, r1 = r0 + 6;
        if (r1 > outer) r1 = outer;
        if (r0 < inner) r0 = inner;
        if (r1 <= r0) continue;
        int gap = icon_gap(n0 + k);
        for (int l = 0; l < SIDES; l++) {
            if (l == gap) continue;
            int16_t q[8] = {
                (int16_t)(cx + (int)(ux[l] * r0)), (int16_t)(cy + (int)(uy[l] * r0)),
                (int16_t)(cx + (int)(ux[l + 1] * r0)), (int16_t)(cy + (int)(uy[l + 1] * r0)),
                (int16_t)(cx + (int)(ux[l + 1] * r1)), (int16_t)(cy + (int)(uy[l + 1] * r1)),
                (int16_t)(cx + (int)(ux[l] * r1)), (int16_t)(cy + (int)(uy[l] * r1)),
            };
            sp_poly_fill(q, 4, fill);
            sp_line(q[6], q[7], q[4], q[5], dark);
            sp_line(q[0], q[1], q[2], q[3], sp_th.bright);
        }
    }
    /* faceted glowing crystalline core */
    sp_disc_add(cx, cy, (int)inner + 7, sp_scale(sp_th.accent, 48));
    int16_t hx[12], hi[12];
    for (int i = 0; i < SIDES; i++) {
        hx[2 * i] = (int16_t)(cx + (int)(ux[i] * inner));
        hx[2 * i + 1] = (int16_t)(cy + (int)(uy[i] * inner));
        hi[2 * i] = (int16_t)(cx + (int)(ux[i] * inner * 0.55f));
        hi[2 * i + 1] = (int16_t)(cy + (int)(uy[i] * inner * 0.55f));
    }
    sp_poly_fill(hx, SIDES, RGB(212, 130, 18));
    sp_poly_fill(hi, SIDES, RGB(255, 210, 74));
    sp_poly(hx, SIDES, sp_th.bright);
    sp_fill(cx - 4, cy - 4, 3, 2, SP_WHITE);

    /* sleek hornet darts from gap to gap with golden wake */
    float a0 = ((float)icon_gap(n0 - 1) + 0.5f) * SECTOR, a1 = ((float)icon_gap(n0) + 0.5f) * SECTOR;
    float d = a1 - a0;
    if (d > SP_PI) d -= SP_TAU;
    if (d < -SP_PI) d += SP_TAU;
    float f = sp_clampf(ph / spacing * 1.8f, 0, 1);
    f = f * f * (3 - 2 * f);
    float oa = a0 + d * f + rot;
    int px = cx + (int)(sp_cos(oa) * orbit), py = cy + (int)(sp_sin(oa) * orbit);
    sp_disc_add(px, py, 7, sp_scale(sp_th.accent, 45));
    draw_hornet(px, py, sp_cos(oa), sp_sin(oa), ((int)(t * 28) & 1) != 0);
}

/* ---- the world -------------------------------------------------------------- */
static const sp_pal_t pal[3] = {    /* molten amber/obsidian, fiery copper/mahogany, royal amethyst/gold */
    /* accent            bright             bg               bg2 */
    { { 244, 174, 34 },  { 255, 234, 152 }, { 14, 8, 4 },    { 40, 22, 8 } },
    { { 244, 114, 42 },  { 255, 216, 156 }, { 18, 6, 5 },    { 50, 18, 12 } },
    { { 238, 186, 62 },  { 255, 240, 180 }, { 10, 7, 22 },   { 32, 22, 58 } },
};

/* A swinging little tune in G, eight bars: the lead buzzes, the bass walks. */
static const sp_song_t song = {
    .bpm = 128, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 8, 8 },
    .ch = {
        "o5 g8. b16 >d8.< b16 a4 g4 | e8. g16 b8. g16 a2 |"
        "g8. b16 >d8.< b16 >e4 d4< | b8. a16 g8. e16 d2 |"
        "c8. e16 g8. e16 a4 g4 | b8. >d16< b8. g16 a4 r4 |"
        "c8. e16 g8. b16 >d8.< b16 a8. f+16 | g4 r8. d16 g4 r4",
        "l4 o3 g b >d< b | e g b g | g b >d< b | d f+ a f+ |"
        "c e g e | g b >d< b | c e d f+ | g r d r",
    },
};

/* for the start picture: sleek black-and-gold hornet flies by (no sp_th) */
static void mascot(int x, int y, float t)
{
    int cy = y - 32 + (int)(sp_sin(t * 5.2f) * 5);
    sp_line_add(x - 16, cy, x - 6, cy, RGB(140, 96, 18));
    draw_hornet(x, cy, 1, 0, ((int)(t * 28) & 1) != 0);
}

const sp_game_t game_zyklo = {
    .name = "BUZZ HIVE", .sub = "HONEYCOMB DODGER",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK LEFT/RIGHT: FLY AROUND", "A / B: LEFT / RIGHT AS WELL", "SLIP THROUGH THE WAX GAPS" },
    .unit = "s", .decimals = 2,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
