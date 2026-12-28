/* vectorjet.c -- BLUEPRINT ACE: TACTICAL DRAFT DOGFIGHT (SPARKADE's VECTORJET).
 *
 * A drafted stealth delta fighter streaking across an aerospace schematic:
 * Prussian blueprint sky with fine drafting grid & azimuth dial, perspective
 * tactical floor with faceted elevation ridgelines, geometric interceptors
 * and armored bombers, structural girder trusses, radar spires, and luminous
 * target waypoints that restore hull and charge the Chain Lock EMP arc.
 *
 * World units as in the original: x right, y up, z into the screen; the
 * ship sits at z = 10, things appear at z = 210.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define MAX_X   11.5f
#define MIN_Y   (-4.2f)
#define MAX_Y   5.6f
#define SHIP_Z  10.0f
#define FAR_Z   210.0f
#define FLOOR_Y (-6.2f)
#define GRID    14.0f
#define FOV     187.0f          /* 0.78 of the short side */
#define CX      120
#define CY      136             /* the horizon */

#define COL_BOLT   RGB(120, 238, 255)       /* tactical laser bolt */
#define COL_RED    RGB(255, 72, 86)         /* enemy threat crimson */
#define COL_DRONE  RGB(255, 112, 82)        /* interceptor accent */
#define COL_HEAVY  RGB(255, 178, 64)        /* armored bomber accent */
#define COL_GOLD   RGB(255, 206, 62)        /* target waypoint / chain lock */

/* three aerospace blueprint palettes: Prussian blue, night-ops amber, stealth crimson */
static const sp_pal_t pal[3] = {
    /* accent             bright              bg              bg2 */
    { { 76, 210, 255 },   { 232, 248, 255 },  { 8, 24, 54 },  { 16, 44, 92 } },
    { { 255, 184, 52 },   { 255, 242, 200 },  { 14, 18, 26 }, { 28, 36, 52 } },
    { { 255, 78, 92 },    { 255, 218, 220 },  { 18, 10, 14 }, { 44, 20, 28 } },
};

/* someone whistling across the schoolyard, in C */
static const sp_song_t song = {
    .bpm = 144, .wave = { SP_WV_TRI, SP_WV_PULSE }, .vol = { 10, 5 },
    .ch = {
        "l8 o5 g4 e g >c4< a4 | g e c e g2 | a4 f a >d4< b4 | >c< b a b g2 |"
        " g4 e g >c4 e4 | d c< b a g4 r4 | a b >c d e4 c4 | d4 <b4> c2",
        "l8 o3 c r g r c r g r | c r g r c r g r | f r >c< r g r >d< r | c r g r c r g r |"
        " c r g r c r g r | g r >d< r g r >d< r | f r >c< r a r >e< r | g r g r c4 r4",
    },
};

enum { N_ENEMY = 32, N_PSHOT = 32, N_ESHOT = 20, N_OBST = 12, N_RING = 4,
       N_ARC = 32, N_SPARK = 128, N_STAR = 48,
       N_ITEM = N_ENEMY + N_PSHOT + N_ESHOT + N_OBST + N_RING };

typedef struct { float x, y, z, base_x, spin, sway_amp, sway_spd, phase; int8_t hp; bool heavy, fired; } enemy_t;
typedef struct { float x, y, z; uint16_t seed; } pshot_t;
typedef struct { float x, y, z, vx, vy; } eshot_t;
typedef struct { float x, y, z; bool hbar; } obst_t;
typedef struct { float x, y, z; bool passed; } ring_t;
typedef struct { float x1, y1, z1, x2, y2, z2, life; } arc_t;
typedef struct { float x, y, vx, vy, life; px_t col; uint8_t size; } spark_t;
typedef struct { float x, y, z; } star_t;
typedef struct { float z; uint8_t type, idx; } item_t;
enum { T_OBST, T_RING, T_ENEMY, T_ESHOT, T_PSHOT };

typedef struct {
    /* the mode */
    float flight_speed, spawn_interval, fire_chance, jagged, bolt_rate;
    px_t sky_top, sky_mid;
    /* the ship */
    float x, y, tx, ty, roll, pitch, invuln, fire_t, charge;
    int shield;
    /* the run */
    float score, world_off, spawn_t, ring_t, dying_t, time, intro_t;
    int seg, kills;
    bool dying, over;
    /* effects */
    float shake, flash;
    px_t flash_col;
    int shake_x, shake_y;
    /* things */
    int n_enemy, n_pshot, n_eshot, n_obst, n_ring, n_arc, n_spark;
    enemy_t enemy[N_ENEMY];
    pshot_t pshot[N_PSHOT];
    eshot_t eshot[N_ESHOT];
    obst_t obst[N_OBST];
    ring_t ring[N_RING];
    arc_t arc[N_ARC];
    spark_t spark[N_SPARK];
    star_t star[N_STAR];
    item_t item[N_ITEM];
} vj_t;

static vj_t *G;
static float cam_x, cam_y;      /* set once per frame */

#ifdef SP_HOST
int vectorjet_god;              /* the test: no damage, for long runs */
#endif

/* ---- projection ------------------------------------------------------------- */
typedef struct { int x, y; float s; } pt_t;

static bool project(float wx, float wy, float wz, pt_t *p)
{
    if (wz <= 0.6f)
        return false;
    float s = FOV / wz;
    p->x = CX + G->shake_x + (int)floorf((wx - cam_x) * s + 0.5f);
    p->y = CY + G->shake_y - (int)floorf((wy - cam_y) * s + 0.5f);
    p->s = s;
    return true;
}

static inline float fog_of(float z) { return sp_clampf(1.0f - z / FAR_Z, 0.1f, 1.0f); }

/* ---- blueprint schematic palette -------------------------------------------- */
static px_t c_sky_top, c_sky_bot, c_grid, c_grid_maj, c_floor, c_line, c_hill_l, c_hill_r, c_ridge, c_dust;
static int bp_mode;

static void set_blueprint(int mode)
{
    static const uint8_t P[3][10][3] = {
        /* sky_top          sky_bot          grid             grid_maj         floor            line             hill_l           hill_r           ridge             dust */
        { { 9, 28, 62 },   { 18, 52, 102 }, { 19, 48, 92 },  { 30, 74, 134 }, { 7, 22, 48 },  { 44, 118, 186 }, { 22, 66, 118 }, { 12, 38, 76 },  { 126, 222, 255 }, { 104, 184, 240 } },
        { { 12, 16, 24 },  { 26, 34, 48 },  { 26, 34, 46 },  { 48, 58, 72 },  { 9, 13, 20 },  { 146, 112, 52 }, { 42, 48, 58 },  { 22, 26, 36 },  { 255, 198, 92 },  { 196, 166, 102 } },
        { { 18, 8, 12 },   { 42, 16, 24 },  { 42, 18, 26 },  { 76, 30, 42 },  { 13, 6, 10 },  { 168, 56, 70 },  { 58, 22, 32 },  { 30, 12, 18 },  { 255, 118, 132 }, { 206, 112, 126 } },
    };
    px_t *c[10] = { &c_sky_top, &c_sky_bot, &c_grid, &c_grid_maj, &c_floor, &c_line, &c_hill_l, &c_hill_r, &c_ridge, &c_dust };
    bp_mode = mode;
    for (int i = 0; i < 10; i++)
        *c[i] = RGB(P[mode][i][0], P[mode][i][1], P[mode][i][2]);
}

/* atmospheric blueprint depth fade: 1 = crisp foreground, 0 = horizon haze */
static inline px_t fade(px_t c, float fog) { return sp_mix(c_sky_bot, c, (int)(sp_clampf(fog, 0, 1) * 256.0f)); }

static void vline(int x, int y0, int y1, int w, px_t c)
{
    if (x < 0 || x + w > SP_W)
        return;
    if (y0 < 0) y0 = 0;
    if (y1 > SP_H) y1 = SP_H;
    for (int y = y0; y < y1; y++) {
        px_t *p = sp_fb + y * SP_W + x;
        p[0] = c;
        if (w > 1) p[1] = c;
    }
}

/* Pre-baked blueprint sky above horizon: vertical Prussian gradient, crisp fine
 * drafting grid, major lines, intersection ticks, and border scale ticks. */
static px_t *page;

static void make_page(void)
{
    page = sp_alloc(sizeof(px_t) * SP_W * CY);
    if (!page)
        return;
    for (int y = 0; y < CY; y++) {
        px_t bg = sp_mix(c_sky_top, c_sky_bot, y * 256 / (CY - 1));
        px_t *row = page + y * SP_W;
        for (int x = 0; x < SP_W; x++)
            row[x] = bg;
    }
    /* minor 16px drafting grid */
    for (int y = 8; y < CY; y += 16)
        for (int x = 0; x < SP_W; x++)
            page[y * SP_W + x] = (y % 32 == 8) ? c_grid_maj : c_grid;
    for (int x = 8; x < SP_W; x += 16) {
        px_t gc = (x % 32 == 8) ? c_grid_maj : c_grid;
        for (int y = 0; y < CY; y++)
            page[y * SP_W + x] = gc;
    }
    /* subtle drafting crosshair ticks at major intersections */
    px_t tick = sp_mix(c_grid_maj, c_ridge, 70);
    for (int y = 40; y < CY - 4; y += 32)
        for (int x = 40; x < SP_W - 24; x += 32) {
            page[y * SP_W + x - 2] = tick; page[y * SP_W + x + 2] = tick;
            page[(y - 2) * SP_W + x] = tick; page[(y + 2) * SP_W + x] = tick;
        }
    /* border measurement scale ticks (safe from round corners) */
    for (int y = 48; y < CY - 4; y += 8) {
        int len = (y % 16 == 0) ? 5 : 3;
        for (int k = 0; k < len; k++) {
            page[y * SP_W + 4 + k] = tick;
            page[y * SP_W + SP_W - 5 - k] = tick;
        }
    }
}

