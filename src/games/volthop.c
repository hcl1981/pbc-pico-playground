/* volthop.c -- BUNNY HOP: a rabbit crosses the fields.
 *
 * Hop forward over lanes drawn in an angled isometric view: tractors and
 * hay wagons on the field tracks, logs and lily pads drifting down the
 * brooks, railway lines where a train rushes through after the bell, and a
 * thunderstorm that follows from behind. Carrots lie on the way. The score
 * is the furthest row reached. (The rules are those of SPARKADE's VOLTHOP.)
 *
 * World: x = column (0 .. 9 playable), y = row (ahead), z = height.
 *   +x -> right and a little down, +y -> up and a little right, +z -> up.
 * Rows are painted from the back to the front, objects in a row from left
 * to right; of a box the front, right and top faces are seen.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define COLS    9
#define EXL     (-6.0f)         /* the lanes go on beyond the playable columns */
#define EXR     13.0f
#define HOP_T   0.11f
#define NLANE   64              /* ring of lanes, row & 63 */
#define UNIT    25.0f           /* pixels per tile (the page: 36.8 at 360 x 420) */
#define NPART   64
#define NTRAIL  11

enum { L_SAFE, L_ROAD, L_RIVER, L_RAIL };
enum { D_NONE, D_UP, D_DOWN, D_LEFT, D_RIGHT };

typedef struct {
    int16_t row;
    uint8_t type;
    int8_t coin;                /* column of the carrot, -1 none */
    int8_t dir;
    uint8_t n;                  /* vehicles or rafts */
    uint16_t pyl;               /* trees and rocks, one bit per column */
    uint8_t warned, blasted, active, warning;
    float speed, len, x[3];
    float period, timer, blastp;
} lane_t;

/* what the three modes differ in (DIFFICULTIES of the page) */
typedef struct {
    float scroll, max_scroll, traffic, pad_lo, pad_hi, rail;
    uint8_t jag, flick;
    uint8_t bpm;
    /* the light of the hour: every colour of the world is multiplied by
     * mul / 256 and lifted by add */
    uint16_t mul[3];
    uint8_t add[3];
} cfg_t;

static const cfg_t cfgs[3] = {
    { 0.40f, 1.05f, 0.68f, 2.8f, 3.6f, 0.08f, 2, 15, 132, { 256, 256, 256 }, { 0, 0, 0 } },      /* a spring day (relaxed) */
    { 0.92f, 1.90f, 1.22f, 2.1f, 2.8f, 0.15f, 3, 24, 146, { 262, 190, 150 }, { 14, 0, 18 } },    /* sunset */
    { 1.35f, 2.60f, 1.65f, 1.8f, 2.4f, 0.21f, 4, 34, 158, { 96, 128, 178 }, { 0, 6, 34 } },      /* moonlight */
};

/* the world's colours and the frame's (launcher card, HUD, game over) */
static const sp_pal_t pal[3] = {
    /* accent            bright             bg               bg2 */
    { { 255, 150, 40 },  { 255, 240, 196 }, { 14, 38, 16 },  { 28, 62, 28 } },
    { { 255, 122, 72 },  { 255, 226, 186 }, { 44, 20, 26 },  { 78, 38, 36 } },
    { { 132, 172, 255 }, { 222, 234, 255 }, { 8, 12, 38 },   { 22, 30, 70 } },
};

static const sp_song_t song = {
    .bpm = 132, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 8 },
    .ch = {
        /* a hopping tune in C: every other eighth is air */
        "l8 o5 c r e r g r e r | f r a r g4 r4 | e r g r >c< r g r | a g f e d4 r4 |"
        "      c r e r g r e r | f r a r >c4< r4 | >d c< b a g f e d | c r g r c4 r4",
        "l4 o3 c g e g | f a f a | c g e g | d f g g |"
        "      c g e g | f a f a | g b g b | c g c r",
    },
};

/* the colours of a mode, worked out once */
static struct {
    px_t grass_a, grass_b, grass_c, grass_mar, grass_edge, tuft, earth;
    px_t dirt, dirt_mar, dirt_side, rut, dirt_shadow;
    px_t water, water_mar, wave, water_shadow;
    px_t gravel, gravel_mar, gravel_side, sleeper, steel;
    px_t trunk, leaf_dk, leaf, leaf_hi, fir, fir_hi, rock, rock_hi, rock_dk, berry;
    px_t bunny, bunny_sh, pink, ink;
    px_t carrot, carrot_hi, carrot_leaf;
    px_t log_top, log_front, log_end, log_edge, lily, lily_dk, lily_hi, lily_fl, reed, reed_top;
    px_t tyre, hub, window, hay, hay_dk, hay_hi, wood, wood_dk;
    px_t cloud, cloud_dk, cloud_hi, rain;
    px_t petal[3];
    bool night;
} P;

static const cfg_t *cfg;
static lane_t lanes[NLANE];
static int gen_to, river_dir, zone_left, zone_type;

static float cam_row, cam_x, amb, pulse, orbzap, flash, shake, beat_t;
static int max_row, volts, beat_n;
static bool dead;
static float dead_t, mile_t;
static int mile_n;
static const char *why;

static struct {
    float x, row, fx, frow, tx, trow, hopt;
    bool hopping;
    uint8_t queued;
    uint8_t ntrail;
    float trail[NTRAIL][3];     /* x, row, z */
} pl;

typedef struct { float x, y, vx, vy, life, max; px_t col; uint8_t size; } part_t;
static part_t parts[NPART];
static struct { float x, row, z, life; } rip[4];

/* the view: set_view() before anything is projected */
static float g_ox, g_oy, g_u = UNIT, g_cx, g_cy;

/* how the game can end */
static const char W_TRACTOR[] = "BUMPED!", W_TRAIN[] = "CHOO CHOO!", W_SPLASH[] = "SPLASH!",
                  W_SWEPT[] = "SWEPT AWAY", W_STORM[] = "SOAKED!";

/* ---- small things ---------------------------------------------------------- */
static inline int rnd_i(float v) { return (int)floorf(v + 0.5f); }

/* a colour of the world in the light of the mode */
static const cfg_t *lit;
static px_t C(int r, int g, int b)
{
    r = (r * lit->mul[0] >> 8) + lit->add[0];
    g = (g * lit->mul[1] >> 8) + lit->add[1];
    b = (b * lit->mul[2] >> 8) + lit->add[2];
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}

static void set_pal(int mode)
{
    lit = &cfgs[mode];
    P.night = mode == 2;

    P.grass_a = C(104, 188, 76);
    P.grass_b = C(92, 174, 68);
    P.grass_c = C(118, 200, 86);
    P.grass_mar = C(66, 142, 60);
    P.grass_edge = C(60, 128, 52);
    P.tuft = C(58, 136, 50);
    P.earth = C(134, 92, 54);

    P.dirt = C(214, 176, 118);
    P.dirt_mar = C(184, 146, 96);
    P.dirt_side = C(150, 112, 70);
    P.rut = C(186, 146, 94);
    P.dirt_shadow = C(160, 124, 80);

    P.water = C(72, 164, 226);
    P.water_mar = C(54, 136, 204);
    P.wave = C(160, 216, 248);
    P.water_shadow = C(48, 126, 196);

    P.gravel = C(168, 160, 150);
    P.gravel_mar = C(140, 132, 124);
    P.gravel_side = C(110, 102, 96);
    P.sleeper = C(116, 78, 48);
    P.steel = C(226, 230, 236);

    P.trunk = C(122, 80, 44);
    P.leaf_dk = C(38, 116, 52);
    P.leaf = C(58, 150, 62);
    P.leaf_hi = C(108, 190, 84);
    P.fir = C(30, 104, 70);
    P.fir_hi = C(56, 140, 92);
    P.rock = C(150, 152, 160);
    P.rock_hi = C(196, 198, 204);
    P.rock_dk = C(104, 106, 118);
    P.berry = C(226, 50, 70);

    /* the rabbit keeps most of its white at any hour */
    P.bunny = sp_mix(C(252, 246, 236), RGB(252, 246, 236), 120);
    P.bunny_sh = sp_mix(C(214, 200, 190), RGB(214, 200, 190), 90);
    P.pink = sp_mix(C(255, 150, 170), RGB(255, 150, 170), 120);
    P.ink = C(70, 48, 40);

    P.carrot = sp_mix(C(255, 132, 24), RGB(255, 132, 24), 140);
    P.carrot_hi = sp_mix(C(255, 190, 90), RGB(255, 190, 90), 140);
    P.carrot_leaf = sp_mix(C(60, 190, 60), RGB(90, 220, 80), 100);

    P.log_top = C(176, 124, 72);
    P.log_front = C(132, 86, 46);
    P.log_end = C(226, 190, 136);
    P.log_edge = C(96, 60, 32);
    P.lily = C(64, 170, 84);
    P.lily_dk = C(36, 124, 66);
    P.lily_hi = C(120, 206, 110);
    P.lily_fl = sp_mix(C(255, 170, 210), RGB(255, 170, 210), 110);
    P.reed = C(46, 110, 50);
    P.reed_top = C(120, 72, 40);

    P.tyre = C(46, 42, 48);
    P.hub = C(236, 208, 96);
    P.window = C(176, 226, 250);
    P.hay = C(240, 204, 92);
    P.hay_dk = C(204, 160, 60);
    P.hay_hi = C(252, 230, 140);
    P.wood = C(164, 112, 64);
    P.wood_dk = C(120, 78, 42);

    P.cloud = C(86, 92, 118);
    P.cloud_dk = C(56, 60, 84);
    P.cloud_hi = C(124, 132, 160);
    P.rain = C(150, 186, 236);

    P.petal[0] = C(255, 255, 255);
    P.petal[1] = C(255, 170, 200);
    P.petal[2] = C(255, 226, 90);
}

static void set_view(float sx, float sy)
{
    g_u = UNIT;
    g_ox = (float)SP_W * 0.46f + sx;
    g_oy = (float)SP_H * 0.72f + sy;
    g_cx = cam_x + 0.5f;
    g_cy = cam_row;
}

/* world -> screen */
static inline void prj(float wx, float wy, float wz, int16_t *o)
{
    float rx = wx - g_cx, ry = wy - g_cy;
    o[0] = (int16_t)((int)(g_ox + (rx * 0.92f + ry * 0.29f) * g_u + 1024.5f) - 1024);
    o[1] = (int16_t)((int)(g_oy + (rx * 0.23f - ry * 0.67f - wz * 0.88f) * g_u + 1024.5f) - 1024);
}

static lane_t *lane_at(int row)
{
    lane_t *l = &lanes[row & (NLANE - 1)];
    return l->row == row ? l : NULL;
}

