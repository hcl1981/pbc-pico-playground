/* orbitax.c -- HORIZON ESCAPE: FLEE THE BLACK HOLE (SPARKADE's ORBITAX).
 *
 * A black hole, and around it rings of wreckage that fall into it without
 * end; a small ship flies outward through the gaps and must not cross the
 * horizon. Score: rings cleared. The rules are ORBITAX's: a maze of rings
 * around a core that zooms out, so every ring shrinks into the core.
 *
 * Ring k lies between the radii r(k) and r(k+1), r(k) = R_CORE * RATIO^(k - zoom).
 * Each ring has 12 sectors: `arc` bit c = the outer wall of sector c is open,
 * `spoke` bit c = the wall between sector c and c+1 is open.
 */
#include <math.h>
#include "../sp.h"

#define SECTORS      12
#define SECTOR_ANGLE (SP_TAU / SECTORS)
#define SC           0.5f                   /* page pixels (520 wide) -> ours */
#define R_CORE       (36.0f * SC)
#define RATIO        1.29f
#define LN_RATIO     0.2546422f
#define MAX_VISIBLE  11
#define MAX_LEAD     6.2f
#define CX           (SP_W / 2)
#define CY           162
#define MAX_R        205.0f                 /* centre to the farthest corner */

#define RING_N  32                          /* rings kept (a window that moves outward) */
#define PATH_N  1024
#define PART_N  72
#define SPARK_N 48

typedef struct {
    float base_zoom, max_zoom, ramp;        /* rings per second */
    float ring_ramp;                        /* more of it per ring cleared */
    float speed;                            /* pixels per second, grows with the zoom */
    float rot;                              /* radians per second */
    float extra_open;
    float bpm;
    int depth;                              /* 2^depth pieces per wall at full size */
    float jitter, flicker;
    uint8_t path[3];
} cfg_t;

static const cfg_t cfgs[3] = {
    { 0.62f, 3.6f, 0.032f, 0.018f, 310 * SC, 0.06f, 0.24f, 128, 2, 3.4f * SC, 14, {  90, 235, 255 } },
    { 0.86f, 4.2f, 0.046f, 0.024f, 360 * SC, 0.22f, 0.16f, 142, 3, 4.8f * SC, 22, { 255, 220, 120 } },
    { 1.12f, 5.0f, 0.062f, 0.032f, 410 * SC, 0.36f, 0.10f, 156, 3, 6.2f * SC, 32, { 130, 255, 200 } },
};

typedef struct { uint16_t spoke, arc; } ring_t;
typedef struct { float ring, angle; } ppt_t;
typedef struct { float x, y, vx, vy, life, max_life; px_t color; uint8_t size; } part_t;
typedef struct { float ring, angle, swirl; uint8_t size, alpha; } spark_t;

typedef struct {
    ring_t rings[RING_N];
    ppt_t path[PATH_N];
    part_t parts[PART_N];
    spark_t sparks[SPARK_N];
} mem_t;

static mem_t *m;
static const cfg_t *cfg;
static int mode_now;
static int gen_upto;
static uint16_t last_gates;
static int path_head, path_len;
static float elapsed, ambient, zoom, world, rot_flip;
static int rot_dir;
static float speed_mult;                   /* the zoom rate over the mode's first one */
static int next_speed, banner_speed;        /* in tenths: the next "SPEED UP!", the one shown */
static float p_ring, p_angle;
static int max_ring;
static float beat_acc, pulse, orb_zap, flash, shake, scrape_t, banner_t, dead_t;
static int beat_step, banner_ring;
static bool dead;
static px_t col_path;

/* ---- small helpers ---------------------------------------------------------- */
static float norm_angle(float a)
{
    a = fmodf(a, SP_TAU);
    if (a < 0) a += SP_TAU;
    if (a >= SP_TAU) a = 0;
    return a;
}

static float hash_signed(uint32_t n)        /* -1 .. 1 */
{
    return (float)(sp_hash(n) & 0xffff) * (1.0f / 32767.5f) - 1.0f;
}

static float ring_r(float ring)             /* radius on the screen */
{
    return R_CORE * expf((ring - zoom) * LN_RATIO);
}

/* ---- the maze: every corridor of a ring has a gate outward ------------------ */
static ring_t *ring_at(int k) { return &m->rings[k & (RING_N - 1)]; }

static void gen_next(void)
{
    int k = ++gen_upto;
    ring_t *r = ring_at(k);
    r->spoke = 0x0fff;
    r->arc = 0;
    if (k < 2) {                            /* the opening rings: no spokes, four gates */
        r->arc = 0x0249;
        return;
    }
    int count = 3 + sp_rnd(3), n = 0;
    int offset = sp_rnd(SECTORS);
    int walls[5];
    for (int i = 0; i < count; i++) {
        int pos = (offset + i * SECTORS / count + sp_rnd(2)) % SECTORS;
        if (r->spoke & (1u << pos)) {
            r->spoke &= (uint16_t)~(1u << pos);
            walls[n++] = pos;
        }
    }
    for (int i = 1; i < n; i++)             /* sort */
        for (int j = i; j > 0 && walls[j - 1] > walls[j]; j--) {
            int t = walls[j]; walls[j] = walls[j - 1]; walls[j - 1] = t;
        }
    uint16_t gates = 0;
    for (int i = 0; i < n; i++) {
        int end = walls[(i + 1) % n];
        int cells[SECTORS], nc = 0, pool[SECTORS], np = 0;
        for (int cur = (walls[i] + 1) % SECTORS; nc < SECTORS; cur = (cur + 1) % SECTORS) {
            cells[nc++] = cur;
            if (cur == end)
                break;
        }
        /* rather not right above a gate of the ring below: the player has to steer */
        for (int j = 0; j < nc; j++)
            if (!(last_gates & (1u << cells[j])))
                pool[np++] = cells[j];
        int g1 = np ? pool[sp_rnd(np)] : cells[sp_rnd(nc)];
        gates |= (uint16_t)(1u << g1);
        if (nc >= 4 && sp_rndf() < cfg->extra_open + 0.12f) {
            np = 0;
            for (int j = 0; j < nc; j++)
                if (cells[j] != g1)
                    pool[np++] = cells[j];
            gates |= (uint16_t)(1u << pool[sp_rnd(np)]);
        }
    }
    r->arc = gates;
    last_gates = gates;
}