/* the sounds */
static void snd_pen(void)   { sp_sweep(1300, 700, 10); }
static void snd_splat(void) { sp_noise(22); sp_sweep(520, 130, 60); }
static void snd_rip(void)   { sp_noise(90); sp_sweep(320, 150, 50); }
static void snd_crumple(void) { sp_noise(60); sp_quiet(30); sp_noise(90); sp_sweep(400, 70, 260); }
static void snd_hoop(void)  { sp_tone(1047, 40); sp_tone(1319, 40); sp_tone(1568, 60); }
static void snd_scribble(void) { sp_sweep(300, 1200, 50); sp_sweep(1200, 300, 40); sp_sweep(300, 1500, 50); }

/* ---- effects ---------------------------------------------------------------- */
static void explode(float wx, float wy, float wz, px_t col, int count)
{
    pt_t p;
    cam_x = G->x * 0.42f;
    cam_y = G->y * 0.38f + 1.4f;
    if (!project(wx, wy, wz, &p))
        return;
    for (int i = 0; i < count && G->n_spark < N_SPARK; i++) {
        spark_t *s = &G->spark[G->n_spark++];
        float a = sp_rndf() * SP_TAU;
        float spd = (70.0f + sp_rndf() * 210.0f) * 0.667f;
        s->x = (float)(p.x - G->shake_x);
        s->y = (float)(p.y - G->shake_y);
        s->vx = sp_cos(a) * spd;
        s->vy = sp_sin(a) * spd;
        s->life = 0.26f + sp_rndf() * 0.36f;
        s->col = i % 3 == 0 ? SP_WHITE : col;
        s->size = (uint8_t)(1 + sp_rnd(3));
    }
}

static void flash(float a, px_t col)
{
    G->flash = a;
    G->flash_col = col;
}

/* ---- the game --------------------------------------------------------------- */
static void start(int mode)
{
    static const struct { float speed, spawn, fire, jag, rate; px_t top, mid; } M[3] = {
        {  76, 1.05f, 0.35f, 1.0f, 14, RGB(3, 8, 22),  RGB(10, 34, 72) },
        {  96, 0.78f, 0.52f, 1.5f, 19, RGB(17, 3, 8),  RGB(58, 10, 26) },
        { 116, 0.58f, 0.72f, 2.0f, 25, RGB(9, 3, 19),  RGB(40, 10, 72) },
    };
    G = sp_alloc(sizeof *G);
    if (!G)
        return;
    mode = sp_clampi(mode, 0, 2);
    G->flight_speed = M[mode].speed;
    G->spawn_interval = M[mode].spawn;
    G->fire_chance = M[mode].fire;
    G->jagged = M[mode].jag;
    G->bolt_rate = M[mode].rate;
    G->sky_top = M[mode].top;
    G->sky_mid = M[mode].mid;
    G->shield = 4;
    G->charge = 40;
    G->spawn_t = 0.6f;
    G->ring_t = 4.0f;
    G->intro_t = 1.3f;
    for (int i = 0; i < N_STAR; i++) {
        G->star[i].x = (sp_rndf() - 0.5f) * 140.0f;
        G->star[i].y = -15.0f + sp_rndf() * 65.0f;
        G->star[i].z = 10.0f + sp_rndf() * FAR_Z;
    }
    set_blueprint(mode);
    make_page();
    sp_voice(SP_WV_THIN);
    sp_sweep(400, 1200, 120);
}

static void spawn_wave(void)
{
    if (sp_rndf() < 0.62f) {
        int count = 1 + (sp_rndf() < 0.5f ? 1 : 0) + (G->score > 2500 && sp_rndf() < 0.45f ? 1 : 0);
        float bx = (sp_rndf() - 0.5f) * 14.0f;
        float by = -1.5f + sp_rndf() * 5.2f;
        for (int i = 0; i < count && G->n_enemy < N_ENEMY; i++) {
            enemy_t *e = &G->enemy[G->n_enemy++];
            e->heavy = sp_rndf() < 0.28f;
            e->base_x = sp_clampf(bx + ((float)i - (float)(count - 1) * 0.5f) * 4.2f, -MAX_X + 1.5f, MAX_X - 1.5f);
            e->x = e->base_x;
            e->y = sp_clampf(by + (float)(i % 2) * 1.4f, MIN_Y + 1.2f, MAX_Y - 1.2f);
            e->z = FAR_Z + (float)i * 14.0f;
            e->hp = e->heavy ? 3 : 1;
            e->spin = sp_rndf() * SP_TAU;
            e->sway_amp = e->heavy ? 1.2f : 2.6f;
            e->sway_spd = 1.4f + sp_rndf() * 1.3f;
            e->phase = (float)sp_rnd(8);
            e->fired = false;
        }
    } else if (G->n_obst < N_OBST) {
        obst_t *o = &G->obst[G->n_obst++];
        o->hbar = sp_rndf() < 0.42f;
        o->z = FAR_Z;
        if (o->hbar) {
            o->x = 0;
            o->y = -2.2f + sp_rndf() * 6.2f;
        } else {
            o->x = (sp_rndf() - 0.5f) * (MAX_X * 1.55f);
            o->y = 0;
        }
    }
}

static void damage(void)
{
    if (G->invuln > 0 || G->dying)
        return;
#ifdef SP_HOST
    if (vectorjet_god)
        return;
#endif
    G->shield--;
    G->invuln = 1.45f;
    G->shake = 14;
    flash(0.48f, COL_RED);
    if (G->shield <= 0) {
        G->dying = true;
        G->dying_t = 1.0f;
        explode(G->x, G->y, SHIP_Z, COL_RED, 40);
        snd_crumple();
    } else
        snd_rip();
}

static void chain_lock(void)
{
    if (G->dying || G->charge < 100.0f)
        return;
    G->charge = 0;
    G->shake = 12;
    flash(0.35f, COL_GOLD);
    sp_snd_flush();
    snd_scribble();

    float px = G->x, py = G->y, pz = SHIP_Z + 2.0f;
    for (;;) {
        int best = -1;
        for (int i = 0; i < G->n_enemy; i++) {
            const enemy_t *e = &G->enemy[i];
            if (e->z > SHIP_Z + 4.0f && e->z < FAR_Z - 15.0f && (best < 0 || e->z > G->enemy[best].z))
                best = i;
        }
        if (best < 0)
            break;
        enemy_t *e = &G->enemy[best];
        if (G->n_arc < N_ARC) {
            arc_t *a = &G->arc[G->n_arc++];
            a->x1 = px; a->y1 = py; a->z1 = pz;
            a->x2 = e->x; a->y2 = e->y; a->z2 = e->z;
            a->life = 0.45f;
        }
        px = e->x; py = e->y; pz = e->z;
        explode(e->x, e->y, e->z, COL_GOLD, 12);
        G->kills++;
        G->score += e->heavy ? 350 : 180;
        *e = G->enemy[--G->n_enemy];
    }
    G->n_eshot = 0;
}