static float surf_z(const lane_t *l)
{
    if (!l) return 0;
    if (l->type == L_SAFE) return 0.22f;
    if (l->type == L_RIVER) return 0.08f;
    return 0;
}

/* the height the ground of a lane is painted at */
static float floor_z(const lane_t *l)
{
    if (l->type == L_SAFE) return 0.22f;
    if (l->type == L_RIVER) return -0.36f;
    return 0;
}

/* ---- the endless lanes ------------------------------------------------------ */
static lane_t *gen_lane(int row)
{
    lane_t *l = lane_at(row);
    if (l)
        return l;
    l = &lanes[row & (NLANE - 1)];
    memset(l, 0, sizeof *l);
    l->row = (int16_t)row;
    l->coin = -1;
    if (row > gen_to)
        gen_to = row;

    if (row <= 2) {
        l->type = L_SAFE;
        if (row <= 0)
            l->pyl = 1u | 1u << (COLS - 1);
        return l;
    }

    if (zone_left <= 0) {
        float roll = sp_rndf();
        if (zone_type != L_SAFE && roll < 0.3f) {
            zone_type = L_SAFE;
            zone_left = 1 + (sp_rndf() < 0.45f ? 1 : 0);
        } else if (roll < 0.3f + cfg->rail && row > 5) {
            zone_type = L_RAIL;
            zone_left = 1;
        } else if (roll < 0.68f) {
            zone_type = L_ROAD;
            zone_left = 2 + sp_rnd(3);
        } else {
            zone_type = L_RIVER;
            zone_left = 1 + sp_rnd(3);
        }
    }
    zone_left--;

    float intensity = 1.0f + (float)row * 0.0045f;
    if (intensity > 1.55f) intensity = 1.55f;
    l->type = (uint8_t)zone_type;
    if (sp_rndf() < 0.22f)
        l->coin = (int8_t)(1 + sp_rnd(COLS - 2));

    if (zone_type == L_SAFE) {
        int count = 1 + sp_rnd(3);
        for (int i = 0; i < count; i++) {
            int c = sp_rnd(COLS);
            if (c != l->coin)
                l->pyl |= (uint16_t)(1u << c);
        }
    } else if (zone_type == L_ROAD || zone_type == L_RIVER) {
        const float span = COLS + 8;
        if (zone_type == L_ROAD) {
            bool lng = sp_rndf() < 0.35f;
            l->dir = sp_rndf() < 0.5f ? 1 : -1;
            l->len = lng ? 2.3f + sp_rndf() * 0.9f : 1.15f + sp_rndf() * 0.55f;
            l->speed = (lng ? 1.7f + sp_rndf() * 1.1f : 2.3f + sp_rndf() * 1.7f) * cfg->traffic * intensity;
            l->n = (uint8_t)(lng ? 2 : (sp_rndf() < 0.55f ? 2 : 3));
        } else {
            river_dir = -river_dir;
            l->dir = (int8_t)river_dir;
            l->len = cfg->pad_lo + sp_rndf() * (cfg->pad_hi - cfg->pad_lo);
            l->speed = (1.35f + sp_rndf() * 1.25f) * (0.85f + cfg->traffic * 0.25f) *
                       (intensity > 1.35f ? 1.35f : intensity);
            l->n = (uint8_t)(l->len > 2.4f ? 2 : 3);
            l->coin = -1;
        }
        float spacing = span / (float)l->n;
        float phase = sp_rndf() * spacing;
        for (int i = 0; i < l->n; i++)
            l->x[i] = fmodf(phase + (float)i * spacing, span) - 4.0f;
    } else {
        l->dir = sp_rndf() < 0.5f ? 1 : -1;
        l->period = (5.2f - (float)row * 0.012f) / sqrtf(cfg->traffic);
        if (l->period < 2.8f) l->period = 2.8f;
        l->timer = sp_rndf() * l->period * 0.7f;
    }
    return l;
}

static void lanes_ahead(void)
{
    int needed = (int)floorf(cam_row) + 24;
    while (gen_to < needed)
        gen_lane(gen_to + 1);
}

/* ---- effects ---------------------------------------------------------------- */
static void spark(float x, float y, float spd, float life, float max, int size, px_t col)
{
    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
        p->life = life; p->max = max;
        p->size = (uint8_t)size;
        p->col = col;
        return;
    }
}

#ifdef SP_HOST
int volthop_god;                /* set by the test: nothing kills */
#endif

static void die(const char *reason)
{
    if (dead)
        return;
#ifdef SP_HOST
    if (volthop_god) {
        pl.x = sp_clampf(pl.x, 0, COLS - 1);
        return;
    }
#endif
    dead = true;
    dead_t = 0;
    why = reason;
    flash = 0.75f;
    shake = 0.4f;
    bool wet = reason == W_SPLASH || reason == W_SWEPT || reason == W_STORM;
    sp_snd_flush();
    if (wet) {                          /* a splash */
        sp_noise(70);
        sp_sweep(700, 180, 110);
    } else {                            /* a bump, and down it goes */
        sp_noise(25);
        sp_sweep(620, 310, 90);
        sp_sweep(392, 131, 120);
    }

    /* a puff of fluff, or of water */
    int16_t p[2];
    set_view(0, 0);
    prj(pl.x + 0.5f, pl.row + 0.5f, 0.45f, p);
    for (int i = 0; i < 42; i++)
        spark(p[0], p[1], 55.0f + sp_rndf() * 175.0f, 0.45f + sp_rndf() * 0.45f, 0.9f,
              2 + sp_rnd(3), wet ? (i & 1 ? P.wave : SP_WHITE) : (i % 3 == 0 ? P.pink : i & 1 ? P.bunny_sh : SP_WHITE));
}

/* ---- hopping ---------------------------------------------------------------- */
static void try_hop(int dir)
{
    if (dead)
        return;
    if (pl.hopping) {
        pl.queued = (uint8_t)dir;
        return;
    }
    int trow = rnd_i(pl.row);
    float tx = pl.x;
    if (dir == D_UP) trow++;
    else if (dir == D_DOWN) trow--;
    else if (dir == D_LEFT) tx -= 1;
    else tx += 1;

    lane_t *tl = gen_lane(trow);
    lane_t *cl = lane_at(rnd_i(pl.row));
    if (tl->type != L_RIVER)
        tx = (float)rnd_i(tx);
    if (tx < 0 || tx > COLS - 1)
        return;

    if (tl->type == L_SAFE && (tl->pyl >> rnd_i(tx) & 1)) {
        if (cl && cl->type == L_RIVER) {
            /* coming off a raft: slip beside the tree */
            int t = rnd_i(tx), s = pl.x > (float)t ? 1 : -1;
            int a = t + s, b = t - s;
            if (a >= 0 && a < COLS && !(tl->pyl >> a & 1)) tx = (float)a;
            else if (b >= 0 && b < COLS && !(tl->pyl >> b & 1)) tx = (float)b;
            else return;
        } else
            return;
    }
    if (trow < (int)floorf(cam_row) - 2)
        return;

    pl.fx = pl.x; pl.frow = pl.row;
    pl.tx = tx; pl.trow = (float)trow;
    pl.hopping = true;
    pl.hopt = 0;

    /* boing: up, and a little back down; higher when going forward */
    unsigned f0 = (unsigned)((dir == D_UP ? 392.0f : 294.0f) * (1.0f + 0.1f * (float)(cfg - cfgs)));
    sp_sweep(f0, f0 * 2, 34);
    sp_sweep(f0 * 2, f0 * 5 / 3, 14);
}

static void finish_hop(void)
{
    pl.hopping = false;
    pl.hopt = 0;
    pl.x = pl.tx;
    pl.row = pl.trow;
    int row = rnd_i(pl.row);
    lane_t *l = lane_at(row);

    int k = 0;
    for (int i = 1; i < 4; i++)
        if (rip[i].life < rip[k].life) k = i;
    rip[k].x = pl.x; rip[k].row = pl.row; rip[k].z = surf_z(l); rip[k].life = 0.32f;

    if (row > max_row) {
        max_row = row;
        orbzap = 0.85f;
        int dist = max_row - 1;
        if (dist > 0 && dist % 25 == 0) {
            sp_snd_flush();
            sp_tone(784, 55); sp_tone(988, 55); sp_tone(1175, 55); sp_tone(1568, 110);
            flash = 0.38f;
            mile_t = 1.4f;
            mile_n = dist;
        }
    }

    if (l && l->coin >= 0 && fabsf(pl.x - (float)l->coin) < 0.65f) {
        l->coin = -1;
        volts++;
        orbzap = 1.0f;
        sp_noise(9); sp_tone(1047, 35); sp_tone(1568, 60);     /* crunch */
        int16_t p[2];
        set_view(0, 0);
        prj(pl.x + 0.5f, pl.row + 0.5f, surf_z(l) + 0.4f, p);
        for (int i = 0; i < 14; i++)
            spark(p[0], p[1], 34.0f + sp_rndf() * 95.0f, 0.35f, 0.35f, 2, i & 1 ? P.carrot : P.carrot_leaf);
    }

    if (pl.queued) {
        int d = pl.queued;
        pl.queued = D_NONE;
        try_hop(d);
    }
}

static float player_z(void)
{
    if (pl.hopping) {
        float fz = surf_z(lane_at(rnd_i(pl.frow))), tz = surf_z(lane_at(rnd_i(pl.trow)));
        return fz + (tz - fz) * pl.hopt + 0.34f + sp_sin(pl.hopt * SP_PI) * 0.82f;
    }
    return surf_z(lane_at(rnd_i(pl.row))) + 0.34f;
}

/* ---- a game ----------------------------------------------------------------- */
static void start(int mode)
{
    cfg = &cfgs[mode];
    set_pal(mode);
    sp_voice(SP_WV_TRI);

    for (int i = 0; i < NLANE; i++)
        lanes[i].row = INT16_MIN;
    gen_to = -9;
    river_dir = 1;
    zone_left = 0;
    zone_type = L_SAFE;
    for (int r = -8; r <= 26; r++)
        gen_lane(r);

    cam_row = 0;
    cam_x = 4;
    max_row = 1;
    volts = 0;
    amb = 0;
    beat_t = 0;
    beat_n = 0;
    pulse = 0.8f;
    orbzap = 0;
    flash = 0.25f;
    shake = 0;
    dead = false;
    dead_t = 0;
    mile_t = 0;
    mile_n = 0;
    why = NULL;
    memset(parts, 0, sizeof parts);
    memset(rip, 0, sizeof rip);
    memset(&pl, 0, sizeof pl);
    pl.x = pl.fx = pl.tx = 4;
    pl.row = pl.frow = pl.trow = 1;
}