static void ensure_ring(int k)
{
    while (gen_upto < k)
        gen_next();
}

/* ---- particles -------------------------------------------------------------- */
static void spawn(float x, float y, float spd, float life, float max_life, int size, px_t c)
{
    for (int i = 0; i < PART_N; i++) {
        part_t *p = &m->parts[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
        p->life = life; p->max_life = max_life;
        p->size = (uint8_t)size; p->color = c;
        return;
    }
}

static void player_xy(float *x, float *y)
{
    float r = ring_r(p_ring), a = p_angle + world;
    *x = CX + sp_cos(a) * r;
    *y = CY + sp_sin(a) * r;
}

static void wall_spark(void)
{
    if (scrape_t <= 0) {                    /* the hull grinds along the rock */
        scrape_t = 0.09f;
        sp_noise(6);
        sp_sweep(150, 110, 10);
    }
    float x, y;
    player_xy(&x, &y);
    for (int i = 0; i < 3; i++)
        spawn(x, y, sp_rnd_range(40, 130) * SC, sp_rnd_range(0.18f, 0.32f), 0.32f, 1, SP_WHITE);
}

/* ---- moving in the maze: as the page does it, with its help at corners ------- */
static void move_sub(float d_ring, float d_angle)
{
    const float r_pad = 0.18f, a_pad = 0.12f;
    int k = (int)floorf(p_ring);
    if (k < 0) k = 0;
    float na = p_angle / SECTOR_ANGLE;
    int c = (int)na % SECTORS;
    float u = na - floorf(na);
    ensure_ring(k);
    const ring_t *rd = ring_at(k);
    bool scraped = false;

    if (d_angle != 0) {
        float next_u = u + d_angle / SECTOR_ANGLE;
        float frac = p_ring - (float)k;
        bool near_arc = frac < r_pad * 1.1f || frac > 1 - r_pad * 1.1f;
        if (next_u > 1 - a_pad || next_u < a_pad) {
            bool fwd = next_u > 1 - a_pad;
            int sp = fwd ? c : (c + SECTORS - 1) % SECTORS;
            bool open = rd->spoke >> sp & 1;
            if (open && !near_arc)
                p_angle = norm_angle(p_angle + d_angle);
            else if (open) {                /* towards the middle of the corridor */
                p_ring += ((float)k + 0.5f - p_ring) * 0.35f;
                p_angle = norm_angle(p_angle + d_angle * 0.5f);
            } else {
                p_angle = norm_angle(((float)c + (fwd ? 1 - a_pad : a_pad)) * SECTOR_ANGLE);
                scraped = true;
            }
        } else
            p_angle = norm_angle(p_angle + d_angle);
    }

    na = p_angle / SECTOR_ANGLE;
    c = (int)na % SECTORS;
    u = na - floorf(na);
    bool near_spoke = u < a_pad * 1.05f || u > 1 - a_pad * 1.05f;

    if (d_ring != 0) {
        float next = p_ring + d_ring;
        if (d_ring > 0 && next > (float)(k + 1) - r_pad) {
            bool open = rd->arc >> c & 1;
            if (open && !near_spoke)
                p_ring = next;
            else if (open) {                /* into the middle of the doorway */
                float target = ((float)c + 0.5f) * SECTOR_ANGLE;
                p_angle = norm_angle(p_angle + (target - p_angle) * 0.35f);
                float lim = (float)(k + 1) - r_pad * 0.5f;
                p_ring = next < lim ? next : lim;
            } else {                        /* slide towards a gate next door */
                int nc = (c + 1) % SECTORS, pc = (c + SECTORS - 1) % SECTORS;
                if (u > 0.65f && (rd->spoke >> c & 1) && (rd->arc >> nc & 1))
                    p_angle = norm_angle(p_angle + 0.045f);
                else if (u < 0.35f && (rd->spoke >> pc & 1) && (rd->arc >> pc & 1))
                    p_angle = norm_angle(p_angle - 0.045f);
                float lim = (float)(k + 1) - r_pad;
                if (p_ring > lim) p_ring = lim;
                scraped = true;
            }
        } else if (d_ring < 0 && next < (float)k + r_pad) {
            bool open = k > 0 && (ring_at(k - 1)->arc >> c & 1);
            if (open && !near_spoke)
                p_ring = next;
            else if (open) {
                float target = ((float)c + 0.5f) * SECTOR_ANGLE;
                p_angle = norm_angle(p_angle + (target - p_angle) * 0.35f);
                float lim = (float)k + r_pad * 0.5f;
                p_ring = next > lim ? next : lim;
            } else {
                float lim = (float)k + r_pad;
                if (p_ring < lim) p_ring = lim;
                scraped = true;
            }
        } else
            p_ring = next;
    }

    if (p_ring > zoom + MAX_LEAD)           /* the camera's ceiling */
        p_ring = zoom + MAX_LEAD;
    if (scraped && sp_rndf() < 0.25f)
        wall_spark();
}

/* ---- the path --------------------------------------------------------------- */
static ppt_t *path_at(int i) { return &m->path[(path_head + i) & (PATH_N - 1)]; }

static void path_push(float ring, float angle)
{
    if (path_len == PATH_N) {
        path_head = (path_head + 1) & (PATH_N - 1);
        path_len--;
    }
    ppt_t *p = path_at(path_len++);
    p->ring = ring;
    p->angle = angle;
}

/* ---- sounds ----------------------------------------------------------------- */
static void sfx_alarm(void)                 /* the pull grows: a siren, twice */
{
    sp_sweep(440, 740, 60);
    sp_sweep(440, 740, 60);
}

static void sfx_milestone(void)             /* ten rings: a bright minor chord upward */
{
    static const uint16_t up[4] = { 659, 784, 988, 1319 };
    for (int i = 0; i < 4; i++)
        sp_tone(up[i], 50);
}

/* ---- a game ----------------------------------------------------------------- */
static void start(int mode)
{
    mode_now = mode;
    cfg = &cfgs[mode];
    col_path = RGB(cfg->path[0], cfg->path[1], cfg->path[2]);
    m = sp_alloc(sizeof *m);
    if (!m)
        return;
    gen_upto = -1;
    last_gates = 0x0249;
    for (int k = 0; k <= 14; k++)
        ensure_ring(k);

    elapsed = ambient = 0;
    zoom = 0;
    world = -SP_PI * 0.5f;
    rot_dir = sp_rnd(2) ? 1 : -1;
    rot_flip = sp_rnd_range(5.0f, 8.0f);

    p_ring = 2.5f;
    p_angle = SECTOR_ANGLE * 0.5f;
    max_ring = 2;
    path_head = path_len = 0;
    path_push(0.5f, p_angle);
    path_push(1.5f, p_angle);
    path_push(p_ring, p_angle);

    beat_acc = 0; beat_step = 0;
    pulse = 0.8f; orb_zap = 0; flash = 0.28f; shake = 0; scrape_t = 0;
    banner_t = 1.6f; banner_ring = 0; banner_speed = 0;
    speed_mult = 1.0f; next_speed = 15;
    dead = false; dead_t = 0;

    for (int i = 0; i < SPARK_N; i++) {
        spark_t *s = &m->sparks[i];
        s->ring = sp_rndf() * 9;
        s->angle = sp_rndf() * SP_TAU;
        s->swirl = sp_rnd_range(0.2f, 0.7f) * (sp_rnd(2) ? 1.0f : -1.0f);
        s->size = (uint8_t)(1 + sp_rnd(3) / 2);
        s->alpha = (uint8_t)(50 + sp_rnd(100));
    }

    sp_voice(SP_WV_TRI);                    /* soft: sounds in the void */
    sp_sweep(220, 880, 110);                /* the drive spools up */
    sp_tone(1319, 40);
}

static void swallowed(void)
{
    dead = true;
    dead_t = 0;
    sp_snd_flush();
    sp_sweep(1400, 500, 90);                /* stretched thin ... */
    sp_sweep(500, 40, 480);                 /* ... and gone */
    flash = 0.72f;
    shake = 0.4f;
    float x, y;
    player_xy(&x, &y);
    for (int i = 0; i < 40; i++)
        spawn(x, y, sp_rnd_range(80, 340) * SC, sp_rnd_range(0.45f, 0.9f), 0.9f,
              1 + sp_rnd(3), i & 1 ? col_path : SP_WHITE);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!m)
        return false;
    ambient += dt;
    pulse -= dt * 4.5f;       if (pulse < 0) pulse = 0;
    orb_zap -= dt * 6.5f;     if (orb_zap < 0) orb_zap = 0;
    flash -= dt * 2.2f;       if (flash < 0) flash = 0;
    shake -= dt;              if (shake < 0) shake = 0;
    if (scrape_t > 0) scrape_t -= dt;
    if (banner_t > 0) banner_t -= dt;

    float drag = expf(-3.7f * dt);          /* the page: * 0.94 per frame */
    for (int i = 0; i < PART_N; i++) {
        part_t *p = &m->parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= drag; p->vy *= drag;
        p->life -= dt;
    }
    for (int i = 0; i < SPARK_N; i++) {
        spark_t *s = &m->sparks[i];
        s->angle = norm_angle(s->angle + s->swirl * dt);
        if (s->ring < zoom - 0.2f) {
            s->ring = zoom + 7.5f + sp_rndf() * 2.5f;
            s->angle = sp_rndf() * SP_TAU;
        }
    }

    if (dead) {                             /* the maze drifts on while the sparks fly */
        dead_t += dt;
        zoom += dt * 0.42f;
        world += dt * 0.14f;
        ensure_ring((int)zoom + MAX_VISIBLE + 2);
        return dead_t < 0.9f;
    }

    elapsed += dt;

    /* the zoom never stops gaining: with the time played and with every ring cleared */
    int cleared = max_ring > 2 ? max_ring - 2 : 0;
    float rate = cfg->base_zoom + elapsed * cfg->ramp + (float)cleared * cfg->ring_ramp;
    if (rate > cfg->max_zoom) rate = cfg->max_zoom;
    speed_mult = rate / cfg->base_zoom;
    if (speed_mult * 10.0f >= (float)next_speed) {
        sfx_alarm();
        if (flash < 0.22f) flash = 0.22f;
        banner_speed = next_speed;
        banner_ring = 0;
        banner_t = 1.4f;
        next_speed += 5;
    }

    /* the beat quickens with it */
    float quick = 1.0f + (speed_mult - 1.0f) * 0.28f;
    if (quick > 1.6f) quick = 1.6f;
    float step = 60.0f / (cfg->bpm * quick) / 4;
    beat_acc += dt;
    static const int pace[3] = { 100, 108, 116 };
    sp_music_tempo((int)((float)pace[mode_now] * quick));
    while (beat_acc >= step) {
        beat_acc -= step;
        if (beat_step % 4 == 0)
            pulse = 1.0f;                   /* the hole throbs; the tune keeps this pace */
        beat_step++;
    }

    /* and faster still for a player far ahead */
    float lead = p_ring - zoom;
    if (lead > 4.4f) rate += (lead - 4.4f) * 0.34f;
    zoom += rate * dt;

    /* the world turns: on NORMAL from ring 6, with reversals on EXTREME and late on FAST */
    if (mode_now != SP_NORMAL || cleared >= 6) {
        if (mode_now == SP_EXTREME || (mode_now == SP_FAST && speed_mult >= 1.8f)) {
            rot_flip -= dt;
            if (rot_flip <= 0) {
                rot_dir = -rot_dir;
                float least = 4.8f - speed_mult * 0.5f;
                if (least < 2.6f) least = 2.6f;
                rot_flip = least + sp_rndf() * 2.5f;
            }
        }
        world += (float)rot_dir * cfg->rot * (1.0f + (speed_mult - 1.0f) * 0.55f) * dt;
        if (world > SP_TAU) world -= SP_TAU;
        if (world < -SP_TAU) world += SP_TAU;
    }

    ensure_ring((int)zoom + MAX_VISIBLE + 3);

    /* the joystick points on the screen, as the page's arrow keys */
    if (in->dx || in->dy) {
        float v = cfg->speed * (1.0f + (speed_mult - 1.0f) * 0.48f);  /* so the pen can keep up */
        if (in->dx && in->dy) v *= 0.70710678f;
        float vx = (float)in->dx * v, vy = (float)in->dy * v;
        float r = ring_r(p_ring);
        if (r < 18 * SC) r = 18 * SC;
        float a = p_angle + world, ca = sp_cos(a), sa = sp_sin(a);
        float d_ring = (vx * ca + vy * sa) * dt / (r * LN_RATIO);
        float d_angle = (-vx * sa + vy * ca) * dt / r;
        float s1 = fabsf(d_ring) / 0.07f, s2 = fabsf(d_angle) / (SECTOR_ANGLE * 0.08f);
        int steps = (int)ceilf(s1 > s2 ? s1 : s2);
        if (steps < 1) steps = 1;
        if (steps > 64) steps = 64;
        for (int s = 0; s < steps; s++)
            move_sub(d_ring / (float)steps, d_angle / (float)steps);
    }

    const ppt_t *last = path_at(path_len - 1);
    float da = fabsf(last->angle - p_angle);
    if (da > SP_PI) da = SP_TAU - da;
    if (fabsf(last->ring - p_ring) > 0.06f || da > 0.035f)
        path_push(p_ring, p_angle);
    while (path_len > 2 && path_at(0)->ring < zoom - 0.5f && path_at(1)->ring < zoom - 0.5f) {
        path_head = (path_head + 1) & (PATH_N - 1);
        path_len--;
    }

    int cur = (int)floorf(p_ring);
    if (cur > max_ring) {
        max_ring = cur;
        float mult = mode_now == SP_EXTREME ? 1.3f : mode_now == SP_FAST ? 1.14f : 1.0f;
        sp_tone((unsigned)(659 * mult), 28);        /* a sonar ping: through */
        sp_tone((unsigned)(988 * mult), 46);
        orb_zap = 1.0f;
        int shown = max_ring - 2;
        if (shown > 0 && shown % 10 == 0) {
            sfx_milestone();
            flash = 0.42f;
            banner_ring = shown;
            banner_speed = 0;
            banner_t = 1.4f;
        }
    }

    if (p_ring - zoom <= 0.16f)
        swallowed();
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* The look: deep space cosmos with subtle diagonal nebula bands, twinkling
 * parallax starfield, a Gargantua-style black hole with photon ring, swirling
 * multi-layered accretion disk & gravitational lensing arcs, 3D shaded orbital
 * bulkhead debris rings, and a sleek multi-layered starfighter with ion trail. */
static px_t col_rock, col_rock_hi, col_rock_lo, col_hot;

static void colours(void)
{
    col_hot = sp_mix(sp_th.accent, SP_WHITE, 128);
    col_rock = sp_mix(sp_th.bg2, RGB(118, 126, 156), 115);
    col_rock_hi = sp_mix(sp_th.bg2, RGB(214, 222, 246), 196);
    col_rock_lo = sp_mix(sp_th.bg, RGB(24, 26, 40), 140);
}

/* deep space cosmos with diagonal nebula bands and multi-depth twinkling stars */
static void sky(int cy, float t)
{
    sp_vgrad(0, 0, SP_W, cy, sp_scale(sp_th.bg, 150), sp_mix(sp_th.bg, sp_th.bg2, 165));
    sp_vgrad(0, cy, SP_W, SP_H - cy, sp_mix(sp_th.bg, sp_th.bg2, 165), sp_scale(sp_th.bg, 150));

    /* subtle diagonal nebula cloud bands varying by mode (3 layered soft bands) */
    px_t neb1 = mode_now == 0 ? RGB(34, 12, 56)
              : mode_now == 1 ? RGB(10, 28, 60)
                              : RGB(50, 10, 32);
    px_t neb2 = mode_now == 0 ? RGB(40, 18, 10)
              : mode_now == 1 ? RGB(10, 38, 54)
                              : RGB(36, 10, 46);
    int drift = (int)(sp_sin(t * 0.25f) * 6);
    sp_ellipse_add(CX - 52 + drift, cy + 42, 42, 11, sp_scale(neb1, 95));
    sp_ellipse_add(CX + 48 - drift, cy - 44, 42, 11, sp_scale(neb1, 95));
    sp_ellipse_add(CX + 10 + drift, cy - 10, 34, 9, sp_scale(neb2, 82));

    /* multi-depth twinkling parallax starfield */
    for (uint32_t i = 0; i < 56; i++) {
        uint32_t h = sp_hash(i * 2246822519u + 7u);
        int depth = (int)(i % 3);
        int x = (int)((h % SP_W + (uint32_t)((int)(t * (float)(depth + 1) * 1.4f))) % SP_W);
        int y = (int)((h >> 8) % SP_H);
        int tw = 120 + depth * 35 + (int)(sp_sin(t * (1.1f + (float)(h >> 20 & 7) * 0.35f) + (float)i) * 70);
        px_t base = (h & 0x30000) == 0 ? RGB(255, 232, 192)
                  : (h & 0x30000) == 0x10000 ? RGB(186, 222, 255)
                                             : RGB(236, 214, 255);
        px_t c = sp_scale(base, sp_clampi(tw, 40, 255));
        sp_px_add(x, y, c);
        if ((i & 7) == 0) {                 /* bright hero stars with cross flares */
            px_t r1 = sp_scale(c, 120), r2 = sp_scale(c, 50);
            sp_px_add(x - 1, y, r1); sp_px_add(x + 1, y, r1);
            sp_px_add(x, y - 1, r1); sp_px_add(x, y + 1, r1);
            sp_px_add(x - 2, y, r2); sp_px_add(x + 2, y, r2);
            sp_px_add(x, y - 2, r2); sp_px_add(x, y + 2, r2);
        }
    }
}

/* half of the multi-layered swirling elliptical accretion disk:
 * outer deep crimson/violet -> fiery orange -> hot gold/white inner plasma */
static void disc_half(int cx, int cy, float r, bool front, px_t c, float t)
{
    float rx = r * 2.15f, ry = r * 0.44f, rxi = r * 1.06f, ryi = r * 0.16f;
    px_t outer_c = sp_mix(c, mode_now == 1 ? RGB(80, 70, 220) : RGB(180, 24, 60), 140);
    px_t mid_c = c;
    px_t hot_c = sp_mix(c, RGB(255, 246, 200), 175);
    int n = (int)ry;
    for (int d = front ? 0 : -n; d <= (front ? n : -1); d++) {
        float u = (float)d / ry;
        float au = fabsf(u);
        int w = (int)(rx * sqrtf(fmaxf(0.0f, 1.0f - u * u)));
        int wi = 0;
        if ((float)(d < 0 ? -d : d) < ryi) {
            float v = (float)d / ryi;
            wi = (int)(rxi * sqrtf(fmaxf(0.0f, 1.0f - v * v)));
        }
        /* multi-band color ramp across the disk thickness */
        px_t band = au < 0.45f ? sp_mix(hot_c, mid_c, (int)(au * 440.0f))
                               : sp_mix(mid_c, outer_c, sp_clampi((int)((au - 0.45f) * 440.0f), 0, 256));
        int heat = 250 - (int)(fabsf(au - 0.48f) * 280.0f);
        px_t col = sp_scale(band, sp_clampi(heat, 55, 255));
        if (wi > 0) {
            sp_fill_add(cx - w, cy + d, w - wi, 1, col);
            sp_fill_add(cx + wi, cy + d, w - wi, 1, col);
        } else {
            sp_fill_add(cx - w, cy + d, 2 * w, 1, col);
        }
    }
    /* orbiting plasma sparks & bright swirling clumps */
    for (int k = 0; k < 4; k++) {
        float a = t * (2.4f + (float)k * 0.55f) + (float)k * 1.6f;
        float s = sp_sin(a);
        if ((s > 0) == front) {
            float rad = 0.62f + (float)(k & 1) * 0.24f;
            int x = cx + (int)(sp_cos(a) * rx * rad);
            int y = cy + (int)(s * ry * rad);
            sp_fill_add(x - 3, y, 6, 1, hot_c);
            sp_fill_add(x - 1, y - 1, 2, 3, SP_WHITE);
        }
    }
}

static void hole(int cx, int cy, float r, px_t c, float t, bool big)
{
    px_t hot = sp_mix(c, RGB(255, 248, 224), 165);
    /* ambient gravitational bloom */
    if (big) {
        sp_ellipse_add(cx, cy, (int)(r * 2.35f), (int)(r * 0.72f), sp_scale(c, 34));
        sp_disc_add(cx, cy, (int)(r * 1.48f), sp_scale(c, 46));
    } else {
        sp_disc_add(cx, cy, (int)(r * 1.55f), sp_scale(c, 36));
    }
    /* subtle gravitational lensing arcs bent above and below the event horizon */
    int lr = (int)(r * 1.18f);
    for (int side = -1; side <= 1; side += 2) {
        int prev_x = 0, prev_y = 0;
        for (int i = 0; i <= 6; i++) {
            float a = (side < 0 ? -SP_PI * 0.86f : SP_PI * 0.14f) + (float)i * (SP_PI * 0.72f / 6.0f);
            int x = cx + (int)(sp_cos(a) * (float)lr);
            int y = cy + (int)(sp_sin(a) * (float)lr * 1.06f);
            int di = i > 3 ? i - 3 : 3 - i;
            if (i > 0)
                sp_line_add(prev_x, prev_y, x, y, sp_scale(hot, 95 + (3 - di) * 28));
            prev_x = x; prev_y = y;
        }
    }
    /* back half of swirling accretion disk */
    disc_half(cx, cy, r, false, sp_scale(c, 165), t);
    /* pitch-black event horizon */
    sp_disc(cx, cy, (int)r, SP_BLACK);
    /* razor-bright golden/white Einstein photon ring */
    sp_glow_circle(cx, cy, (int)r, hot);
    sp_circle_add(cx, cy, (int)r + 1, sp_scale(SP_WHITE, 140));
    /* front half of swirling accretion disk */
    disc_half(cx, cy, r, true, sp_scale(sp_mix(c, SP_WHITE, 55), 220), t);
}

/* 3D shaded metallic/obsidian orbital bulkhead wall segment with inner lit rim,
 * outer depth shadow, and subtle structural panel dividers so gaps read razor-sharp. */
static void wall(float cx, float cy, float a0, float r0, float a1, float r1, int n,
                 float jit, float w, uint32_t seed, px_t rock, px_t lit, px_t dark)
{
    float x[9], y[9];
    bool arc = a0 != a1;
    for (int i = 0; i <= n; i++) {
        float t = (float)i / (float)n;
        float a = a0 + (a1 - a0) * t, r = r0 + (r1 - r0) * t;
        if (i && i < n) {
            float off = hash_signed(seed + (uint32_t)i * 7919u) * jit * 0.55f;
            if (arc) r += off;
            else a += off / r;
        }
        x[i] = cx + sp_cos(a) * r;
        y[i] = cy + sp_sin(a) * r;
    }
    float ox, oy;
    if (arc) {
        float am = (a0 + a1) * 0.5f;
        ox = sp_cos(am) * w; oy = sp_sin(am) * w;
    } else {
        ox = -sp_sin(a0) * w; oy = sp_cos(a0) * w;
    }
    int iox = (int)(ox + (ox < 0 ? -0.5f : 0.5f)), ioy = (int)(oy + (oy < 0 ? -0.5f : 0.5f));
    px_t mid = sp_mix(rock, lit, 72);
    for (int i = 0; i < n; i++) {
        int x0 = (int)x[i], y0 = (int)y[i], x1 = (int)x[i + 1], y1 = (int)y[i + 1];
        if ((x0 < -8 && x1 < -8) || (x0 > SP_W + 7 && x1 > SP_W + 7) ||
            (y0 < -8 && y1 < -8) || (y0 > SP_H + 7 && y1 > SP_H + 7))
            continue;
        if (w >= 1.5f) {
            int16_t q[8] = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1,
                             (int16_t)(x1 + iox), (int16_t)(y1 + ioy),
                             (int16_t)(x0 + iox), (int16_t)(y0 + ioy) };
            sp_poly_fill(q, 4, (i & 1) ? rock : mid);
            if (w >= 2.8f)
                sp_line(x0 + iox, y0 + ioy, x1 + iox, y1 + ioy, dark);
            /* bulkhead panel seam divider on major segments */
            if (i > 0 && w >= 3.6f && (i & 1) == 0)
                sp_line(x0, y0, x0 + iox, y0 + ioy, dark);
        }
        /* bright inner rim facing the black hole */
        sp_line(x0, y0, x1, y1, lit);
    }
    /* crisp illuminated end-caps so doorway gaps pop cleanly */
    if (w >= 2.6f) {
        sp_line((int)x[0], (int)y[0], (int)x[0] + iox, (int)y[0] + ioy, lit);
        sp_line((int)x[n], (int)y[n], (int)x[n] + iox, (int)y[n] + ioy, lit);
    }
}