static bool update(const sp_in_t *in, float dt)
{
    if (!G)
        return false;
    G->time += dt;
    if (G->intro_t > 0) G->intro_t -= dt;
    if (G->shake > 0) G->shake = G->shake - dt * 28.0f > 0 ? G->shake - dt * 28.0f : 0;
    if (G->flash > 0) G->flash = G->flash - dt * 1.9f > 0 ? G->flash - dt * 1.9f : 0;
    if (G->shake > 0.3f) {
        G->shake_x = (int)((sp_rndf() - 0.5f) * G->shake * 0.667f);
        G->shake_y = (int)((sp_rndf() - 0.5f) * G->shake * 0.667f);
    } else
        G->shake_x = G->shake_y = 0;

    float star_spd = G->dying ? 38.0f : G->flight_speed;
    G->world_off += star_spd * dt;
    while (G->world_off >= GRID) { G->world_off -= GRID; G->seg++; }
    for (int i = 0; i < N_STAR; i++) {
        star_t *st = &G->star[i];
        st->z -= star_spd * dt;
        if (st->z <= 2.0f) {
            st->z = FAR_Z;
            st->x = (sp_rndf() - 0.5f) * 140.0f;
            st->y = -15.0f + sp_rndf() * 65.0f;
        }
    }
    float damp = 1.0f - 3.7f * dt;
    if (damp < 0) damp = 0;
    for (int i = G->n_spark - 1; i >= 0; i--) {
        spark_t *s = &G->spark[i];
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= damp; s->vy *= damp;
        s->life -= dt;
        if (s->life <= 0)
            *s = G->spark[--G->n_spark];
    }
    for (int i = G->n_arc - 1; i >= 0; i--) {
        G->arc[i].life -= dt;
        if (G->arc[i].life <= 0)
            G->arc[i] = G->arc[--G->n_arc];
    }

    if (G->dying) {
        G->dying_t -= dt;
        if (G->dying_t <= 0) {
            G->over = true;
            return false;
        }
        return true;
    }

    if (G->invuln > 0) G->invuln = G->invuln > dt ? G->invuln - dt : 0;

    if (in->dx) G->tx = sp_clampf(G->tx + (float)in->dx * 22.0f * dt, -MAX_X, MAX_X);
    if (in->dy) G->ty = sp_clampf(G->ty - (float)in->dy * 15.0f * dt, MIN_Y, MAX_Y);
    float k = dt * 11.0f < 1.0f ? dt * 11.0f : 1.0f;
    float ox = G->x, oy = G->y;
    G->x += (G->tx - G->x) * k;
    G->y += (G->ty - G->y) * k;
    float vx = (G->x - ox) / dt, vy = (G->y - oy) / dt;
    float kr = dt * 10.0f < 1.0f ? dt * 10.0f : 1.0f;
    G->roll += (sp_clampf(-vx * 0.042f, -0.68f, 0.68f) - G->roll) * kr;
    G->pitch += (sp_clampf(vy * 0.028f, -0.35f, 0.35f) - G->pitch) * kr;

    if (in->pressed & SP_B)
        chain_lock();

    G->score += dt * 35.0f;

    G->fire_t -= dt;
    if (G->fire_t <= 0) {
        G->fire_t = 0.16f;
        for (int s = -1; s <= 1; s += 2)
            if (G->n_pshot < N_PSHOT) {
                pshot_t *p = &G->pshot[G->n_pshot++];
                p->x = G->x + (float)s * 1.45f;
                p->y = G->y - 0.1f;
                p->z = SHIP_Z + 2.0f;
                p->seed = (uint16_t)sp_rnd(999);
            }
        snd_pen();
    }

    G->spawn_t -= dt;
    if (G->spawn_t <= 0) {
        spawn_wave();
        float ramp = 1.0f - G->score / 25000.0f;
        G->spawn_t = G->spawn_interval * (ramp > 0.55f ? ramp : 0.55f);
    }
    G->ring_t -= dt;
    if (G->ring_t <= 0) {
        if (G->n_ring < N_RING) {
            ring_t *r = &G->ring[G->n_ring++];
            r->x = (sp_rndf() - 0.5f) * 14.0f;
            r->y = -1.5f + sp_rndf() * 4.8f;
            r->z = FAR_Z;
            r->passed = false;
        }
        G->ring_t = 5.5f + sp_rndf() * 3.0f;
    }

    float bonus = G->score * 0.0015f;
    float spd = G->flight_speed + (bonus < 35.0f ? bonus : 35.0f);

    for (int i = G->n_pshot - 1; i >= 0; i--) {
        pshot_t *s = &G->pshot[i];
        s->z += 220.0f * dt;
        bool gone = s->z > FAR_Z;
        for (int j = G->n_enemy - 1; j >= 0 && !gone; j--) {
            enemy_t *e = &G->enemy[j];
            float dx = s->x - e->x, dy = s->y - e->y, r = e->heavy ? 2.5f : 1.9f;
            if (fabsf(s->z - e->z) < 9.5f && dx * dx + dy * dy < r * r) {
                gone = true;
                if (--e->hp <= 0) {
                    explode(e->x, e->y, e->z, e->heavy ? COL_HEAVY : COL_DRONE, 18);
                    G->kills++;
                    G->score += e->heavy ? 350 : 150;
                    G->charge += e->heavy ? 22 : 12;
                    if (G->charge > 100.0f) G->charge = 100.0f;
                    if (G->shake < 4.5f) G->shake = 4.5f;
                    snd_splat();
                    *e = G->enemy[--G->n_enemy];
                } else
                    explode(s->x, s->y, s->z, COL_HEAVY, 6);
            }
        }
        if (gone)
            *s = G->pshot[--G->n_pshot];
    }

    for (int i = G->n_enemy - 1; i >= 0; i--) {
        enemy_t *e = &G->enemy[i];
        e->z -= spd * 0.85f * dt;
        e->spin += dt * 3.2f;
        if (e->spin > SP_TAU) e->spin -= SP_TAU;
        e->x = e->base_x + sp_sin(G->time * e->sway_spd + e->phase) * e->sway_amp;

        if (!e->fired && e->z < 115.0f && e->z > 60.0f && sp_rndf() < G->fire_chance * dt * 3.5f
            && G->n_eshot < N_ESHOT) {
            e->fired = true;
            float tf = (e->z - SHIP_Z) / (spd * 1.45f);
            if (tf < 0.4f) tf = 0.4f;
            eshot_t *s = &G->eshot[G->n_eshot++];
            s->x = e->x; s->y = e->y; s->z = e->z - 2.0f;
            s->vx = (G->x - e->x) / tf * 0.65f;
            s->vy = (G->y - e->y) / tf * 0.65f;
        }

        float dx = e->x - G->x, dy = e->y - G->y;
        if (fabsf(e->z - SHIP_Z) < 4.0f && dx * dx + dy * dy < 2.2f * 2.2f) {
            explode(e->x, e->y, e->z, e->heavy ? COL_HEAVY : COL_DRONE, 20);
            *e = G->enemy[--G->n_enemy];
            damage();
            continue;
        }
        if (e->z < 2.0f)
            *e = G->enemy[--G->n_enemy];
    }

    for (int i = G->n_eshot - 1; i >= 0; i--) {
        eshot_t *s = &G->eshot[i];
        s->z -= spd * 1.45f * dt;
        s->x += s->vx * dt;
        s->y += s->vy * dt;
        float dx = s->x - G->x, dy = s->y - G->y;
        if (fabsf(s->z - SHIP_Z) < 3.4f && dx * dx + dy * dy < 1.7f * 1.7f) {
            *s = G->eshot[--G->n_eshot];
            damage();
            continue;
        }
        if (s->z < 2.0f)
            *s = G->eshot[--G->n_eshot];
    }

    for (int i = G->n_obst - 1; i >= 0; i--) {
        obst_t *o = &G->obst[i];
        o->z -= spd * dt;
        if (fabsf(o->z - SHIP_Z) < 3.2f) {
            if (!o->hbar && fabsf(G->x - o->x) < 2.3f * 0.5f + 1.15f)
                damage();
            else if (o->hbar && fabsf(G->y - o->y) < 1.2f * 0.5f + 0.9f)
                damage();
        }
        if (o->z < 2.0f)
            *o = G->obst[--G->n_obst];
    }

    for (int i = G->n_ring - 1; i >= 0; i--) {
        ring_t *r = &G->ring[i];
        r->z -= spd * dt;
        if (!r->passed && r->z <= SHIP_Z + 2.2f && r->z >= SHIP_Z - 3.2f) {
            float dx = G->x - r->x, dy = G->y - r->y;
            if (dx * dx + dy * dy < 3.5f * 3.5f) {
                r->passed = true;
                G->score += 350;
                G->charge += 35;
                if (G->charge > 100.0f) G->charge = 100.0f;
                if (G->shield < 4) G->shield++;
                flash(0.18f, COL_GOLD);
                snd_hoop();
            }
        }
        if (r->z < 2.0f)
            *r = G->ring[--G->n_ring];
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* sleek drafted azimuth compass / radar dial in the blueprint sky */
static void draw_compass(int ux, int uy, int rad, float t)
{
    px_t ring = sp_mix(c_grid_maj, c_ridge, 96);
    px_t fine = sp_mix(c_sky_top, c_ridge, 72);
    sp_circle(ux, uy, rad, ring);
    sp_circle(ux, uy, rad - 5, fine);
    /* cardinal ticks */
    for (int i = 0; i < 8; i++) {
        float a = (float)i * (SP_TAU / 8.0f);
        float c = sp_cos(a), s = sp_sin(a);
        int r0 = (i & 1) ? rad - 3 : rad - 5;
        sp_line(ux + (int)(c * (float)r0), uy + (int)(s * (float)r0),
                ux + (int)(c * (float)(rad + 2)), uy + (int)(s * (float)(rad + 2)), ring);
    }
    /* rotating radar sweep vector */
    float sw = t * 1.15f;
    sp_line_add(ux, uy, ux + (int)(sp_cos(sw) * (float)(rad - 2)),
                uy + (int)(sp_sin(sw) * (float)(rad - 2)), sp_scale(c_ridge, 160));
    sp_line_add(ux, uy, ux + (int)(sp_cos(sw - 0.18f) * (float)(rad - 3)),
                uy + (int)(sp_sin(sw - 0.18f) * (float)(rad - 3)), sp_scale(c_ridge, 70));
    sp_fill(ux - 1, uy - 1, 3, 3, c_ridge);
}

static void draw_sky(void)
{
    int sx = G->shake_x, sy = G->shake_y;
    if (page)
        memcpy(sp_fb, page, sizeof(px_t) * SP_W * CY);
    else
        sp_vgrad(0, 0, SP_W, CY, c_sky_top, c_sky_bot);
    if (sy > 0)
        sp_fill(0, CY, SP_W, sy, c_sky_bot);

    /* drafted aerospace azimuth compass in upper right sky */
    draw_compass(194 + sx, 74 + sy, 17, G->time);

    /* subtle drafted horizon altitude line */
    sp_fill(0, CY + sy, SP_W, 1, c_line);
    sp_fill(0, CY + sy + 1, SP_W, SP_H - CY - sy - 1, c_floor);
}

static void draw_world(void)
{
    pt_t a, b, c, d;
    /* crisp blueprint elevation specks rushing past */
    for (int i = 0; i < N_STAR; i++) {
        const star_t *st = &G->star[i];
        if (!project(st->x, st->y, st->z, &a))
            continue;
        float al = sp_clampf(1.0f - st->z / FAR_Z, 0.1f, 0.85f);
        px_t col = fade(c_dust, al);
        if (a.s > 6.0f) sp_fill_add(a.x, a.y, 2, 1, col);
        else sp_px_add(a.x, a.y, col);
    }

    /* tactical floor perspective blueprint grid */
    px_t edge = c_ridge, mid = c_line;
    for (int gx = -24; gx <= 24; gx += 4)
        if (project((float)gx, FLOOR_Y, 2.5f, &a) && project((float)gx, FLOOR_Y, FAR_Z, &b))
            sp_line(a.x, a.y, b.x, b.y, (gx == 16 || gx == -16) ? edge : mid);

    for (int n = 15; n >= 1; n--) {
        float z = (float)n * GRID - G->world_off;
        if (z < 2.5f)
            continue;
        float fog = 1.0f - z / FAR_Z;
        if (fog < 0.05f) fog = 0.05f;
        if (project(-24, FLOOR_Y, z, &a) && project(24, FLOOR_Y, z, &b))
            sp_fill(a.x, a.y, b.x - a.x, 1, sp_mix(c_floor, c_line, 52 + (int)(204.0f * fog)));
        /* drafted faceted elevation mountain ridgelines on both sides */
        int k = (G->seg + n) % 1000;
        float peak = 5.5f + fabsf(sp_sin((float)k * 1.7f)) * 9.5f;
        px_t fl = fade(c_hill_l, 0.25f + 0.75f * fog);
        px_t fr = fade(c_hill_r, 0.25f + 0.75f * fog);
        px_t rg = fade(c_ridge, 0.18f + 0.82f * fog);
        for (int side = -1; side <= 1; side += 2)
            if (project((float)side * 15, FLOOR_Y, z, &a) && project((float)side * 22, FLOOR_Y + peak, z, &b)
                && project((float)side * 34, FLOOR_Y, z, &c) && project((float)side * 22, FLOOR_Y, z, &d)) {
                if (a.x < -3000 || a.x > 3000 || c.x < -3000 || c.x > 3000 || b.y < -3000)
                    continue;
                /* two-tone faceted mountain shading */
                sp_tri(a.x, a.y, b.x, b.y, d.x, d.y, side < 0 ? fr : fl);
                sp_tri(d.x, d.y, b.x, b.y, c.x, c.y, side < 0 ? fl : fr);
                /* crisp blueprint ridge highlights */
                sp_line(a.x, a.y, b.x, b.y, rg);
                sp_line(b.x, b.y, c.x, c.y, sp_scale(rg, 175));
                if (fog > 0.35f)
                    sp_line(b.x, b.y, d.x, d.y, sp_scale(rg, 130));
            }
    }
}

/* sleek drafted geometric interceptor drone */
static void draw_interceptor(int x, int y, int r, float spin, float fog)
{
    px_t hull_hi = fade(RGB(72, 108, 152), fog);
    px_t hull_lo = fade(RGB(28, 46, 76), fog);
    px_t rim = fade(COL_DRONE, fog);
    px_t core = fade(SP_WHITE, fog);
    if (r < 4) {
        sp_fill(x - r, y - r, 2 * r + 1, 2 * r + 1, rim);
        return;
    }
    float cs = sp_cos(spin * 0.4f), sn = sp_sin(spin * 0.4f);
    int wx = (int)((float)r * 1.45f * cs), wy = (int)((float)r * 0.38f * sn);
    int hx = (int)((float)r * 0.35f * sn), hy = (int)((float)r * 0.92f * cs);
    /* swept outer diamond wings */
    sp_tri(x - wx, y - wy, x + hx, y - hy, x, y + r / 2, hull_hi);
    sp_tri(x + wx, y + wy, x + hx, y - hy, x, y + r / 2, hull_lo);
    sp_line(x - wx, y - wy, x + hx, y - hy, rim);
    sp_line(x + wx, y + wy, x + hx, y - hy, rim);
    sp_line(x - wx, y - wy, x, y + r / 2, rim);
    sp_line(x + wx, y + wy, x, y + r / 2, rim);
    /* inner targeting core & glowing sensor eye */
    int cr = r / 3;
    if (cr < 2) cr = 2;
    sp_disc_add(x, y, cr + 2, sp_scale(COL_RED, (int)(fog * 120)));
    sp_disc(x, y, cr, fade(COL_RED, fog));
    sp_px(x, y, core);
}

/* armored geometric heavy bomber / gunship */
static void draw_bomber(int x, int y, float sz, float spin, float fog)
{
    float ang = 0.24f * sp_sin(spin);
    float cs = sp_cos(ang), sn = sp_sin(ang);
    float w = sz * 1.05f, h = sz * 0.56f;
    if (sz < 5.0f) {
        sp_fill(x - (int)w, y - (int)h, 2 * (int)w + 1, 2 * (int)h + 1, fade(COL_HEAVY, fog));
        return;
    }
    static const float U[6] = { -1.0f, -0.45f, 0.45f, 1.0f, 0.55f, -0.55f };
    static const float V[6] = {  0.1f, -1.0f, -1.0f, 0.1f, 0.95f,  0.95f };
    int16_t p[12];
    for (int i = 0; i < 6; i++) {
        p[2 * i] = (int16_t)(x + (int)(U[i] * w * cs - V[i] * h * sn));
        p[2 * i + 1] = (int16_t)(y + (int)(U[i] * w * sn + V[i] * h * cs));
    }
    px_t armor_a = fade(RGB(76, 86, 112), fog);
    px_t armor_b = fade(RGB(42, 48, 68), fog);
    px_t rim = fade(COL_HEAVY, fog);
    px_t hi = fade(SP_WHITE, fog);
    /* upper lit fuselage & lower shaded hull */
    sp_poly_fill(p, 6, armor_b);
    sp_tri(p[0], p[1], p[2], p[3], p[4], p[5], armor_a);
    sp_tri(p[0], p[1], p[4], p[5], p[6], p[7], armor_a);
    sp_poly(p, 6, rim);
    /* structural schematic spine & twin glowing thruster/sensor cores */
    sp_line(p[0], p[1], p[6], p[7], hi);
    int er = (int)(sz * 0.18f);
    if (er < 1) er = 1;
    for (int k = -1; k <= 1; k += 2) {
        int ex = x + (int)((float)k * w * 0.36f * cs);
        int ey = y + (int)((float)k * w * 0.36f * sn);
        sp_disc_add(ex, ey, er + 2, sp_scale(COL_HEAVY, (int)(fog * 120)));
        sp_disc(ex, ey, er, fade(COL_RED, fog));
        sp_px(ex, ey, hi);
    }
}

static void draw_enemy(const enemy_t *e, float fog)
{
    pt_t p;
    if (!project(e->x, e->y, e->z, &p))
        return;
    float sz = (e->heavy ? 2.1f : 1.4f) * p.s;
    if (sz < 3.0f) sz = 3.0f;
    if (sz > 300.0f) sz = 300.0f;
    if (p.x < -400 || p.x > SP_W + 400 || p.y < -400 || p.y > SP_H + 400)
        return;
    float f = 0.42f + 0.58f * fog;
    if (e->heavy)
        draw_bomber(p.x, p.y, sz, e->spin, f);
    else
        draw_interceptor(p.x, p.y, (int)(sz * 0.76f), e->spin, f);
}

static void draw_obst(const obst_t *o, float fog)
{
    pt_t a, b;
    float f = 0.32f + 0.68f * fog;
    px_t body = fade(RGB(34, 56, 86), f);
    px_t rim = fade(c_ridge, f);
    px_t warn = fade(COL_RED, f);
    if (o->hbar) {
        /* drafted structural girder / laser barrier truss */
        if (!project(-MAX_X - 2.0f, o->y, o->z, &a) || !project(MAX_X + 2.0f, o->y, o->z, &b))
            return;
        if (a.y < -40 || a.y > SP_H + 40)
            return;
        int hh = (int)(0.6f * a.s);
        if (hh < 1) hh = 1;
        if (hh > 200) hh = 200;
        int x0 = a.x < -4 ? -4 : a.x, x1 = b.x > SP_W + 4 ? SP_W + 4 : b.x;
        sp_fill(x0, a.y - hh, x1 - x0, 2 * hh, body);
        sp_fill(x0, a.y - hh, x1 - x0, 1, rim);
        sp_fill(x0, a.y + hh, x1 - x0, 1, rim);
        /* glowing center hazard strip */
        sp_fill_add(x0, a.y, x1 - x0, 1, sp_scale(warn, 190));
        /* truss X-bracing */
        if (hh >= 3 && a.s > 2.2f) {
            int step = hh * 2;
            if (step < 8) step = 8;
            for (int x = x0; x < x1 - step; x += step) {
                sp_line(x, a.y - hh + 1, x + step, a.y + hh - 1, sp_scale(rim, 170));
                sp_line(x + step, a.y - hh + 1, x, a.y + hh - 1, sp_scale(rim, 130));
            }
        }
    } else {
        /* drafted tactical radar spire / steel pylon */
        if (!project(o->x, FLOOR_Y, o->z, &a) || !project(o->x, FLOOR_Y + 13.0f, o->z, &b))
            return;
        int pw = (int)(2.3f * a.s);
        if (pw < 2) pw = 2;
        int x0 = a.x - pw / 2, x1 = x0 + pw;
        if (x1 < -20 || x0 > SP_W + 20)
            return;
        int top = b.y < -20 ? -20 : b.y, bot = a.y > SP_H + 20 ? SP_H + 20 : a.y;
        int tip = (int)(1.8f * a.s);
        int body_top = b.y + tip;
        if (body_top < top) body_top = top;
        if (bot > body_top) {
            sp_fill(x0, body_top, pw, bot - body_top, body);
            sp_fill(x0, body_top, pw / 3, bot - body_top, fade(RGB(56, 92, 132), f));
            sp_fill(x1 - pw / 3, body_top, pw / 3, bot - body_top, fade(RGB(18, 32, 54), f));
            /* horizontal schematic rib ticks */
            if (pw >= 5) {
                int step = pw > 12 ? pw : 12;
                for (int y = body_top + step; y < bot - 2; y += step)
                    sp_fill(x0 + 1, y, pw - 2, 1, sp_scale(rim, 160));
            }
        }
        if (b.y + tip > -20 && b.y < SP_H) {
            sp_tri(x0, b.y + tip, x1, b.y + tip, a.x, b.y, fade(RGB(56, 92, 132), f));
            sp_line(x0, b.y + tip, a.x, b.y, rim);
            sp_line(x1, b.y + tip, a.x, b.y, rim);
            /* pulsing apex warning beacon */
            if (b.y >= 0 && b.y < SP_H) {
                sp_disc_add(a.x, b.y, 4, sp_scale(COL_RED, (int)(f * 160)));
                sp_fill(a.x - 1, b.y - 1, 2, 2, warn);
            }
        }
        vline(x0, body_top, bot, 1, rim);
        vline(x1, body_top, bot, 1, rim);
    }
}

static void draw_ring(const ring_t *r, float fog)
{
    pt_t p;
    if (!project(r->x, r->y, r->z, &p))
        return;
    int rad = (int)(2.9f * p.s);
    if (rad < 4) rad = 4;
    if (rad > 400)
        return;
    float f = 0.35f + 0.65f * fog;
    if (r->passed) f *= 0.35f;
    px_t gold = fade(COL_GOLD, f);
    px_t hi = fade(SP_WHITE, f);
    sp_circle_add(p.x, p.y, rad + 1, sp_scale(COL_GOLD, (int)(f * 95)));
    sp_circle(p.x, p.y, rad, gold);
    if (rad > 6) sp_circle(p.x, p.y, rad - 1, hi);
    if (rad > 12) sp_circle_add(p.x, p.y, rad - 2, sp_scale(COL_GOLD, (int)(f * 95)));
    /* four crisp tactical waypoint cardinal ticks */
    int tk = rad > 14 ? 5 : 3;
    sp_line(p.x - rad - tk, p.y, p.x - rad + 2, p.y, hi);
    sp_line(p.x + rad - 2, p.y, p.x + rad + tk, p.y, hi);
    sp_line(p.x, p.y - rad - tk, p.x, p.y - rad + 2, hi);
    sp_line(p.x, p.y + rad - 2, p.x, p.y + rad + tk, hi);
}

static void draw_eshot(const eshot_t *s)
{
    pt_t p;
    if (!project(s->x, s->y, s->z, &p))
        return;
    int r = (int)(0.55f * p.s);
    if (r < 2) r = 2;
    if (r > 40) r = 40;
    sp_disc_add(p.x, p.y, r + 3, sp_scale(COL_RED, 110));
    sp_disc(p.x, p.y, r, COL_RED);
    sp_disc(p.x, p.y, r > 2 ? r / 2 : 1, RGB(255, 224, 180));
}

static void draw_pshot(const pshot_t *s, float fog)
{
    pt_t a, b;
    if (!project(s->x, s->y, s->z, &a) || !project(s->x, s->y, s->z + 7.5f, &b))
        return;
    px_t c = sp_scale(COL_BOLT, (int)((0.45f + 0.55f * fog) * 256));
    sp_glow_line(a.x, a.y, b.x, b.y, c);
}

static void draw_things(void)
{
    int n = 0;
    item_t *it = G->item;
    for (int i = 0; i < G->n_obst; i++)  it[n++] = (item_t){ G->obst[i].z, T_OBST, (uint8_t)i };
    for (int i = 0; i < G->n_ring; i++)  it[n++] = (item_t){ G->ring[i].z, T_RING, (uint8_t)i };
    for (int i = 0; i < G->n_enemy; i++) it[n++] = (item_t){ G->enemy[i].z, T_ENEMY, (uint8_t)i };
    for (int i = 0; i < G->n_eshot; i++) it[n++] = (item_t){ G->eshot[i].z, T_ESHOT, (uint8_t)i };
    for (int i = 0; i < G->n_pshot; i++) it[n++] = (item_t){ G->pshot[i].z, T_PSHOT, (uint8_t)i };
    for (int i = 1; i < n; i++) {
        item_t t = it[i];
        int j = i - 1;
        for (; j >= 0 && it[j].z < t.z; j--)
            it[j + 1] = it[j];
        it[j + 1] = t;
    }
    for (int i = 0; i < n; i++) {
        float fog = fog_of(it[i].z);
        switch (it[i].type) {
        case T_OBST:  draw_obst(&G->obst[it[i].idx], fog); break;
        case T_RING:  draw_ring(&G->ring[it[i].idx], fog); break;
        case T_ENEMY: draw_enemy(&G->enemy[it[i].idx], fog); break;
        case T_ESHOT: draw_eshot(&G->eshot[it[i].idx]); break;
        default:      draw_pshot(&G->pshot[it[i].idx], fog); break;
        }
    }

    /* Chain Lock tactical EMP arcs */
    uint32_t tick = (uint32_t)(G->time * G->bolt_rate);
    for (int i = 0; i < G->n_arc; i++) {
        const arc_t *a = &G->arc[i];
        pt_t p, q;
        if (!project(a->x1, a->y1, a->z1, &p) || !project(a->x2, a->y2, a->z2, &q))
            continue;
        int al = (int)(sp_clampf(a->life / 0.45f, 0, 1) * 256);
        uint32_t seed = tick + (uint32_t)(a->life * 40.0f) + (uint32_t)i * 13u;
        sp_bolt(p.x, p.y, q.x, q.y, (int)(6.0f * G->jagged), seed, sp_scale(COL_GOLD, al));
        if (al > 100)
            sp_circle_add(q.x, q.y, 8 + (256 - al) / 14, sp_scale(COL_GOLD, al / 2));
    }
}

/* drafted swept-wing stealth delta fighter */
static const float ship_v[9][3] = {
    {  0.0f,  0.10f,  2.5f },   /* 0 nose */
    {  0.0f,  0.52f, -0.35f },  /* 1 dorsal canopy ridge */
    {  0.0f, -0.26f, -1.2f },   /* 2 ventral keel */
    { -2.45f, -0.14f, -1.2f },  /* 3 left wingtip */
    {  2.45f, -0.14f, -1.2f },  /* 4 right wingtip */
    { -0.78f,  0.08f, -1.45f }, /* 5 left tail/engine */
    {  0.78f,  0.08f, -1.45f }, /* 6 right tail/engine */
    { -0.92f,  0.54f, -1.55f }, /* 7 left canted stabilizer tip */
    {  0.92f,  0.54f, -1.55f }, /* 8 right canted stabilizer tip */
};

static void ship_face(const pt_t *v, int i, int j, int k, px_t fill, px_t edge)
{
    sp_tri(v[i].x, v[i].y, v[j].x, v[j].y, v[k].x, v[k].y, fill);
    sp_line(v[i].x, v[i].y, v[j].x, v[j].y, edge);
    sp_line(v[j].x, v[j].y, v[k].x, v[k].y, edge);
    sp_line(v[k].x, v[k].y, v[i].x, v[i].y, edge);
}

static void draw_fighter(void)
{
    if (G->dying)
        return;
    if (G->invuln > 0 && (int)(G->time * 16.0f) % 2 == 0)
        return;
    pt_t v[9];
    float cr = sp_cos(G->roll), sr = sp_sin(G->roll), cp = sp_cos(G->pitch), sn = sp_sin(G->pitch);
    for (int i = 0; i < 9; i++) {
        float py = ship_v[i][1] * cp - ship_v[i][2] * sn;
        float pz = ship_v[i][1] * sn + ship_v[i][2] * cp;
        float rx = ship_v[i][0] * cr - py * sr;
        float ry = ship_v[i][0] * sr + py * cr;
        if (!project(G->x + rx, G->y + ry, SHIP_Z + pz, &v[i]))
            return;
    }
    px_t edge = SP_WHITE;
    px_t wing_l = RGB(184, 224, 248);
    px_t wing_r = RGB(132, 178, 218);
    px_t fuse_l = RGB(84, 134, 186);
    px_t fuse_r = RGB(52, 92, 142);
    px_t tail_c = RGB(36, 66, 112);

    /* crisp wingtip contrails */
    for (int i = 3; i <= 4; i++) {
        int len = 7 + (int)(3.0f * sp_sin(G->time * 28.0f + (float)i));
        int dx = i == 3 ? -1 : 1;
        sp_line_add(v[i].x, v[i].y + 1, v[i].x + dx * 3, v[i].y + len, sp_scale(c_ridge, 140));
    }

    /* swept delta wings & stealth fuselage */
    ship_face(v, 0, 3, 5, wing_l, edge);
    ship_face(v, 0, 4, 6, wing_r, edge);
    ship_face(v, 0, 5, 1, fuse_l, edge);
    ship_face(v, 0, 6, 1, fuse_r, edge);
    ship_face(v, 5, 6, 1, tail_c, edge);
    ship_face(v, 5, 6, 2, RGB(24, 46, 82), edge);
    /* canted twin tail fins (sleek, attached along rear engine nacelles) */
    int ml_x = (v[5].x * 2 + v[0].x) / 3, ml_y = (v[5].y * 2 + v[0].y) / 3;
    int mr_x = (v[6].x * 2 + v[0].x) / 3, mr_y = (v[6].y * 2 + v[0].y) / 3;
    sp_tri(v[5].x, v[5].y, v[7].x, v[7].y, ml_x, ml_y, fuse_l);
    sp_line(v[5].x, v[5].y, v[7].x, v[7].y, c_ridge);
    sp_line(v[7].x, v[7].y, ml_x, ml_y, edge);
    sp_tri(v[6].x, v[6].y, v[8].x, v[8].y, mr_x, mr_y, fuse_r);
    sp_line(v[6].x, v[6].y, v[8].x, v[8].y, c_ridge);
    sp_line(v[8].x, v[8].y, mr_x, mr_y, edge);

    /* glowing cockpit canopy facet */
    int cx0 = (v[0].x * 2 + v[1].x * 3) / 5, cy0 = (v[0].y * 2 + v[1].y * 3) / 5;
    int clx = (v[5].x + v[1].x * 2) / 3, cly = (v[5].y + v[1].y * 2) / 3;
    int crx = (v[6].x + v[1].x * 2) / 3, cry = (v[6].y + v[1].y * 2) / 3;
    sp_tri(cx0, cy0, clx, cly, crx, cry, sp_th.accent);
    sp_line(cx0, cy0, (clx + crx) / 2, (cly + cry) / 2, SP_WHITE);

    /* twin glowing thruster plumes */
    int pulse = 3 + ((int)(G->time * 36.0f) & 1);
    for (int i = 5; i <= 6; i++) {
        int tx = (v[i].x * 2 + v[2].x) / 3, ty = (v[i].y * 2 + v[2].y) / 3 + 1;
        sp_disc_add(tx, ty, pulse + 3, sp_scale(sp_th.accent, 140));
        sp_disc(tx, ty, pulse - 1, SP_WHITE);
    }

    /* tactical HUD aiming reticles ahead */
    static const struct { float z; int sz, al; } ret[2] = { { 92, 8, 120 }, { 44, 13, 210 } };
    for (int n = 0; n < 2; n++) {
        pt_t r;
        if (!project(G->x, G->y, ret[n].z, &r))
            continue;
        px_t c = sp_scale(c_ridge, ret[n].al);
        int s = ret[n].sz, b = s * 38 / 100;
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2) {
                int x = r.x + sx * s, y = r.y + sy * s;
                sp_line_add(x, y, x - sx * b, y, c);
                sp_line_add(x, y - sy, x, y - sy * b, c);
            }
        if (n == 1)
            sp_px_add(r.x, r.y, sp_th.bright);
    }
}

static void draw(void)
{
    if (!G) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    cam_x = G->x * 0.42f;
    cam_y = G->y * 0.38f + 1.4f;
    draw_sky();
    draw_world();
    draw_things();
    draw_fighter();

    /* glowing schematic debris sparks */
    for (int i = 0; i < G->n_spark; i++) {
        const spark_t *s = &G->spark[i];
        int sz = s->life > 0.2f ? s->size + 1 : s->size;
        sp_fill_add((int)s->x + G->shake_x - sz / 2, (int)s->y + G->shake_y - sz / 2, sz, sz, s->col);
    }
    /* subtle additive flash frame on impact/ring */
    if (G->flash > 0.02f) {
        int a = (int)(G->flash * 140.0f);
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(G->flash_col, a));
    }

    /* tactical HUD: SCORE, HULL, BOOST */
    sp_hud_row("SCORE", sp_fmt("%d", (int)G->score), "HULL", "", "BOOST",
               G->charge >= 100.0f ? "READY" : sp_fmt("%d%%", (int)G->charge));
    for (int i = 0; i < 4; i++) {
        int x = 95 + i * 13, y = 26;
        if (i < G->shield) {
            sp_tri(x + 5, y, x, y + 7, x + 10, y + 7, sp_th.bright);
            sp_line(x + 5, y, x + 5, y + 7, sp_th.accent);
        } else {
            sp_line(x + 5, y, x, y + 7, sp_th.dim);
            sp_line(x + 5, y, x + 10, y + 7, sp_th.dim);
            sp_line(x, y + 7, x + 10, y + 7, sp_th.dim);
        }
    }
    if (G->over)
        return;
    if (G->charge >= 100.0f && !G->dying) {
        if ((int)(G->time * 3.0f) % 3 != 2)
            sp_banner(SP_W / 2, 246, "B: CHAIN LOCK!", COL_GOLD);
    } else {
        sp_text(SP_F_S, 84 - sp_text_w(SP_F_S, "BOOST"), 259, "BOOST", sp_th.bright);
        sp_bar(90, 262, 92, 5, G->charge / 100.0f, sp_th.accent);
    }
    if (G->intro_t > 0)
        sp_banner(SP_W / 2, 62, "ENGAGE!", sp_th.bright);
}