static void update_lanes(float dt)
{
    int lo = (int)floorf(cam_row) - 8;
    for (int r = lo; r <= gen_to; r++) {
        lane_t *l = lane_at(r);
        if (!l)
            continue;
        if (l->type == L_ROAD || l->type == L_RIVER) {
            const float span = COLS + 8;
            for (int i = 0; i < l->n; i++) {
                l->x[i] += (float)l->dir * l->speed * dt;
                if (l->dir > 0 && l->x[i] > COLS + 4) l->x[i] -= span;
                else if (l->dir < 0 && l->x[i] + l->len < -4) l->x[i] += span;
            }
        } else if (l->type == L_RAIL) {
            const float warn_dur = (cfg == &cfgs[0]) ? 1.30f : 0.95f;
            const float blast_dur = 0.34f;
            l->timer += dt;
            if (l->timer >= l->period) {
                l->timer -= l->period;
                l->warned = l->blasted = 0;
            }
            float t_warn = l->period - warn_dur - blast_dur, t_blast = l->period - blast_dur;
            l->warning = l->timer >= t_warn && l->timer < t_blast;
            l->active = l->timer >= t_blast;
            l->blastp = l->active ? (l->timer - t_blast) / blast_dur : 0;
            bool near = !dead && fabsf((float)r - pl.row) <= 7;
            if (l->warning && !l->warned) {
                l->warned = 1;
                if (near) { sp_tone(988, 60); sp_quiet(25); sp_tone(784, 60); }      /* the crossing bell */
            }
            if (l->active && !l->blasted) {
                l->blasted = 1;
                if (near) {
                    sp_noise(45);                   /* the train and its whistle */
                    sp_sweep(660, 622, 95);
                    if (shake < 0.16f) shake = 0.16f;
                }
            }
        }
    }
}

static bool update(const sp_in_t *in, float dt)
{
    amb += dt;
    pulse -= dt * 4.5f;   if (pulse < 0) pulse = 0;
    orbzap -= dt * 6.0f;  if (orbzap < 0) orbzap = 0;
    flash -= dt * 2.2f;   if (flash < 0) flash = 0;
    shake -= dt;          if (shake < 0) shake = 0;
    if (mile_t > 0) mile_t -= dt;

    float damp = 1.0f - 3.7f * dt;
    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
    }
    for (int i = 0; i < 4; i++)
        if (rip[i].life > 0) rip[i].life -= dt;

    update_lanes(dt);

    if (dead) {
        /* let the flash and the sparks play, then hand over to the frame */
        dead_t += dt;
        return dead_t < 0.85f;
    }

    /* the page's beat (nothing shows it in this world) */
    float step = 60.0f / (float)cfg->bpm;
    beat_t += dt;
    while (beat_t >= step) {
        beat_t -= step;
        pulse = 1.0f;
        beat_n++;
    }

    if (in->pressed & (SP_UP | SP_B)) try_hop(D_UP);
    else if (in->pressed & SP_DOWN) try_hop(D_DOWN);
    else if (in->pressed & SP_LEFT) try_hop(D_LEFT);
    else if (in->pressed & SP_RIGHT) try_hop(D_RIGHT);

    if (pl.hopping) {
        pl.hopt += dt / HOP_T;
        if (pl.hopt >= 1)
            finish_hop();
        else {
            pl.x = pl.fx + (pl.tx - pl.fx) * pl.hopt;
            pl.row = pl.frow + (pl.trow - pl.frow) * pl.hopt;
        }
    }

    if (pl.ntrail == NTRAIL)
        memmove(pl.trail[0], pl.trail[1], sizeof pl.trail[0] * (NTRAIL - 1));
    else
        pl.ntrail++;
    pl.trail[pl.ntrail - 1][0] = pl.x;
    pl.trail[pl.ntrail - 1][1] = pl.row;
    pl.trail[pl.ntrail - 1][2] = player_z();

    /* the camera: the storm's own pace, and after the player */
    int dist = max_row - 1;
    float scroll = cfg->scroll + (float)dist * 0.008f;
    if (scroll > cfg->max_scroll) scroll = cfg->max_scroll;
    if (dist >= 1)
        cam_row += scroll * dt;
    float want = pl.row - 1.8f;
    if (want > cam_row) {
        float k = dt * 7.5f;
        cam_row += (want - cam_row) * (k > 1 ? 1 : k);
    }
    float want_x = 4.0f + (pl.x - 4.0f) * 0.42f, k = dt * 6.0f;
    cam_x += (want_x - cam_x) * (k > 1 ? 1 : k);
    lanes_ahead();

    float pc = pl.x + 0.5f;
    lane_t *cl = lane_at(rnd_i(pl.row));
    if (cl) {
        if (cl->type == L_ROAD) {
            float rpad = (cfg == &cfgs[0]) ? 0.18f : 0.26f;
            for (int i = 0; i < cl->n; i++)
                if (pc + rpad > cl->x[i] && pc - rpad < cl->x[i] + cl->len) {
                    die(W_TRACTOR);
                    return true;
                }
        } else if (cl->type == L_RAIL && cl->active) {
            die(W_TRAIN);
            return true;
        } else if (cl->type == L_RIVER && !pl.hopping) {
            float lpad = (cfg == &cfgs[0]) ? 0.28f : 0.16f;
            bool on = false;
            for (int i = 0; i < cl->n; i++)
                if (pc >= cl->x[i] - lpad && pc <= cl->x[i] + cl->len + lpad) {
                    on = true;
                    break;
                }
            if (!on) {
                die(W_SPLASH);
                return true;
            }
            pl.x += (float)cl->dir * cl->speed * dt;
            if (pl.x < -0.45f || pl.x > COLS - 0.55f) {
                die(W_SWEPT);
                return true;
            }
        }
    }
    if (pl.row < cam_row - 2.35f)
        die(W_STORM);
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static inline int U(float f) { return (int)(g_u * f + 0.5f); }

/* a flat piece of ground: x0 .. x1, y0 .. y1 at height z */
static void quad(float x0, float x1, float y0, float y1, float z, px_t c)
{
    int16_t q[8];
    prj(x0, y0, z, q); prj(x1, y0, z, q + 2); prj(x1, y1, z, q + 4); prj(x0, y1, z, q + 6);
    if (q[4] < 0 || q[0] >= SP_W || q[7] >= SP_H || q[3] < 0)
        return;
    sp_poly_fill(q, 4, c);
}

/* a piece of a wall that faces the viewer (y fixed): a window, a stripe */
static void fquad(float x0, float x1, float y, float z0, float z1, px_t c)
{
    int16_t q[8];
    prj(x0, y, z0, q); prj(x1, y, z0, q + 2); prj(x1, y, z1, q + 4); prj(x0, y, z1, q + 6);
    sp_poly_fill(q, 4, c);
}

static void wline(float x0, float y0, float x1, float y1, float z, px_t c)
{
    int16_t a[2], b[2];
    prj(x0, y0, z, a); prj(x1, y1, z, b);
    sp_line(a[0], a[1], b[0], b[1], c);
}

/* A box: front (y0), right (x1) and top (z1) faces, and its edges. */
static void box(float x0, float x1, float y0, float y1, float z0, float z1,
                px_t top, px_t front, px_t right, px_t edge)
{
    int16_t t[8], f[8];
    prj(x0, y0, z1, t); prj(x1, y0, z1, t + 2); prj(x1, y1, z1, t + 4); prj(x0, y1, z1, t + 6);
    int dz = (int)((z1 - z0) * 0.88f * g_u + 0.5f);
    if (t[4] < 0 || t[0] >= SP_W || t[7] >= SP_H || t[3] + dz < 0)
        return;
    f[0] = t[0]; f[1] = (int16_t)(t[1] + dz); f[2] = t[2]; f[3] = (int16_t)(t[3] + dz);
    f[4] = t[2]; f[5] = t[3]; f[6] = t[0]; f[7] = t[1];
    sp_poly_fill(f, 4, front);
    f[0] = t[2]; f[1] = (int16_t)(t[3] + dz); f[2] = t[4]; f[3] = (int16_t)(t[5] + dz);
    f[4] = t[4]; f[5] = t[5]; f[6] = t[2]; f[7] = t[3];
    sp_poly_fill(f, 4, right);
    sp_poly_fill(t, 4, top);
    sp_poly(t, 4, edge);
    sp_line(t[0], t[1] + dz, t[2], t[3] + dz, edge);
    sp_line(t[2], t[3] + dz, t[4], t[5] + dz, edge);
    sp_fill(t[0], t[1], 1, dz + 1, edge);
    sp_fill(t[2], t[3], 1, dz + 1, edge);
    sp_fill(t[4], t[5], 1, dz + 1, edge);
}

/* a line across the lanes, cut to what the screen shows (a .. b in x) */
static void span(float wy, float wz, int16_t *a, int16_t *b)
{
    int16_t p[2], q[2];
    prj(EXL, wy, wz, p); prj(EXR, wy, wz, q);
    int w = q[0] - p[0];
    if (w < 1) w = 1;
    a[0] = -6; a[1] = (int16_t)(p[1] + (q[1] - p[1]) * (-6 - p[0]) / w);
    b[0] = SP_W + 5; b[1] = (int16_t)(p[1] + (q[1] - p[1]) * (SP_W + 5 - p[0]) / w);
}

/* a soft shadow: fast scanline ellipse darkening */
static void shadow(int cx, int cy, int rx, int ry)
{
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;
    sp_shadow_ellipse(cx, cy, rx, ry, 160);
}

/* a lamp that is on: warm glow even by day, radiant by night */
static void lamp(int x, int y, int r, px_t c)
{
    sp_disc_add(x, y, r + (P.night ? 5 : 3), sp_scale(c, P.night ? 48 : 30));
    sp_disc_add(x, y, r + 2, sp_scale(c, P.night ? 92 : 64));
    sp_disc(x, y, r, c);
    sp_px(x, y, SP_WHITE);
}