/* sleek multi-layered starfighter at (x, y), nose towards unit (dx, dy) */
static void ship(float x, float y, float dx, float dy, float s, px_t jet, float flick)
{
    float nx = -dy, ny = dx;
    int tx = (int)(x + dx * 7.5f * s), ty = (int)(y + dy * 7.5f * s);
    int lx = (int)(x - dx * 4.5f * s + nx * 5.6f * s), ly = (int)(y - dy * 4.5f * s + ny * 5.6f * s);
    int rx = (int)(x - dx * 4.5f * s - nx * 5.6f * s), ry = (int)(y - dy * 4.5f * s - ny * 5.6f * s);
    int bx = (int)(x - dx * 2.5f * s), by = (int)(y - dy * 2.5f * s);
    /* dynamic twin-layered plasma thruster flame */
    float fl = (7.0f + flick * 6.0f) * s;
    sp_tri((int)(x - dx * 2.2f * s + nx * 2.3f * s), (int)(y - dy * 2.2f * s + ny * 2.3f * s),
           (int)(x - dx * 2.2f * s - nx * 2.3f * s), (int)(y - dy * 2.2f * s - ny * 2.3f * s),
           (int)(x - dx * (2.2f * s + fl)), (int)(y - dy * (2.2f * s + fl)), jet);
    sp_tri((int)(x - dx * 2.2f * s + nx * 1.1f * s), (int)(y - dy * 2.2f * s + ny * 1.1f * s),
           (int)(x - dx * 2.2f * s - nx * 1.1f * s), (int)(y - dy * 2.2f * s - ny * 1.1f * s),
           (int)(x - dx * (2.2f * s + fl * 0.58f)), (int)(y - dy * (2.2f * s + fl * 0.58f)), SP_WHITE);
    /* wingtip gunmetal nacelles */
    sp_line(lx, ly, (int)(x + dx * 1.2f * s + nx * 4.2f * s), (int)(y + dy * 1.2f * s + ny * 4.2f * s), RGB(110, 128, 168));
    sp_line(rx, ry, (int)(x + dx * 1.2f * s - nx * 4.2f * s), (int)(y + dy * 1.2f * s - ny * 4.2f * s), RGB(76, 88, 122));
    /* shaded swept delta wings */
    sp_tri(tx, ty, lx, ly, bx, by, RGB(224, 236, 255));
    sp_tri(tx, ty, rx, ry, bx, by, RGB(126, 144, 184));
    /* sculpted central fuselage spine & leading edge highlight */
    sp_line(tx, ty, lx, ly, SP_WHITE);
    sp_line(tx, ty, bx, by, SP_WHITE);
    /* glowing cyan cockpit canopy with glare */
    int cx_ = (int)(x + dx * 1.8f * s), cy_ = (int)(y + dy * 1.8f * s);
    sp_fill(cx_ - 1, cy_ - 1, 3, 3, RGB(24, 96, 160));
    sp_px(cx_, cy_, RGB(140, 240, 255));
}