static int32_t score(void) { return G ? (int32_t)G->score : 0; }

static const char *verdict(void) { return "SHOT DOWN"; }

/* ---- icon 3D miniature helpers (clipped strictly inside the 200x100 launcher card) ---- */
static bool vj_clip_line(int *ax, int *ay, int *bx, int *by, int x0, int y0, int x1, int y1)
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

static void vj_line(int x0, int y0, int x1, int y1, int lx0, int ly0, int lx1, int ly1, px_t c, int mode)
{
    int pad = mode == 2 ? 2 : 0;
    if (!vj_clip_line(&x0, &y0, &x1, &y1, lx0 + pad, ly0 + pad, lx1 - pad, ly1 - pad))
        return;
    if (mode == 2)      sp_glow_line(x0, y0, x1, y1, c);
    else if (mode == 1) sp_line_add(x0, y0, x1, y1, c);
    else                sp_line(x0, y0, x1, y1, c);
}

static int vj_clip_edge(const int16_t *in, int n, int axis, int lim, int keep_ge, int16_t *out)
{
    if (n <= 0) return 0;
    int m = 0;
    int px = in[2 * (n - 1)], py = in[2 * (n - 1) + 1];
    int pin = keep_ge ? ((axis ? py : px) >= lim) : ((axis ? py : px) <= lim);
    for (int i = 0; i < n; i++) {
        int qx = in[2 * i], qy = in[2 * i + 1];
        int qin = keep_ge ? ((axis ? qy : qx) >= lim) : ((axis ? qy : qx) <= lim);
        if (pin != qin && m < 16) {
            int da = axis ? (qy - py) : (qx - px);
            int ix = axis ? px + (da ? (int)((int64_t)(qx - px) * (lim - py) / da) : 0) : lim;
            int iy = axis ? lim : py + (da ? (int)((int64_t)(qy - py) * (lim - px) / da) : 0);
            out[2 * m] = (int16_t)ix; out[2 * m + 1] = (int16_t)iy; m++;
        }
        if (qin && m < 16) { out[2 * m] = (int16_t)qx; out[2 * m + 1] = (int16_t)qy; m++; }
        px = qx; py = qy; pin = qin;
    }
    return m;
}