/* one plump rounded bunny ear from (bx, by) to (tx, ty), width scaled to head rh */
static void bunny_ear(int bx, int by, int tx, int ty, int rh, bool show_pink)
{
    int steps = rh >= 5 ? 7 : 5;
    int rmax = rh >= 5 ? 3 : 2;
    /* 1. dark outline capsule */
    for (int i = 0; i <= steps; i++) {
        int ex = bx + (tx - bx) * i / steps;
        int ey = by + (ty - by) * i / steps;
        int rad = (i == 0 || i == steps) ? (rmax > 1 ? rmax - 1 : 1) : rmax;
        sp_disc(ex, ey, rad + 1, P.ink);
    }
    /* 2. plump cream-white ear body + top highlight */
    for (int i = 0; i <= steps; i++) {
        int ex = bx + (tx - bx) * i / steps;
        int ey = by + (ty - by) * i / steps;
        int rad = (i == 0 || i == steps) ? (rmax > 1 ? rmax - 1 : 1) : rmax;
        sp_disc(ex, ey, rad, P.bunny);
        if (rad >= 2)
            sp_px(ex - 1, ey - 1, SP_WHITE);
    }
    /* 3. soft pink inner ear nestled cleanly inside the white fur */
    if (show_pink && rh >= 3) {
        int i0 = 1, i1 = steps - 1;
        int ir = rh >= 5 ? 1 : 0;
        for (int i = i0; i <= i1; i++) {
            int ex = bx + (tx - bx) * i / steps;
            int ey = by + (ty - by) * i / steps;
            if (ir > 0) sp_disc(ex, ey, ir, P.pink);
            else        sp_px(ex, ey, P.pink);
        }
    }
}

/* The rabbit, its body around (x, y), looking the way it last hopped.
 * air = 0 .. 1: how high in its hop; the ears fly back. */
static void bunny_head(int hx, int hy, int rh, int dir, float ax, bool away, float air)
{
    int eh = rh * 2 + 2 - (int)(air * (float)rh * 0.45f);
    int lean = -(int)(ax * (float)rh * (0.35f + air * 0.72f));
    for (int e = -1; e <= 1; e += 2) {
        int sep = rh >= 5 ? (rh * 3 / 5) : (rh / 2 + (dir == D_UP || dir == D_DOWN ? 1 : 0));
        int bx = hx + e * sep - (dir == D_RIGHT ? 1 : dir == D_LEFT ? -1 : 0);
        int by = hy - rh + 2;
        int spread = (dir == D_RIGHT || dir == D_LEFT) ? (e * 2 - (e < 0 ? 1 : 0)) : (e * 2);
        int tx = bx + lean + spread;
        int ty = by - eh + (e < 0 && dir == D_RIGHT ? 1 : e > 0 && dir == D_LEFT ? 1 : 0);
        bunny_ear(bx, by, tx, ty, rh, !away);
    }
    sp_disc(hx, hy, rh + 1, P.ink);
    sp_disc(hx, hy, rh, P.bunny_sh);
    sp_disc(hx, hy - 1, rh - 1 > 1 ? rh - 1 : 1, P.bunny);
    if (rh >= 3)
        sp_px(hx - 1, hy - rh + 1, SP_WHITE);       /* forehead highlight */
    if (dir == D_DOWN) {
        sp_fill(hx - rh / 2 - 1, hy - 1, 2, 2, P.ink);
        sp_fill(hx + rh / 2, hy - 1, 2, 2, P.ink);
        sp_px(hx - rh / 2 - 1, hy - 1, SP_WHITE);
        sp_px(hx + rh / 2, hy - 1, SP_WHITE);
        sp_px(hx, hy + rh / 2, P.pink);
    } else if (dir == D_RIGHT) {
        sp_fill(hx + rh / 2 - 1, hy - 1, 2, 2, P.ink);
        sp_px(hx + rh / 2 - 1, hy - 1, SP_WHITE);
        sp_px(hx + rh, hy + 1, P.pink);
        sp_px(hx + rh / 2, hy + 2, P.pink);
    } else if (dir == D_LEFT) {
        sp_fill(hx - rh / 2, hy - 1, 2, 2, P.ink);
        sp_px(hx - rh / 2, hy - 1, SP_WHITE);
        sp_px(hx - rh, hy + 1, P.pink);
        sp_px(hx - rh / 2, hy + 2, P.pink);
    }
}

static void draw_bunny(int x, int y, int dir, float air)
{
    static const float fx[5] = { 0.40f, 0.40f, -0.40f, -0.97f, 0.97f };
    static const float fy[5] = { -0.92f, -0.92f, 0.92f, -0.24f, 0.24f };
    float ax = fx[dir], ay = fy[dir];
    int rb = U(0.24f), rh = U(0.18f);
    if (rb < 3) rb = 3;
    if (rh < 2) rh = 2;
    int hx = x + (int)(ax * (float)rb * 0.9f), hy = y - rh - 1 + (int)(ay * (float)rb * 0.45f);
    int tx = x - (int)(ax * (float)(rb + 1)), ty = y + 1 - (int)(ay * (float)rb * 0.6f);
    int tr = rb / 3 < 1 ? 1 : rb / 3;
    bool away = ay < 0;

    if (!away) {
        sp_disc(tx, ty, tr + 1, P.ink);
        sp_disc(tx, ty, tr, SP_WHITE);
    } else
        bunny_head(hx, hy, rh, dir, ax, away, air);
    sp_disc(x, y, rb + 1, P.ink);
    sp_disc(x, y, rb, P.bunny_sh);
    sp_disc(x - 1, y - 1, rb - 1 > 1 ? rb - 1 : 1, P.bunny);
    if (rb >= 4)
        sp_ellipse(x - 1, y - rb / 2, rb / 2, rb / 4 > 1 ? rb / 4 : 1, SP_WHITE);
    if (air < 0.15f && rb >= 5) {           /* tucked hind paws */
        sp_fill(x - rb, y + rb - 1, 3, 2, P.bunny_sh);
        sp_fill(x + rb - 2, y + rb - 1, 3, 2, P.bunny_sh);
        sp_px(x - rb, y + rb - 1, P.bunny);
        sp_px(x + rb - 2, y + rb - 1, P.bunny);
    }
    if (!away)
        bunny_head(hx, hy, rh, dir, ax, away, air);
    else {
        sp_disc(tx, ty, tr + 1, P.bunny_sh);
        sp_disc(tx, ty, tr, SP_WHITE);
    }
}

static void draw_player(void)
{
    int16_t a[2], b[2];
    float z = player_z(), gz = surf_z(lane_at(rnd_i(pl.row)));
    float lift = z - (gz + 0.34f);
    if (lift < 0) lift = 0;
    float s = 1.0f - lift * 0.45f;
    if (s < 0.45f) s = 0.45f;
    prj(pl.x + 0.5f, pl.row + 0.5f, gz + 0.02f, a);
    shadow(a[0], a[1], (int)(g_u * 0.30f * s), (int)(g_u * 0.15f * s));
    prj(pl.x + 0.5f, pl.row + 0.5f, z - 0.06f, b);
    float dx = pl.tx - pl.fx, dr = pl.trow - pl.frow;
    int dir = dr < -0.5f ? D_DOWN : dr > 0.5f ? D_UP : dx > 0.3f ? D_RIGHT : dx < -0.3f ? D_LEFT : D_UP;
    draw_bunny(b[0], b[1], dir, lift > 0.82f ? 1.0f : lift / 0.82f);
}

/* the ground of a lane: 2 quads (full margin strip + playable middle) */
static void ground(int r, float z, px_t mid, px_t mar)
{
    float y0 = (float)r, y1 = (float)(r + 1);
    quad(EXL, EXR, y0, y1, z, mar);
    quad(0, COLS, y0, y1, z, mid);
}

/* the beveled cliff wall of a lane towards the lower lane in front of it */
static void wall(int r, float z, px_t side)
{
    lane_t *f = lane_at(r - 1);
    float zf = f ? floor_z(f) : z - 0.57f;
    if (zf >= z)
        return;
    int16_t q[8];
    prj(EXL, (float)r, z, q); prj(EXR, (float)r, z, q + 2);
    int dz = (int)((z - zf) * 0.88f * g_u + 0.5f);
    q[4] = q[2]; q[5] = (int16_t)(q[3] + dz); q[6] = q[0]; q[7] = (int16_t)(q[1] + dz);
    sp_poly_fill(q, 4, side);
    if (dz >= 4)
        sp_line(q[6], q[7] - 1, q[4], q[5] - 1, sp_scale(side, 185));
}

/* a detailed spoked wheel standing on the track */
static void wheel(float x, float y, float r)
{
    int16_t p[2];
    prj(x, y, r + 0.02f, p);
    int pr = U(r * 0.92f);
    if (pr < 2) pr = 2;
    sp_disc(p[0], p[1], pr, P.tyre);
    if (pr >= 5) {
        sp_circle(p[0], p[1], pr - 1, sp_mix(P.tyre, SP_WHITE, 46));    /* tyre sidewall sheen */
        sp_disc(p[0], p[1], pr - 2, P.hub);
        sp_line(p[0] - (pr - 2), p[1], p[0] + (pr - 2), p[1], P.tyre);  /* spokes */
        sp_line(p[0], p[1] - (pr - 2), p[0], p[1] + (pr - 2), P.tyre);
        sp_disc(p[0], p[1], 1, SP_WHITE);
    } else if (pr >= 4) {
        sp_disc(p[0], p[1], 2, P.hub);
        sp_px(p[0], p[1], P.tyre);
    } else {
        sp_fill(p[0], p[1], 1, 1, P.hub);
    }
}

/* a gleaming shaded tractor from ta to tb in the lane fr, driving towards dir */
static void draw_tractor(float ta, float tb, float fr, int dir, uint32_t id)
{
    static const uint8_t paint[4][3] = { { 228, 58, 48 }, { 48, 130, 220 }, { 246, 156, 32 }, { 40, 154, 114 } };
    const uint8_t *pc = paint[id & 3];
    px_t top = C(pc[0] + (255 - pc[0]) / 3, pc[1] + (255 - pc[1]) / 3, pc[2] + (255 - pc[2]) / 3);
    px_t sheen = sp_mix(top, SP_WHITE, 130);
    px_t front = C(pc[0], pc[1], pc[2]), right = C(pc[0] * 3 / 4, pc[1] * 3 / 4, pc[2] * 3 / 4);
    px_t edge = C(pc[0] / 2, pc[1] / 2, pc[2] / 2);
    float cl = (tb - ta) * 0.5f;
    float ca = dir > 0 ? ta : tb - cl, cb = ca + cl;        /* the cab is at the back */
    float ha = dir > 0 ? cb : ta, hb = dir > 0 ? tb : ca;   /* the bonnet */
    int16_t p[2];

    for (int k = 0; k < 2; k++) {
        if ((k == 0) == (dir > 0)) {
            box(ca, cb, fr + 0.2f, fr + 0.8f, 0.14f, 0.92f, top, front, right, edge);
            /* metallic cab roof highlight */
            wline(ca + 0.06f, fr + 0.72f, cb - 0.06f, fr + 0.72f, 0.93f, sheen);
            /* glass cab window with diagonal sky reflection */
            fquad(ca + 0.08f, cb - 0.08f, fr + 0.2f, 0.52f, 0.82f, P.window);
            wline(ca + 0.14f, fr + 0.19f, ca + 0.26f, fr + 0.19f, 0.78f, SP_WHITE);
        } else {
            box(ha, hb, fr + 0.27f, fr + 0.73f, 0.14f, 0.52f, top, front, right, edge);
            /* gleaming metallic hood sheen + radiator grille */
            wline(ha + 0.06f, fr + 0.62f, hb - 0.06f, fr + 0.62f, 0.53f, sheen);
            /* exhaust pipe & animated drifting smoke wisps */
            prj((ha + hb) * 0.5f, fr + 0.5f, 0.52f, p);
            int eh = U(0.24f);
            sp_fill(p[0] - 1, p[1] - eh, 2, eh, P.tyre);
            sp_px(p[0] - 1, p[1] - eh, P.steel);
            for (int sm = 0; sm < 2; sm++) {
                float ph = amb * 1.7f + (float)(id & 15) * 0.31f + (float)sm * 0.5f;
                ph -= floorf(ph);
                int sx = p[0] - dir * (int)(ph * 8.0f);
                int sy = p[1] - eh - 2 - (int)(ph * 9.0f);
                sp_disc(sx, sy, 1 + (int)(ph * 2.4f), sm ? C(216, 222, 232) : C(240, 242, 248));
            }
        }
    }
    wheel((ca + cb) * 0.5f, fr + 0.18f, 0.27f);
    wheel(dir > 0 ? hb - 0.2f : ha + 0.2f, fr + 0.25f, 0.15f);
    prj(dir > 0 ? hb : ha, fr + 0.36f, 0.36f, p);
    lamp(p[0], p[1], 1, RGB(255, 238, 154));
}