static void draw(void)
{
    colours();
    if (!m) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }

    float cx = CX, cy = CY;
    if (shake > 0) {
        float mag = 12 * SC * (shake / 0.4f);
        cx += sp_rnd_range(-mag, mag);
        cy += sp_rnd_range(-mag, mag);
    }
    float ps = 1 + pulse * 0.02f;
    float core_r = R_CORE * ps;

    sky(CY, ambient);

    /* stars and dust that the hole pulls in on a spiral */
    for (int i = 0; i < SPARK_N; i++) {
        const spark_t *s = &m->sparks[i];
        float r = ring_r(s->ring) * ps;
        if (r < R_CORE * 0.9f || r > MAX_R)
            continue;
        float a = s->angle + world;
        int x = (int)(cx + sp_cos(a) * r), y = (int)(cy + sp_sin(a) * r);
        px_t c = sp_scale(i & 1 ? col_hot : sp_th.bright, s->alpha);
        if (s->size > 1) sp_fill_add(x, y, 2, 2, c);
        else sp_px_add(x, y, c);
    }

    bool danger = !dead && p_ring - zoom < 1.35f;
    px_t cc = danger ? RGB(255, 50, 80) : sp_th.accent;

    /* three subtle spiral gas streams feeding into the hole */
    for (int arm = 0; arm < 3; arm++) {
        float r = core_r * 1.5f;
        for (int j = 0; j < 14; j++, r *= 1.18f) {
            float a = (float)arm * (SP_TAU / 3) + (float)j * 0.36f + world - ambient * 0.5f;
            int x = (int)(cx + sp_cos(a) * r), y = (int)(cy + sp_sin(a) * r);
            px_t c = sp_scale(cc, 155 - j * 9);
            int s = j < 4 ? 1 : j < 9 ? 2 : 3;
            sp_fill_add(x, y, s, s, c);
        }
    }

    /* 3D orbital bulkhead debris rings */
    int zk = (int)floorf(zoom);
    int min_k = zk - 1 < 0 ? 0 : zk - 1;
    float r_in = ring_r((float)min_k) * ps;
    for (int k = min_k; k <= zk + MAX_VISIBLE && k <= gen_upto; k++, r_in *= RATIO) {
        float r_out = r_in * RATIO;
        if (r_out < R_CORE * 0.85f)
            continue;
        if (r_in > MAX_R)
            break;
        float outer = sp_clampf((1.15f - r_in / MAX_R) * 3.0f, 0, 1);
        float inner = sp_clampf((r_out - R_CORE * 0.85f) / (R_CORE * 0.6f), 0, 1);
        float alpha = outer * inner;
        if (alpha <= 0.02f)
            continue;
        const ring_t *rd = ring_at(k);
        float size = sp_clampf(r_out / (170 * SC), 0.45f, 1.25f);
        int depth = r_out < 75 * SC ? 1 : (cfg->depth < 2 ? cfg->depth : 2);
        int al = (int)(alpha * 256);
        int heat = (int)sp_clampf(300 - r_out * 2.5f, 48, 256);
        px_t rock = sp_scale(sp_mix(col_rock, sp_scale(cc, 165), heat / 2), al);
        px_t lit = sp_scale(sp_mix(col_rock_hi, col_hot, heat), al);
        px_t dark = sp_scale(col_rock_lo, al);
        float w = r_out * 0.052f;
        if (w > 5.5f) w = 5.5f;
        float jit = cfg->jitter * size;
        for (int c = 0; c < SECTORS; c++) {
            float a0 = (float)c * SECTOR_ANGLE + world, a1 = a0 + SECTOR_ANGLE;
            if (!(rd->arc >> c & 1)) {
                uint32_t id = (uint32_t)(k * 37 + c * 13);
                wall(cx, cy, a0, r_out, a1, r_out, 1 << depth, jit, w,
                     sp_hash(id * 193u), rock, lit, dark);
            }
            if (!(rd->spoke >> c & 1)) {
                uint32_t id = (uint32_t)(k * 53 + c * 17 + 7);
                wall(cx, cy, a1, r_in, a1, r_out, depth > 1 ? 1 << (depth - 1) : 2, jit * 0.68f, w * 0.82f,
                     sp_hash(id * 231u), rock, lit, dark);
            }
        }
    }

    /* luminous ion motion trail */
    float px = 0, py = 0, hx = 0, hy = -1;
    if (!dead) {
        float lx = 0, ly = 0;
        for (int i = 0; i < path_len; i++) {
            const ppt_t *p = path_at(i);
            float r = ring_r(p->ring) * ps;
            if (r < R_CORE * 0.65f) r = R_CORE * 0.65f;
            float a = p->angle + world;
            float x = cx + sp_cos(a) * r, y = cy + sp_sin(a) * r;
            if (i == 0) { lx = x; ly = y; continue; }
            float dx = x - lx, dy = y - ly;
            if (i == path_len - 1) {
                const ppt_t *q = path_at(i - 1);
                float rq = ring_r(q->ring) * ps, aq = q->angle + world;
                float qx = x - (cx + sp_cos(aq) * rq), qy = y - (cy + sp_sin(aq) * rq);
                float l = sqrtf(qx * qx + qy * qy);
                if (l > 0.05f) { hx = qx / l; hy = qy / l; }
                else { hx = sp_cos(a); hy = sp_sin(a); }
            }
            if (dx * dx + dy * dy < 9.0f && i < path_len - 1)
                continue;
            int fade = 256 - (path_len - 1 - i) * 3;
            if (fade < 85) fade = 85;
            px_t tc = sp_scale(col_path, fade);
            sp_line((int)lx, (int)ly, (int)x, (int)y, sp_mix(tc, SP_WHITE, fade > 210 ? 90 : 0));
            if (fade > 140) {
                px_t th = sp_scale(tc, 90);
                if (fabsf(dx) >= fabsf(dy)) {
                    sp_line_add((int)lx, (int)ly - 1, (int)x, (int)y - 1, th);
                    sp_line_add((int)lx, (int)ly + 1, (int)x, (int)y + 1, th);
                } else {
                    sp_line_add((int)lx - 1, (int)ly, (int)x - 1, (int)y, th);
                    sp_line_add((int)lx + 1, (int)ly, (int)x + 1, (int)y, th);
                }
            }
            lx = x; ly = y;
        }
        px = lx; py = ly;
    }

    hole((int)cx, (int)cy, core_r, cc, ambient, true);

    /* starfighter at the tip of the ion trail */
    if (!dead) {
        int glow_r = (int)((18 + pulse * 4 + orb_zap * 10) * SC);
        sp_disc_add((int)px, (int)py, glow_r, sp_scale(col_path, 42));
        if (orb_zap > 0.04f)
            sp_circle_add((int)px, (int)py, (int)((1.0f - orb_zap) * 15) + 5,
                          sp_scale(sp_th.bright, (int)(orb_zap * 210)));
        float flick = hash_signed((uint32_t)(ambient * 30)) * 0.5f + 0.5f;
        ship(px, py, hx, hy, 1.25f, sp_mix(col_path, SP_WHITE, (int)(flick * 120)), flick);
    }

    for (int i = 0; i < PART_N; i++) {
        const part_t *p = &m->parts[i];
        if (p->life <= 0)
            continue;
        int t = (int)(p->life / p->max_life * 256);
        sp_fill_add((int)p->x, (int)p->y, p->size, p->size, sp_scale(p->color, t > 256 ? 256 : t));
    }

    if (flash > 0.02f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(255, 244, 232), (int)(flash * 256)));

    int shown = max_ring - 2;
    int cs = (int)(elapsed * 100);
    int tenths = (int)(speed_mult * 10.0f + 0.5f);
    sp_hud_row("RING", sp_fmt("%d", shown < 0 ? 0 : shown),
               "PULL", sp_fmt("%d.%dG", tenths / 10, tenths % 10),
               "TIME", sp_fmt("%d.%02d", cs / 100, cs % 100));
    if (dead)
        return;
    if (banner_t > 0) {
        if (banner_speed)
            sp_banner(SP_W / 2, 50, sp_fmt("PULL RISING! %d.%dG", banner_speed / 10, banner_speed % 10),
                      RGB(255, 224, 102));
        else if (banner_ring)
            sp_banner(SP_W / 2, 50, sp_fmt("RING %d CLEARED!", banner_ring), SP_WHITE);
        else
            sp_banner(SP_W / 2, 50, "FLY OUTWARD", sp_th.bright);
    }
    if (danger && ((int)(ambient * 5) & 1 || p_ring - zoom > 0.8f))
        sp_banner(SP_W / 2, 248, "EVENT HORIZON!", SP_RED);
}

