/* plasmacut.c -- ICE SLICE: PENGUIN FLOE CUTTER (SPARKADE's PLASMACUT in a world of its own).
 *
 * A penguin walks the edge of an ice floe, saws into it and closes the cut:
 * the piece the polar bear is not on drifts off and sinks. 75 % cut away
 * clears the floe. Crabs patrol the edge, and the bear
 * break an open cut, a cut left alone cracks open from its start (the
 * fuse). A slow, careful cut leaves a pond full of fish and counts double.
 *
 * In the code the names are still SPARKADE's: the core is the bear, the
 * sparks are the crabs, the rail is the floe's edge, claimed land is water.
 *
 * The field is the original's 88 x 88 cells at 2.5 pixels each. Claimed land
 * is kept as a list of rectangles, the rails as a list of runs; both are
 * rebuilt only when a cut closes.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../sp.h"

#define GW 88
#define GH 88
#define NCELL (GW * GH)
#define TOTAL_IN ((GW - 2) * (GH - 2))
#define TARGET 75.0f
#define FX 10                               /* the field on the screen */
#define FY 44
#define FS 220
#define PXS 0.4583f                         /* a pixel of the original's 480 canvas, here */

enum { C_VOID, C_CLAIMED, C_BORDER, C_TRAIL };
enum { ST_PLAY, ST_CLEAR, ST_DYING, ST_NOMEM };

typedef struct {
    float core_speed, spark_speed;
    uint8_t base_sparks, dual_level, depth;
    float bpm, jitter, chaos, flicker, grow, bonus;
} cfg_t;

static const cfg_t CFG[3] = {
    { 15.5f, 16.5f, 2, 3, 2, 132, 2.3f, 0.28f, 15, 0.013f, 1.00f },
    { 21.0f, 22.0f, 3, 2, 3, 146, 3.4f, 0.62f, 24, 0.017f, 1.25f },
    { 26.5f, 27.5f, 3, 1, 3, 158, 4.5f, 0.92f, 34, 0.022f, 1.50f },
};

#define HN 7
typedef struct {
    float x, y, vx, vy, speed, turn, growth;
    float ang[3], spd[3], len[3];
    float hist[HN][8];                      /* ax ay bx by cx cy x y */
    uint8_t hn;
} core_t;

typedef struct {
    int16_t x, y;
    int8_t dx, dy;
    float speed, accum, delay, charge, charge_max, flash;
} spark_t;

typedef struct { float x, y, vx, vy, life, max; uint8_t kind; } part_t;
typedef struct { float x0, y0, x1, y1, life, max; uint32_t seed; bool spark; } ibolt_t;
typedef struct { float x, y, life; px_t col; char text[40], sub[32]; } popup_t;
typedef struct { uint8_t x0, y0, x1, y1, st; } rect_t;
typedef struct { uint8_t x0, y0, x1, y1; } seg_t;
typedef struct { float angle, r, speed, swirl, alpha; } vortex_t;

#define MAX_RECT 1400
#define MAX_FRECT 500
#define MAX_SEG 700
#define MAX_FACE 500
#define MAX_PART 96
#define MAX_IBOLT 16
#define MAX_POP 3
#define MAX_VORTEX 32
#define MAX_SPARK 5
#define BANDS (GH / 4)

/* from sp_alloc */
static uint8_t *grid, *fsty, *vis, *trx, *try_;
static int16_t *queue;
static rect_t *rects, *frects;
static seg_t *segs, *faces;                 /* faces: edges with water to the south */
static part_t *parts;
static vortex_t *vortex;

static const cfg_t *cfg;
static int st, level, lives;
static int32_t pts, next_life;
static float claimed, level_time, ambient, invuln, clear_t, die_t;
static float beat_acc, pulse, orb_zap, shake, flash, radar;
static int nrect, nfrect, nseg, nface, ntrail;
static float fflash;                        /* the fresh land lighting up */
static bool fflash_slow;
static bool gold_lock, slow_now;

static struct {
    int x, y, sx, sy;
    bool drawing, slow;
    float acc, idle;
    uint8_t hx[10], hy[10], hn;
} pl;
static struct { bool on; int index; float acc; } fuse;

static core_t cores[2];
static int ncore;
static spark_t sparks[MAX_SPARK];
static int nspark;
static ibolt_t ibolts[MAX_IBOLT];
static popup_t pops[MAX_POP];
static char banner[40];
static float banner_t, crackle_t;
static px_t banner_col;
static uint8_t dirs[4];
static int ndir;

static int ox, oy;                          /* the field's corner, shaken */
static void world_colors(int m);

/* ---- sounds: bells, saw, splashes -------------------------------------------- */
static void snd_start(void) { sp_tone(1047, 40); sp_tone(1319, 40); sp_tone(1568, 40); sp_tone(2093, 70); }
static void snd_saw(bool slow) { sp_noise(5); sp_tone(slow ? 196 : 262, 6); }
static void snd_extra(void) { sp_tone(1568, 45); sp_tone(2093, 45); sp_tone(2637, 80); }
static void snd_toggle(bool on) { sp_tone(on ? 1319 : 988, 22); }
static void snd_crack(void) { sp_noise(10); sp_sweep(1500, 900, 28); }
static void snd_crab(void) { sp_sweep(260, 880, 26); sp_tone(1760, 12); sp_quiet(14); sp_tone(1760, 12); }
static void snd_dunk(void) { sp_snd_flush(); sp_noise(36); sp_sweep(700, 140, 110); }
static void snd_lost(void)
{
    sp_snd_flush();
    sp_noise(40);
    sp_tone(784, 90); sp_tone(659, 90); sp_tone(523, 90); sp_tone(392, 150);
}
static void snd_clear(void)
{
    sp_tone(1047, 60); sp_tone(1319, 60); sp_tone(1568, 60); sp_tone(2093, 60); sp_tone(2637, 110);
}

static inline int idx(int x, int y) { return y * GW + x; }
static inline bool inb(int x, int y) { return x >= 0 && x < GW && y >= 0 && y < GH; }
static inline int ri(float v) { return (int)floorf(v + 0.5f); }
static inline int cpx(int c) { return (c * 5) >> 1; }          /* a cell's left edge, pixels */
static inline float ccx(float c) { return (float)ox + c * 2.5f + 1.25f; }  /* its centre */
static inline float ccy(float c) { return (float)oy + c * 2.5f + 1.25f; }

static void set_banner(const char *s, px_t c)
{
    snprintf(banner, sizeof banner, "%s", s);
    banner_col = c;
    banner_t = 1.45f;
}

/* ---- particles, impact bolts ------------------------------------------------ */
static void burst(float x, float y, int n, float v0, float v1, float l0, float l1, float max, int kind)
{
    for (int i = 0, k = 0; i < MAX_PART && k < n; i++) {
        part_t *p = &parts[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = sp_rnd_range(v0, v1);
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * v; p->vy = sp_sin(a) * v;
        p->life = sp_rnd_range(l0, l1);
        p->max = max;
        p->kind = (uint8_t)((k & 1) ? kind : 0);
        k++;
    }
}

static void add_ibolt(float x, float y, float a, float d, float life, bool spark)
{
    for (int i = 0; i < MAX_IBOLT; i++) {
        ibolt_t *b = &ibolts[i];
        if (b->life > 0)
            continue;
        b->x0 = x; b->y0 = y;
        b->x1 = x + sp_cos(a) * d; b->y1 = y + sp_sin(a) * d;
        b->life = b->max = life;
        b->seed = sp_rand();
        b->spark = spark;
        return;
    }
}

/* ---- the lists the picture is drawn from ------------------------------------ */
/* Rectangles of equal cells: runs per row, joined with the same run above. */
static inline int cell_key(int i, bool land)
{
    if (land)
        return grid[i] == C_CLAIMED ? (fsty[i] == 2 ? 2 : 1) : 0;
    return vis[i] == 255;
}

static int build_rects(rect_t *out, int max, bool land)
{
    uint16_t open[GW / 2 + 2], cur[GW / 2 + 2];     /* the runs of the row above, of this row */
    int nopen = 0, n = 0;
    for (int y = 0; y < GH; y++) {
        int ncur = 0, x = 0;
        while (x < GW) {
            int key = cell_key(idx(x, y), land);
            if (!key) { x++; continue; }
            int x0 = x;
            while (x + 1 < GW && cell_key(idx(x + 1, y), land) == key)
                x++;
            int x1 = x++, at = -1;
            for (int o = 0; o < nopen; o++) {
                const rect_t *r = &out[open[o]];
                if (r->x0 == x0 && r->x1 == x1 && r->st == key) { at = open[o]; break; }
            }
            if (at >= 0) {
                out[at].y1 = (uint8_t)y;
            } else if (n < max) {
                out[n] = (rect_t){ (uint8_t)x0, (uint8_t)y, (uint8_t)x1, (uint8_t)y, (uint8_t)key };
                at = n++;
            }
            if (at >= 0)
                cur[ncur++] = (uint16_t)at;
        }
        memcpy(open, cur, sizeof(uint16_t) * (size_t)ncur);
        nopen = ncur;
    }
    return n;
}

static void build_segs(void)
{
    nseg = 0;
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            if (grid[idx(x, y)] != C_BORDER)
                continue;
            int x0 = x;
            while (x + 1 < GW && grid[idx(x + 1, y)] == C_BORDER)
                x++;
            if (x > x0 && nseg < MAX_SEG)
                segs[nseg++] = (seg_t){ (uint8_t)x0, (uint8_t)y, (uint8_t)x, (uint8_t)y };
        }
    for (int x = 0; x < GW; x++)
        for (int y = 0; y < GH; y++) {
            if (grid[idx(x, y)] != C_BORDER)
                continue;
            int y0 = y;
            while (y + 1 < GH && grid[idx(x, y + 1)] == C_BORDER)
                y++;
            if (y > y0 && nseg < MAX_SEG)
                segs[nseg++] = (seg_t){ (uint8_t)x, (uint8_t)y0, (uint8_t)x, (uint8_t)y };
        }
    /* for the picture only: where the floe's side shows, water south of the edge */
    nface = 0;
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            int x0 = x;
            while (x < GW && grid[idx(x, y)] == C_BORDER && (y == GH - 1 || grid[idx(x, y + 1)] == C_CLAIMED))
                x++;
            if (x > x0 && nface < MAX_FACE)
                faces[nface++] = (seg_t){ (uint8_t)x0, (uint8_t)y, (uint8_t)(x - 1), (uint8_t)y };
        }
}

static void nearest_border(int fx, int fy, int ax, int ay, int min_avoid, int *rx, int *ry)
{
    int bx = fx, by = fy, bd = 1 << 30;
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            if (grid[idx(x, y)] != C_BORDER)
                continue;
            if (min_avoid > 0 && (x - ax) * (x - ax) + (y - ay) * (y - ay) < min_avoid * min_avoid)
                continue;
            int d = (x - fx) * (x - fx) + (y - fy) * (y - fy);
            if (d < bd) { bd = d; bx = x; by = y; }
        }
    *rx = bx; *ry = by;
}