static void vj_tri(int x0, int y0, int x1, int y1, int x2, int y2,
                   int lx0, int ly0, int lx1, int ly1, px_t c)
{
    int16_t a[32] = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2 };
    int16_t b[32];
    int n = vj_clip_edge(a, 3, 0, lx0, 1, b);
    n = vj_clip_edge(b, n, 0, lx1, 0, a);
    n = vj_clip_edge(a, n, 1, ly0, 1, b);
    n = vj_clip_edge(b, n, 1, ly1, 0, a);
    if (n >= 3)
        sp_poly_fill(a, n, c);
}

static bool vj_proj(float wx, float wy, float wz, int vx, int hy, float icx, float icy, pt_t *p)
{
    if (wz <= 0.8f) return false;
    float s = 96.0f / wz;
    p->x = vx + (int)floorf((wx - icx) * s + 0.5f);
    p->y = hy - (int)floorf((wy - icy) * s + 0.5f);
    p->s = s;
    return true;
}

/* the card: exact 3D miniature of BLUEPRINT ACE gameplay — scrolling faceted mountain
 * canyon, 3D stealth delta fighter with twin tail fins & HUD reticles, golden waypoint
 * gate pass-through, and twin laser bolts intercepting a weaving drone ahead */
static void icon(int cx, int cy, float t)
{
    int mode = 0;
    for (int m = 1; m < 3; m++)
        if (sp_th.accent == RGB(pal[m].accent[0], pal[m].accent[1], pal[m].accent[2]))
            mode = m;
    set_blueprint(mode);

    const int x0 = cx - 99, y0 = cy - 49, x1 = cx + 99, y1 = cy + 49;
    const int hy = cy - 3;

    /* fighter smooth flight path & 3D banking (exact gameplay dynamics) */
    float fx = sp_sin(t * 0.92f) * 4.8f;
    float fy = -0.5f + sp_sin(t * 1.45f) * 1.3f;
    float fvx = sp_cos(t * 0.92f) * 4.8f * 0.92f;
    float fvy = sp_cos(t * 1.45f) * 1.3f * 1.45f;
    float froll = sp_clampf(-fvx * 0.085f, -0.52f, 0.52f);
    float fpitch = sp_clampf(fvy * 0.06f, -0.25f, 0.25f);
    float icx = fx * 0.42f, icy = fy * 0.38f + 1.4f;

    /* 1. Blueprint sky + minor/major drafting grid + crosshair ticks + azimuth compass */
    sp_vgrad(x0, y0, x1 - x0 + 1, hy - y0, c_sky_top, c_sky_bot);
    sp_fill(x0, hy, x1 - x0 + 1, y1 - hy + 1, c_floor);
    for (int y = y0 + 8; y < hy; y += 10)
        sp_fill(x0, y, x1 - x0 + 1, 1, ((y - y0) % 20 == 8) ? c_grid_maj : c_grid);
    for (int x = x0 + 10; x <= x1; x += 12)
        vline(x, y0, hy, 1, ((x - x0) % 24 == 10) ? c_grid_maj : c_grid);
    px_t tick = sp_mix(c_grid_maj, c_ridge, 70);
    for (int y = y0 + 18; y < hy - 4; y += 20)
        for (int x = x0 + 22; x < x1 - 12; x += 24) {
            sp_px(x - 1, y, tick); sp_px(x + 1, y, tick);
            sp_px(x, y - 1, tick); sp_px(x, y + 1, tick);
        }
    draw_compass(cx + 58, y0 + 17, 11, t);

    /* rushing blueprint elevation specks */
    for (int i = 0; i < 18; i++) {
        uint32_t h = sp_hash((uint32_t)i * 4999u + 7u);
        float sx = ((float)(h & 255) / 255.0f - 0.5f) * 90.0f;
        float sy = -4.0f + (float)((h >> 8) & 255) / 255.0f * 42.0f;
        float sz = 160.0f - fmodf(t * 58.0f + (float)i * 9.3f, 154.0f);
        pt_t sp;
        if (vj_proj(sx, sy, sz, cx, hy, icx, icy, &sp) &&
            sp.x >= x0 + 1 && sp.x <= x1 - 2 && sp.y >= y0 + 1 && sp.y < hy)
            sp_px_add(sp.x, sp.y, fade(c_dust, sp_clampf(1.0f - sz / 165.0f, 0.15f, 0.85f)));
    }

    /* 2. Tactical 3D perspective floor + scrolling 3D faceted mountain canyon */
    sp_fill(x0, hy, x1 - x0 + 1, 1, c_line);
    pt_t a, b, c, d;
    for (int gx = -24; gx <= 24; gx += 4)
        if (vj_proj((float)gx, FLOOR_Y, 1.8f, cx, hy, icx, icy, &a) &&
            vj_proj((float)gx, FLOOR_Y, 180.0f, cx, hy, icx, icy, &b))
            vj_line(a.x, a.y, b.x, b.y, x0, hy, x1, y1, (gx == 16 || gx == -16) ? c_ridge : c_line, 0);

    float wspd = 66.0f;
    float woff = fmodf(t * wspd, GRID);
    int seg = (int)floorf(t * wspd / GRID);
    for (int n = 13; n >= 1; n--) {
        float z = (float)n * GRID - woff;
        if (z < 1.8f)
            continue;
        float fog = sp_clampf(1.0f - z / 185.0f, 0.06f, 1.0f);
        if (vj_proj(-24.0f, FLOOR_Y, z, cx, hy, icx, icy, &a) &&
            vj_proj(24.0f, FLOOR_Y, z, cx, hy, icx, icy, &b)) {
            int lx = a.x < x0 ? x0 : a.x, rx = b.x > x1 ? x1 : b.x;
            if (a.y >= hy && a.y <= y1 && rx > lx)
                sp_fill(lx, a.y, rx - lx, 1, sp_mix(c_floor, c_line, 52 + (int)(204.0f * fog)));
        }
        int k = (seg + n) % 1000;
        float peak = 5.5f + fabsf(sp_sin((float)k * 1.7f)) * 9.0f;
        px_t fl = fade(c_hill_l, 0.25f + 0.75f * fog);
        px_t fr = fade(c_hill_r, 0.25f + 0.75f * fog);
        px_t rg = fade(c_ridge, 0.18f + 0.82f * fog);
        for (int side = -1; side <= 1; side += 2) {
            if (vj_proj((float)side * 15.0f, FLOOR_Y, z, cx, hy, icx, icy, &a) &&
                vj_proj((float)side * 22.0f, FLOOR_Y + peak, z, cx, hy, icx, icy, &b) &&
                vj_proj((float)side * 34.0f, FLOOR_Y, z, cx, hy, icx, icy, &c) &&
                vj_proj((float)side * 22.0f, FLOOR_Y, z, cx, hy, icx, icy, &d)) {
                vj_tri(a.x, a.y, b.x, b.y, d.x, d.y, x0, y0, x1, y1, side < 0 ? fr : fl);
                vj_tri(d.x, d.y, b.x, b.y, c.x, c.y, x0, y0, x1, y1, side < 0 ? fl : fr);
                vj_line(a.x, a.y, b.x, b.y, x0, y0, x1, y1, rg, 0);
                vj_line(b.x, b.y, c.x, c.y, x0, y0, x1, y1, sp_scale(rg, 175), 0);
                if (fog > 0.35f)
                    vj_line(b.x, b.y, d.x, d.y, x0, y0, x1, y1, sp_scale(rg, 130), 0);
            }
        }
    }

    /* 3. Golden waypoint ring flying toward camera — fighter flies cleanly through it! */
    float rper = 3.2f;
    float rcyc = floorf(t / rper);
    float ur = fmodf(t / rper, 1.0f);
    float rz = 160.0f - ur * 157.5f;
    float t_pass = (rcyc + (160.0f - SHIP_Z) / 157.5f) * rper;
    float rx = sp_sin(t_pass * 0.92f) * 4.8f;
    float ry = -0.5f + sp_sin(t_pass * 1.45f) * 1.3f;
    pt_t rp;
    if (rz > 2.2f && vj_proj(rx, ry, rz, cx, hy, icx, icy, &rp)) {
        int rad = (int)(2.9f * rp.s);
        if (rad < 3) rad = 3;
        float rf = 0.35f + 0.65f * sp_clampf(1.0f - rz / 170.0f, 0.0f, 1.0f);
        if (rz < SHIP_Z) rf *= sp_clampf((rz - 2.2f) / (SHIP_Z - 2.2f), 0.15f, 0.55f);
        px_t gold = fade(COL_GOLD, rf);
        px_t hi = fade(SP_WHITE, rf);
        enum { RSEG = 20 };
        int px0 = rp.x + rad, py0 = rp.y;
        for (int i = 1; i <= RSEG; i++) {
            float ang = (float)i * (SP_TAU / (float)RSEG);
            int px1 = rp.x + (int)(sp_cos(ang) * (float)rad);
            int py1 = rp.y + (int)(sp_sin(ang) * (float)rad);
            vj_line(px0, py0, px1, py1, x0, y0, x1, y1, gold, 0);
            if (rad > 7)
                vj_line(px0, py0, px1, py1, x0, y0, x1, y1, sp_scale(COL_GOLD, (int)(rf * 105.0f)), 1);
            px0 = px1; py0 = py1;
        }
        int tk = rad > 12 ? 4 : 2;
        vj_line(rp.x - rad - tk, rp.y, rp.x - rad + 2, rp.y, x0, y0, x1, y1, hi, 0);
        vj_line(rp.x + rad - 2, rp.y, rp.x + rad + tk, rp.y, x0, y0, x1, y1, hi, 0);
        vj_line(rp.x, rp.y - rad - tk, rp.x, rp.y - rad + 2, x0, y0, x1, y1, hi, 0);
        vj_line(rp.x, rp.y + rad - 2, rp.x, rp.y + rad + tk, x0, y0, x1, y1, hi, 0);
    }

    /* 4. Approaching interceptor drone + twin 3D laser bolts + spark burst on hit */
    float dper = 2.4f;
    float ud = fmodf(t / dper + 0.45f, 1.0f);
    float dcyc = floorf(t / dper + 0.45f);
    float t_hit = (dcyc - 0.45f + 0.72f) * dper;
    float dx_tgt = sp_sin(t_hit * 0.92f) * 4.8f;
    float dy_tgt = -0.5f + sp_sin(t_hit * 1.45f) * 1.3f;
    if (ud < 0.72f) {
        float du = ud / 0.72f;
        float dz = 165.0f - du * 122.0f;
        float dx = dx_tgt + sp_sin(t * 2.8f) * 2.2f * (1.0f - du);
        float dy = dy_tgt + 0.6f * (1.0f - du);
        pt_t ep;
        if (vj_proj(dx, dy, dz, cx, hy, icx, icy, &ep)) {
            int er = (int)(1.4f * ep.s * 0.76f);
            if (er < 3) er = 3;
            if (er > 14) er = 14;
            if (ep.x >= x0 + er + 4 && ep.x <= x1 - er - 4 && ep.y >= y0 + er + 4 && ep.y <= y1 - er - 4)
                draw_interceptor(ep.x, ep.y, er, t * 3.2f, 0.42f + 0.58f * (1.0f - dz / 180.0f));
        }
    } else if (ud < 0.96f) {
        float bu = (ud - 0.72f) / 0.24f;
        pt_t ep;
        if (vj_proj(dx_tgt, dy_tgt, 43.0f, cx, hy, icx, icy, &ep)) {
            int fade_a = (int)((1.0f - bu) * 255.0f);
            for (int i = 0; i < 8; i++) {
                float ang = (float)i * (SP_TAU / 8.0f) + 0.3f;
                int dist = (int)(bu * (10.0f + (float)(i & 1) * 6.0f));
                int px_ = ep.x + (int)(sp_cos(ang) * (float)dist);
                int py_ = ep.y + (int)(sp_sin(ang) * (float)dist);
                if (px_ >= x0 + 2 && px_ <= x1 - 2 && py_ >= y0 + 2 && py_ <= y1 - 2)
                    sp_fill_add(px_, py_, 2, 2, sp_scale((i & 1) ? COL_DRONE : SP_WHITE, fade_a));
            }
        }
    }

    /* twin streaming 3D laser bolts firing ahead */
    for (int b_i = 0; b_i < 2; b_i++) {
        float bu = fmodf(t * 2.4f + (float)b_i * 0.5f, 1.0f);
        float bz = SHIP_Z + 3.0f + bu * 135.0f;
        float bx_off = sp_sin((t - bu / 2.4f) * 0.92f) * 4.8f;
        float by_off = -0.5f + sp_sin((t - bu / 2.4f) * 1.45f) * 1.3f;
        float bfog = 0.45f + 0.55f * sp_clampf(1.0f - bz / 170.0f, 0.0f, 1.0f);
        px_t bc = sp_scale(COL_BOLT, (int)(bfog * 256.0f));
        for (int s = -1; s <= 1; s += 2) {
            pt_t p0, p1;
            if (vj_proj(bx_off + (float)s * 1.45f, by_off - 0.1f, bz, cx, hy, icx, icy, &p0) &&
                vj_proj(bx_off + (float)s * 1.45f, by_off - 0.1f, bz + 9.0f, cx, hy, icx, icy, &p1))
                vj_line(p0.x, p0.y, p1.x, p1.y, x0, y0, x1, y1, bc, 2);
        }
    }

    /* 5. Exact 3D stealth delta fighter (ship_v[9][3]) + twin tail fins + aiming reticles */
    pt_t v[9];
    float cr = sp_cos(froll), sr = sp_sin(froll), cp = sp_cos(fpitch), sn = sp_sin(fpitch);
    bool ok = true;
    for (int i = 0; i < 9; i++) {
        float py = ship_v[i][1] * cp - ship_v[i][2] * sn;
        float pz = ship_v[i][1] * sn + ship_v[i][2] * cp;
        float rx_ = ship_v[i][0] * cr - py * sr;
        float ry_ = ship_v[i][0] * sr + py * cr;
        if (!vj_proj(fx + rx_, fy + ry_, SHIP_Z + pz, cx, hy, icx, icy, &v[i]))
            ok = false;
    }
    if (ok) {
        px_t edge = SP_WHITE;
        px_t wing_l = RGB(184, 224, 248), wing_r = RGB(132, 178, 218);
        px_t fuse_l = RGB(84, 134, 186),  fuse_r = RGB(52, 92, 142);
        px_t tail_c = RGB(36, 66, 112);

        /* wingtip contrails */
        for (int i = 3; i <= 4; i++) {
            int len = 5 + (int)(2.0f * sp_sin(t * 28.0f + (float)i));
            int dx = i == 3 ? -1 : 1;
            vj_line(v[i].x, v[i].y + 1, v[i].x + dx * 2, v[i].y + len, x0, y0, x1, y1, sp_scale(c_ridge, 140), 1);
        }
        /* delta wings & stealth fuselage */
        int faces[6][3] = { {0,3,5}, {0,4,6}, {0,5,1}, {0,6,1}, {5,6,1}, {5,6,2} };
        px_t fcol[6] = { wing_l, wing_r, fuse_l, fuse_r, tail_c, RGB(24, 46, 82) };
        for (int f = 0; f < 6; f++) {
            int i0 = faces[f][0], i1 = faces[f][1], i2 = faces[f][2];
            vj_tri(v[i0].x, v[i0].y, v[i1].x, v[i1].y, v[i2].x, v[i2].y, x0, y0, x1, y1, fcol[f]);
            vj_line(v[i0].x, v[i0].y, v[i1].x, v[i1].y, x0, y0, x1, y1, edge, 0);
            vj_line(v[i1].x, v[i1].y, v[i2].x, v[i2].y, x0, y0, x1, y1, edge, 0);
            vj_line(v[i2].x, v[i2].y, v[i0].x, v[i0].y, x0, y0, x1, y1, edge, 0);
        }
        /* canted twin tail fins */
        int ml_x = (v[5].x * 2 + v[0].x) / 3, ml_y = (v[5].y * 2 + v[0].y) / 3;
        int mr_x = (v[6].x * 2 + v[0].x) / 3, mr_y = (v[6].y * 2 + v[0].y) / 3;
        vj_tri(v[5].x, v[5].y, v[7].x, v[7].y, ml_x, ml_y, x0, y0, x1, y1, fuse_l);
        vj_line(v[5].x, v[5].y, v[7].x, v[7].y, x0, y0, x1, y1, c_ridge, 0);
        vj_line(v[7].x, v[7].y, ml_x, ml_y, x0, y0, x1, y1, edge, 0);
        vj_tri(v[6].x, v[6].y, v[8].x, v[8].y, mr_x, mr_y, x0, y0, x1, y1, fuse_r);
        vj_line(v[6].x, v[6].y, v[8].x, v[8].y, x0, y0, x1, y1, c_ridge, 0);
        vj_line(v[8].x, v[8].y, mr_x, mr_y, x0, y0, x1, y1, edge, 0);

        /* glowing cockpit canopy */
        int cx0 = (v[0].x * 2 + v[1].x * 3) / 5, cy0 = (v[0].y * 2 + v[1].y * 3) / 5;
        int clx = (v[5].x + v[1].x * 2) / 3, cly = (v[5].y + v[1].y * 2) / 3;
        int crx = (v[6].x + v[1].x * 2) / 3, cry = (v[6].y + v[1].y * 2) / 3;
        vj_tri(cx0, cy0, clx, cly, crx, cry, x0, y0, x1, y1, sp_th.accent);
        vj_line(cx0, cy0, (clx + crx) / 2, (cly + cry) / 2, x0, y0, x1, y1, SP_WHITE, 0);

        /* twin glowing thruster plumes */
        int pulse = 2 + ((int)(t * 36.0f) & 1);
        for (int i = 5; i <= 6; i++) {
            int tx = (v[i].x * 2 + v[2].x) / 3, ty = (v[i].y * 2 + v[2].y) / 3 + 1;
            if (tx >= x0 + 6 && tx <= x1 - 6 && ty >= y0 + 6 && ty <= y1 - 6) {
                sp_disc_add(tx, ty, pulse + 2, sp_scale(sp_th.accent, 145));
                sp_disc(tx, ty, pulse - 1 > 1 ? pulse - 1 : 1, SP_WHITE);
            }
        }
    }

    /* dual tactical HUD aiming reticles ahead */
    static const struct { float z; int sz, al; } ret[2] = { { 92, 5, 115 }, { 44, 8, 200 } };
    for (int n = 0; n < 2; n++) {
        pt_t r;
        if (!vj_proj(fx, fy, ret[n].z, cx, hy, icx, icy, &r))
            continue;
        px_t col = sp_scale(c_ridge, ret[n].al);
        int s = ret[n].sz, bk = s * 40 / 100;
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2) {
                int x = r.x + sx * s, y = r.y + sy * s;
                vj_line(x, y, x - sx * bk, y, x0, y0, x1, y1, col, 1);
                vj_line(x, y - sy, x, y - sy * bk, x0, y0, x1, y1, col, 1);
            }
        if (n == 1 && r.x >= x0 + 1 && r.x <= x1 - 1 && r.y >= y0 + 1 && r.y <= y1 - 1)
            sp_px_add(r.x, r.y, sp_th.bright);
    }

    /* subtle golden flash when slipping through the waypoint ring */
    if (rz <= SHIP_Z && rz > SHIP_Z - 14.0f) {
        int a_f = (int)((1.0f - (SHIP_Z - rz) / 14.0f) * 34.0f);
        sp_fill_add(x0, y0, x1 - x0 + 1, y1 - y0 + 1, sp_scale(COL_GOLD, a_f));
    }
}