/* a textured golden hay wagon */
static void draw_wagon(float wa, float wb, float fr)
{
    box(wa, wb, fr + 0.22f, fr + 0.78f, 0.16f, 0.32f, P.wood, P.wood, P.wood_dk, P.wood_dk);
    box(wa + 0.05f, wb - 0.05f, fr + 0.25f, fr + 0.75f, 0.32f, 0.78f, P.hay_hi, P.hay, P.hay_dk, P.hay_dk);
    /* sunlit golden hay crown & straw texture */
    wline(wa + 0.12f, fr + 0.62f, wb - 0.12f, fr + 0.62f, 0.79f, SP_WHITE);
    for (float x = wa + 0.24f; x < wb - 0.16f; x += 0.34f) {
        int16_t p[2];
        prj(x, fr + 0.25f, 0.68f, p);
        sp_line(p[0], p[1], p[0] + 2, p[1] + U(0.24f), P.hay_dk);
        sp_line(p[0] + 1, p[1], p[0] + 3, p[1] + U(0.18f), P.hay_hi);
    }
    /* wooden side stakes */
    for (float x = wa + 0.2f; x <= wb - 0.15f; x += (wb - wa - 0.4f) * 0.5f) {
        int16_t a[2], b[2];
        prj(x, fr + 0.22f, 0.30f, a); prj(x, fr + 0.22f, 0.66f, b);
        sp_line(a[0], a[1], b[0], b[1], P.wood_dk);
    }
    wheel(wa + 0.26f, fr + 0.2f, 0.15f);
    wheel(wb - 0.26f, fr + 0.2f, 0.15f);
}

static void draw_vehicle(const lane_t *l, int i)
{
    float fr = (float)l->row;
    float x0 = l->x[i] + 0.06f, x1 = l->x[i] + l->len - 0.06f;
    int16_t a[2], b[2];
    prj(x0, fr, 0, a); prj(x1, fr + 1, 0, b);
    if (b[0] < -8 || a[0] > SP_W + 8)
        return;
    quad(x0 + 0.08f, x1 + 0.12f, fr + 0.08f, fr + 0.82f, 0.01f, P.dirt_shadow);
    uint32_t id = sp_hash((uint32_t)(l->row * 31 + i * 7));
    if (l->len <= 2.0f) {
        draw_tractor(x0, x1, fr, l->dir, id);
        return;
    }
    /* a long one: the tractor pulls a hay wagon */
    const float tl = 1.2f;
    if (l->dir > 0) {
        draw_wagon(x0, x1 - tl - 0.14f, fr);
        wline(x1 - tl - 0.14f, fr + 0.5f, x1 - tl, fr + 0.5f, 0.22f, P.tyre);
        draw_tractor(x1 - tl, x1, fr, 1, id);
    } else {
        draw_tractor(x0, x0 + tl, fr, -1, id);
        wline(x0 + tl, fr + 0.5f, x0 + tl + 0.14f, fr + 0.5f, 0.22f, P.tyre);
        draw_wagon(x0 + tl + 0.14f, x1, fr);
    }
}

/* lush Ghibli trees, pines, berry bushes & sculpted mossy boulders */
static void draw_tree(int x, int y, uint32_t kind)
{
    if (x < -18 || x > SP_W + 18 || y < -12 || y > SP_H + 34)
        return;
    switch (kind & 3) {
    case 0: /* rounded oak / apple tree with layered sunlit canopy */
        sp_fill(x - U(0.08f), y - U(0.52f), U(0.16f) + 1, U(0.52f) + 1, P.trunk);
        sp_fill(x - U(0.08f), y - U(0.50f), 1, U(0.48f), P.wood);
        sp_disc(x, y - U(0.76f), U(0.39f), P.leaf_dk);
        sp_disc(x - U(0.08f), y - U(0.86f), U(0.32f), P.leaf);
        sp_disc(x - U(0.12f), y - U(0.98f), U(0.14f), P.leaf_hi);
        if (kind & 4) {                     /* glossy red apples */
            sp_fill(x + U(0.13f), y - U(0.70f), 3, 3, P.berry);
            sp_px(x + U(0.13f), y - U(0.70f), SP_WHITE);
            sp_fill(x - U(0.20f), y - U(0.75f), 3, 3, P.berry);
            sp_px(x - U(0.20f), y - U(0.75f), SP_WHITE);
            sp_fill(x + U(0.02f), y - U(0.98f), 3, 3, P.berry);
            sp_px(x + U(0.02f), y - U(0.98f), SP_WHITE);
        }
        break;
    case 1: /* layered spruce / pine */
        sp_fill(x - 1, y - U(0.24f), 3, U(0.24f) + 1, P.trunk);
        for (int i = 0; i < 3; i++) {
            int w = U(0.38f - (float)i * 0.08f), by = y - U(0.14f + (float)i * 0.28f), ty = by - U(0.46f);
            sp_tri(x - w, by, x + w, by, x, ty, P.fir);
            sp_tri(x - w, by, x - w / 6, by, x, ty, P.fir_hi);
        }
        break;
    case 2: /* flowering berry bush */
        sp_ellipse(x, y - U(0.18f), U(0.32f), U(0.20f), P.leaf_dk);
        sp_disc(x, y - U(0.31f), U(0.25f), P.leaf);
        sp_disc(x - U(0.08f), y - U(0.39f), U(0.11f), P.leaf_hi);
        sp_fill(x - U(0.20f), y - U(0.22f), 2, 2, P.berry);
        sp_fill(x + U(0.14f), y - U(0.30f), 2, 2, P.berry);
        sp_fill(x + U(0.02f), y - U(0.14f), 2, 2, P.berry);
        break;
    default: { /* sculpted boulder with sunlit facet & moss cap */
        int w = U(0.32f), h = U(0.50f);
        int16_t q[10] = { (int16_t)(x - w), (int16_t)y, (int16_t)(x - w + 2), (int16_t)(y - h * 2 / 3),
                          (int16_t)(x - 1), (int16_t)(y - h), (int16_t)(x + w - 1), (int16_t)(y - h / 2),
                          (int16_t)(x + w), (int16_t)y };
        sp_poly_fill(q, 5, P.rock);
        sp_tri(x - 1, y - h, x + w - 1, y - h / 2, x + w, y, P.rock_dk);
        sp_tri(x - w + 2, y - h * 2 / 3, x - 1, y - h, x - w / 3, y - h / 2, P.rock_hi);
        sp_fill(x - w / 2, y - h + 2, w / 2 + 1, 2, P.leaf);
        sp_fill(x - w, y, 2 * w + 1, 1, P.rock_dk);
        break;
    }
    }
}

static void draw_pylon(int r, int c)
{
    int16_t p[2];
    float fr = (float)r, fc = (float)c;
    prj(fc + 0.5f, fr + 0.42f, 0.23f, p);
    shadow(p[0] + U(0.08f), p[1], U(0.36f), U(0.17f));
    draw_tree(p[0], p[1], sp_hash((uint32_t)(r * 16 + c)) >> 3);
}

/* a vibrant shaded carrot with horizontal ridges & lush leafy crown */
static void draw_carrot(int x, int y)
{
    int w = U(0.14f), h = U(0.38f);
    if (w < 2) w = 2;
    px_t car_dk = sp_scale(P.carrot, 175);
    sp_tri(x - w - 1, y - h / 3 - 1, x + w + 1, y - h / 3 - 1, x, y + h + 1, P.ink);
    sp_tri(x - w, y - h / 3, x + w, y - h / 3, x, y + h - 1, P.carrot);
    /* shaded right slope + sunlit left gleam */
    sp_tri(x + 1, y - h / 3, x + w, y - h / 3, x, y + h - 1, car_dk);
    sp_line(x - w / 2, y - h / 3 + 1, x - 1, y + h / 2, P.carrot_hi);
    /* subtle horizontal carrot ridges */
    sp_line(x - w + 1, y, x + w - 2, y, car_dk);
    sp_line(x - w / 2, y + h / 3, x + w / 2, y + h / 3, car_dk);
    /* lush green leafy fronds */
    px_t leaf_hi = sp_mix(P.carrot_leaf, SP_WHITE, 90);
    sp_line(x, y - h / 3 - 1, x - w - 2, y - h / 3 - U(0.22f), P.carrot_leaf);
    sp_line(x, y - h / 3 - 1, x - 1, y - h / 3 - U(0.30f), leaf_hi);
    sp_line(x + 1, y - h / 3 - 1, x + 1, y - h / 3 - U(0.30f), P.carrot_leaf);
    sp_line(x + 1, y - h / 3 - 1, x + w + 2, y - h / 3 - U(0.22f), P.carrot_leaf);
}

static void draw_coin(const lane_t *l)
{
    int16_t p[2];
    float fr = (float)l->row, fc = (float)l->coin, gz = surf_z(l);
    float bob = 0.42f + sp_sin(amb * 5.5f + fr) * 0.1f;
    prj(fc + 0.5f, fr + 0.5f, gz + 0.02f, p);
    shadow(p[0], p[1], U(0.19f), U(0.10f));
    prj(fc + 0.5f, fr + 0.5f, gz + bob, p);
    draw_carrot(p[0], p[1]);
}