static int32_t score(void) { return max_ring > 2 ? max_ring - 2 : 0; }

static const char *verdict(void) { return "SPAGHETTIFIED"; }

/* the card in the launcher: nebula, Gargantua hole, 3D orbital bulkheads, banking starfighter */
static void icon(int cx, int cy, float t)
{
    colours();
    sp_ellipse_add(cx - 18, cy + 10, 68, 18, RGB(12, 5, 24));
    sp_ellipse_add(cx - 18, cy + 10, 40, 10, RGB(12, 5, 22));
    sp_ellipse_add(cx + 20, cy - 10, 60, 16, RGB(16, 7, 8));
    sp_ellipse_add(cx + 20, cy - 10, 34, 9, RGB(14, 6, 8));
    for (uint32_t i = 0; i < 22; i++) {
        uint32_t h = sp_hash(i * 977u + 5u);
        int tw = 140 + (int)(sp_sin(t * 2.2f + (float)i) * 90);
        sp_px_add(cx - 96 + (int)(h % 192), cy - 44 + (int)((h >> 8) % 88),
                  sp_scale(i & 1 ? RGB(255, 232, 198) : RGB(196, 224, 255), tw));
    }
    for (int k = 0; k < 2; k++) {
        float r = k ? 42.0f : 27.0f, rot = (k ? -0.25f : 0.4f) * t;
        uint32_t bits = k ? 0x6dbu : 0xb5du;
        for (int c = 0; c < SECTORS; c++)
            if (bits >> c & 1) {
                float a0 = (float)c * SECTOR_ANGLE + rot;
                wall((float)cx, (float)cy, a0, r, a0 + SECTOR_ANGLE, r, 2, 1.2f, k ? 3.2f : 2.2f,
                     (uint32_t)(k * 100 + c), col_rock, sp_mix(col_rock_hi, col_hot, k ? 75 : 175),
                     col_rock_lo);
            }
    }
    hole(cx, cy, 11.0f, sp_th.accent, t, false);
    /* sleek starfighter weaving outward cleanly inside the card bounds */
    float u = fmodf(t, 4.6f) / 4.6f;
    float a = t * 1.35f, r = 18.0f + u * 44.0f;
    float x = (float)cx + sp_cos(a) * r * 1.22f, y = (float)cy + sp_sin(a) * r * 0.56f;
    float dx = -sp_sin(a) * 1.22f + sp_cos(a) * 0.25f, dy = sp_cos(a) * 0.56f + sp_sin(a) * 0.12f;
    float l = sqrtf(dx * dx + dy * dy);
    dx /= l; dy /= l;
    px_t trail = RGB(90, 235, 255);
    sp_line_add((int)(x - dx * 20), (int)(y - dy * 20), (int)x, (int)y, sp_scale(trail, 150));
    sp_line_add((int)(x - dx * 12), (int)(y - dy * 12), (int)x, (int)y, sp_scale(SP_WHITE, 120));
    sp_disc_add((int)x, (int)y, 7, sp_scale(trail, 44));
    ship(x, y, dx, dy, 1.25f, trail, 0.5f + 0.5f * sp_sin(t * 30));
}