/* parade mascot: sleek drafted delta stealth fighter flying right (own colors only, no sp_th) */
static void mascot(int x, int y, float t)
{
    int fy = y - 22 + (int)(sp_sin(t * 4.2f) * 3.0f);
    const px_t hull_hi = RGB(178, 222, 250), hull_lo = RGB(62, 112, 168);
    const px_t wing_dk = RGB(30, 62, 110), edge = RGB(236, 248, 255), cyan = RGB(76, 218, 255);
    /* thruster flame */
    int fl = 8 + ((int)(t * 30.0f) & 3);
    sp_tri(x - 14, fy - 2, x - 14, fy + 4, x - 14 - fl, fy + 1, cyan);
    sp_disc_add(x - 15, fy + 1, 5, RGB(30, 96, 130));
    sp_fill(x - 16, fy, 3, 2, SP_WHITE);
    /* far wing & tail fin */
    sp_tri(x + 2, fy - 1, x - 14, fy - 10, x - 10, fy - 1, wing_dk);
    sp_line(x + 2, fy - 1, x - 14, fy - 10, cyan);
    /* sleek fuselage */
    sp_tri(x + 19, fy + 1, x - 14, fy - 3, x - 12, fy + 5, hull_hi);
    sp_tri(x + 19, fy + 1, x - 12, fy + 5, x - 14, fy + 2, hull_lo);
    /* near swept delta wing */
    sp_tri(x + 5, fy + 2, x - 15, fy + 11, x - 10, fy + 2, hull_lo);
    /* glowing canopy */
    sp_tri(x + 9, fy, x + 1, fy - 4, x - 2, fy, cyan);
    sp_line(x + 9, fy, x + 1, fy - 4, SP_WHITE);
    /* crisp blueprint vector edges */
    sp_line(x + 19, fy + 1, x - 14, fy - 3, edge);
    sp_line(x + 19, fy + 1, x - 12, fy + 5, edge);
    sp_line(x + 5, fy + 2, x - 15, fy + 11, edge);
    sp_line(x - 15, fy + 11, x - 10, fy + 2, cyan);
}