/* ---- a level ---------------------------------------------------------------- */
static void init_board(void)
{
    memset(grid, C_VOID, NCELL);
    memset(fsty, 0, NCELL);
    for (int x = 0; x < GW; x++)
        grid[idx(x, 0)] = grid[idx(x, GH - 1)] = C_BORDER;
    for (int y = 0; y < GH; y++)
        grid[idx(0, y)] = grid[idx(GW - 1, y)] = C_BORDER;
    claimed = 0;
    level_time = 0;
    nrect = nfrect = 0;
    fflash = 0;
    for (int i = 0; i < MAX_IBOLT; i++)
        ibolts[i].life = 0;
    build_segs();

    pl.x = pl.sx = GW / 2;
    pl.y = pl.sy = GH - 1;
    pl.drawing = false;
    pl.acc = pl.idle = 0;
    pl.hx[0] = (uint8_t)pl.x; pl.hy[0] = (uint8_t)pl.y; pl.hn = 1;
    ntrail = 0;
    fuse.on = false;
    fuse.index = 0;
    invuln = 1.6f;

    ncore = level >= cfg->dual_level ? 2 : 1;
    float speed = cfg->core_speed + fminf(16.0f, (float)(level - 1) * 2.8f);
    for (int c = 0; c < ncore; c++) {
        core_t *k = &cores[c];
        float a = sp_rndf() * SP_TAU;
        k->x = (float)GW * (ncore == 1 ? 0.5f : (c == 0 ? 0.34f : 0.66f));
        k->y = (float)GH * 0.42f;
        k->vx = sp_cos(a) * speed;
        k->vy = sp_sin(a) * speed;
        k->speed = speed;
        k->turn = sp_rnd_range(0.6f, 1.7f);
        k->growth = 1.0f;
        for (int j = 0; j < 3; j++)
            k->ang[j] = sp_rndf() * SP_TAU;
        k->spd[0] = 2.6f + (float)c * 0.7f; k->len[0] = 5.4f;
        k->spd[1] = -2.2f - (float)c * 0.6f; k->len[1] = 4.9f;
        k->spd[2] = 1.7f + (float)c * 0.5f; k->len[2] = 4.3f;
        k->hn = 0;
    }

    nspark = cfg->base_sparks + (level - 1) / 2;
    if (nspark > MAX_SPARK)
        nspark = MAX_SPARK;
    float ss = cfg->spark_speed + fminf(15.0f, (float)(level - 1) * 2.4f);
    for (int s = 0; s < nspark; s++) {
        spark_t *sp = &sparks[s];
        sp->x = (int16_t)(GW * (s + 1) / (nspark + 1));
        sp->y = 0;
        sp->dx = (s & 1) ? -1 : 1;
        sp->dy = 0;
        sp->speed = ss * (0.92f + (float)(s & 1) * 0.14f);
        sp->accum = 0;
        sp->delay = 0.12f + (float)s * 0.36f;
        sp->charge = sp->charge_max = 0.62f;
        sp->flash = 0;
    }
}

static void add_score(int32_t n)
{
    pts += n;
    if (pts >= next_life) {
        if (lives < 5)
            lives++;
        next_life += 50000;
        set_banner("EXTRA PENGUIN", SP_GOLD);
        snd_extra();
    }
}

static void start(int m)
{
    cfg = &CFG[m];
    grid = sp_alloc(NCELL);
    fsty = sp_alloc(NCELL);
    vis = sp_alloc(NCELL);
    trx = sp_alloc(TOTAL_IN + 4);
    try_ = sp_alloc(TOTAL_IN + 4);
    queue = sp_alloc(NCELL * sizeof(int16_t));
    rects = sp_alloc(MAX_RECT * sizeof(rect_t));
    frects = sp_alloc(MAX_FRECT * sizeof(rect_t));
    segs = sp_alloc(MAX_SEG * sizeof(seg_t));
    parts = sp_alloc(MAX_PART * sizeof(part_t));
    faces = sp_alloc(MAX_FACE * sizeof(seg_t));
    vortex = sp_alloc(MAX_VORTEX * sizeof(vortex_t));

    level = 1;
    pts = 0;
    next_life = 50000;
    lives = 3;
    beat_acc = 0;
    pulse = 0.8f;
    orb_zap = shake = radar = ambient = 0;
    flash = 0.25f;
    gold_lock = slow_now = false;
    ndir = 0;
    crackle_t = 0;
    die_t = clear_t = 0;
    memset(pops, 0, sizeof pops);
    memset(ibolts, 0, sizeof ibolts);
    if (!vortex) {                          /* the last one taken: all or nothing */
        st = ST_NOMEM;
        return;
    }
    st = ST_PLAY;

    world_colors(m);
    sp_voice(SP_WV_TRI);
    for (int i = 0; i < MAX_VORTEX; i++) {
        vortex_t *v = &vortex[i];
        v->angle = sp_rndf() * SP_TAU;
        v->r = sp_rnd_range(0.08f, 0.63f);
        v->speed = sp_rnd_range(0.05f, 0.14f);
        v->swirl = sp_rnd_range(0.4f, 1.2f) * (sp_rnd(2) ? 1.0f : -1.0f);
        v->alpha = sp_rnd_range(0.25f, 0.75f);
    }
    init_board();
    set_banner("FLOE 1", sp_th.bright);
    snd_start();
}