/* for the start parade: sleek starfighter banking right with glowing ion trail (no sp_th) */
static void mascot(int x, int y, float t)
{
    float bank = sp_sin(t * 2.8f) * 0.22f;
    float cy = (float)(y - 34) + sp_sin(t * 2.8f) * 5.0f;
    float dx = sp_cos(bank), dy = sp_sin(bank);
    px_t ion = RGB(84, 230, 255);
    sp_line_add(x - 20, (int)(cy - dy * 16), x - 2, (int)cy, sp_scale(ion, 110));
    sp_line_add(x - 14, (int)(cy - dy * 10) - 1, x - 2, (int)cy - 1, sp_scale(ion, 70));
    sp_line_add(x - 14, (int)(cy - dy * 10) + 1, x - 2, (int)cy + 1, sp_scale(ion, 70));
    sp_disc_add(x - 4, (int)cy, 7, sp_scale(ion, 40));
    ship((float)x, cy, dx, dy, 1.55f, ion, 0.5f + 0.5f * sp_sin(t * 28));
}

#ifdef SP_HOST
/* for the test that plays by itself */
void orbitax_peek(float *v, unsigned *spoke, unsigned *arc);
void orbitax_peek(float *v, unsigned *spoke, unsigned *arc)
{
    v[0] = p_ring; v[1] = p_angle; v[2] = world; v[3] = zoom; v[4] = dead ? 1.0f : 0.0f; v[5] = elapsed;
    int k = (int)floorf(p_ring);
    *spoke = m && k >= 0 && k <= gen_upto ? ring_at(k)->spoke : 0xfffu;
    *arc = m && k >= 0 && k <= gen_upto ? ring_at(k)->arc : 0u;
}
#endif