#ifdef SP_HOST
/* the test's pilot: flies around what hurts, through rings, at drones */
uint32_t vectorjet_autopilot(void)
{
    if (!G || G->dying)
        return 0;
    float spd = G->flight_speed + (G->score * 0.0015f < 35.0f ? G->score * 0.0015f : 35.0f);
    float wx = G->tx, wy = G->ty;
    bool have = false;
    float best = 1e9f;
    for (int i = 0; i < G->n_ring; i++)
        if (!G->ring[i].passed && G->ring[i].z > SHIP_Z && G->ring[i].z < 150.0f && G->ring[i].z < best) {
            best = G->ring[i].z; wx = G->ring[i].x; wy = G->ring[i].y; have = true;
        }
    if (!have)
        for (int i = 0; i < G->n_enemy; i++)
            if (G->enemy[i].z > 40.0f && G->enemy[i].z < best) {
                best = G->enemy[i].z; wx = G->enemy[i].x; wy = G->enemy[i].y; have = true;
            }
    for (int i = 0; i < G->n_obst; i++) {
        const obst_t *o = &G->obst[i];
        float tt = (o->z - SHIP_Z) / spd;
        if (tt > 1.4f || o->z < SHIP_Z - 4.0f)
            continue;
        if (o->hbar) {
            if (fabsf(wy - o->y) < 2.6f)
                wy = o->y > 0.7f ? o->y - 3.2f : o->y + 3.2f;
        } else if (fabsf(wx - o->x) < 3.4f)
            wx = o->x > 0 ? o->x - 4.2f : o->x + 4.2f;
    }
    for (int i = 0; i < G->n_eshot; i++) {
        const eshot_t *s = &G->eshot[i];
        float tt = (s->z - SHIP_Z) / (spd * 1.45f);
        if (tt > 0.7f || tt < -0.1f)
            continue;
        float ax = s->x + s->vx * tt, ay = s->y + s->vy * tt;
        if (fabsf(ax - wx) < 2.6f && fabsf(ay - wy) < 2.6f)
            wx = ax > 0 ? ax - 3.6f : ax + 3.6f;
    }
    for (int i = 0; i < G->n_enemy; i++) {
        const enemy_t *e = &G->enemy[i];
        if (e->z < 38.0f && e->z > SHIP_Z - 4.0f && fabsf(e->x - wx) < 3.6f && fabsf(e->y - wy) < 3.2f)
            wy = e->y > 0.7f ? e->y - 4.0f : e->y + 4.0f;
    }
    uint32_t b = 0;
    if (wx > G->tx + 0.4f) b |= SP_RIGHT;
    if (wx < G->tx - 0.4f) b |= SP_LEFT;
    if (wy > G->ty + 0.4f) b |= SP_UP;
    if (wy < G->ty - 0.4f) b |= SP_DOWN;
    static int tap;
    if (G->charge >= 100.0f && G->n_enemy >= 2 && (++tap & 7) == 0)
        b |= SP_B;
    return b;
}
int vectorjet_kills(void) { return G ? G->kills : 0; }
#endif

const sp_game_t game_vectorjet = {
    .name = "BLUEPRINT ACE", .sub = "TACTICAL DRAFT DOGFIGHT",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "STICK: FLY - AUTO CANNONS", "GOLD GATES: HULL + BOOST", "B: CHAIN LOCK AT 100% BOOST" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