/* a bark-shaded log drifting down the brook with concentric cut wood rings */
static void draw_log(float x0, float x1, float fr)
{
    int16_t p[2];
    quad(x0 + 0.06f, x1 + 0.1f, fr + 0.12f, fr + 0.82f, -0.34f, P.water_shadow);
    box(x0, x1, fr + 0.2f, fr + 0.8f, -0.3f, 0.08f, P.log_top, P.log_front, P.log_end, P.log_edge);
    /* sunlit top bark ridge + shadowed grooves */
    wline(x0 + 0.10f, fr + 0.68f, x1 - 0.12f, fr + 0.68f, 0.085f, sp_mix(P.log_top, P.log_end, 130));
    wline(x0 + 0.18f, fr + 0.42f, x1 - 0.35f, fr + 0.42f, 0.085f, P.log_front);
    wline(x0 + 0.55f, fr + 0.58f, x1 - 0.14f, fr + 0.58f, 0.085f, P.log_front);
    wline(x0 + 0.10f, fr + 0.20f, x1 - 0.10f, fr + 0.20f, -0.10f, P.log_edge);
    /* concentric wood-grain rings on the cut end */
    prj(x1, fr + 0.5f, -0.11f, p);
    sp_circle(p[0], p[1], 3, P.log_front);
    sp_px(p[0], p[1], P.log_edge);
    /* sprouting twig with two bright leaves */
    prj(x0 + 0.3f, fr + 0.8f, 0.08f, p);
    sp_line(p[0], p[1], p[0] + 2, p[1] - 5, P.log_edge);
    sp_ellipse(p[0] + 3, p[1] - 6, 2, 1, P.lily_hi);
    sp_ellipse(p[0] - 1, p[1] - 4, 2, 1, P.lily);
}

/* veined emerald lily pads in a row, with smooth elliptical leaves & pink lotus buds */
static void draw_lilies(float x0, float x1, float fr, uint32_t id)
{
    int k = (int)((x1 - x0) / 0.8f + 0.5f);
    if (k < 1) k = 1;
    float w = (x1 - x0) / (float)k;
    int rx = (int)(w * 0.46f * g_u), ry = (int)(0.30f * g_u);
    if (rx < 4) rx = 4;
    if (ry < 3) ry = 3;
    for (int j = 0; j < k; j++) {
        int16_t c[2];
        prj(x0 + ((float)j + 0.5f) * w, fr + 0.5f, 0.08f, c);
        if (c[0] < -rx - 2 || c[0] > SP_W + rx + 2 || c[1] < -ry - 4 || c[1] > SP_H + ry + 4)
            continue;
        sp_ellipse(c[0] + 2, c[1] + 2, rx, ry, P.water_shadow);
        sp_ellipse(c[0], c[1], rx, ry, P.lily_dk);
        sp_ellipse(c[0], c[1], rx - 1, ry - 1, P.lily);
        /* radial veins & clean water notch */
        int side = ((id >> (j * 2)) & 1) ? 1 : -1;
        sp_tri(c[0], c[1], c[0] + side * rx, c[1] - ry / 2, c[0] + side * rx, c[1] + ry / 3, P.water_shadow);
        sp_line(c[0], c[1], c[0] - side * (rx - 2), c[1] - 1, P.lily_hi);
        sp_line(c[0], c[1], c[0] - side * (rx / 2), c[1] - ry + 1, P.lily_hi);
        sp_line(c[0], c[1], c[0] - side * (rx / 2), c[1] + ry - 1, P.lily_dk);
        if ((id >> (j + 12) & 3) == 0) {                    /* pink lotus bud */
            int fx = c[0] + U(0.12f), fy = c[1] - U(0.08f);
            sp_disc(fx, fy, U(0.11f), P.lily_fl);
            sp_fill(fx - 1, fy - 1, 2, 2, SP_WHITE);
            sp_px(fx, fy, RGB(255, 226, 86));
        }
    }
}

static void draw_raft(int row, float x0, float x1)
{
    uint32_t id = sp_hash((uint32_t)row * 77u + 5u);
    if (id & 0x100)
        draw_log(x0, x1, (float)row);
    else
        draw_lilies(x0, x1, (float)row, id);
}

/* steam locomotive & brightly shaded passenger cars */
static void draw_car(float x0, float x1, float fr, int n, int dir)
{
    bool loco = (n % 5 == 0);
    if (loco) {
        /* crisp shaded steam locomotive with boiler, cab, brass trim & smokestack */
        px_t iron = C(48, 52, 66), iron_hi = C(96, 102, 122), iron_dk = C(24, 26, 38);
        px_t brass = C(242, 198, 72), red = C(208, 48, 48);
        float cab_a = dir > 0 ? x0 : x1 - 0.85f, cab_b = cab_a + 0.85f;
        float boil_a = dir > 0 ? cab_b : x0 + 0.15f, boil_b = dir > 0 ? x1 - 0.15f : cab_a;
        box(x0, x1, fr + 0.18f, fr + 0.82f, 0.10f, 0.24f, red, red, C(140, 28, 30), P.ink);
        if (dir > 0) {
            box(cab_a, cab_b, fr + 0.20f, fr + 0.80f, 0.24f, 0.96f, red, iron, iron_dk, P.ink);
            fquad(cab_a + 0.15f, cab_b - 0.15f, fr + 0.20f, 0.54f, 0.82f, C(255, 236, 160));
            box(boil_a, boil_b, fr + 0.25f, fr + 0.75f, 0.24f, 0.74f, iron_hi, iron, iron_dk, P.ink);
        } else {
            box(boil_a, boil_b, fr + 0.25f, fr + 0.75f, 0.24f, 0.74f, iron_hi, iron, iron_dk, P.ink);
            box(cab_a, cab_b, fr + 0.20f, fr + 0.80f, 0.24f, 0.96f, red, iron, iron_dk, P.ink);
            fquad(cab_a + 0.15f, cab_b - 0.15f, fr + 0.20f, 0.54f, 0.82f, C(255, 236, 160));
        }
        /* brass boiler band + smokestack + glowing golden headlamp */
        wline(boil_a + 0.35f, fr + 0.25f, boil_a + 0.35f, fr + 0.75f, 0.75f, brass);
        int16_t p[2];
        prj(dir > 0 ? boil_b - 0.25f : boil_a + 0.25f, fr + 0.5f, 0.74f, p);
        sp_fill(p[0] - 2, p[1] - 7, 5, 7, iron_dk);
        sp_fill(p[0] - 3, p[1] - 8, 7, 2, brass);
        sp_disc(p[0] - dir * 5, p[1] - 11, 3, C(236, 240, 248));
        sp_disc(p[0] - dir * 10, p[1] - 13, 2, C(216, 224, 236));
        prj(dir > 0 ? boil_b : boil_a, fr + 0.5f, 0.50f, p);
        lamp(p[0], p[1], 2, RGB(255, 242, 168));
        wheel(x0 + 0.45f, fr + 0.18f, 0.18f);
        wheel(x1 - 0.45f, fr + 0.18f, 0.18f);
        return;
    }
    px_t body = n & 1 ? C(216, 66, 56) : C(54, 118, 198);
    px_t dark = n & 1 ? C(148, 36, 36) : C(34, 76, 144);
    px_t roof = C(240, 236, 224);
    box(x0, x1, fr + 0.2f, fr + 0.8f, 0.1f, 0.86f, roof, body, dark, P.ink);
    wline(x0 + 0.1f, fr + 0.65f, x1 - 0.1f, fr + 0.65f, 0.87f, SP_WHITE);
    /* sunlit windows with frames */
    fquad(x0 + 0.18f, x0 + 0.92f, fr + 0.2f, 0.48f, 0.72f, C(255, 244, 186));
    fquad(x0 + 1.15f, x1 - 0.18f, fr + 0.2f, 0.48f, 0.72f, C(255, 244, 186));
    fquad(x0, x1, fr + 0.2f, 0.1f, 0.22f, P.tyre);
    wheel(x0 + 0.35f, fr + 0.18f, 0.13f);
    wheel(x1 - 0.35f, fr + 0.18f, 0.13f);
}