/* ---- a cut closes: what the cores are not in becomes land -------------------- */
static void complete_cut(void)
{
    bool slow = pl.slow;
    for (int i = 0; i < ntrail; i++)
        grid[idx(trx[i], try_[i])] = C_BORDER;

    memset(vis, 0, NCELL);
    int comp_size[4] = { 0, 0, 0, 0 }, core_comp[2] = { 0, 0 }, next = 1;
    for (int c = 0; c < ncore; c++) {
        int cx = sp_clampi(ri(cores[c].x), 1, GW - 2);
        int cy = sp_clampi(ri(cores[c].y), 1, GH - 2);
        int seed = -1;
        if (grid[idx(cx, cy)] == C_VOID)
            seed = idx(cx, cy);
        else
            for (int rad = 1; rad <= 6 && seed < 0; rad++)
                for (int dy = -rad; dy <= rad && seed < 0; dy++)
                    for (int dx = -rad; dx <= rad; dx++) {
                        int nx = cx + dx, ny = cy + dy;
                        if (nx > 0 && nx < GW - 1 && ny > 0 && ny < GH - 1 &&
                            grid[idx(nx, ny)] == C_VOID) {
                            seed = idx(nx, ny);
                            break;
                        }
                    }
        if (seed < 0)
            continue;
        if (vis[seed]) {
            core_comp[c] = vis[seed];
            continue;
        }
        int cid = next++, qh = 0, qt = 0;
        core_comp[c] = cid;
        vis[seed] = (uint8_t)cid;
        queue[qt++] = (int16_t)seed;
        while (qh < qt) {
            int cur = queue[qh++];
            int bx = cur % GW, by = cur / GW, n;
            if (bx > 1) { n = cur - 1; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
            if (bx < GW - 2) { n = cur + 1; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
            if (by > 1) { n = cur - GW; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
            if (by < GH - 2) { n = cur + GW; if (!vis[n] && grid[n] == C_VOID) { vis[n] = (uint8_t)cid; queue[qt++] = (int16_t)n; } }
        }
        comp_size[cid] = qt;
    }
    int keep = 1;
    if (next > 2 && comp_size[2] > comp_size[1])
        keep = 2;

    /* a core cut off in the smaller pocket is vaporized */
    int32_t split = 0;
    if (next > 2) {
        int alive = 0;
        core_t tmp = cores[0];
        for (int c = 0; c < ncore; c++) {
            if (core_comp[c] == keep) {
                if (!alive)
                    tmp = cores[c];
                alive++;
                continue;
            }
            split += 5000;
            flash = 0.62f;
            shake = 0.32f;
            burst(cores[c].x, cores[c].y, 36, 10, 44, 0.45f, 0.9f, 0.9f, 1);
            for (int k = 0; k < 8; k++)
                add_ibolt(cores[c].x, cores[c].y, (float)k / 8.0f * SP_TAU + sp_rndf() * 0.4f,
                          sp_rnd_range(10, 22), 0.36f, false);
        }
        if (alive > 0 && alive < ncore) {
            cores[0] = tmp;
            ncore = alive;
        }
    }

    int captured = 0, remaining = 0;
    int32_t sum_x = 0, sum_y = 0;
    for (int y = 1; y < GH - 1; y++)
        for (int x = 1; x < GW - 1; x++) {
            int i = idx(x, y);
            if (grid[i] != C_VOID)
                continue;
            if (vis[i] == keep) {
                remaining++;
            } else {
                grid[i] = C_CLAIMED;
                fsty[i] = slow ? 2 : 1;
                vis[i] = 255;               /* marks the fresh land for its flash */
                captured++;
                sum_x += x;
                sum_y += y;
            }
        }

    /* the rail is what still touches the void */
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            if (grid[i] != C_BORDER && grid[i] != C_CLAIMED)
                continue;
            bool touches = false;
            for (int dy = -1; dy <= 1 && !touches; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if (inb(x + dx, y + dy) && grid[idx(x + dx, y + dy)] == C_VOID) {
                        touches = true;
                        break;
                    }
            if (touches) {
                grid[i] = C_BORDER;
            } else {
                if (grid[i] == C_BORDER && fsty[i] == 0)
                    fsty[i] = slow ? 2 : 1;
                grid[i] = C_CLAIMED;
            }
        }

    if (grid[idx(pl.x, pl.y)] != C_BORDER)
        nearest_border(pl.x, pl.y, 0, 0, 0, &pl.x, &pl.y);
    pl.drawing = false;
    ntrail = 0;
    pl.idle = 0;
    fuse.on = false;
    fuse.index = 0;
    orb_zap = 1.0f;

    for (int s = 0; s < nspark; s++) {
        spark_t *sp = &sparks[s];
        if (grid[idx(sp->x, sp->y)] == C_BORDER)
            continue;
        int nx, ny;
        nearest_border(sp->x, sp->y, pl.x, pl.y, 12, &nx, &ny);
        sp->x = (int16_t)nx; sp->y = (int16_t)ny;
        sp->accum = 0;
        sp->delay = 0.04f;
        sp->charge = sp->charge_max = 0.52f;
        sp->flash = 0;
    }

    float prev = claimed;
    claimed = (float)(TOTAL_IN - remaining) * 100.0f / (float)TOTAL_IN;
    float gain = claimed > prev ? claimed - prev : 0;
    float big = gain >= 15.0f ? 1.5f : 1.0f;
    int32_t got = (int32_t)ri(((float)captured * 4.0f + gain * 140.0f) * (slow ? 2.0f : 1.0f) * big * cfg->bonus) + split;
    int g10 = ri(gain * 10.0f);

    if (captured > 0) {
        nfrect = build_rects(frects, MAX_FRECT, false);
        fflash = 0.92f;
        fflash_slow = slow;
        popup_t *p = &pops[0];
        for (int i = 1; i < MAX_POP; i++)
            if (pops[i].life < p->life)
                p = &pops[i];
        p->x = (float)sum_x / (float)captured;
        p->y = (float)sum_y / (float)captured;
        p->life = 1.4f;
        p->col = (slow || split) ? SP_GOLD : sp_th.accent;
        if (split)
            snprintf(p->text, sizeof p->text, "BEAR ADRIFT! +%d.%d%%", g10 / 10, g10 % 10);
        else
            snprintf(p->text, sizeof p->text, "+%d.%d%%", g10 / 10, g10 % 10);
        if (slow)
            snprintf(p->sub, sizeof p->sub, "2X FISH +%d", (int)got);
        else
            snprintf(p->sub, sizeof p->sub, "+%d", (int)got);
    }
    if (split)
        set_banner(sp_fmt("BEAR ADRIFT! +%d", (int)split), SP_GOLD);

    /* the piece breaks off: a splash, then bells going up */
    sp_snd_flush();
    sp_noise(22);
    sp_sweep(520, 170, 38);
    {
        unsigned base = slow ? 1175 : 880;
        sp_tone(base, 34); sp_tone(base * 5 / 4, 34); sp_tone(base * 3 / 2, 34);
        if (gain >= 15.0f)
            sp_tone(base * 2, 50);
    }
    add_score(got);
    nrect = build_rects(rects, MAX_RECT, true);
    build_segs();

    if (claimed >= TARGET) {
        int32_t bonus = (int32_t)ri((2500.0f * (float)level + (claimed - TARGET) * 500.0f) * cfg->bonus);
        add_score(bonus);
        snd_clear();
        flash = 0.58f;
        st = ST_CLEAR;
        clear_t = 1.9f;
        set_banner(sp_fmt("FLOE DONE! +%d", (int)bonus), SP_GOLD);
    }
}

static void player_hit(float hx, float hy)
{
    if (invuln > 0 || st != ST_PLAY)
        return;
    shake = 0.4f;
    flash = 0.72f;
    lives--;
    burst(hx, hy, 38, 12, 48, 0.42f, 0.84f, 0.84f, 1);
    for (int i = 0; i < 7; i++)
        add_ibolt(hx, hy, (float)i / 7.0f * SP_TAU + (sp_rndf() - 0.5f) * 0.45f,
                  sp_rnd_range(10, 24), 0.38f, false);

    if (pl.drawing) {
        for (int i = 0; i < ntrail; i++)
            if (grid[idx(trx[i], try_[i])] == C_TRAIL)
                grid[idx(trx[i], try_[i])] = C_VOID;
        pl.x = pl.sx;
        pl.y = pl.sy;
        if (grid[idx(pl.x, pl.y)] != C_BORDER)
            nearest_border(pl.x, pl.y, 0, 0, 0, &pl.x, &pl.y);
        pl.drawing = false;
        ntrail = 0;
        pl.hx[0] = (uint8_t)pl.x; pl.hy[0] = (uint8_t)pl.y; pl.hn = 1;
    }
    fuse.on = false;
    fuse.index = 0;
    pl.idle = 0;
    invuln = 2.0f;

    if (lives <= 0) {
        st = ST_DYING;
        die_t = 0.9f;
        snd_lost();
    } else {
        snd_dunk();
        set_banner(sp_fmt("SPLASH! %d LEFT", lives), SP_RED);
    }
}

/* ---- moving ----------------------------------------------------------------- */
static const int8_t DX[4] = { 0, 0, -1, 1 }, DY[4] = { -1, 1, 0, 0 };   /* up down left right */

static void trail_push(int x, int y)
{
    if (ntrail < TOTAL_IN) {
        trx[ntrail] = (uint8_t)x;
        try_[ntrail] = (uint8_t)y;
        ntrail++;
    }
    grid[idx(x, y)] = C_TRAIL;
    pl.idle = 0;
    fuse.on = false;
    if (crackle_t <= 0) {                   /* the saw rasping */
        crackle_t = 0.1f;
        snd_saw(pl.slow);
    }
}

static bool step_player(int dir)
{
    int nx = pl.x + DX[dir], ny = pl.y + DY[dir];
    if (!inb(nx, ny))
        return false;
    int cell = grid[idx(nx, ny)];
    if (!pl.drawing) {
        if (cell == C_BORDER) {
            pl.x = nx; pl.y = ny;
            return true;
        }
        if (cell == C_VOID) {
            pl.drawing = true;
            pl.slow = slow_now;
            pl.sx = pl.x; pl.sy = pl.y;
            pl.x = nx; pl.y = ny;
            ntrail = 0;
            fuse.index = 0;
            trail_push(nx, ny);
            return true;
        }
        return false;
    }
    if (cell == C_VOID) {
        pl.x = nx; pl.y = ny;
        trail_push(nx, ny);
        return true;
    }
    if (cell == C_BORDER) {
        if (nx == pl.sx && ny == pl.sy && ntrail <= 2)
            return false;
        pl.x = nx; pl.y = ny;
        complete_cut();
        return true;
    }
    return false;
}

static bool blocked(int x, int y)
{
    return !inb(x, y) || grid[idx(x, y)] == C_BORDER || grid[idx(x, y)] == C_CLAIMED;
}

static float sgn(float v) { return v > 0 ? 1.0f : v < 0 ? -1.0f : 0.0f; }

static void update_cores(float dt)
{
    for (int c = 0; c < ncore; c++) {
        core_t *k = &cores[c];
        k->turn -= dt;
        if (k->turn <= 0) {
            k->turn = sp_rnd_range(0.55f, 1.65f);
            float a = atan2f(k->vy, k->vx) + (sp_rndf() - 0.5f) * 1.35f;
            k->vx = sp_cos(a) * k->speed;
            k->vy = sp_sin(a) * k->speed;
        }
        float nx = k->x + k->vx * dt;
        if (blocked(ri(nx + sgn(k->vx) * 1.3f), ri(k->y)))
            k->vx = -k->vx;
        else
            k->x = nx;
        float ny = k->y + k->vy * dt;
        if (blocked(ri(k->x), ri(ny + sgn(k->vy) * 1.3f)))
            k->vy = -k->vy;
        else
            k->y = ny;

        /* never inside land */
        int rx = sp_clampi(ri(k->x), 1, GW - 2), ry = sp_clampi(ri(k->y), 1, GH - 2);
        if (grid[idx(rx, ry)] != C_VOID && grid[idx(rx, ry)] != C_TRAIL) {
            bool found = false;
            for (int rad = 1; rad <= 8 && !found; rad++)
                for (int dy = -rad; dy <= rad && !found; dy++)
                    for (int dx = -rad; dx <= rad; dx++) {
                        int tx = rx + dx, ty = ry + dy;
                        if (tx > 0 && tx < GW - 1 && ty > 0 && ty < GH - 1 &&
                            grid[idx(tx, ty)] == C_VOID) {
                            k->x = (float)tx; k->y = (float)ty;
                            found = true;
                            break;
                        }
                    }
        }

        /* the anomaly grows while the level lasts */
        k->growth = st == ST_PLAY ? fminf(2.35f, 1.0f + level_time * cfg->grow) : 1.0f;
        float g = k->growth * (1.0f + pulse * 0.05f);
        float h[8];
        for (int j = 0; j < 3; j++) {
            k->ang[j] += k->spd[j] * dt;
            if (k->ang[j] > SP_TAU) k->ang[j] -= SP_TAU;
            if (k->ang[j] < 0) k->ang[j] += SP_TAU;
            h[j * 2] = k->x + sp_cos(k->ang[j]) * k->len[j] * g;
            h[j * 2 + 1] = k->y + sp_sin(k->ang[j]) * k->len[j] * g;
        }
        h[6] = k->x; h[7] = k->y;
        memmove(k->hist[1], k->hist[0], sizeof(float) * 8 * (HN - 1));
        memcpy(k->hist[0], h, sizeof h);
        if (k->hn < HN)
            k->hn++;

        if (pl.drawing && st == ST_PLAY) {
            /* the bear itself: its middle and eight points around its body */
            float br = 10.0f * (0.82f + k->growth * 0.34f) * 0.2f;
            for (int p = 0; p < 9; p++) {
                float qx = k->x, qy = k->y;
                if (p) {
                    float a = (float)(p - 1) * (SP_TAU / 8.0f);
                    qx += sp_cos(a) * br;
                    qy += sp_sin(a) * br;
                }
                int gx = ri(qx), gy = ri(qy);
                if (inb(gx, gy) && grid[idx(gx, gy)] == C_TRAIL) {
                    player_hit((float)gx, (float)gy);
                    return;
                }
                float ddx = qx - (float)pl.x, ddy = qy - (float)pl.y;
                if (ddx * ddx + ddy * ddy < 1.35f * 1.35f) {
                    player_hit((float)pl.x, (float)pl.y);
                    return;
                }
            }
        }
    }
}

static void update_sparks(float dt)
{
    for (int s = 0; s < nspark; s++) {
        spark_t *sp = &sparks[s];
        if (sp->delay > 0) {
            sp->delay = fmaxf(0, sp->delay - dt);
            continue;
        }
        if (sp->charge > 0) {
            sp->charge -= dt;
            if (sp->charge <= 0) {
                sp->charge = 0;
                sp->flash = 1.0f;
                if (st == ST_PLAY)
                    snd_crab();
                burst((float)sp->x, (float)sp->y, 16, 8, 32, 0.25f, 0.5f, 0.5f, 2);
                for (int k = 0; k < 5; k++)
                    add_ibolt((float)sp->x, (float)sp->y, (float)k / 5.0f * SP_TAU + sp_rndf() * 0.6f,
                              sp_rnd_range(6, 13), 0.24f, true);
            }
            continue;
        }
        if (sp->flash > 0)
            sp->flash = fmaxf(0, sp->flash - dt * 2.6f);

        sp->accum += sp->speed * dt;
        while (sp->accum >= 1.0f) {
            sp->accum -= 1.0f;
            int valid[4], nv = 0, nonrev[4], nn = 0, straight = -1;
            static const int8_t SX[4] = { 1, -1, 0, 0 }, SY[4] = { 0, 0, 1, -1 };
            for (int d = 0; d < 4; d++) {
                int nx = sp->x + SX[d], ny = sp->y + SY[d];
                if (!inb(nx, ny) || grid[idx(nx, ny)] != C_BORDER)
                    continue;
                valid[nv++] = d;
                if (SX[d] == sp->dx && SY[d] == sp->dy)
                    straight = d;
                if (!(SX[d] == -sp->dx && SY[d] == -sp->dy))
                    nonrev[nn++] = d;
            }
            if (nv > 0) {
                int ch;
                if (straight >= 0 && (nn == 1 || sp_rndf() < 0.72f)) ch = straight;
                else if (nn > 0) ch = nonrev[sp_rnd(nn)];
                else ch = valid[0];
                sp->dx = SX[ch]; sp->dy = SY[ch];
                sp->x = (int16_t)(sp->x + sp->dx);
                sp->y = (int16_t)(sp->y + sp->dy);
            }
            int ddx = sp->x - pl.x, ddy = sp->y - pl.y;
            if (st == ST_PLAY && (float)(ddx * ddx + ddy * ddy) < 1.25f * 1.25f) {
                player_hit((float)pl.x, (float)pl.y);
                return;
            }
        }
    }
}

static int active_dir(const sp_in_t *in)
{
    static const uint32_t BIT[4] = { SP_UP, SP_DOWN, SP_LEFT, SP_RIGHT };
    for (int d = 0; d < 4; d++) {
        bool held = (in->held & BIT[d]) != 0;
        int at = -1;
        for (int i = 0; i < ndir; i++)
            if (dirs[i] == d)
                at = i;
        if ((!held || (in->pressed & BIT[d])) && at >= 0) {     /* take it out */
            for (int i = at; i < ndir - 1; i++)
                dirs[i] = dirs[i + 1];
            ndir--;
            at = -1;
        }
        if (held && at < 0 && ndir < 4) {                       /* the newest first */
            for (int i = ndir; i > 0; i--)
                dirs[i] = dirs[i - 1];
            dirs[0] = (uint8_t)d;
            ndir++;
        }
    }
    return ndir ? dirs[0] : -1;
}

static bool update(const sp_in_t *in, float dt)
{
    if (st == ST_NOMEM)
        return !(in->pressed & (SP_A | SP_B));

    ambient += dt;
    radar -= dt * 16.5f;
    if (radar < 0) radar += 33.0f;
    pulse = fmaxf(0, pulse - dt * 4.5f);
    orb_zap = fmaxf(0, orb_zap - dt * 6.0f);
    invuln = fmaxf(0, invuln - dt);
    shake = fmaxf(0, shake - dt);
    flash = fmaxf(0, flash - dt * 2.2f);
    fflash = fmaxf(0, fflash - dt * 2.3f);
    banner_t = fmaxf(0, banner_t - dt);
    crackle_t = fmaxf(0, crackle_t - dt);

    for (int i = 0; i < MAX_VORTEX; i++) {
        vortex_t *v = &vortex[i];
        v->r -= v->speed * dt;
        v->angle += v->swirl * dt;
        if (v->angle > SP_TAU) v->angle -= SP_TAU;
        if (v->angle < 0) v->angle += SP_TAU;
        if (v->r < 0.04f) {
            v->r = sp_rnd_range(0.55f, 0.7f);
            v->angle = sp_rndf() * SP_TAU;
        }
    }
    float drag = powf(0.94f, dt * 60.0f);
    for (int i = 0; i < MAX_PART; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= drag; p->vy *= drag;
        p->life -= dt;
    }
    for (int i = 0; i < MAX_IBOLT; i++)
        if (ibolts[i].life > 0)
            ibolts[i].life -= dt;
    for (int i = 0; i < MAX_POP; i++)
        if (pops[i].life > 0) {
            pops[i].y -= 7.0f * dt;
            pops[i].life -= dt;
        }

    if (in->pressed & SP_A) {
        gold_lock = !gold_lock;
        snd_toggle(gold_lock);
    }
    slow_now = gold_lock || (in->held & SP_B);
    int dir = active_dir(in);

    if (st == ST_DYING) {
        die_t -= dt;
        return die_t > 0;
    }
    if (st == ST_CLEAR) {
        clear_t -= dt;
        if (clear_t <= 0) {
            level++;
            st = ST_PLAY;
            init_board();
            set_banner(sp_fmt("FLOE %d", level), sp_th.bright);
        }
        return true;
    }

    level_time += dt;
    beat_acc += dt;
    float beat = 60.0f / cfg->bpm;
    while (beat_acc >= beat) {              /* the page's kick drum, here only seen */
        beat_acc -= beat;
        pulse = 1.0f;
    }

    float speed = pl.drawing ? (pl.slow ? 16.5f : 30.0f) : 34.0f;
    bool moved = false;
    if (dir >= 0) {
        pl.acc += speed * dt;
        while (pl.acc >= 1.0f) {
            pl.acc -= 1.0f;
            if (!step_player(dir)) {
                pl.acc = 0;
                break;
            }
            moved = true;
            if (pl.hn == 10) {
                memmove(pl.hx, pl.hx + 1, 9);
                memmove(pl.hy, pl.hy + 1, 9);
                pl.hn = 9;
            }
            pl.hx[pl.hn] = (uint8_t)pl.x; pl.hy[pl.hn] = (uint8_t)pl.y;
            pl.hn++;
            if (st != ST_PLAY)
                return true;
        }
    } else {
        pl.acc = 0;
    }

    /* a stalled line burns down from its start */
    if (pl.drawing && !moved) {
        pl.idle += dt;
        if (pl.idle > 0.45f && ntrail > 0) {
            if (!fuse.on) {
                fuse.on = true;
                fuse.index = 0;
                fuse.acc = 0;
                snd_crack();
            }
            fuse.acc += 26.0f * dt;
            while (fuse.acc >= 1.0f && fuse.on) {
                fuse.acc -= 1.0f;
                fuse.index++;
                if (fuse.index >= ntrail - 1) {
                    fuse.index = ntrail - 1;
                    player_hit((float)pl.x, (float)pl.y);
                    return true;
                }
            }
        }
    }

    update_cores(dt);
    if (st != ST_PLAY)
        return true;
    update_sparks(dt);
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* Small figures as pixel pictures: a letter per pixel, '.' is nothing.
 * `k` enlarges (the card), `flip` mirrors; `body` and `scarf` are the two
 * colours that change (letters k and s). */
static px_t ink(char ch, px_t body, px_t scarf)
{
    switch (ch) {
    case 'k': return body;
    case 'b': return RGB(68, 92, 138);      /* glossy navy-slate sheen on penguin back */
    case 's': return scarf;
    case 't': return sp_scale(scarf, 178);  /* shaded scarf fold */
    case 'w': return RGB(255, 255, 255);
    case 'g': return RGB(196, 222, 244);    /* cool ice-blue belly shadow */
    case 'o': return RGB(255, 154, 34);     /* bright orange beak & feet */
    case 'a': return RGB(214, 96, 18);      /* shaded orange beak/foot underside */
    case 'r': return RGB(236, 66, 52);      /* crab shell mid */
    case 'h': return RGB(255, 136, 108);    /* crab glossy highlight */
    case 'd': return RGB(154, 28, 34);      /* crab dark shell/legs */
    case 'p': return RGB(255, 168, 128);    /* crab bright claw tip */
    case 'n': return RGB(16, 20, 36);       /* deep eye ink */
    }
    return RGB(255, 0, 255);
}

static void sprite(int x, int y, const char *const *rows, int w, int h, int k, bool flip,
                   px_t body, px_t scarf)
{
    for (int r = 0; r < h; r++) {
        const char *s = rows[r];
        for (int c = 0; c < w; c++) {
            char ch = s[flip ? w - 1 - c : c];
            if (ch == '.')
                continue;
            if (k == 1) sp_px(x + c, y + r, ink(ch, body, scarf));
            else sp_fill(x + c * k, y + r * k, k, k, ink(ch, body, scarf));
        }
    }
}

#define C_BODY  RGB(22, 30, 56)
#define C_SCARF RGB(236, 52, 62)
#define C_FISH  RGB(255, 198, 66)
#define C_FUR   RGB(252, 250, 244)
#define C_FUR2  RGB(210, 226, 242)
#define C_LINE  RGB(62, 92, 146)

static const char *const PENGUIN_HEAD[6] = {
    "....kbk....",
    "...kbbkk...",
    "..kbkkkkk..",
    "..kwwkwwk..",
    "..kwnwnwk..",
    "..kwwoawk..",
};
static const char *const PENGUIN_BODY[2][7] = {
    {
        ".ksstssstk.",
        ".bkwwwwwkk.",
        "kbkwwwwwkkk",
        "k.kwwwwwk.k",
        "..kwwgwgk..",
        "...kggkk...",
        "..oa...oa..",
    }, {
        ".ksstssstk.",
        ".bkwwwwwkk.",
        ".bkwwwwwkk.",
        ".kkwwwwwkk.",
        "..kwwgwgk..",
        "..okggkko..",
        ".oa.....oa.",
    },
};
/* seen from the side, walking to the right */
static const char *const PENGUIN_SIDE_HEAD[6] = {
    "....kbbk...",
    "...kbbkkk..",
    "...kbkwwk..",
    "...kbkwnkoo",
    "...kkkwwka.",
    "...kkkkwk..",
};
static const char *const PENGUIN_SIDE[2][7] = {
    {
        "..tssstss..",
        "..kbkkwwk..",
        ".kbbkkwwwk.",
        ".kbkkkwwgk.",
        "..kkkkggk..",
        "...kkkkk...",
        "....ooa....",
    }, {
        "..tssstss..",
        "..kbkkwwk..",
        ".kbbkkwwwk.",
        "kkbkkkwwgk.",
        "..kkkkggk..",
        "...kkkkk...",
        "..oa..oa...",
    },
};
/* from behind, walking away */
static const char *const PENGUIN_BACK_HEAD[6] = {
    "....kbk....",
    "...kbbkk...",
    "..kbbkkkk..",
    "..kbkkkkk..",
    "..kkkkkkk..",
    "..kkkkkkk..",
};
static const char *const PENGUIN_BACK[2][7] = {
    {
        ".ksstssstk.",
        ".kbbkkkkkk.",
        "kkbkkkkkkkk",
        "k.kkkkkkk.k",
        "..kkkkkkk..",
        "...kkgkk...",
        "..oa...oa..",
    }, {
        ".ksstssstk.",
        ".kbbkkkkkk.",
        ".kbkkkkkkk.",
        ".kkkkkkkkk.",
        "..kkkkkkk..",
        "..okkgkko..",
        ".oa.....oa.",
    },
};
static const char *const PENGUIN_MINI[7] = {
    "..kbk..",
    ".kbbkk.",
    ".kwowk.",
    ".kwwwk.",
    "kkwwgkk",
    ".kwwwk.",
    ".o...o.",
};
static const char *const CRAB[2][8] = {
    {
        "pp.......pp",
        "p.h.....h.p",
        ".r.w...w.r.",
        ".r.n...n.r.",
        "..rhhrrhr..",
        ".rrrrrrrrr.",
        "..rdrrrdr..",
        ".d.d...d.d.",
    }, {
        "p.p.....p.p",
        "php.....php",
        ".r.w...w.r.",
        ".r.n...n.r.",
        "..rhhrrhr..",
        ".rrrrrrrrr.",
        "..rdrrrdr..",
        "d..d...d..d",
    },
};

/* (x, y): the middle of the belly. dir: where it walks, 0 right, 1 left,
 * 2 up (seen from behind), 3 down (seen from the front). step: 0 or 1, the waddle. */
static void draw_penguin(int x, int y, int k, int dir, int step, px_t scarf, float t)
{
    int lean = step ? k : 0;
    /* soft shadow under feet */
    sp_shadow_ellipse(x, y + 4 * k, 5 * k, 2 * k, 185);
    /* fluttering scarf tail behind the penguin */
    int fl = (int)(sp_sin(t * 11.0f) * 1.4f);
    px_t sc_dk = sp_scale(scarf, 178);
    if (dir == 0) {
        sp_fill(x - 6 * k, y - 3 * k + fl * k / 2, 3 * k, 2 * k, scarf);
        sp_fill(x - 8 * k, y - 2 * k + fl * k, 2 * k, k, sc_dk);
    } else if (dir == 1) {
        sp_fill(x + 4 * k, y - 3 * k + fl * k / 2, 3 * k, 2 * k, scarf);
        sp_fill(x + 7 * k, y - 2 * k + fl * k, 2 * k, k, sc_dk);
    } else {
        sp_fill(x + 4 * k, y - 2 * k + fl * k / 2, 2 * k, 2 * k, scarf);
        sp_fill(x + 5 * k, y - 1 * k + fl * k, 2 * k, k, sc_dk);
    }
    if (dir < 2) {
        bool flip = dir == 1;
        sprite(x - 5 * k, y - 9 * k + lean, PENGUIN_SIDE_HEAD, 11, 6, k, flip, C_BODY, scarf);
        sprite(x - 5 * k, y - 3 * k, PENGUIN_SIDE[step], 11, 7, k, flip, C_BODY, scarf);
    } else if (dir == 2) {
        sprite(x - 5 * k + lean, y - 9 * k, PENGUIN_BACK_HEAD, 11, 6, k, false, C_BODY, scarf);
        sprite(x - 5 * k, y - 3 * k, PENGUIN_BACK[step], 11, 7, k, false, C_BODY, scarf);
    } else {
        sprite(x - 5 * k + lean, y - 9 * k, PENGUIN_HEAD, 11, 6, k, false, C_BODY, scarf);
        sprite(x - 5 * k, y - 3 * k, PENGUIN_BODY[step], 11, 7, k, false, C_BODY, scarf);
    }
}

static void draw_crab(int x, int y, int k, int step)
{
    sp_shadow_ellipse(x, y + 3 * k, 5 * k, 2 * k, 185);
    sprite(x - 5 * k, y - 5 * k, CRAB[step & 1], 11, 8, k, false, 0, 0);
}

/* Sculpted, richly shaded Arctic Polar Bear: r is the body's radius. dir:
 * 0 right, 1 left (side), 2 up (behind), 3 down (front). step: 0 or 1. */
static void draw_bear(int x, int y, int r, int dir, int step, bool angry, px_t shade)
{
    (void)shade;
    const px_t dark = RGB(22, 26, 44);
    const px_t fur_hi = SP_WHITE;
    const px_t fur_sh = C_FUR2;
    const px_t fur_dp = RGB(168, 196, 224);
    const px_t ear_in = RGB(238, 188, 194);
    if (dir < 2) {
        int s = dir ? -1 : 1, br = r * 3 / 4, hr = r / 2 + 1;
        int lw = r / 3 < 2 ? 2 : r / 3, lh = r / 2 + 2;
        sp_shadow_ellipse(x + s, y + br + lh - 2, r + 4, 3, 180);
        /* far legs (cooler ice-blue shadow) */
        for (int i = 0; i < 4; i++) {
            static const int8_t at[4] = { -5, -2, 2, 5 };
            bool far_leg = (i == 1 || i == 2);
            bool fwd = ((i & 1) != 0) == (step != 0);
            int lx = x + s * (at[i] * r / 6 + (fwd ? 2 : -1)) - lw / 2, ly = y + br - 3 - (fwd ? 1 : 0);
            sp_fill(lx - 1, ly, lw + 2, lh + 1, C_LINE);
            sp_fill(lx, ly, lw, lh, far_leg ? fur_dp : C_FUR);
            if (!far_leg)
                sp_fill(lx + (s > 0 ? 0 : lw - 1), ly + lh - 2, 1, 2, fur_sh);
            sp_px(lx + (s > 0 ? lw - 1 : 0), ly + lh - 1, dark);        /* claw */
        }
        /* tail */
        sp_disc(x - s * (r + 1), y - 1, 2, C_LINE);
        sp_disc(x - s * (r + 1), y - 1, 1, C_FUR);
        /* body: dark outline, shaded belly, cream body, sunlit top back */
        sp_ellipse(x, y, r + 1, br + 1, C_LINE);
        sp_ellipse(x, y, r, br, fur_sh);
        sp_ellipse(x, y - 1, r - 1, br - 1, C_FUR);
        sp_ellipse(x - s, y - br / 2, r * 2 / 3, br / 3 > 1 ? br / 3 : 1, fur_hi);
        /* head & sculpted snout */
        int hx = x + s * (r + 1), hy = y - r / 4 + (step ? 1 : 0);
        sp_disc(hx - s * hr / 2, hy - hr + 1, hr / 3 + 2, C_LINE);      /* ear */
        sp_disc(hx, hy, hr + 1, C_LINE);
        sp_disc(hx + s * (hr - 1), hy + hr / 3, hr / 2 + 2, C_LINE);    /* snout */
        sp_disc(hx - s * hr / 2, hy - hr + 1, hr / 3 + 1, C_FUR);
        sp_px(hx - s * hr / 2, hy - hr + 1, ear_in);
        sp_disc(hx, hy, hr, fur_sh);
        sp_disc(hx, hy - 1, hr - 1 > 1 ? hr - 1 : 1, C_FUR);
        if (hr >= 4)
            sp_fill(hx - 1, hy - hr + 2, 3, 1, fur_hi);                 /* crown gleam */
        sp_disc(hx + s * (hr - 1), hy + hr / 3, hr / 2 + 1, fur_sh);
        sp_disc(hx + s * (hr - 1), hy + hr / 3 - 1, hr / 2, C_FUR);
        int nx = hx + s * (hr + hr / 2) - (s > 0 ? 1 : 0), ny = hy + hr / 3 - 1;
        sp_fill(nx, ny, 2, 2, dark);                                    /* glossy nose */
        sp_px(nx, ny, RGB(140, 160, 190));
        int ex = hx + s * (hr / 3) - (s > 0 ? 0 : 1), ey = hy - hr / 3;
        sp_fill(ex, ey, 1 + (hr > 5), 2, dark);                         /* eye */
        sp_px(ex, ey, SP_WHITE);
        if (angry)
            sp_line(hx, hy - hr / 3 - 3, hx + s * (hr / 2 + 1), hy - hr / 3 - 1, dark);
        return;
    }
    /* from the front or from behind */
    int hr = r * 5 / 8, hy = y - r * 3 / 4, e = hr * 3 / 4;
    int pl_ = step ? -1 : 1;
    if (dir == 2)
        hy = y - r / 2;
    sp_shadow_ellipse(x + 1, y + r / 2 + 2, r + 2, r * 2 / 3 > 2 ? r * 2 / 3 : 2, 180);
    /* paws */
    sp_disc(x - r + 2, y + r - 2 + pl_, r / 4 + 2, C_LINE);
    sp_disc(x + r - 2, y + r - 2 - pl_, r / 4 + 2, C_LINE);
    sp_disc(x - r + 2, y - r / 3 - pl_, r / 4 + 2, C_LINE);
    sp_disc(x + r - 2, y - r / 3 + pl_, r / 4 + 2, C_LINE);
    sp_disc(x - r + 2, y + r - 2 + pl_, r / 4 + 1, fur_sh);
    sp_disc(x + r - 2, y + r - 2 - pl_, r / 4 + 1, fur_sh);
    sp_disc(x - r + 2, y - r / 3 - pl_, r / 4 + 1, C_FUR);
    sp_disc(x + r - 2, y - r / 3 + pl_, r / 4 + 1, C_FUR);
    /* ears */
    sp_disc(x - e, hy - e, hr / 3 + 2, C_LINE);
    sp_disc(x + e, hy - e, hr / 3 + 2, C_LINE);
    sp_disc(x - e, hy - e, hr / 3 + 1, C_FUR);
    sp_disc(x + e, hy - e, hr / 3 + 1, C_FUR);
    if (dir == 2) {
        sp_disc(x, hy, hr + 1, C_LINE);
        sp_disc(x, hy, hr, C_FUR);
        sp_disc(x, y, r, C_LINE);
        sp_disc(x, y, r - 1, fur_sh);
        sp_disc(x, y - 1, r - 2 > 1 ? r - 2 : 1, C_FUR);
        sp_ellipse(x, y - r / 2, r / 2, r / 4 > 1 ? r / 4 : 1, fur_hi);
        sp_disc(x, y + r - 2, 2, C_LINE);
        sp_disc(x, y + r - 2, 1, C_FUR);
        return;
    }
    sp_px(x - e, hy - e, ear_in);
    sp_px(x + e, hy - e, ear_in);
    sp_disc(x, y, r, C_LINE);
    sp_disc(x, y, r - 1, fur_sh);
    sp_disc(x, y - 1, r - 2 > 1 ? r - 2 : 1, C_FUR);
    sp_ellipse(x, y + r / 3, r / 2, r / 3 > 1 ? r / 3 : 1, fur_dp);     /* soft shaded lower belly */
    sp_disc(x, hy, hr + 1, C_LINE);
    sp_disc(x, hy, hr, fur_sh);
    sp_disc(x, hy - 1, hr - 1 > 1 ? hr - 1 : 1, C_FUR);
    if (hr >= 4)
        sp_fill(x - 2, hy - hr + 2, 5, 1, fur_hi);                      /* sunlit crown */
    int ed = hr / 2 + 1;
    sp_disc(x, hy + hr / 2, hr / 3 + 1, fur_sh);
    sp_disc(x, hy + hr / 2 - 1, hr / 3, C_FUR);
    sp_fill(x - 1, hy + hr / 2 - 1, 2 + (hr > 5), 1 + (hr > 5), dark);
    sp_px(x - 1, hy + hr / 2 - 1, RGB(140, 160, 190));
    sp_fill(x - ed, hy - 1, 1 + (hr > 5), 2, dark);
    sp_fill(x + ed - (hr > 5), hy - 1, 1 + (hr > 5), 2, dark);
    sp_px(x - ed, hy - 1, SP_WHITE);
    sp_px(x + ed - (hr > 5), hy - 1, SP_WHITE);
    if (angry) {
        sp_line(x - ed - 1, hy - 4, x - ed + 1, hy - 3, dark);
        sp_line(x + ed + 1, hy - 4, x + ed - 1, hy - 3, dark);
    }
}

/* ---- the world: an ice floe in the polar sea, by day, at dusk, in the polar night */
typedef struct {
    uint8_t ice[3], ice2[3];        /* the floe at the top and at the bottom of the field */
    uint8_t rim[3];                 /* the bank of snow along its edge */
    uint8_t face[3], face2[3];      /* its 3D turquoise glacial cliff side */
    uint8_t sea[3], sea2[3];        /* the ocean from top to bottom */
    uint8_t pond[3], pond2[3];      /* the turquoise fish pond of a careful cut */
    uint8_t glint[3];               /* glistening wave crests */
    uint8_t mark[3];                /* glacial cracks and facets */
    uint8_t groove[3];              /* the saw's cut */
} world_t;

static const world_t WORLD[3] = {
    /* Arctic day: crisp pale glacial ice, rich turquoise cliff, deep navy -> cold cerulean ocean */
    { { 232, 248, 255 }, { 182, 224, 248 }, { 255, 255, 255 }, { 56, 178, 214 }, { 22, 92, 146 },
      { 18, 96, 168 }, { 6, 30, 76 }, { 24, 172, 182 }, { 10, 92, 118 },
      { 166, 234, 255 }, { 138, 194, 232 }, { 20, 86, 162 } },
    /* Polar sunset: rose-pearl glacier, coral-indigo cliff, twilight plum ocean */
    { { 255, 234, 222 }, { 232, 192, 212 }, { 255, 250, 242 }, { 188, 118, 152 }, { 112, 58, 108 },
      { 98, 54, 126 }, { 28, 14, 58 }, { 42, 144, 156 }, { 16, 72, 98 },
      { 255, 196, 146 }, { 208, 158, 184 }, { 112, 44, 108 } },
    /* Aurora night: starlit sapphire glacier, glowing cyan cliff, deep midnight ocean */
    { { 156, 202, 232 }, { 96, 144, 196 }, { 220, 248, 255 }, { 46, 142, 178 }, { 16, 56, 104 },
      { 8, 38, 76 }, { 2, 10, 28 }, { 12, 116, 112 }, { 4, 52, 62 },
      { 104, 248, 198 }, { 74, 122, 172 }, { 10, 44, 104 } },
};

static px_t c_ice_top, c_ice_bot, c_sea_top, c_sea_bot, c_pond_top, c_pond_bot;
static px_t c_rim, c_face, c_face_hi, c_face2, c_glint, c_mark, c_groove;
static bool face_left;
static uint8_t face_dir = 3;
static uint8_t bear_dir[2] = { 3, 3 };

static px_t rgb3(const uint8_t *c) { return RGB(c[0], c[1], c[2]); }

static void world_colors(int m)
{
    const world_t *w = &WORLD[m];
    c_ice_top = rgb3(w->ice);   c_ice_bot = rgb3(w->ice2);
    c_sea_top = rgb3(w->sea);   c_sea_bot = rgb3(w->sea2);
    c_pond_top = rgb3(w->pond); c_pond_bot = rgb3(w->pond2);
    c_rim = rgb3(w->rim);
    c_face = rgb3(w->face);
    c_face_hi = sp_mix(c_face, c_rim, 128);
    c_face2 = rgb3(w->face2);
    c_glint = rgb3(w->glint);
    c_mark = rgb3(w->mark);
    c_groove = rgb3(w->groove);
}

static inline px_t sea_row(int y, bool pond)
{
    int t = sp_clampi(y, 0, SP_H - 1) * 256 / (SP_H - 1);
    return sp_mix(pond ? c_pond_top : c_sea_top, pond ? c_pond_bot : c_sea_bot, t);
}

static void fill_sea(int x, int y, int w, int h, bool pond)
{
    if (w <= 0 || h <= 0)
        return;
    sp_vgrad(x, y, w, h, sea_row(y, pond), sea_row(y + h - 1, pond));
}

static void draw_ice(void)
{
    /* silky glacial surface gradient */
    sp_vgrad(ox, oy, FS, FS, c_ice_top, c_ice_bot);

    /* smooth crystalline diagonal glacial sheen bands (no pinstriping) */
    px_t sheen = sp_scale(c_rim, 16);
    static const int band_x[3] = { -40, 56, 148 };
    static const int band_w[3] = { 26, 18, 22 };
    for (int b = 0; b < 3; b++) {
        for (int s = 0; s < band_w[b]; s++) {
            int x0 = ox + band_x[b] + s, y0 = oy;
            int x1 = ox + band_x[b] + s + FS / 2, y1 = oy + FS;
            if (x0 < ox) { y0 += (ox - x0) * 2; x0 = ox; }
            if (x1 > ox + FS - 1) { y1 -= (x1 - (ox + FS - 1)) * 2; x1 = ox + FS - 1; }
            if (y0 < oy + FS && y1 > oy && x0 <= x1)
                sp_line_add(x0, y0, x1, y1, sheen);
        }
    }

    /* organic glacial facets, delicate etched ice crevasses, sparse snowdrifts & twinkling frost glints */
    px_t facet_lt = sp_mix(c_ice_top, c_rim, 170);
    px_t drift_sh = sp_mix(c_ice_bot, c_mark, 110);
    px_t glint_c = sp_scale(SP_WHITE, 130);
    for (int j = 0; j < 7; j++)
        for (int i = 0; i < 7; i++) {
            uint32_t h = sp_hash((uint32_t)(i + j * 7 + level * 49) * 2654435761u);
            int x = ox + 10 + i * 30 + (int)(h & 17), y = oy + 10 + j * 30 + (int)(h >> 5 & 17);
            if (x >= ox + FS - 12 || y >= oy + FS - 12)
                continue;
            switch (h >> 10 & 7) {
            case 0: /* delicate etched hairline ice crevasse with sunlit lip */
                sp_line(x, y + 5, x + 6, y, c_mark);
                sp_line(x, y + 6, x + 6, y + 1, facet_lt);
                sp_line(x + 5, y + 6, x + 10, y + 2, c_mark);
                break;
            case 1: /* subtle organic snowdrift ripple */
                sp_line(x, y + 1, x + 9, y + 1, drift_sh);
                sp_line(x + 1, y, x + 8, y, facet_lt);
                sp_line(x + 2, y - 1, x + 6, y - 1, c_rim);
                break;
            case 2: /* branched hairline glacial crack */
                sp_line(x, y, x + 4, y + 3, c_mark);
                sp_line(x + 4, y + 3, x + 2, y + 7, c_mark);
                sp_line(x + 4, y + 3, x + 9, y + 4, c_mark);
                sp_px(x + 4, y + 2, c_rim);
                break;
            case 3:
            case 4: /* twinkling crystalline frost glint */
                if (sp_sin(ambient * 2.4f + (float)(h & 63)) > 0.15f) {
                    sp_px_add(x, y, SP_WHITE);
                    sp_px_add(x - 1, y, glint_c);
                    sp_px_add(x + 1, y, glint_c);
                    sp_px_add(x, y - 1, glint_c);
                    sp_px_add(x, y + 1, glint_c);
                }
                break;
            default: /* clean open glacial ice */
                break;
            }
        }
}

static void draw_water(void)
{
    for (int i = 0; i < nrect; i++) {
        const rect_t *r = &rects[i];
        int x0 = cpx(r->x0), y0 = cpx(r->y0);
        fill_sea(ox + x0, oy + y0, cpx(r->x1 + 1) - x0, cpx(r->y1 + 1) - y0, r->st == 2);
    }
    if (fflash > 0.02f) {                   /* the piece just cut loose sinks in white foam */
        int t = sp_clampi((int)(fflash * 278.0f), 0, 256);
        for (int i = 0; i < nfrect; i++) {
            const rect_t *r = &frects[i];
            int x0 = cpx(r->x0), y0 = cpx(r->y0), y1 = cpx(r->y1 + 1);
            px_t base = sea_row(oy + (y0 + y1) / 2, fflash_slow);
            sp_fill(ox + x0, oy + y0, cpx(r->x1 + 1) - x0, y1 - y0, sp_mix(base, c_rim, t));
        }
    }
}

/* is the screen pixel open water? 0 no, 1 sea, 2 a fish pond */
static int water_at(int sx, int sy)
{
    int fx = sx - ox, fy = sy - oy;
    if (fx < 0 || fy < 0 || fx >= FS || fy >= FS)
        return fy < FS + 5 && fy >= 0 && fx >= 0 && fx < FS ? 0 : 1;
    int i = idx(fx * 2 / 5, fy * 2 / 5);
    if (grid[i] != C_CLAIMED)
        return 0;
    return fsty[i] == 2 ? 2 : 1;
}

/* glistening wave crests, subtle ripple bands, tiny drifting ice fragments & pond fish */
static void draw_waves(void)
{
    px_t rip_c = sp_mix(c_sea_top, c_glint, 76);
    for (int j = 0; j < 20; j++)
        for (int i = 0; i < 9; i++) {
            uint32_t h = sp_hash((uint32_t)(i * 31 + j * 7 + 1) * 2246822519u);
            float ph = ambient * 1.1f + (float)(h >> 4 & 63) * 0.1f;
            int x = i * 27 + (int)(h & 15) + ri(sp_sin(ph) * 3.0f);
            int y = j * 14 + 3 + (int)(h >> 10 & 7);
            int a = water_at(x - 1, y), b = water_at(x + 7, y);
            if (!a || !b || y >= FY + FS + 4)
                continue;
            if (a == 2 && b == 2 && (h >> 13 & 1)) {
                /* shimmering golden fish in a 2x pond */
                bool left = (h >> 14 & 1) != 0;
                int fx = x + ri(sp_sin(ph * 2.3f) * 2.5f);
                sp_fill(fx, y, 5, 2, C_FISH);
                sp_fill(fx + 1, y, 3, 1, RGB(255, 238, 150));
                sp_px(left ? fx + 5 : fx - 1, y - 1, C_FISH);
                sp_px(left ? fx + 5 : fx - 1, y + 2, C_FISH);
                sp_px(left ? fx + 5 : fx - 1, y + ((int)(ph * 3.0f) & 1), RGB(224, 146, 26));
                sp_px(left ? fx : fx + 4, y, RGB(40, 26, 10));
            } else if ((h & 15) == 0 && water_at(x + 4, y + 3) == 1) {
                /* tiny drifting ice floe fragment with 1px turquoise edge */
                sp_fill(x, y, 5, 2, c_ice_top);
                sp_fill(x + 1, y, 3, 1, c_rim);
                sp_fill(x, y + 2, 5, 1, c_face);
            } else {
                /* glistening cyan/white wave crest + subtle ripple */
                sp_fill(x + 1, y, 4, 1, c_glint);
                sp_px(x + 2, y, SP_WHITE);
                sp_px(x, y + 1, rip_c);
                sp_px(x + 5, y + 1, rip_c);
            }
        }
}

static void draw_rims(void)
{
    /* 3D turquoise-cyan glacial cliff wall (4px thick) + soft water shadow underneath */
    for (int i = 0; i < nface; i++) {
        const seg_t *s = &faces[i];
        int x0 = ox + cpx(s->x0), w = cpx(s->x1 + 1) - cpx(s->x0), y = oy + cpx(s->y0 + 1);
        sp_dim_rect(x0, y + 4, w, 2, 165);              /* water shadow cast by the iceberg */
        sp_fill(x0, y, w, 1, c_face_hi);                /* bright icy bevel lip */
        sp_fill(x0, y + 1, w, 2, c_face);               /* rich turquoise glacial cliff */
        sp_fill(x0, y + 3, w, 1, c_face2);              /* deep submerged waterline */
        /* vertical glacial striations along the cliff wall */
        for (int sx = x0 + 3; sx < x0 + w - 2; sx += 7) {
            sp_fill(sx, y + 1, 1, 2, c_face2);
            if (sx + 2 < x0 + w)
                sp_px(sx + 2, y + 1, c_face_hi);
        }
    }
    /* snowy rim along every uncut edge, brighter on top/left with cool inner bevel */
    px_t inner = sp_mix(c_ice_bot, c_face, 96);
    for (int i = 0; i < nseg; i++) {
        const seg_t *s = &segs[i];
        int x0 = cpx(s->x0), y0 = cpx(s->y0);
        if (s->y0 == s->y1) {
            int w = cpx(s->x1 + 1) - x0;
            sp_fill(ox + x0, oy + y0, w, 3, c_rim);
            sp_fill(ox + x0, oy + y0 + 2, w, 1, inner);
        } else {
            int h = cpx(s->y1 + 1) - y0;
            sp_fill(ox + x0, oy + y0, 3, h, c_rim);
            sp_fill(ox + x0 + 2, oy + y0, 1, h, inner);
        }
    }
}

/* one straight piece of the cut, cell to cell: pass 0 snow-chip ridge, pass 1 carved groove */
static void trail_leg(int ax, int ay, int bx, int by, int pass, px_t c)
{
    int x0 = ox + cpx(ax < bx ? ax : bx), y0 = oy + cpx(ay < by ? ay : by);
    int x1 = ox + cpx(ax > bx ? ax : bx) + 2, y1 = oy + cpx(ay > by ? ay : by) + 2;
    if (pass == 0) sp_fill(x0 - 1, y0 - 1, x1 - x0 + 2, y1 - y0 + 2, c);
    else sp_fill(x0, y0, x1 - x0, y1 - y0, c);
}

static void draw_trail(void)
{
    px_t groove = pl.slow ? RGB(236, 150, 20) : c_groove;
    px_t hi = pl.slow ? RGB(255, 224, 110) : c_rim;
    for (int pass = 0; pass < 2; pass++) {
        int ax = pl.sx, ay = pl.sy;
        for (int i = 0; i < ntrail; i++) {
            int x = trx[i], y = try_[i];
            bool corner = i == ntrail - 1;
            if (!corner) {
                int px_ = i ? trx[i - 1] : pl.sx, py_ = i ? try_[i - 1] : pl.sy;
                corner = (x - px_ != trx[i + 1] - x) || (y - py_ != try_[i + 1] - y);
            }
            if (!corner)
                continue;
            trail_leg(ax, ay, x, y, pass, pass ? groove : hi);
            ax = x; ay = y;
        }
    }
    /* a cut left alone breaks open from its start */
    if (fuse.on && fuse.index < ntrail) {
        for (int i = 0; i <= fuse.index; i++) {
            int x = ox + cpx(trx[i]), y = oy + cpx(try_[i]);
            sp_fill(x - 1 + (int)(sp_hash((uint32_t)i) & 1), y - 1 + (int)(sp_hash((uint32_t)i) >> 1 & 1), 4, 4,
                    sea_row(y, false));
        }
        int fx = ri(ccx((float)trx[fuse.index])), fy = ri(ccy((float)try_[fuse.index]));
        uint32_t tick = (uint32_t)(ambient * 18.0f);
        for (int k = 0; k < 4; k++) {
            uint32_t h = sp_hash(tick * 4u + (uint32_t)k);
            float a = (float)k / 4.0f * SP_TAU + (float)(h & 255) / 255.0f;
            int mx = fx + ri(sp_cos(a) * 4.0f), my = fy + ri(sp_sin(a) * 4.0f);
            sp_line(fx, fy, mx, my, c_groove);
            sp_line(mx, my, mx + ri(sp_cos(a + 0.9f) * 4.0f), my + ri(sp_sin(a + 0.9f) * 4.0f), c_groove);
        }
        sp_disc_add(fx, fy, 4, sp_scale(c_glint, 110));
        sp_disc(fx, fy, 2, SP_WHITE);
        sp_px(fx, fy, c_groove);
    }
}

/* snow blowing across: soft frost specks over ice, glistening white over water */
static void draw_snow(void)
{
    int mx = ox + FS / 2, my = oy + FS / 2;
    for (int i = 0; i < MAX_VORTEX; i++) {
        const vortex_t *v = &vortex[i];
        int x = mx + ri(sp_cos(v->angle) * v->r * (float)FS), y = my + ri(sp_sin(v->angle) * v->r * (float)FS);
        if (x < ox + 2 || y < oy + 2 || x >= ox + FS - 2 || y >= oy + FS - 2)
            continue;
        sp_px(x, y, water_at(x, y) ? SP_WHITE : c_mark);
        if (v->alpha > 0.5f)
            sp_px(x + 1, y, water_at(x + 1, y) ? SP_WHITE : c_mark);
    }
}

/* The bear walking about on what is left of the floe: it turns the way it goes. */
static void draw_cores(void)
{
    for (int c = 0; c < ncore; c++) {
        const core_t *k = &cores[c];
        if (!k->hn)
            continue;
        float mx = ccx(k->x), my = ccy(k->y), gr = k->growth;
        float ax = fabsf(k->vx), ay = fabsf(k->vy);
        if (ax > ay * 1.25f)      bear_dir[c] = k->vx > 0 ? 0 : 1;
        else if (ay > ax * 1.25f) bear_dir[c] = k->vy > 0 ? 3 : 2;
        float nr = 10.0f * (0.82f + gr * 0.34f);
        int step = st == ST_PLAY ? (int)(ambient * 7.0f) & 1 : 0;
        draw_bear(ri(mx), ri(my), ri(nr * 0.62f), bear_dir[c], step, gr > 1.5f, c_mark);
    }
}

/* The crabs on the edge. */
static void draw_sparks(void)
{
    const float rad = 4.8f;
    for (int s = 0; s < nspark; s++) {
        const spark_t *sp = &sparks[s];
        if (sp->delay > 0)
            continue;
        int x = ri(ccx((float)sp->x)), y = ri(ccy((float)sp->y));
        if (sp->charge > 0) {
            float prog = 1.0f - sp->charge / sp->charge_max;
            int rr = ri(fmaxf(3.0f, rad * (4.2f - prog * 3.4f)));
            sp_circle(x, y, rr, SP_WHITE);
            if (rr > 8)
                sp_circle(x, y, rr - 5, c_glint);
            for (int k = 0; k < 3; k++) {
                float a = (float)k * 2.1f + (float)s + prog * 3.0f;
                sp_disc(x + ri(sp_cos(a) * (float)rr * 0.5f), y + ri(sp_sin(a) * (float)rr * 0.5f) - (int)(prog * 4.0f),
                        1, SP_WHITE);
            }
            if (prog > 0.55f)
                sprite(x - 5, y - 5 + 3, CRAB[0], 11, 4, 1, false, 0, 0);
            continue;
        }
        if (sp->flash > 0.01f) {
            int r = ri(rad * (1.5f + (1.0f - sp->flash) * 3.0f));
            sp_circle(x, y, r, SP_WHITE);
            sp_circle(x, y, r + 1, c_glint);
        }
        draw_crab(x, y + 1, 1, (sp->x + sp->y) >> 1);
    }
}

static void draw_player(void)
{
    if (st == ST_DYING)
        return;
    if (pl.hn >= 2 && pl.hx[pl.hn - 1] != pl.hx[pl.hn - 2]) {
        face_left = pl.hx[pl.hn - 1] < pl.hx[pl.hn - 2];
        face_dir = face_left ? 1 : 0;
    } else if (pl.hn >= 2 && pl.hy[pl.hn - 1] != pl.hy[pl.hn - 2])
        face_dir = pl.hy[pl.hn - 1] < pl.hy[pl.hn - 2] ? 2 : 3;
    if (invuln > 0 && ((int)(ambient * 16.0f) & 1) == 0)
        return;
    bool gold = pl.drawing ? pl.slow : slow_now;
    int x = ri(ccx((float)pl.x)), y = ri(ccy((float)pl.y));
    int step = (pl.x + pl.y) & 1;
    if (pl.drawing) {                       /* gleaming ice saw + flying white/cyan ice chips */
        int sx = x + (face_left ? -7 : 7), up = (int)(ambient * 14.0f) & 1;
        sp_line(sx, y - 4 + up, sx, y + 3 + up, RGB(154, 178, 206));
        sp_line(sx + (face_left ? 1 : -1), y - 4 + up, sx + (face_left ? 1 : -1), y + 2 + up, SP_WHITE);
        sp_fill(sx - 1, y - 6 + up, 3, 2, RGB(164, 92, 42));
        /* flying ice-chip sparks */
        for (int k = 0; k < 4; k++) {
            float ph = fmodf(ambient * 7.5f + (float)k * 0.25f, 1.0f);
            float ang = (face_left ? 2.1f : 0.4f) + (float)k * 0.45f;
            int cx_ = sx + (int)(sp_cos(ang) * ph * 7.0f);
            int cy_ = y + 2 - (int)(sp_sin(ph * SP_PI) * 5.0f);
            sp_px(cx_, cy_, (k & 1) ? c_glint : SP_WHITE);
        }
    }
    draw_penguin(x, y, 1, face_dir, step, gold ? SP_GOLD : C_SCARF, ambient);
    if (orb_zap > 0.05f) {
        int n = 3 + (int)(orb_zap * 4.0f);
        sp_px(x - n - 3, y - 8, SP_WHITE);
        sp_px(x + n + 3, y - 8, SP_WHITE);
        sp_px(x, y - 11 - n, SP_WHITE);
        sp_px(x - n - 3, y - 7, c_glint);
        sp_px(x + n + 3, y - 7, c_glint);
        sp_px(x, y - 10 - n, c_glint);
    }
}

/* text that reads on ice and on water alike: light with a dark edge */
static void text_edge(int font, int cx, int y, const char *s, px_t c)
{
    int x = cx - sp_text_w(font, s) / 2;
    px_t d = RGB(6, 24, 54);
    sp_text_ink(font, x - 1, y, s, d);
    sp_text_ink(font, x + 1, y, s, d);
    sp_text_ink(font, x, y - 1, s, d);
    sp_text_ink(font, x, y + 1, s, d);
    sp_text_ink(font, x, y, s, c);
}

static void draw_field(void)
{
    draw_ice();
    draw_water();
    draw_waves();
    draw_rims();
    if (pl.drawing && ntrail > 0)
        draw_trail();
    draw_snow();
    draw_cores();
    draw_sparks();
    draw_player();

    /* splashes: drops flying out along a line, spray */
    for (int i = 0; i < MAX_IBOLT; i++) {
        const ibolt_t *b = &ibolts[i];
        if (b->life <= 0)
            continue;
        float u = 1.0f - b->life / b->max, u0 = fmaxf(0, u - 0.35f);
        float x0 = ccx(b->x0), y0 = ccy(b->y0), dx = ccx(b->x1) - x0, dy = ccy(b->y1) - y0;
        dy -= sp_sin(u * SP_PI) * 6.0f;
        sp_line(ri(x0 + dx * u0), ri(y0 + dy * u0), ri(x0 + dx * u), ri(y0 + dy * u),
                b->spark ? RGB(255, 150, 130) : c_glint);
        sp_fill(ri(x0 + dx * u), ri(y0 + dy * u), 2, 2, SP_WHITE);
    }
    for (int i = 0; i < MAX_PART; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0)
            continue;
        px_t c = p->kind == 0 ? SP_WHITE : p->kind == 1 ? c_glint : RGB(244, 96, 76);
        int x = ri(ccx(p->x)), y = ri(ccy(p->y));
        if (p->life > p->max * 0.4f) sp_fill(x, y, 2, 2, c);
        else sp_px(x, y, c);
    }
    for (int i = 0; i < MAX_POP; i++) {
        const popup_t *p = &pops[i];
        if (p->life <= 0)
            continue;
        if (p->life < 0.3f && ((int)(ambient * 20.0f) & 1))
            continue;
        int w = sp_text_w(SP_F_M, p->text) / 2 + 3, w2 = sp_text_w(SP_F_S, p->sub) / 2 + 3;
        if (w2 > w) w = w2;
        int x = sp_clampi(ri(ccx(p->x)), ox + w, ox + FS - w);
        int y = sp_clampi(ri(ccy(p->y)), oy + 16, oy + FS - 20);
        text_edge(SP_F_M, x, y - 12, p->text, SP_WHITE);
        text_edge(SP_F_S, x, y + 3, p->sub, p->col);
    }
    if (flash > 0.03f) {
        int n = 1 + (int)(flash * 9.0f);
        sp_fill(ox, oy, FS, n, SP_WHITE);
        sp_fill(ox, oy + FS - n, FS, n, SP_WHITE);
        sp_fill(ox, oy, n, FS, SP_WHITE);
        sp_fill(ox + FS - n, oy, n, FS, SP_WHITE);
        sp_fill_add(ox, oy, FS, FS, sp_scale(RGB(235, 248, 255), (int)(flash * 40.0f)));
    }
}

static void draw(void)
{
    if (st == ST_NOMEM) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }
    /* silky Arctic ocean backdrop */
    sp_vgrad(0, 0, SP_W, SP_H, c_sea_top, c_sea_bot);
    ox = FX; oy = FY;
    if (shake > 0) {
        int m = (int)(4.6f * shake / 0.4f) + 1;
        ox += sp_rnd(2 * m + 1) - m;
        oy += sp_rnd(2 * m + 1) - m;
    }
    draw_field();

    char l1[24], v1[16], v2[32];
    int p10 = (int)(claimed * 10.0f);
    snprintf(l1, sizeof l1, "FLOE %d", level);
    snprintf(v1, sizeof v1, "%d", (int)pts);
    snprintf(v2, sizeof v2, "%d.%d%%", p10 / 10, p10 % 10);
    sp_hud_row(l1, v1, "CUT 75%", v2, "LIVES", "");
    for (int i = 0; i < lives && i < 5; i++)
        sprite(165 + i * 10, 26, PENGUIN_MINI, 7, 7, 1, false, RGB(96, 140, 204), 0);
    /* how much is cut off, with the mark at 75 % */
    sp_bar(22, 40, 196, 2, claimed / 100.0f, sp_th.accent);
    sp_fill(22 + 147, 39, 2, 4, SP_GOLD);

    bool gold = pl.drawing ? pl.slow : slow_now;
    if (gold)
        sp_text_c(SP_F_S, SP_W / 2, 267, gold_lock ? "2X FISH CUT - LOCKED" : "2X FISH CUT", SP_GOLD);
    else
        sp_text_c(SP_F_S, SP_W / 2, 267, "HOLD B: 2X FISH CUT", RGB(166, 208, 240));

    if (banner_t > 0)
        sp_banner(SP_W / 2, FY + 34, banner, banner_col);
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "COLD DIP!"; }

static const sp_pal_t pal[3] = {            /* a bright day, dusk, the polar night */
    { { 96, 204, 255 },  { 228, 246, 255 }, { 6, 22, 50 },  { 14, 46, 88 } },
    { { 255, 156, 124 }, { 255, 234, 218 }, { 36, 14, 38 }, { 70, 32, 62 } },
    { { 90, 240, 180 },  { 216, 255, 238 }, { 3, 12, 26 },  { 8, 34, 52 } },
};

/* The card: a 3D glacial floe in a glistening Arctic sea, bear, crab, penguin sawing. */
static void icon(int cx, int cy, float t)
{
    int m = sp_th.accent == RGB(pal[2].accent[0], pal[2].accent[1], pal[2].accent[2]) ? 2
          : sp_th.accent == RGB(pal[1].accent[0], pal[1].accent[1], pal[1].accent[2]) ? 1 : 0;
    const world_t *w = &WORLD[m];
    px_t sea = rgb3(w->sea), deep = rgb3(w->sea2);
    px_t ice1 = rgb3(w->ice), ice2 = rgb3(w->ice2), rim = rgb3(w->rim);
    px_t face = rgb3(w->face), face_hi = sp_mix(face, rim, 128), face2 = rgb3(w->face2);
    px_t glint = rgb3(w->glint), mark = rgb3(w->mark);
    int sx0 = cx - 94, sy0 = cy - 44;
    for (int r = 0; r < 88; r++) {
        int e = r < 6 ? 6 - r : r > 81 ? r - 81 : 0;
        e = e * e / 4;
        sp_fill(sx0 + e, sy0 + r, 188 - 2 * e, 1, sp_mix(sea, deep, r * 256 / 87));
    }
    /* glistening waves & drifting mini ice fragments */
    for (int i = 0; i < 12; i++) {
        uint32_t h = sp_hash((uint32_t)i * 977u + 5u);
        int x = sx0 + 8 + (int)(h % 166) + (int)(sp_sin(t * 1.1f + (float)i) * 3.0f), y = sy0 + 5 + i * 7;
        sp_fill(x + 1, y, 4, 1, glint);
        sp_px(x + 2, y, SP_WHITE);
    }
    /* tiny drifting ice chunks in corners */
    sp_fill(sx0 + 12, sy0 + 18, 8, 3, ice1);
    sp_fill(sx0 + 12, sy0 + 21, 8, 2, face);
    sp_fill(sx0 + 166, sy0 + 62, 10, 3, ice1);
    sp_fill(sx0 + 166, sy0 + 65, 10, 2, face);

    int x0 = cx - 60, y0 = cy - 36, fw = 120, fh = 64;
    sp_vgrad(x0, y0, fw, fh, ice1, ice2);
    /* glacial sheen & etched cracks */
    sp_line_add(x0 + 14, y0 + 2, x0 + 42, y0 + fh - 2, sp_scale(rim, 34));
    sp_line_add(x0 + 18, y0 + 2, x0 + 46, y0 + fh - 2, sp_scale(rim, 34));
    sp_line(x0 + 20, y0 + 16, x0 + 27, y0 + 10, mark);
    sp_line(x0 + 90, y0 + 20, x0 + 100, y0 + 25, mark);
    sp_ellipse(x0 + 86, y0 + 11, 6, 2, rim);
    /* 3D turquoise glacial cliff wall + shadow */
    sp_dim_rect(x0, y0 + fh + 5, fw, 2, 165);
    sp_fill(x0, y0 + fh, fw, 1, face_hi);
    sp_fill(x0, y0 + fh + 1, fw, 3, face);
    sp_fill(x0, y0 + fh + 4, fw, 1, face2);
    for (int fx = x0 + 6; fx < x0 + fw - 4; fx += 9)
        sp_fill(fx, y0 + fh + 1, 1, 3, face2);

    /* cut-out corner revealing shimmering ocean */
    int px0 = x0, py0 = y0 + 38, pw = 38;
    sp_vgrad(px0 - 1, py0, pw, y0 + fh + 8 - py0,
             sp_mix(sea, deep, (py0 - sy0) * 256 / 87),
             sp_mix(sea, deep, (y0 + fh + 7 - sy0) * 256 / 87));
    sp_fill(px0 + 10, py0 + 14, 4, 1, glint);
    sp_px(px0 + 11, py0 + 14, SP_WHITE);
    sp_fill(px0 + 21, py0 + 24, 4, 1, glint);
    sp_fill(px0, py0 - 2, pw, 2, rim);
    sp_fill(px0, py0, pw - 2, 1, face_hi);
    sp_fill(px0, py0 + 1, pw - 2, 3, face);
    sp_fill(px0, py0 + 4, pw - 2, 1, face2);
    sp_fill(px0 + pw - 2, py0 - 2, 2, fh - 36, rim);
    /* snowy rim around the rest */
    sp_fill(x0, y0, fw, 2, rim);
    sp_fill(x0, y0, 2, 38, rim);
    sp_fill(x0 + fw - 2, y0, 2, fh, rim);
    sp_fill(px0 + pw - 2, y0 + fh - 2, fw - pw + 2, 2, rim);

    /* the cut */
    float u = fmodf(t, 3.4f) / 2.6f;
    if (u > 1.0f) u = 1.0f;
    int sx = x0 + 96, sy = y0 + fh - 2, len = (int)(u * 80.0f);
    int up = len < 24 ? len : 24, left = len - up;
    sp_fill(sx - 1, sy - up, 4, up + 1, rim);
    if (left > 0)
        sp_fill(sx - left, sy - 25, left + 3, 4, rim);
    sp_fill(sx, sy - up, 2, up, rgb3(w->groove));
    if (left > 0)
        sp_fill(sx - left, sy - 24, left + 2, 2, rgb3(w->groove));

    /* sculpted polar bear */
    int kx = x0 + 40 + (int)(10.0f * sp_sin(t * 0.9f)), ky = y0 + 23 + (int)(3.0f * sp_cos(t * 1.3f));
    draw_bear(kx, ky, 11, sp_cos(t * 0.9f) > 0 ? 0 : 1, (int)(t * 5.0f) & 1, false, mark);

    /* crab on top edge + penguin sawing with ice chips */
    int q = (int)(t * 26.0f) % (2 * (fw - 24));
    int qx = q < fw - 24 ? q : 2 * (fw - 24) - q;
    draw_crab(x0 + 12 + qx, y0 + 2, 1, q >> 2);
    int gx = sx - left + 1, gy = sy - up;
    if (u < 1.0f) {
        for (int k = 0; k < 4; k++) {
            float ph = fmodf(t * 6.0f + (float)k * 0.25f, 1.0f);
            sp_px(gx - 4 + (int)(sp_cos((float)k * 1.4f) * ph * 9.0f),
                  gy + 2 - (int)(sp_sin(ph * SP_PI) * 6.0f), (k & 1) ? glint : SP_WHITE);
        }
    }
    draw_penguin(gx, gy - 6, 2, left > 0 ? 1 : 2, u < 1.0f ? (int)(t * 6.0f) & 1 : 0, C_SCARF, t);
}

#ifdef SP_HOST
/* for the test that plays by itself */
typedef struct {
    const uint8_t *grid;
    int px, py, drawing, state, level, ncore, nspark, ntrail;
    int *lives;
    float cx[2], cy[2], cg[2];
    int sx[5], sy[5], sactive[5];
} plasmacut_dbg_t;
void plasmacut_dbg(plasmacut_dbg_t *d);
void plasmacut_dbg(plasmacut_dbg_t *d)
{
    d->grid = grid;
    d->px = pl.x; d->py = pl.y; d->drawing = pl.drawing;
    d->state = st; d->level = level; d->ncore = ncore; d->nspark = nspark; d->ntrail = ntrail;
    d->lives = &lives;
    for (int c = 0; c < ncore; c++) {
        d->cx[c] = cores[c].x; d->cy[c] = cores[c].y; d->cg[c] = cores[c].growth;
    }
    for (int s = 0; s < nspark; s++) {
        d->sx[s] = sparks[s].x; d->sy[s] = sparks[s].y;
        d->sactive[s] = sparks[s].delay <= 0 && sparks[s].charge <= 0;
    }
}
#endif

/* cool and playful: a glockenspiel over a plain bass, C major */
static const sp_song_t song = {
    .bpm = 118, .wave = { SP_WV_TRI, SP_WV_SQUARE }, .vol = { 10, 5 },
    .ch = {
        "l8 o5 e g o6 c o5 g a g e4 | d f a f g f d4 | e g o6 c o5 g o6 d c o5 a4 | g e d e c2 |"
        "a o6 c e c d c o5 a4 | g b o6 d o5 b o6 c o5 b g4 | f a o6 c o5 a g e d e | c4 e4 c2",
        "l4 o3 c g e g | d a f a | c g e g | g d c2 |"
        "a e a e | g d g d | f a g b | c g c2",
    },
};

/* for the start picture: the penguin waddles right with fluttering scarf (no sp_th) */
static void mascot(int x, int y, float t)
{
    draw_penguin(x, y - 8, 2, 0, (int)(t * 6) & 1, C_SCARF, t);
}

const sp_game_t game_plasmacut = {
    .name = "ICE SLICE", .sub = "PENGUIN FLOE CUTTER",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: WALK THE EDGE, SAW IN", "HOLD B: SLOW 2X FISH CUT", "A: LOCK FISH CUT ON/OFF" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