/* the same hole in three lights: amber, a blue-white quasar, dying crimson */
static const sp_pal_t pal[3] = {
    /* accent            bright             bg             bg2 */
    { { 255, 150, 44 },  { 255, 226, 176 }, { 5, 2, 12 },  { 34, 14, 60 } },
    { { 96, 176, 255 },  { 206, 234, 255 }, { 2, 4, 14 },  { 12, 30, 66 } },
    { { 255, 64, 120 },  { 255, 204, 220 }, { 10, 2, 8 },  { 56, 10, 40 } },
};

/* floating, driving, minor: long notes over a bass that never rests (8 bars) */
static const sp_song_t song = {
    .bpm = 126, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 8, 8 },
    .ch = {
        "l4 o5 e2 a g | f2. e | e2 g >c< | b2. r | >c2< b a | a2 f a | f2 e d | e2. r",
        "l8 o3 a>e<a>e<a>e<a>e< | f>c<f>c<f>c<f>c< | cgcgcgcg | g>d<g>d<g>d<g>d< |"
        " a>e<a>e<a>e<a>e< | f>c<f>c<f>c<f>c< | dadadada | ebebebeb",
    },
};

const sp_game_t game_orbitax = {
    .name = "HORIZON ESCAPE", .sub = "FLEE THE BLACK HOLE",
    .pal = pal, .ui = SP_UI_NEON, .song = &song,
    .help = { "STICK: STEER YOUR SHIP", "OUT THROUGH THE DEBRIS GAPS", "DON'T CROSS THE HORIZON" },
    .unit = " RINGS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