static void draw_row(int r, const lane_t *l, bool with_player)
{
    float fr = (float)r;
    int16_t a[2], b[2];
    /* fast row culling: skip lanes completely above or below the viewport */
    span(fr, 0.22f, a, b);
    if (a[1] < -26 && b[1] < -26)
        return;
    span(fr + 1.0f, -0.36f, a, b);
    if (a[1] > SP_H + 44 && b[1] > SP_H + 44)
        return;

    if (l->type == L_SAFE) {
        ground(r, 0.22f, r & 1 ? P.grass_a : P.grass_b, P.grass_mar);
        for (int c = r & 1; c < COLS; c += 2)
            quad((float)c, (float)(c + 1), fr, fr + 1, 0.22f, r & 1 ? P.grass_c : P.grass_a);
        wall(r, 0.22f, P.earth);
        span(fr, 0.22f, a, b);
        sp_line(a[0], a[1], b[0], b[1], sp_mix(P.grass_c, SP_WHITE, 48));
        sp_line(a[0], a[1] + 1, b[0], b[1] + 1, P.grass_edge);
        /* delicate clover clusters & tiny daisy/buttercup wildflowers */
        for (int c = -1; c < COLS + 1; c++) {
            uint32_t h = sp_hash((uint32_t)(r * 37 + c + 400));
            if ((h & 3) == 3)
                continue;
            prj((float)c + 0.15f + (float)(h >> 4 & 7) * 0.1f, fr + 0.15f + (float)(h >> 8 & 7) * 0.1f, 0.22f, a);
            if ((unsigned)a[0] >= SP_W || (unsigned)a[1] >= SP_H)
                continue;
            if ((h & 3) == 1) {
                px_t pc = P.petal[(h >> 12) % 3];
                sp_fill(a[0] - 1, a[1], 3, 1, pc);
                sp_fill(a[0], a[1] - 1, 1, 3, pc);
                sp_px(a[0], a[1], (h >> 12) % 3 == 2 ? P.berry : P.petal[2]);
            } else if ((h & 3) == 0) {
                sp_px(a[0] - 1, a[1] - 1, P.tuft);
                sp_px(a[0] + 1, a[1] - 1, P.tuft);
                sp_px(a[0], a[1] - 2, P.grass_edge);
                sp_px(a[0], a[1], P.tuft);
            } else {
                sp_px(a[0] - 1, a[1] - 2, P.tuft);
                sp_fill(a[0], a[1] - 3, 1, 3, P.tuft);
                sp_px(a[0] + 1, a[1] - 2, P.tuft);
            }
        }
    } else if (l->type == L_ROAD) {
        ground(r, 0, P.dirt, P.dirt_mar);
        wall(r, 0, P.dirt_side);
        /* parallel tire ruts with sandy edge highlight & roadside pebbles */
        px_t rut_hi = sp_mix(P.dirt, SP_WHITE, 46);
        for (int k = 0; k < 2; k++) {
            span(fr + (k ? 0.3f : 0.72f), 0, a, b);
            sp_line(a[0], a[1], b[0], b[1], P.rut);
            sp_line(a[0], a[1] + 1, b[0], b[1] + 1, P.dirt_side);
        }
        for (int c = 0; c < COLS; c += 2) {
            uint32_t h = sp_hash((uint32_t)(r * 53 + c + 90));
            prj((float)c + (float)(h & 15) * 0.1f, fr + 0.1f + (float)(h >> 4 & 7) * 0.1f, 0, a);
            if ((unsigned)a[0] >= SP_W || (unsigned)a[1] >= SP_H)
                continue;
            sp_fill(a[0], a[1], 2, 1, P.dirt_side);
            sp_px(a[0], a[1] - 1, rut_hi);
            sp_fill(a[0] + 5, a[1] + 3, 2, 1, P.rock);
        }
    } else if (l->type == L_RIVER) {
        ground(r, -0.36f, P.water, P.water_mar);
        quad(EXL, EXR, fr + 0.84f, fr + 1.0f, -0.355f, P.water_shadow);
        float shift = fmodf(amb * (float)l->dir * 1.1f, 2.0f);
        if (shift < 0) shift += 2;
        for (float x = -4; x < COLS + 2; x += 2) {
            prj(x + shift, fr + 0.32f, -0.36f, a);
            if (a[0] < -10 || a[0] > SP_W + 4) continue;
            sp_fill(a[0], a[1], U(0.34f), 1, P.wave);
            sp_px(a[0] + U(0.14f), a[1], SP_WHITE);
            sp_fill(a[0] + U(0.62f), a[1] - U(0.22f), U(0.22f), 1, P.wave);
        }
        int ord[3] = { 0, 1, 2 };
        for (int i = 1; i < l->n; i++)
            for (int j = i; j > 0 && l->x[ord[j]] < l->x[ord[j - 1]]; j--) {
                int t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t;
            }
        for (int i = 0; i < l->n; i++) {
            float x0 = l->x[ord[i]] + 0.06f, x1 = l->x[ord[i]] + l->len - 0.06f;
            prj(x0, fr, 0, a); prj(x1, fr + 1, 0, b);
            if (b[0] < -8 || a[0] > SP_W + 8)
                continue;
            draw_raft(r, x0, x1);
        }
        for (int k = 0; k < 2; k++) {
            float bx = k ? COLS + 0.1f : -0.1f;
            for (int j = 0; j < 3; j++) {
                prj(bx, fr + 0.2f + (float)j * 0.3f, -0.36f, a);
                if (a[0] < -6 || a[0] > SP_W + 6) continue;
                int sway = (int)(sp_sin(amb * 2.2f + fr + (float)j * 1.7f) * 1.6f);
                int h = U(0.62f) + (j & 1) * 3;
                sp_line(a[0], a[1], a[0] + sway, a[1] - h, P.reed);
                sp_fill(a[0] + sway - 1, a[1] - h - 3, 2, 5, P.reed_top);
            }
        }
    } else {
        float wp = l->warning ? 0.45f + 0.55f * sp_sin(amb * 36.0f) : 0;
        ground(r, 0, P.gravel, P.gravel_mar);
        wall(r, 0, P.gravel_side);
        if (l->warning)
            quad(0, COLS, fr + 0.05f, fr + 0.95f, 0.02f, sp_mix(P.gravel, RGB(255, 60, 70), 40 + (int)(wp * 90)));
        px_t sl_hi = sp_mix(P.sleeper, P.wood, 128);
        for (float x = -1.5f; x < COLS + 1.8f; x += 0.5f) {
            prj(x, fr + 0.14f, 0.02f, a);
            if (a[0] < -12 || a[0] > SP_W + 12) continue;
            prj(x, fr + 0.86f, 0.02f, b);
            sp_line(a[0], a[1], b[0], b[1], sl_hi);
        }
        for (int k = 0; k < 2; k++) {
            span(fr + (k ? 0.28f : 0.72f), 0.07f, a, b);
            sp_line(a[0], a[1], b[0], b[1], P.steel);
            sp_line(a[0], a[1] + 1, b[0], b[1] + 1, P.ink);
        }
    }

    /* the ring where the rabbit landed: dust, or a ripple on the water */
    for (int i = 0; i < 4; i++) {
        if (rip[i].life <= 0 || rnd_i(rip[i].row) != r)
            continue;
        float t = 1.0f - rip[i].life / 0.32f;
        prj(rip[i].x + 0.5f, rip[i].row + 0.5f, rip[i].z + 0.03f, a);
        float rx = g_u * (0.2f + t * 0.48f), ry = g_u * (0.11f + t * 0.25f);
        px_t c = l->type == L_RIVER ? P.wave : l->type == L_SAFE ? P.grass_c : P.petal[0];
        for (int k = 0; k < 8; k++) {
            float ang = (float)k * (SP_TAU / 8) + 0.3f;
            sp_fill(a[0] + (int)(sp_cos(ang) * rx), a[1] + (int)(sp_sin(ang) * ry), 2, t < 0.5f ? 2 : 1, c);
        }
    }

    /* what stands in the lane, from the left: 0 .. 15 tree, 16 .. 18 vehicle, 32 carrot, 33 rabbit */
    struct { float x; int what; } ob[8];
    int n = 0;
    if (l->type == L_SAFE) {
        int cnt = 0;
        for (int c = 0; c < COLS && cnt < 3; c++)
            if (l->pyl >> c & 1) { ob[n].x = (float)c; ob[n++].what = c; cnt++; }
    } else if (l->type == L_ROAD)
        for (int i = 0; i < l->n; i++) { ob[n].x = l->x[i]; ob[n++].what = 16 + i; }
    if (l->coin >= 0) { ob[n].x = (float)l->coin; ob[n++].what = 32; }
    if (with_player) { ob[n].x = pl.x; ob[n++].what = 33; }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && ob[j].x < ob[j - 1].x; j--) {
            float tx = ob[j].x; ob[j].x = ob[j - 1].x; ob[j - 1].x = tx;
            int tw = ob[j].what; ob[j].what = ob[j - 1].what; ob[j - 1].what = tw;
        }
    if (l->type == L_SAFE) {
        uint32_t h = sp_hash((uint32_t)(r * 91 + 7));
        if (h & 3) {
            prj(-1.0f - (float)(h >> 2 & 7) * 0.22f, fr + 0.4f, 0.22f, a);
            draw_tree(a[0], a[1], h >> 5 & 1);
        }
    }
    for (int i = 0; i < n; i++) {
        int w = ob[i].what;
        if (w < 16) draw_pylon(r, w);
        else if (w < 32) draw_vehicle(l, w - 16);
        else if (w == 32) draw_coin(l);
        else draw_player();
    }
    if (l->type == L_SAFE) {
        uint32_t h = sp_hash((uint32_t)(r * 91 + 8));
        if (h & 3) {
            prj(COLS + 0.6f + (float)(h >> 2 & 7) * 0.22f, fr + 0.4f, 0.22f, a);
            draw_tree(a[0], a[1], h >> 5 & 1);
        }
    }

    if (l->type == L_RAIL) {
        bool on = l->warning || l->active;
        int ph = (int)(amb * 7.0f) & 1;
        if (l->active) {
            float sh = fmodf((float)l->dir * l->blastp * 9.0f, 2.6f);
            int n0 = (int)floorf((float)l->dir * l->blastp * 9.0f / 2.6f);
            for (int k = 0; k < 8; k++) {
                float x0 = -6.5f + sh + (float)k * 2.6f;
                if (x0 + 2.45f < -3.0f || x0 > COLS + 3.0f)
                    continue;
                draw_car(x0, x0 + 2.45f, fr, k - n0, l->dir);
            }
            for (int k = 0; k < 3; k++) {
                span(fr + 0.3f + (float)k * 0.2f, 0.95f + (float)k * 0.08f, a, b);
                int x = (int)(sp_hash((uint32_t)(amb * 60.0f) + (uint32_t)(k * 13)) % 200u);
                int y = a[1] + (b[1] - a[1]) * (x - a[0]) / (b[0] - a[0]);
                sp_fill(x, y, 26, 1, SP_WHITE);
            }
        }
        for (int k = 0; k < 2; k++) {
            float bx = k ? COLS + 0.3f : -0.3f;
            prj(bx, fr + 0.5f, 0, a);
            int h = U(0.86f);
            sp_fill(a[0] - 1, a[1] - h, 3, h, P.ink);
            sp_fill(a[0], a[1] - h, 1, h, P.steel);
            sp_fill(a[0] - 6, a[1] - h - 3, 13, 6, P.ink);
            for (int j = 0; j < 2; j++) {
                int lx = a[0] - 3 + j * 6, ly = a[1] - h;
                if (on && j == ph)
                    lamp(lx, ly, 2, j ? RGB(255, 190, 50) : RGB(255, 62, 56));
                else
                    sp_disc(lx, ly, 2, RGB(110, 28, 32));
            }
            sp_line(a[0] - 4, a[1] - h + 5, a[0] + 4, a[1] - h + 11, SP_WHITE);
            sp_line(a[0] + 4, a[1] - h + 5, a[0] - 4, a[1] - h + 11, SP_WHITE);
        }
    }
}

/* the thunderstorm that follows: rain ahead of it, the cloud bank behind */
static void draw_storm(uint32_t tick)
{
    int16_t a[2], b[2];
    span(cam_row - 2.35f, -0.3f, a, b);
    int h = (int)(1.65f * 0.88f * g_u), w = b[0] - a[0];
    for (int i = 0; i < 22; i++) {
        uint32_t hs = sp_hash((uint32_t)i * 131u + 9u);
        int x = (int)(hs % 250u);
        int y0 = a[1] + (b[1] - a[1]) * (x - a[0]) / w;
        int fall = (int)((amb * 150.0f + (float)(hs >> 8 & 63))) % (h + 10);
        int y = y0 - h + fall - 10;
        sp_line(x, y, x - 3, y + 8, P.rain);
    }
    int16_t q[8] = { a[0], a[1], b[0], b[1], (int16_t)(SP_W + 5), (int16_t)(SP_H + 40), -6, (int16_t)(SP_H + 40) };
    sp_poly_fill(q, 4, P.cloud_dk);
    int drift = (int)(amb * 7.0f) % 22;
    for (int x = -12 + drift; x < SP_W + 14; x += 22) {
        int y = a[1] + (b[1] - a[1]) * (x - a[0]) / w;
        int bob = (int)(sp_sin(amb * 1.8f + (float)x * 0.21f) * 2.0f);
        int rr = 12 + ((x - drift) / 22 & 1) * 3;
        sp_ellipse(x, y + 3 + bob, rr, rr - 2, P.cloud);
        sp_ellipse(x - 3, y - 1 + bob, rr - 5, rr - 6, P.cloud_hi);
    }
    /* now and then it lightens in there */
    uint32_t ls = sp_hash(tick / 4u);
    if (ls % 6u == 0) {
        int x = 20 + (int)(ls >> 8) % 200;
        int y = a[1] + (b[1] - a[1]) * (x - a[0]) / w + 12;
        const px_t c = RGB(255, 246, 170);
        sp_line(x, y, x - 4, y + 9, c); sp_line(x + 1, y, x - 3, y + 9, c);
        sp_line(x - 4, y + 9, x + 2, y + 11, c);
        sp_line(x + 2, y + 11, x - 3, y + 22, c); sp_line(x + 3, y + 11, x - 2, y + 22, c);
    }
}

static void draw(void)
{
    sp_clear(P.grass_mar);              /* the lanes cover all of it */
    uint32_t tick = (uint32_t)(amb * (float)cfg->flick);

    float sx = 0, sy = 0;
    if (shake > 0) {
        float m = 7.0f * (shake / 0.4f);
        sx = sp_rnd_range(-m, m);
        sy = sp_rnd_range(-m, m);
    }
    set_view(sx, sy);

    int lo = (int)floorf(cam_row) - 4, hi = (int)floorf(cam_row) + 13;
    int prow = rnd_i(pl.row);
    bool drawn = dead;
    for (int r = hi; r >= lo; r--) {
        const lane_t *l = lane_at(r);
        if (!l)
            continue;
        bool wp = !dead && prow == r;
        draw_row(r, l, wp);
        if (wp) drawn = true;
    }
    if (!drawn)
        draw_player();

    draw_storm(tick);

    if (P.night)                        /* fireflies */
        for (int i = 0; i < 9; i++) {
            uint32_t hs = sp_hash((uint32_t)i * 977u + 3u);
            int x = (int)(hs % 220u) + 10 + (int)(sp_sin(amb * 0.7f + (float)i) * 9.0f);
            int y = (int)((hs >> 8) % 150u) + 50 + (int)(sp_cos(amb * 0.9f + (float)i * 2.1f) * 7.0f);
            int al = 90 + (int)(sp_sin(amb * 3.0f + (float)i * 1.3f) * 80.0f);
            sp_disc_add(x, y, 3, sp_scale(RGB(200, 255, 90), al / 3));
            sp_px_add(x, y, sp_scale(RGB(230, 255, 160), al + 80));
        }

    for (int i = 0; i < NPART; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        int s = 1 + (int)((float)p->size * p->life / p->max);
        sp_fill((int)p->x - s / 2, (int)p->y - s / 2, s, s, p->col);
    }
    if (flash > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(255, 250, 235), (int)(flash * 256)));

    sp_hud_row("HOPS", sp_fmt("%d", max_row - 1), "CARROTS", sp_fmt("%d", volts), NULL, NULL);
    if (mile_t > 0)
        sp_banner(SP_W / 2, 52, sp_fmt("%d HOPS!", mile_n), SP_GOLD);
    else if (max_row == 1 && amb < 4.0f && !dead)
        sp_banner(SP_W / 2, 52, "OUTRUN THE STORM", sp_th.bright);
}

static int32_t score(void) { return max_row - 1; }
static const char *verdict(void) { return why ? why : "CAUGHT!"; }

/* ---- the card in the launcher: meadow, track, brook, meadow, and the rabbit --- */
static void icon(int cx, int cy, float t)
{
    int mode = sp_th.accent == RGB(pal[1].accent[0], pal[1].accent[1], pal[1].accent[2]) ? 1 :
               sp_th.accent == RGB(pal[2].accent[0], pal[2].accent[1], pal[2].accent[2]) ? 2 : 0;
    set_pal(mode);
    g_u = 16;
    g_ox = (float)cx - 4;
    g_oy = (float)cy + 12;
    g_cx = 3.5f;
    g_cy = 2.0f;
    amb = t;

    const float W = 7;
    float tc = fmodf(t, 3.2f);
    /* the rabbit: a hop every 0.8 s, rows 0 .. 3 */
    int step = (int)(tc / 0.8f);
    float ht = (tc - (float)step * 0.8f) / 0.16f;
    float orow = (float)step, hop = 0;
    if (ht < 1 && step > 0) {
        orow = (float)(step - 1) + ht;
        hop = sp_sin(ht * SP_PI);
    }
    static const uint8_t type[4] = { L_SAFE, L_ROAD, L_RIVER, L_SAFE };
    static const float zs[4] = { 0.22f, 0, -0.36f, 0.22f };
    int16_t a[2];
    for (int r = 3; r >= 0; r--) {
        float fr = (float)r, z = zs[r];
        if (type[r] == L_RIVER) {
            quad(0, W, fr, fr + 1, z, P.water);
            float lx = 1.2f + sp_sin(t * 0.8f) * 0.5f;
            draw_log(lx, lx + 2.4f, fr);
            draw_lilies(5.0f, 6.6f, fr, 0x2a51u);
        } else if (type[r] == L_ROAD) {
            box(0, W, fr, fr + 1, z - 0.3f, z, P.dirt, P.dirt_side, P.dirt_side, P.dirt_side);
            float fq = t / 3.2f + 0.3f;
            fq -= floorf(fq);
            float x0 = fq * (W + 1.3f) - 1.3f, x1 = x0 + 1.3f;
            if (x0 > 0 && x1 < W)
                draw_tractor(x0, x1, fr, 1, 0);
        } else {
            float zf = r ? zs[r - 1] : z - 0.5f;
            box(0, W, fr, fr + 1, zf, z, r ? P.grass_a : P.grass_b, P.earth, P.earth, P.grass_edge);
            for (int c = r & 1; c < 7; c += 2)
                quad((float)c, (float)(c + 1), fr, fr + 1, z, P.grass_c);
            float pc = r ? 1.0f : 5.0f;
            prj(pc + 0.5f, fr + 0.45f, 0.22f, a);
            draw_tree(a[0], a[1], r ? 4 : 2);
            if (r) {
                prj(5.5f, fr + 0.5f, 0.6f + sp_sin(t * 5.0f) * 0.08f, a);
                draw_carrot(a[0], a[1]);
            }
        }
        if (rnd_i(orow) == r) {
            int k = rnd_i(orow);
            float gz = type[k] == L_SAFE ? 0.22f : type[k] == L_RIVER ? 0.08f : 0;
            prj(type[k] == L_RIVER ? 3.0f : 3.5f, orow + 0.5f, gz + 0.28f + hop * 0.82f, a);
            draw_bunny(a[0], a[1], D_UP, hop);
        }
    }
    g_u = UNIT;
}

/* for the start picture: the rabbit hops joyfully right (no sp_th) */
static void mascot(int x, int y, float t)
{
    float hop = fabsf(sp_sin(t * 6.0f));
    set_pal(0);
    g_u = 36;
    sp_shadow_ellipse(x, y - 1, (int)(11.0f - hop * 3.0f), (int)(4.0f - hop * 1.0f), 165);
    draw_bunny(x, y - 9 - (int)(hop * 10.0f), D_RIGHT, hop);
    g_u = UNIT;
}

const sp_game_t game_volthop = {
    .name = "BUNNY HOP", .sub = "ACROSS THE FIELDS",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK UP OR B: HOP FORWARD", "LEFT/RIGHT: SIDESTEP", "DOWN: HOP BACK" },
    .unit = " HOPS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};

#ifdef SP_HOST
/* for the test that plays by itself */
void volthop_state(float *x, float *row, int *hopping, float *cam, int *is_dead);
int volthop_probe(int drow, int dcol, float t0, float t1);
const char *volthop_why(void);
const char *volthop_why(void) { return why ? why : "-"; }

void volthop_state(float *x, float *row, int *hopping, float *cam, int *is_dead)
{
    *x = pl.x; *row = pl.row; *hopping = pl.hopping; *cam = cam_row; *is_dead = dead;
}

/* Would the tile drow, dcol away be deadly between t0 and t1 seconds from
 * now? 0 fine, 1 deadly, 2 cannot be entered. */
int volthop_probe(int drow, int dcol, float t0, float t1)
{
    int row = rnd_i(pl.row) + drow;
    lane_t *l = gen_lane(row);
    float x = pl.x + (float)dcol;
    if (l->type != L_RIVER) x = (float)rnd_i(x);
    if (x < 0 || x > COLS - 1) return 2;
    if (l->type == L_SAFE) return (l->pyl >> rnd_i(x) & 1) ? 2 : 0;
    if (row < (int)floorf(cam_row) - 2) return 2;
    const float span = COLS + 8;
    float pc = x + 0.5f;
    if (l->type == L_RAIL) {
        float tb = l->period - 0.34f;
        for (float t = t0; t <= t1; t += 0.03f)
            if (fmodf(l->timer + t, l->period) >= tb) return 1;
        return 0;
    }
    for (float t = t0; t <= t1; t += 0.03f) {
        bool on = false;
        for (int i = 0; i < l->n; i++) {
            float ix = l->x[i] + (float)l->dir * l->speed * t;
            for (int k = -1; k <= 1; k++) {
                float jx = ix + (float)k * span;
                if (l->type == L_ROAD) {
                    if (pc + 0.5f > jx && pc - 0.5f < jx + l->len) return 1;
                } else if (pc >= jx + 0.25f && pc <= jx + l->len - 0.25f)
                    on = true;
            }
        }
        if (l->type == L_RIVER) {
            if (!on) return 1;
            float end = x + (float)l->dir * l->speed * (t1 - t0);
            if (end < 0.2f || end > COLS - 1.2f) return 1;
            return 0;                   /* once on a pad the orb rides with it */
        }
    }
    return 0;
}
/* is a train to be seen? 0 no, 1 the lights are warning, 2 it is passing */
int volthop_train(void);
int volthop_train(void)
{
    int best = 0;
    for (int r = (int)cam_row - 1; r < (int)cam_row + 7; r++) {
        lane_t *l = lane_at(r);
        if (l && l->type == L_RAIL) {
            if (l->active) best = 2;
            else if (l->warning && best < 1) best = 1;
        }
    }
    return best;
}
#endif
