/* fluxpair.c -- SUSHI MATCH: PAIR THE PLATES.
 *
 * SPARKADE's FLUXPAIR at a sushi bar. A grid of lacquer lids (4x4 / 4x5 /
 * 4x6) on a bamboo mat, a plate under each. Found pairs are carried off and
 * their two places are served again later, one after the other, with dishes
 * that never form an instant pair. The appetite sinks all the time; pairs
 * whet it, misses cost appetite and the combo (up to x8). Gone = over.
 * The rules are FLUXPAIR's.
 */
#include "../sp.h"
#include <math.h>
#include <stdlib.h>

#define K 0.65f                 /* lengths of the page (360 wide) -> this screen */
#define NSYM 16
#define MAXCARDS 24
#define NSPARK 112
#define NPOP 4
#define NBOLT 2
#define NMOTE 18

enum { PH_READY, PH_VANISH, PH_EMPTY, PH_SPAWN };
enum { RES_NONE, RES_MATCH, RES_MISS };

typedef struct {
    int8_t sym, pend;
    uint8_t phase, target;      /* target: 1 = wants to be face up */
    float prog, delay, flip, flash, glow, miss;
} card_t;

typedef struct { float x, y, vx, vy, life, size; px_t col; } spark_t;
typedef struct { float x, y, life; char txt[12]; } pop_t;
typedef struct { int16_t x1, y1, x2, y2; float life, max; px_t col; } bolt_t;
typedef struct { float x, y, vx, vy, ph; } mote_t;

typedef struct { float max_energy, drain_base, drain_ramp, gain, miss; float jag; int bolt_rate; uint8_t rows; } diff_t;
static const diff_t DIFFS[3] = {
    { 46, 1.00f, 0.025f, 6.2f, 1.4f, 1.00f, 12, 4 },
    { 42, 1.25f, 0.032f, 5.5f, 2.0f, 1.48f, 18, 5 },
    { 40, 1.45f, 0.038f, 5.0f, 2.4f, 1.95f, 24, 6 },
};

/* the colour of each dish: the rim of its plate, its crumbs */
static const px_t SYM_COL[NSYM] = {
    RGB(255, 126, 68),  RGB(250, 198, 44),  RGB(255, 118, 126), RGB(68, 178, 72),
    RGB(246, 108, 36),  RGB(214, 38, 56),   RGB(168, 92, 40),   RGB(142, 206, 62),
    RGB(116, 48, 32),   RGB(198, 124, 52),  RGB(32, 166, 172),  RGB(255, 134, 188),
    RGB(78, 134, 220),  RGB(246, 140, 196), RGB(154, 86, 216),  RGB(224, 46, 44),
};

static const diff_t *df;
static card_t cards[MAXCARDS];
static int cols, rows, ncards, csize, cgap, gx0, gy0;
static int cur;                         /* the cursor's card */
static int8_t waiting[8];
static int nwait;
static int8_t sel[2], res_pair[2];
static int nsel, res_type;
static float res_timer;
static int pts, pairs, combo;
static float energy, gtime, shake, flash_a, intro, dying;
static px_t flash_col;
static int shx, shy, seed_tick;
static bool over;
static int look_now;                    /* which mood of the bar */
static spark_t *sparks;                 /* sp_alloc */
static pop_t pops[NPOP];
static bolt_t bolts[NBOLT];
static mote_t motes[NMOTE];

/* ---- layout ------------------------------------------------------------------ */
static void card_centre(int i, int *cx, int *cy)
{
    *cx = gx0 + (i % cols) * (csize + cgap) + csize / 2;
    *cy = gy0 + (i / cols) * (csize + cgap) + csize / 2;
}

/* ---- effects ----------------------------------------------------------------- */
static void spawn_sparks(int x, int y, px_t col, int count, float speed)
{
    if (!sparks)
        return;
    for (int i = 0; i < NSPARK && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        float v = speed * K * (0.28f + sp_rndf() * 0.85f);
        s->x = (float)x; s->y = (float)y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->size = 1.0f + sp_rndf() * 1.6f;
        s->col = col;
        count--;
    }
}

static void spawn_bolt(int slot, int x1, int y1, int x2, int y2, px_t col, float life)
{
    bolt_t *b = &bolts[slot];
    b->x1 = (int16_t)x1; b->y1 = (int16_t)y1; b->x2 = (int16_t)x2; b->y2 = (int16_t)y2;
    b->col = col; b->life = b->max = life;
}

static void spawn_popup(int x, int y, const char *txt)
{
    pop_t *best = &pops[0];
    for (int i = 0; i < NPOP; i++)
        if (pops[i].life < best->life)
            best = &pops[i];
    best->x = (float)x; best->y = (float)y; best->life = 0.95f;
    int k = 0;
    for (; txt[k] && k < (int)sizeof best->txt - 1; k++)
        best->txt[k] = txt[k];
    best->txt[k] = 0;
}

/* ---- the board --------------------------------------------------------------- */
/* a symbol that is not on the board (nor on its way), and not in `excl` */
static int pick_fresh(uint32_t excl)
{
    uint8_t cnt[NSYM] = { 0 };
    for (int i = 0; i < ncards; i++) {
        int s = cards[i].phase == PH_EMPTY ? cards[i].pend : cards[i].sym;
        if (s >= 0)
            cnt[s]++;
    }
    int8_t cand[NSYM];
    for (int limit = 1; limit <= 2; limit++) {
        int n = 0;
        for (int s = 0; s < NSYM; s++)
            if (!(excl >> s & 1) && cnt[s] < limit)
                cand[n++] = (int8_t)s;
        if (n)
            return cand[sp_rnd(n)];
    }
    return sp_rnd(NSYM);
}

static void init_board(void)
{
    int8_t pool[NSYM], deck[MAXCARDS];
    for (int i = 0; i < NSYM; i++)
        pool[i] = (int8_t)i;
    for (int i = NSYM - 1; i > 0; i--) {
        int j = sp_rnd(i + 1);
        int8_t t = pool[i]; pool[i] = pool[j]; pool[j] = t;
    }
    for (int i = 0; i < ncards / 2; i++)
        deck[2 * i] = deck[2 * i + 1] = pool[i % NSYM];
    for (int i = ncards - 1; i > 0; i--) {
        int j = sp_rnd(i + 1);
        int8_t t = deck[i]; deck[i] = deck[j]; deck[j] = t;
    }
    nwait = 0;
    for (int i = 0; i < ncards; i++) {
        card_t *c = &cards[i];
        c->sym = deck[i]; c->pend = -1;
        c->phase = PH_SPAWN; c->target = 0;
        c->prog = 0; c->delay = 0; c->flip = 0;
        c->flash = 0.75f; c->glow = 0; c->miss = 0;
    }
}

static int on_board(int s, int ia, int ib)
{
    int n = 0;
    for (int i = 0; i < ncards; i++) {
        if (i == ia || i == ib)
            continue;
        int cs = cards[i].phase == PH_EMPTY ? cards[i].pend : cards[i].sym;
        if (cs == s)
            n++;
    }
    return n;
}

/* The heart of the game: the two matched slots get two DIFFERENT symbols,
 * one of them usually the partner of a single that is already waiting, and
 * they arrive at different times. */
static void schedule_refill(int ia, int ib, int matched)
{
    int n = 0;
    for (int i = 0; i < nwait; i++)
        if (on_board(waiting[i], ia, ib) == 1)
            waiting[n++] = waiting[i];
    nwait = n;

    int a, b;
    int max_singles = ncards / 2 - 3;
    if (max_singles > 4)
        max_singles = 4;
    if (nwait == 0) {
        a = pick_fresh(1u << matched);
        b = pick_fresh(1u << matched | 1u << a);
        waiting[nwait++] = (int8_t)a;
        waiting[nwait++] = (int8_t)b;
    } else if (nwait >= max_singles && nwait >= 2) {
        a = waiting[0]; b = waiting[1];
        for (int i = 2; i < nwait; i++)
            waiting[i - 2] = waiting[i];
        nwait -= 2;
    } else {
        a = waiting[0];
        for (int i = 1; i < nwait; i++)
            waiting[i - 1] = waiting[i];
        nwait--;
        uint32_t excl = 1u << matched | 1u << a;
        for (int i = 0; i < nwait; i++)
            excl |= 1u << waiting[i];
        b = pick_fresh(excl);
        waiting[nwait++] = (int8_t)b;
    }
    if (sp_rnd(2)) { int t = a; a = b; b = t; }
    float early = 0.85f + sp_rndf() * 0.55f;
    float late = early + 0.95f + sp_rndf() * 0.95f;
    float da = early, db = late;
    if (sp_rnd(2)) { da = late; db = early; }

    card_t *ca = &cards[ia], *cb = &cards[ib];
    ca->phase = PH_VANISH; ca->prog = 0; ca->pend = (int8_t)a; ca->delay = da; ca->glow = 1;
    cb->phase = PH_VANISH; cb->prog = 0; cb->pend = (int8_t)b; cb->delay = db; cb->glow = 1;
}

static void click(int idx)
{
    /* a miss still on show: close it at once, so play stays quick */
    if (res_timer > 0 && res_type == RES_MISS) {
        cards[res_pair[0]].target = 0;
        cards[res_pair[1]].target = 0;
        res_timer = 0; res_type = RES_NONE; nsel = 0;
    }
    if (res_timer > 0 && res_type == RES_MATCH)
        return;
    card_t *c = &cards[idx];
    if (c->phase != PH_READY || c->target)
        return;

    c->target = 1;
    sel[nsel++] = (int8_t)idx;
    int x, y;
    card_centre(idx, &x, &y);
    spawn_sparks(x, y, SYM_COL[c->sym], 7, 100);
    if (nsel < 2) {
        sp_tone(659, 30); sp_tone(880, 45);     /* a plucked string */
        return;
    }

    int ia = sel[0], ib = sel[1], xa, ya, xb, yb;
    card_t *ca = &cards[ia], *cb = &cards[ib];
    card_centre(ia, &xa, &ya);
    card_centre(ib, &xb, &yb);
    if (ca->sym == cb->sym) {
        pairs++;
        int gain = 150 * combo;
        pts += gain;
        if (combo < 8)
            combo++;
        energy += df->gain;
        if (energy > df->max_energy)
            energy = df->max_energy;
        ca->glow = cb->glow = 1;
        px_t col = SYM_COL[ca->sym];
        spawn_bolt(0, xa, ya, xb, yb, col, 0.42f);
        spawn_bolt(1, xa, ya, xb, yb, SP_WHITE, 0.34f);
        spawn_sparks(xa, ya, col, 18, 190);
        spawn_sparks(xb, yb, col, 18, 190);
        spawn_popup((xa + xb) / 2, (ya + yb) / 2 - 12,
                    combo > 2 ? sp_fmt("+%d x%d", gain, combo - 1) : sp_fmt("+%d", gain));
        shake = 6.5f * K;
        flash_a = 0.16f; flash_col = col;
        unsigned base = 360u + (unsigned)(combo - 2 > 7 ? 7 : combo - 2) * 65u;
        sp_snd_flush();
        sp_tone(base, 45); sp_tone(base * 9 / 8, 45);       /* up the scale, higher with the combo */
        sp_tone(base * 3 / 2, 45); sp_tone(base * 2, 65);
        res_type = RES_MATCH; res_timer = 0.42f;
    } else {
        combo = 1;
        energy -= df->miss;
        if (energy < 0.2f)
            energy = 0.2f;
        ca->miss = cb->miss = 1;
        sp_snd_flush();
        sp_tone(233, 80); sp_tone(175, 100);
        res_type = RES_MISS; res_timer = 0.62f;
    }
    res_pair[0] = (int8_t)ia; res_pair[1] = (int8_t)ib;
}

/* ---- start, update ----------------------------------------------------------- */
static void start(int mode)
{
    df = &DIFFS[mode < 0 || mode > 2 ? 0 : mode];
    look_now = (int)(df - DIFFS);
    cols = 4; rows = df->rows; ncards = cols * rows;
    /* the field: y = 71 .. 271, showing the full lacquered tray below the HUD */
    cgap = rows == 4 ? 6 : rows == 5 ? 5 : 4;
    csize = (200 - cgap * (rows - 1)) / rows;
    if (csize > 45)
        csize = 45;
    gx0 = (SP_W - (cols * csize + (cols - 1) * cgap)) / 2;
    gy0 = 71 + (200 - (rows * csize + (rows - 1) * cgap)) / 2;

    sparks = sp_alloc(NSPARK * sizeof *sparks);
    for (int i = 0; i < NPOP; i++) pops[i].life = 0;
    for (int i = 0; i < NBOLT; i++) bolts[i].life = 0;
    for (int i = 0; i < NMOTE; i++) {
        motes[i].x = sp_rndf(); motes[i].y = sp_rndf();
        motes[i].vx = (sp_rndf() - 0.5f) * 0.018f;
        motes[i].vy = -0.006f - sp_rndf() * 0.016f;
        motes[i].ph = sp_rndf() * SP_TAU;
    }
    pts = 0; pairs = 0; combo = 1;
    energy = df->max_energy;
    nsel = 0; res_timer = 0; res_type = RES_NONE;
    gtime = 0; shake = 0; flash_a = 0; flash_col = SP_WHITE; shx = shy = 0; seed_tick = 0;
    intro = 1.1f; dying = 0; over = false;
    cur = cols + 1;
    init_board();
    sp_voice(SP_WV_PULSE);
    sp_tone(392, 50); sp_tone(523, 50); sp_tone(587, 50); sp_tone(784, 50);
}

static void animate(float dt)
{
    gtime += dt;
    seed_tick = (int)(gtime * (float)df->bolt_rate);
    if (intro > 0) intro -= dt;
    if (shake > 0) { shake -= dt * 28 * K; if (shake < 0) shake = 0; }
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }
    if (shake > 0.2f) {
        shx = (int)floorf((sp_rndf() - 0.5f) * shake + 0.5f);
        shy = (int)floorf((sp_rndf() - 0.5f) * shake + 0.5f);
    } else {
        shx = shy = 0;
    }

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f; else if (m->x > 1.02f) m->x = -0.02f;
    }

    for (int i = 0; i < ncards; i++) {
        card_t *c = &cards[i];
        int x, y;
        if (c->phase == PH_VANISH) {
            c->prog += dt * 4.6f;
            if (c->prog >= 1) {
                c->phase = PH_EMPTY; c->prog = 0; c->flip = 0; c->target = 0; c->sym = -1;
                card_centre(i, &x, &y);
                spawn_sparks(x, y, sp_th.bright, 8, 110);
            }
            continue;
        }
        if (c->phase == PH_EMPTY) {
            if (!over) {
                c->delay -= dt;
                if (c->delay <= 0) {
                    c->sym = c->pend; c->pend = -1;
                    c->phase = PH_SPAWN; c->prog = 0; c->flip = 0; c->target = 0;
                    c->flash = 1; c->glow = 0; c->miss = 0;
                    card_centre(i, &x, &y);
                    spawn_sparks(x, y, sp_th.bright, 14, 155);
                    unsigned p = 92u + (unsigned)sp_rnd(29);    /* pitch, percent */
                    sp_noise(3);                                /* a plate set down */
                    sp_tone(880u * p / 100u, 20); sp_tone(1320u * p / 100u, 37);
                }
            }
            continue;
        }
        if (c->phase == PH_SPAWN) {
            c->prog += dt * 3.1f;
            if (c->prog >= 1) { c->phase = PH_READY; c->prog = 1; }
        }
        float tgt = (float)c->target;
        if (c->flip != tgt) {
            float step = dt * 8.5f;
            if (fabsf(tgt - c->flip) <= step) c->flip = tgt;
            else c->flip += tgt > c->flip ? step : -step;
        }
        if (c->flash > 0) { c->flash -= dt * 1.9f; if (c->flash < 0) c->flash = 0; }
        if (c->glow > 0) { c->glow -= dt * 2.2f; if (c->glow < 0) c->glow = 0; }
        if (c->miss > 0) { c->miss -= dt * 2.6f; if (c->miss < 0) c->miss = 0; }
    }

    if (sparks) {
        float damp = expf(-4.354f * dt);        /* 0.93 per 1/60 s */
        for (int i = 0; i < NSPARK; i++) {
            spark_t *s = &sparks[i];
            if (s->life <= 0)
                continue;
            s->x += s->vx * dt; s->y += s->vy * dt;
            s->vx *= damp; s->vy *= damp;
            s->life -= dt;
        }
    }
    for (int i = 0; i < NBOLT; i++)
        if (bolts[i].life > 0)
            bolts[i].life -= dt;
    for (int i = 0; i < NPOP; i++)
        if (pops[i].life > 0) {
            pops[i].y -= dt * 34 * K;
            pops[i].life -= dt;
        }
}

static bool update(const sp_in_t *in, float dt)
{
    if (over) {                         /* let the red flash and the shake play out */
        animate(dt);
        dying -= dt;
        return dying > 0;
    }

    /* the cursor: wraps around the grid */
    int cx = cur % cols, cy = cur / cols, old = cur;
    if (in->repeat & SP_LEFT)  cx = (cx + cols - 1) % cols;
    if (in->repeat & SP_RIGHT) cx = (cx + 1) % cols;
    if (in->repeat & SP_UP)    cy = (cy + rows - 1) % rows;
    if (in->repeat & SP_DOWN)  cy = (cy + 1) % rows;
    cur = cy * cols + cx;
    if (cur != old && !(in->pressed & (SP_B | SP_C)))
        sp_tone(1175, 6);
    if (in->pressed & (SP_B | SP_C))
        click(cur);

    animate(dt);

    if (res_timer > 0) {
        res_timer -= dt;
        if (res_timer <= 0) {
            if (res_type == RES_MATCH) {
                schedule_refill(res_pair[0], res_pair[1], cards[res_pair[0]].sym);
            } else if (res_type == RES_MISS) {
                cards[res_pair[0]].target = 0;
                cards[res_pair[1]].target = 0;
            }
            res_type = RES_NONE; nsel = 0; res_timer = 0;
        }
    }

    float ramp = (float)pairs * df->drain_ramp;
    if (ramp > 1.6f)
        ramp = 1.6f;
    energy -= (df->drain_base + ramp) * dt;
    if (energy <= 0) {
        energy = 0;
        over = true;
        dying = 0.6f;
        flash_a = 0.45f; flash_col = SP_RED;
        shake = 12 * K;
        sp_snd_flush();
        sp_tone(294, 60); sp_tone(262, 60); sp_tone(196, 60);
    }
    return true;
}

/* ---- drawing: the dishes ------------------------------------------------------- */
#define C_PLATE  RGB(250, 244, 232)
#define C_PLATE_S RGB(222, 210, 190)
#define C_RICE   RGB(255, 255, 250)
#define C_RICE_S RGB(204, 192, 170)     /* soft shade that sets rice off from the plate */
#define C_NORI   RGB(24, 34, 34)
#define C_NORI_H RGB(54, 72, 68)
#define C_SALMON RGB(252, 118, 62)
#define C_SALMON_D RGB(212, 76, 36)
#define C_TUNA   RGB(198, 28, 48)
#define C_TUNA_L RGB(242, 74, 88)
#define C_RED    RGB(224, 44, 46)
#define C_GREEN  RGB(88, 184, 68)
#define C_WOOD   RGB(156, 96, 48)

static float s_cx, s_cy, s_rx, s_ry;    /* where and how big the dish is: -1 .. 1 is its box */

static int rnd_i(float v) { return (int)floorf(v + 0.5f); }

/* a filled ellipse, radii in pixels */
static void ell(int cx, int cy, int rx, int ry, px_t c)
{
    if (rx < 1 || ry < 1) {
        sp_fill(cx - (rx > 0 ? rx : 0), cy - (ry > 0 ? ry : 0), 2 * (rx > 0 ? rx : 0) + 1, 2 * (ry > 0 ? ry : 0) + 1, c);
        return;
    }
    sp_ellipse(cx, cy, rx, ry, c);
}

static void g_ell(float x, float y, float rx, float ry, px_t c)
{
    ell(rnd_i(s_cx + x * s_rx), rnd_i(s_cy + y * s_ry), (int)(rx * s_rx), (int)(ry * s_ry), c);
}

static void g_rect(float x0, float y0, float x1, float y1, px_t c)
{
    int a = rnd_i(s_cx + x0 * s_rx), b = rnd_i(s_cy + y0 * s_ry);
    int w = rnd_i(s_cx + x1 * s_rx) - a, h = rnd_i(s_cy + y1 * s_ry) - b;
    sp_fill(a, b, w < 1 ? 1 : w, h < 1 ? 1 : h, c);
}

static void g_tri(float x0, float y0, float x1, float y1, float x2, float y2, px_t c)
{
    sp_tri(rnd_i(s_cx + x0 * s_rx), rnd_i(s_cy + y0 * s_ry), rnd_i(s_cx + x1 * s_rx), rnd_i(s_cy + y1 * s_ry),
           rnd_i(s_cx + x2 * s_rx), rnd_i(s_cy + y2 * s_ry), c);
}

/* a line, two pixels thick when the dish is big enough */
static void g_line(float x0, float y0, float x1, float y1, px_t c)
{
    int a = rnd_i(s_cx + x0 * s_rx), b = rnd_i(s_cy + y0 * s_ry);
    int e = rnd_i(s_cx + x1 * s_rx), f = rnd_i(s_cy + y1 * s_ry);
    sp_line(a, b, e, f, c);
    if (s_ry >= 12) {
        if (abs(e - a) > abs(f - b)) sp_line(a, b + 1, e, f + 1, c);
        else                         sp_line(a + 1, b, e + 1, f, c);
    }
}

/* a shaded plump cushion of sushi rice for a nigiri */
static void g_rice(void)
{
    g_ell(0, 0.42f, 0.86f, 0.38f, C_RICE_S);
    g_ell(0, 0.30f, 0.80f, 0.34f, C_RICE);
}

/* High-detail Kyoto sushi artwork: 16 distinct, mouthwatering dishes */
static void draw_symbol(int id, float cx, float cy, float rx, float ry)
{
    s_cx = cx; s_cy = cy; s_rx = rx; s_ry = ry;
    switch (id) {
    case 0:                             /* marbled orange salmon nigiri with white fat stripes */
        g_rice();
        g_ell(0, -0.08f, 0.92f, 0.44f, C_SALMON_D);
        g_ell(0, -0.16f, 0.90f, 0.40f, C_SALMON);
        g_line(-0.56f, -0.40f, -0.32f, 0.16f, RGB(255, 224, 198));
        g_line(-0.14f, -0.50f, 0.08f, 0.22f, RGB(255, 224, 198));
        g_line(0.30f, -0.44f, 0.50f, 0.16f, RGB(255, 224, 198));
        g_ell(-0.34f, -0.34f, 0.22f, 0.08f, RGB(255, 238, 220));
        break;
    case 1:                             /* golden layered tamago omelet tied with dark nori */
        g_rice();
        g_rect(-0.84f, -0.56f, 0.84f, 0.14f, RGB(204, 140, 18));
        g_rect(-0.80f, -0.56f, 0.80f, 0.04f, RGB(255, 206, 48));
        g_rect(-0.80f, -0.56f, 0.80f, -0.38f, RGB(255, 238, 138));
        g_line(-0.76f, -0.24f, 0.76f, -0.24f, RGB(218, 152, 24));
        g_rect(-0.22f, -0.62f, 0.22f, 0.68f, C_NORI);
        g_rect(-0.14f, -0.58f, -0.06f, 0.62f, C_NORI_H);
        break;
    case 2:                             /* curved coral-and-white shrimp ebi with red tail */
        g_tri(0.28f, -0.28f, 0.96f, -0.86f, 0.88f, -0.18f, C_RED);
        g_tri(0.32f, -0.22f, 0.96f, -0.10f, 0.74f, 0.10f, RGB(180, 26, 36));
        g_ell(-0.08f, 0.08f, 0.80f, 0.78f, RGB(255, 118, 96));
        g_ell(-0.08f, 0.08f, 0.62f, 0.60f, RGB(255, 214, 198));
        g_ell(0.16f, 0.24f, 0.38f, 0.38f, C_PLATE);
        g_rect(0.16f, 0.24f, 0.82f, 0.90f, C_PLATE);
        g_line(-0.52f, -0.48f, -0.20f, -0.10f, C_RED);
        g_line(-0.82f, 0.08f, -0.28f, 0.16f, C_RED);
        g_line(-0.50f, 0.66f, -0.12f, 0.48f, C_RED);
        g_ell(-0.34f, -0.36f, 0.14f, 0.08f, SP_WHITE);
        break;
    case 3:                             /* nori-wrapped cucumber & salmon maki roll */
        g_ell(0, 0.06f, 0.86f, 0.84f, RGB(14, 20, 22));
        g_ell(0, 0, 0.84f, 0.82f, C_NORI);
        g_ell(0, 0, 0.64f, 0.62f, C_RICE_S);
        g_ell(0, -0.02f, 0.60f, 0.58f, C_RICE);
        g_ell(-0.14f, -0.08f, 0.26f, 0.26f, C_GREEN);
        g_ell(0.16f, 0.10f, 0.24f, 0.24f, C_SALMON);
        g_ell(-0.18f, -0.14f, 0.10f, 0.10f, RGB(196, 244, 152));
        g_ell(0.12f, 0.04f, 0.09f, 0.09f, RGB(255, 220, 196));
        break;
    case 4:                             /* sparkling amber-orange ikura roe gunkan */
        g_ell(0, 0.62f, 0.76f, 0.26f, C_NORI);
        g_rect(-0.78f, -0.18f, 0.78f, 0.62f, C_NORI);
        g_rect(-0.62f, -0.04f, -0.48f, 0.58f, C_NORI_H);
        for (int i = 0; i < 4; i++) {
            float bx = -0.54f + (float)i * 0.36f;
            g_ell(bx, -0.26f, 0.24f, 0.24f, i & 1 ? RGB(236, 76, 20) : RGB(255, 118, 28));
            g_ell(bx - 0.07f, -0.33f, 0.08f, 0.08f, RGB(255, 224, 150));
        }
        for (int i = 0; i < 3; i++) {
            float bx = -0.36f + (float)i * 0.36f;
            g_ell(bx, -0.58f, 0.22f, 0.22f, i & 1 ? RGB(255, 134, 34) : RGB(244, 86, 22));
            g_ell(bx - 0.06f, -0.64f, 0.07f, 0.07f, SP_WHITE);
        }
        break;
    case 5:                             /* deep ruby tuna maguro nigiri */
        g_rice();
        g_ell(0, -0.10f, 0.90f, 0.40f, RGB(136, 14, 32));
        g_ell(0, -0.20f, 0.88f, 0.36f, C_TUNA);
        g_ell(-0.10f, -0.30f, 0.66f, 0.20f, C_TUNA_L);
        g_line(-0.44f, -0.38f, -0.18f, -0.02f, RGB(255, 166, 172));
        g_line(0.10f, -0.40f, 0.34f, -0.04f, RGB(255, 166, 172));
        g_ell(-0.34f, -0.36f, 0.20f, 0.08f, RGB(255, 214, 218));
        break;
    case 6:                             /* glazed caramelized unagi eel nigiri with sesame */
        g_rice();
        g_ell(0, -0.08f, 0.92f, 0.42f, RGB(94, 44, 18));
        g_ell(0, -0.16f, 0.88f, 0.38f, RGB(154, 78, 30));
        g_ell(-0.12f, -0.26f, 0.62f, 0.16f, RGB(204, 122, 52));
        g_rect(-0.20f, -0.56f, 0.20f, 0.66f, C_NORI);
        g_ell(-0.46f, -0.22f, 0.07f, 0.07f, RGB(255, 238, 186));
        g_ell(0.46f, -0.20f, 0.07f, 0.07f, RGB(255, 238, 186));
        g_ell(0.32f, -0.34f, 0.07f, 0.07f, RGB(255, 238, 186));
        break;
    case 7:                             /* sculpted jade wasabi swirl on shiso leaf */
        g_ell(0, 0.46f, 0.90f, 0.44f, RGB(42, 114, 44));
        g_ell(0, 0.36f, 0.78f, 0.38f, RGB(104, 164, 44));
        g_ell(0, 0.30f, 0.72f, 0.34f, RGB(160, 216, 74));
        g_ell(0, -0.08f, 0.54f, 0.34f, RGB(104, 164, 44));
        g_ell(0, -0.14f, 0.48f, 0.30f, RGB(172, 224, 84));
        g_ell(0.04f, -0.50f, 0.28f, 0.28f, RGB(114, 174, 48));
        g_ell(0.02f, -0.56f, 0.20f, 0.20f, RGB(214, 246, 134));
        break;
    case 8:                             /* shoyu soy sauce bottle with red pouring cap */
        g_rect(-0.26f, -0.94f, 0.28f, -0.62f, C_RED);
        g_rect(-0.18f, -0.90f, -0.06f, -0.66f, RGB(255, 136, 128));
        g_rect(-0.14f, -0.62f, 0.16f, -0.30f, RGB(64, 28, 20));
        g_ell(0, -0.10f, 0.52f, 0.34f, RGB(64, 28, 20));
        g_rect(-0.52f, -0.10f, 0.52f, 0.92f, RGB(64, 28, 20));
        g_rect(-0.42f, -0.04f, -0.32f, 0.84f, RGB(116, 62, 46));
        g_rect(-0.30f, 0.14f, 0.32f, 0.64f, C_PLATE);
        g_ell(0, 0.39f, 0.16f, 0.16f, C_RED);
        break;
    case 9:                             /* crossed cedar chopsticks on porcelain rest */
        g_rect(-0.52f, 0.42f, 0.54f, 0.74f, RGB(46, 98, 186));
        g_rect(-0.46f, 0.44f, 0.48f, 0.54f, RGB(118, 174, 242));
        for (int k = 0; k < 3; k++) {
            float o = (float)k * 0.07f;
            g_line(-0.90f + o, 0.84f, 0.62f + o, -0.90f, k == 1 ? RGB(224, 152, 78) : C_WOOD);
            g_line(0.90f - o, 0.84f, -0.62f - o, -0.90f, k == 1 ? RGB(224, 152, 78) : C_WOOD);
        }
        break;
    case 10:                            /* steaming Kyoto matcha green tea cup */
        g_tri(-0.70f, -0.14f, 0.70f, -0.14f, 0.46f, 0.90f, RGB(24, 144, 156));
        g_tri(-0.70f, -0.14f, -0.46f, 0.90f, 0.46f, 0.90f, RGB(24, 144, 156));
        g_ell(0, -0.14f, 0.70f, 0.22f, RGB(14, 102, 118));
        g_ell(0, -0.12f, 0.56f, 0.14f, RGB(164, 208, 72));
        g_rect(-0.36f, 0.30f, 0.38f, 0.44f, RGB(154, 226, 228));
        g_line(-0.24f, -0.46f, -0.10f, -0.68f, RGB(180, 186, 188));
        g_line(-0.10f, -0.68f, -0.24f, -0.92f, RGB(180, 186, 188));
        g_line(0.22f, -0.46f, 0.36f, -0.68f, RGB(180, 186, 188));
        g_line(0.36f, -0.68f, 0.22f, -0.92f, RGB(180, 186, 188));
        break;
    case 11:                            /* hanami dango: sakura pink, ivory, matcha on skewer */
        g_rect(-0.05f, -0.96f, 0.07f, 0.98f, C_WOOD);
        g_ell(0, -0.58f, 0.34f, 0.30f, RGB(255, 134, 178));
        g_ell(-0.10f, -0.66f, 0.10f, 0.08f, RGB(255, 220, 232));
        g_ell(0, 0, 0.42f, 0.36f, C_RICE_S);
        g_ell(0, -0.02f, 0.32f, 0.28f, C_RICE);
        g_ell(0, 0.56f, 0.34f, 0.30f, C_GREEN);
        g_ell(-0.10f, 0.48f, 0.10f, 0.08f, RGB(194, 240, 150));
        break;
    case 12:                            /* onigiri rice triangle wrapped in crisp nori */
        g_tri(0, -0.94f, -0.94f, 0.80f, 0.94f, 0.80f, C_RICE_S);
        g_ell(0, -0.48f, 0.34f, 0.34f, C_RICE_S);
        g_tri(0, -0.80f, -0.78f, 0.68f, 0.78f, 0.68f, C_RICE);
        g_ell(0, -0.48f, 0.26f, 0.26f, C_RICE);
        g_rect(-0.36f, 0.10f, 0.38f, 0.80f, C_NORI);
        g_rect(-0.26f, 0.16f, -0.18f, 0.74f, C_NORI_H);
        g_ell(0, -0.22f, 0.14f, 0.14f, C_RED);
        break;
    case 13:                            /* narutomaki fishcake blossom with pink swirl */
        for (int i = 0; i < 8; i++)
            g_ell(0.62f * sp_cos((float)i * (SP_TAU / 8)), 0.62f * sp_sin((float)i * (SP_TAU / 8)), 0.28f, 0.28f, C_RICE_S);
        g_ell(0, 0, 0.66f, 0.66f, C_RICE_S);
        for (int i = 0; i < 8; i++)
            g_ell(0.58f * sp_cos((float)i * (SP_TAU / 8)), 0.58f * sp_sin((float)i * (SP_TAU / 8)), 0.20f, 0.20f, C_RICE);
        g_ell(0, 0, 0.60f, 0.60f, C_RICE);
        g_ell(0, 0, 0.46f, 0.46f, RGB(255, 108, 168));
        g_ell(0.06f, 0.04f, 0.32f, 0.32f, C_RICE);
        g_ell(0.12f, 0.06f, 0.16f, 0.16f, RGB(255, 108, 168));
        break;
    case 14:                            /* shaded octopus tako specialty */
        for (int i = 0; i < 4; i++)
            g_ell(-0.60f + (float)i * 0.40f, 0.56f, 0.18f, 0.34f, RGB(126, 58, 192));
        g_ell(0, -0.18f, 0.66f, 0.62f, RGB(158, 86, 224));
        g_ell(-0.18f, -0.44f, 0.24f, 0.14f, RGB(214, 166, 255));
        g_ell(-0.26f, -0.18f, 0.15f, 0.17f, SP_WHITE);
        g_ell(0.26f, -0.18f, 0.15f, 0.17f, SP_WHITE);
        g_ell(-0.24f, -0.14f, 0.06f, 0.07f, C_NORI);
        g_ell(0.28f, -0.14f, 0.06f, 0.07f, C_NORI);
        break;
    default:                            /* crimson kani crab specialty */
        g_line(-0.50f, 0.10f, -0.72f, -0.40f, RGB(164, 22, 30));
        g_line(0.50f, 0.10f, 0.72f, -0.40f, RGB(164, 22, 30));
        g_line(-0.50f, 0.50f, -0.92f, 0.74f, RGB(164, 22, 30));
        g_line(0.50f, 0.50f, 0.92f, 0.74f, RGB(164, 22, 30));
        g_line(-0.56f, 0.34f, -0.96f, 0.36f, RGB(164, 22, 30));
        g_line(0.56f, 0.34f, 0.96f, 0.36f, RGB(164, 22, 30));
        g_ell(-0.70f, -0.56f, 0.26f, 0.26f, C_RED);
        g_ell(0.70f, -0.56f, 0.26f, 0.26f, C_RED);
        g_tri(-0.70f, -0.62f, -0.84f, -0.90f, -0.56f, -0.90f, C_PLATE);
        g_tri(0.70f, -0.62f, 0.84f, -0.90f, 0.56f, -0.90f, C_PLATE);
        g_ell(0, 0.30f, 0.62f, 0.44f, C_RED);
        g_ell(0, 0.18f, 0.44f, 0.20f, RGB(255, 108, 86));
        g_ell(-0.22f, -0.16f, 0.12f, 0.14f, SP_WHITE);
        g_ell(0.22f, -0.16f, 0.12f, 0.14f, SP_WHITE);
        g_ell(-0.22f, -0.16f, 0.05f, 0.06f, C_NORI);
        g_ell(0.22f, -0.16f, 0.05f, 0.06f, C_NORI);
        break;
    }
}

/* ---- drawing: Kyoto cedar counter, bamboo tatami & lacquered bento lids -------- */
typedef struct {
    px_t wood_a, wood_b, seam;          /* warm cedar / walnut / ebony counter planks */
    px_t mat, mat_hi, slat, string;     /* woven bamboo / tatami mat & reed twine */
    px_t tray, tray_hi;                 /* dark lacquered tray frame around mat */
    px_t shade;                         /* soft shadow on the mat */
    px_t band;                          /* upper HUD lacquer strip */
} look_t;
static const look_t looks[3] = {
    { RGB(206, 152, 96), RGB(188, 134, 80), RGB(126, 82, 46),
      RGB(108, 138, 74), RGB(128, 158, 88), RGB(84, 112, 56), RGB(218, 206, 166),
      RGB(28, 18, 18), RGB(68, 44, 40), RGB(54, 78, 36), RGB(34, 20, 14) },
    { RGB(126, 70, 42), RGB(108, 56, 34), RGB(64, 30, 18),
      RGB(184, 154, 100), RGB(206, 178, 122), RGB(148, 120, 74), RGB(126, 34, 30),
      RGB(24, 12, 14), RGB(62, 28, 28), RGB(112, 88, 52), RGB(30, 10, 10) },
    { RGB(44, 42, 54), RGB(34, 34, 46), RGB(18, 18, 26),
      RGB(28, 48, 72), RGB(40, 64, 92), RGB(18, 34, 54), RGB(208, 168, 84),
      RGB(14, 14, 20), RGB(52, 50, 66), RGB(10, 20, 36), RGB(10, 10, 16) },
};

#define C_LACQ_BK  RGB(22, 14, 16)      /* glossy black lacquer bezel */
#define C_LACQ_BKH RGB(74, 52, 56)      /* black lacquer specular rim */
#define C_LID_TOP  RGB(218, 48, 38)     /* luminous vermilion lacquer top */
#define C_LID_BOT  RGB(142, 20, 24)     /* deep oxblood-crimson lacquer base */
#define C_LID_HOV  RGB(246, 78, 56)     /* hovered lacquer highlight */
#define C_GOLD_L   RGB(238, 192, 84)    /* delicate gold-leaf trim */
#define C_KNOB     RGB(252, 206, 86)    /* sculpted golden central knob */
#define C_KNOB_DK  RGB(146, 88, 22)

/* warm shaded cedar-wood counter boards with rich horizontal grain */
static void wood(const look_t *lk, int x0, int y0, int x1, int y1, int oy)
{
    if (x1 <= x0 || y1 <= y0)
        return;
    px_t grain_dk = sp_mix(lk->wood_b, lk->seam, 105);
    px_t grain_lt = sp_mix(lk->wood_a, SP_WHITE, 26);
    for (int i = (y0 - oy) / 34; oy + i * 34 < y1; i++) {
        int by = oy + i * 34, a = by < y0 ? y0 : by, b = by + 34 > y1 ? y1 : by + 34;
        px_t top = (i & 1) ? lk->wood_b : lk->wood_a;
        px_t bot = sp_mix(top, lk->seam, 54);
        sp_vgrad(x0, a, x1 - x0, b - a, top, bot);
        if (by >= y0) {
            sp_fill(x0, by, x1 - x0, 1, lk->seam);
            if (by + 1 < b)
                sp_fill(x0, by + 1, x1 - x0, 1, grain_lt);
        }
        for (int k = 0; k < 5; k++) {               /* horizontal wood grain */
            uint32_t hsh = sp_hash((uint32_t)(i * 5 + k) * 77u + 3u);
            int gx = (int)(hsh % 240u), gy = by + 4 + (int)(hsh >> 8 & 15) + k * 3, gl = 16 + (int)(hsh >> 12 & 47);
            int ga = gx < x0 ? x0 : gx, gb = gx + gl > x1 ? x1 : gx + gl;
            if (gy >= a && gy < b && gb > ga)
                sp_fill(ga, gy, gb - ga, 1, (k & 1) ? grain_dk : grain_lt);
        }
    }
}

/* cedar counter + dark lacquered tray frame + woven bamboo/tatami mat */
static void draw_bar(const look_t *lk, int cx0, int cy0, int cw, int ch, int x, int y, int w, int h)
{
    int fx = x - 4, fy = y - 4, fw = w + 8, fh = h + 8;
    wood(lk, cx0, cy0, cx0 + cw, fy, cy0);
    wood(lk, cx0, fy, fx, fy + fh, cy0);
    wood(lk, fx + fw, fy, cx0 + cw, fy + fh, cy0);
    wood(lk, cx0, fy + fh, cx0 + cw, cy0 + ch, cy0);

    /* soft drop shadow under the dark lacquered tray */
    sp_dim_rect(fx + 3, fy + fh, fw, 3, 130);
    sp_dim_rect(fx + fw, fy + 3, 3, fh, 130);

    /* beveled dark lacquered tray border with gold-leaf corner accents */
    sp_fill(fx, fy, fw, fh, lk->tray);
    sp_fill(fx, fy, fw - 1, 1, lk->tray_hi);
    sp_fill(fx, fy, 1, fh - 1, lk->tray_hi);
    sp_frame(fx + 2, fy + 2, fw - 4, fh - 4, sp_mix(lk->tray, C_GOLD_L, 110));
    sp_fill(fx + 1, fy + 1, 4, 1, C_GOLD_L); sp_fill(fx + 1, fy + 1, 1, 4, C_GOLD_L);
    sp_fill(fx + fw - 5, fy + 1, 4, 1, C_GOLD_L); sp_fill(fx + fw - 2, fy + 1, 1, 4, C_GOLD_L);
    sp_fill(fx + 1, fy + fh - 2, 4, 1, C_GOLD_L); sp_fill(fx + 1, fy + fh - 5, 1, 4, C_GOLD_L);
    sp_fill(fx + fw - 5, fy + fh - 2, 4, 1, C_GOLD_L); sp_fill(fx + fw - 2, fy + fh - 5, 1, 4, C_GOLD_L);

    /* woven bamboo / tatami mat with reed slats & vertical binding cords */
    sp_fill(x, y, w, h, lk->mat);
    for (int yy = y; yy < y + h; yy += 4) {
        if (yy + 1 < y + h) sp_fill(x, yy, w, 1, lk->mat_hi);
        if (yy + 3 < y + h) sp_fill(x, yy + 3, w, 1, lk->slat);
    }
    /* subtle vertical woven twine stitches along left & right edges of the bamboo mat */
    for (int sx = 0; sx < 2; sx++) {
        int tx = sx ? x + w - 5 : x + 4;
        for (int yy = y + 1; yy < y + h - 1; yy += 4)
            sp_fill(tx, yy, 2, 2, lk->string);
    }
}

/* a pair is carried off: chopsticks from one plate to the other */
static void chopsticks(int x1, int y1, int x2, int y2, int a)
{
    float dx = (float)(x2 - x1), dy = (float)(y2 - y1);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1)
        return;
    int nx = rnd_i(-dy / len * 3), ny = rnd_i(dx / len * 3);
    px_t c = a > 110 ? C_WOOD : sp_mix(C_WOOD, C_KNOB, 128);
    for (int s = -1; s <= 1; s += 2) {
        int ax = x1 + nx * s, ay = y1 + ny * s, bx = x2 + nx * s / 3, by = y2 + ny * s / 3;
        sp_line(ax, ay, bx, by, c);
        if (fabsf(dx) > fabsf(dy)) sp_line(ax, ay + 1, bx, by + 1, RGB(224, 152, 78));
        else                       sp_line(ax + 1, ay, bx + 1, by, RGB(224, 152, 78));
    }
}

/* One sushi slot, centred on (cx, cy). Closed: luxurious red-and-black Japanese
 * lacquered bento lid with vermilion sheen, gold-leaf inner border & golden knob.
 * Revealed: crisp glazed ivory ceramic plate with detailed sushi artwork. */
static void draw_card(const card_t *c, int cx, int cy, int size, bool hover, float time, const look_t *lk)
{
    int hs = size / 2;
    if (c->phase == PH_EMPTY) {
        int x = cx - hs + 2, y = cy - hs + 2, w = size - 4;
        for (int i = 0; i < w; i += 6) {
            int l = i + 3 > w ? w - i : 3;
            sp_fill(x + i, y, l, 1, lk->shade);
            sp_fill(x + i, y + w - 1, l, 1, lk->shade);
            sp_fill(x, y + i, 1, l, lk->shade);
            sp_fill(x + w - 1, y + i, 1, l, lk->shade);
        }
        if (c->delay < 0.45f) {
            float ch = 1 - (c->delay < 0 ? 0 : c->delay) / 0.45f;
            int rr = rnd_i((float)hs * 0.95f * (1 - ch * 0.65f));
            if (rr < 3) rr = 3;
            px_t rc = sp_mix(lk->mat, SP_WHITE, (int)(90 + ch * 160));
            sp_circle(cx, cy, rr, rc);
            if (ch > 0.5f)
                sp_circle(cx, cy, rr - 1, rc);
            sp_disc(cx, cy, 1 + rnd_i(ch * 2.0f), SP_WHITE);
        }
        return;
    }

    bool up = c->flip >= 0.5f;
    float fsx = fabsf(c->flip - 0.5f) * 2;
    if (fsx < 0.05f) fsx = 0.05f;
    float sc = 1;
    if (c->phase == PH_VANISH) {
        float p = c->prog > 1 ? 1 : c->prog;
        sc = 1 - p * p; if (sc < 0.05f) sc = 0.05f;
    } else if (c->phase == PH_SPAWN) {
        float p = c->prog > 1 ? 1 : c->prog;
        sc = p < 0.65f ? 0.1f + p / 0.65f * 1.02f : 1.12f - (p - 0.65f) / 0.35f * 0.12f;
    }
    if (c->miss > 0)
        cx += rnd_i(sp_sin(c->miss * 28) * 5 * K * c->miss);

    float fw = (float)hs * fsx * sc, fh = (float)hs * sc;
    int hw = rnd_i(fw), hh = rnd_i(fh);
    if (hw < 1) hw = 1;
    if (hh < 1) hh = 1;
    int x = cx - hw, y = cy - hh, w = 2 * hw, h = 2 * hh;
    px_t scol = c->sym >= 0 ? SYM_COL[c->sym & 15] : sp_th.accent;

    /* soft drop shadow underneath the bento lid / ceramic plate */
    if (w >= 4 && h >= 4)
        sp_dim_rect(x + 2, y + 3, w, h, 145);

    if (up) {
        /* crisp glazed ivory ceramic sushi dish with dish-colored rim */
        px_t body = C_PLATE;
        if (c->miss > 0.05f)
            body = RGB(255, 214, 204);
        else if (c->glow > 0.02f)
            body = sp_mix(C_PLATE, sp_mix(scol, SP_WHITE, 120), (int)(c->glow * 200));
        int rad = (w > 12 && h > 12) ? 4 : (w > 6 && h > 6) ? 2 : 0;
        sp_rrect(x, y, w, h, rad, body);
        if (w > 10 && h > 10) {
            sp_rrect_frame(x, y, w, h, rad, RGB(196, 182, 158));
            sp_rrect_frame(x + 2, y + 2, w - 4, h - 4, rad > 1 ? rad - 1 : 0, scol);
            sp_fill(x + 3, y + 1, w - 6, 1, SP_WHITE);
            sp_fill(x + 3, y + h - 2, w - 6, 1, C_PLATE_S);
        }
        if (c->sym >= 0 && hw >= 3)
            draw_symbol(c->sym, (float)cx, (float)cy, (float)size * 0.34f * fsx * sc, (float)size * 0.34f * sc);
    } else {
        /* luxurious red-and-black Japanese lacquered bento lid */
        int rad = (w > 12 && h > 12) ? 3 : (w > 6 && h > 6) ? 1 : 0;
        /* outer beveled black-lacquer frame */
        sp_rrect(x, y, w, h, rad, C_LACQ_BK);
        if (w > 6 && h > 6) {
            sp_fill(x + rad, y, w - 2 * rad, 1, C_LACQ_BKH);
            sp_fill(x, y + rad, 1, h - 2 * rad, C_LACQ_BKH);
        }
        /* deep vermilion-crimson top with silky top-to-bottom sheen */
        if (w > 6 && h > 6) {
            px_t top_c = hover ? C_LID_HOV : C_LID_TOP;
            px_t bot_c = hover ? C_LID_TOP : C_LID_BOT;
            sp_vgrad(x + 2, y + 2, w - 4, h - 4, top_c, bot_c);
            sp_fill(x + 3, y + 2, w - 6, 1, sp_mix(top_c, SP_WHITE, 75));
        } else {
            sp_fill(x, y, w, h, hover ? C_LID_HOV : C_LID_TOP);
        }
        /* delicate gold-leaf inner hairline border */
        if (w > 14 && h > 14) {
            px_t gold = hover ? SP_GOLD : C_GOLD_L;
            sp_frame(x + 4, y + 4, w - 8, h - 8, sp_mix(C_LID_BOT, gold, hover ? 245 : 190));
            sp_px(x + 4, y + 4, SP_GOLD);
            sp_px(x + w - 5, y + 4, SP_GOLD);
            sp_px(x + 4, y + h - 5, SP_GOLD);
            sp_px(x + w - 5, y + h - 5, SP_GOLD);
        }
        /* sculpted glossy golden central knob with dark recess & specular highlight */
        int kr = rnd_i((float)size * 0.14f * sc), kx = rnd_i((float)size * 0.14f * sc * fsx);
        if (kr >= 1 && kx >= 1) {
            ell(cx + 1, cy + 1, kx + 1, kr + 1, C_LACQ_BK);
            ell(cx, cy, kx, kr, C_KNOB_DK);
            if (kx >= 2 && kr >= 2)
                ell(cx, cy, kx - 1, kr - 1, C_KNOB);
            else
                ell(cx, cy, kx, kr, C_KNOB);
            if (kx >= 2)
                sp_fill(cx - kx / 2, cy - kr / 2, 2, 2, RGB(255, 250, 224));
        }
    }

    if (c->flash > 0.02f)
        sp_fill_add(x, y, w, h, sp_scale(RGB(255, 244, 214), (int)(c->flash * 0.45f * 256)));
}

/* text that can be read on wood and bamboo: a dark edge under a light word */
static void text_lit(int font, int x, int y, const char *s, px_t c)
{
    sp_text_ink(font, x + 1, y + 1, s, RGB(40, 20, 12));
    sp_text_ink(font, x, y, s, c);
}

/* ---- drawing: the frame -------------------------------------------------------- */
static void draw(void)
{
    const look_t *lk = &looks[look_now];
    int fw0 = cols * (csize + cgap) - cgap, fh0 = rows * (csize + cgap) - cgap;
    draw_bar(lk, 0, 62, SP_W, SP_H - 62, gx0 - 6, gy0 - 3, fw0 + 12, fh0 + 6);

    /* delicate sakura petals drifting across the counter */
    for (int i = 0; i < NMOTE; i++) {
        const mote_t *m = &motes[i];
        int x = (int)(m->x * SP_W), y = 62 + (int)(m->y * (SP_H - 62));
        bool turn = sp_sin(gtime * 2 + m->ph) > 0;
        sp_fill(x, y, turn ? 3 : 2, turn ? 2 : 3, RGB(255, 196, 214));
        sp_px(x + 1, y + 1, RGB(255, 240, 244));
    }

    /* upper lacquered HUD bar: appetite meter & combo */
    sp_vgrad(0, 0, SP_W, 61, sp_mix(lk->band, SP_WHITE, 14), lk->band);
    sp_fill(0, 60, SP_W, 1, C_GOLD_L);
    sp_fill(0, 61, SP_W, 2, sp_th.accent);
    sp_fill(0, 63, SP_W, 1, C_LACQ_BK);
    sp_hud_row("SCORE", sp_fmt("%d", pts), "PAIRS", sp_fmt("%d", pairs), NULL, NULL);

    float ratio = df ? energy / df->max_energy : 0;
    px_t bc = sp_th.accent;
    if (ratio < 0.28f)
        bc = sp_mix(SP_RED, SP_GOLD, (int)(128 + 127 * sp_sin(gtime * 12)));
    sp_text(SP_F_S, 20, 47, "APPETITE", sp_th.bright);
    sp_bar(78, 49, 114, 6, ratio, bc);
    int fw = (int)(114 * ratio);
    if (fw > 2 && ratio >= 0.28f)
        sp_fill_add(78 + fw * 2 / 3, 49, fw - fw * 2 / 3, 6, sp_scale(SP_WHITE, 110));
    sp_text_r(SP_F_M, 220, 44, sp_fmt("x%d", combo), SP_GOLD);

    for (int i = 0; i < ncards; i++) {
        int cx, cy;
        card_centre(i, &cx, &cy);
        const card_t *c = &cards[i];
        bool hover = !over && i == cur && c->phase == PH_READY && !c->target;
        draw_card(c, cx + shx, cy + shy, csize, hover, gtime, lk);
    }

    /* crisp glowing gold corner brackets around the selected tile */
    if (!over && ncards) {
        int cx, cy, hs = csize / 2 + 2;
        card_centre(cur, &cx, &cy);
        cx += shx; cy += shy;
        px_t cc = sp_mix(C_KNOB, SP_WHITE, (int)(110 + 110 * sp_sin(gtime * 9.0f)));
        int l = csize / 4 + 2;
        int x0 = cx - hs, y0 = cy - hs, x1 = cx - hs + 2 * hs - 1 + (csize & 1), y1 = cy - hs + 2 * hs - 1 + (csize & 1);
        /* subtle dark backing so gold brackets shine sharply on any mat */
        sp_frame(x0 - 2, y0 - 2, x1 - x0 + 5, y1 - y0 + 5, sp_scale(C_LACQ_BK, 200));
        for (int k = 0; k < 2; k++) {
            sp_fill(x0 - k, y0 - k, l, 1, cc);             sp_fill(x0 - k, y0 - k, 1, l, cc);
            sp_fill(x1 - l + 1 + k, y0 - k, l, 1, cc);     sp_fill(x1 + k, y0 - k, 1, l, cc);
            sp_fill(x0 - k, y1 + k, l, 1, cc);             sp_fill(x0 - k, y1 - l + 1 + k, 1, l, cc);
            sp_fill(x1 - l + 1 + k, y1 + k, l, 1, cc);     sp_fill(x1 + k, y1 - l + 1 + k, 1, l, cc);
        }
    }

    /* chopsticks between a matched pair */
    if (bolts[0].life > 0) {
        const bolt_t *b = &bolts[0];
        chopsticks(b->x1 + shx, b->y1 + shy, b->x2 + shx, b->y2 + shy, (int)(b->life / b->max * 256));
    }
    if (bolts[1].life > 0) {
        const bolt_t *b = &bolts[1];
        float f = 1 - b->life / b->max;
        int x = b->x1 + (int)((float)(b->x2 - b->x1) * f) + shx, y = b->y1 + (int)((float)(b->y2 - b->y1) * f) + shy;
        sp_fill(x - 3, y, 7, 1, SP_WHITE);
        sp_fill(x, y - 3, 1, 7, SP_WHITE);
        sp_fill(x - 1, y - 1, 3, 3, SP_WHITE);
    }

    if (sparks)
        for (int i = 0; i < NSPARK; i++) {
            const spark_t *s = &sparks[i];
            if (s->life <= 0)
                continue;
            int sz = s->size >= 1.8f && s->life > 0.12f ? 2 : 1;
            sp_fill((int)s->x + shx, (int)s->y + shy, sz, sz, s->life > 0.3f ? SP_WHITE : s->col);
        }

    for (int i = 0; i < NPOP; i++) {
        const pop_t *p = &pops[i];
        if (p->life <= 0)
            continue;
        int w = sp_text_w(SP_F_M, p->txt);
        int x = sp_clampi((int)p->x - w / 2, 16, SP_W - 16 - w), y = (int)p->y - 7;
        if (y < 66) y = 66;
        text_lit(SP_F_M, x + shx, y + shy, p->txt, p->life > 0.25f ? SP_GOLD : RGB(255, 236, 170));
    }

    if (intro > 0 && !over)
        sp_banner(SP_W / 2, gy0 + (rows * (csize + cgap) - cgap) / 2 - 10, "FIND THE PAIRS", sp_th.bright);

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 256)));
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "ALL FULL"; }

/* ---- the card in the launcher -------------------------------------------------- */
static const sp_pal_t pal[3];

/* Rich Kyoto lacquer tray with 3 always-visible mouthwatering sushi plates plus
 * an animated lifting pair of bento lids & chopsticks! */
static void icon(int cx, int cy, float t)
{
    enum { C = 6, R = 3, S = 25, G = 4 };
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const look_t *lk = &looks[m];
    float cyc = t / 3.6f;
    int n = (int)cyc;
    float p = (cyc - (float)n) * 3.6f;
    /* keep 3 signature plates revealed (salmon, ebi, ikura) while another pair flips */
    static const int8_t SHOW[3][2] = { { 1, 0 }, { 9, 4 }, { 16, 2 } };
    static const int8_t PAIRS[3][3] = { { 4, 13, 5 }, { 6, 11, 3 }, { 2, 15, 1 } };
    int pi = n % 3;
    int ia = PAIRS[pi][0], ib = PAIRS[pi][1], sym = PAIRS[pi][2];

    int x0 = cx - (C * S + (C - 1) * G) / 2 + S / 2;
    int y0 = cy - (R * S + (R - 1) * G) / 2 + S / 2;
    int ax = 0, ay = 0, bx = 0, by = 0;

    draw_bar(lk, cx - 100, cy - 50, 200, 100,
             x0 - S / 2 - 4, y0 - S / 2 - 3, C * (S + G) - G + 8, R * (S + G) - G + 6);
    for (int i = 0; i < C * R; i++) {
        card_t c = { .sym = (int8_t)sym, .pend = -1, .phase = PH_READY };
        int x = x0 + (i % C) * (S + G), y = y0 + (i / C) * (S + G);
        for (int s = 0; s < 3; s++) {
            if (i == SHOW[s][0]) {
                c.sym = SHOW[s][1];
                c.flip = 1.0f;
            }
        }
        if (i == ia || i == ib) {
            float t0 = i == ia ? 0.25f : 0.75f;
            float back = i == ia ? 2.45f : 3.05f;
            if (i == ia) { ax = x; ay = y; } else { bx = x; by = y; }
            if (p < 1.55f) {
                c.flip = sp_clampf((p - t0) * 8.5f, 0, 1);
                c.glow = p > 1.0f ? 1 - (p - 1.0f) * 2 : 0;
            } else if (p < 1.78f) {
                c.phase = PH_VANISH; c.flip = 1; c.prog = (p - 1.55f) * 4.4f;
            } else if (p < back) {
                c.phase = PH_EMPTY; c.delay = back - p;
            } else if (p < back + 0.32f) {
                c.phase = PH_SPAWN; c.prog = (p - back) * 3.1f; c.flash = 1 - (p - back) * 1.9f;
            } else {
                c.flash = sp_clampf(1 - (p - back) * 1.9f, 0, 1);
            }
        }
        draw_card(&c, x, y, S, i == ia && p < 0.35f, t, lk);
    }
    if (p > 1.0f && p < 1.45f)
        chopsticks(ax, ay, bx, by, (int)((1.45f - p) * 2.2f * 256));
}

/* Parade mascot: adorable gleaming salmon nigiri on a wooden geta sushi plate
 * gliding right, with warm cedar grain, marbled salmon & steam wisps. No sp_th. */
static void mascot(int x, int y, float t)
{
    int gy = y - 2 + (int)(sp_sin(t * 5.2f) * 1.6f);
    /* delicate rising aroma/steam wisps */
    for (int k = 0; k < 2; k++) {
        float f = fmodf(t * 0.9f + (float)k * 0.5f, 1.0f);
        int sx = x - 4 + k * 8 + (int)(sp_sin(t * 3.5f + (float)k * 2.0f) * 2.0f);
        int sy = gy - 20 - (int)(f * 10.0f);
        sp_px_add(sx, sy, sp_scale(RGB(255, 248, 232), (int)((1.0f - f) * 170.0f)));
        sp_px_add(sx, sy - 1, sp_scale(RGB(255, 248, 232), (int)((1.0f - f) * 110.0f)));
    }
    /* wooden geta sushi board: dark lacquered legs + warm cedar plank */
    sp_fill(x - 13, gy - 3, 4, 4, RGB(44, 24, 18));
    sp_fill(x + 9, gy - 3, 4, 4, RGB(44, 24, 18));
    sp_bevel(x - 16, gy - 7, 32, 5, RGB(196, 142, 82), 75);
    sp_fill(x - 15, gy - 5, 30, 1, RGB(154, 102, 52));
    /* plump sushi rice cushion */
    sp_ellipse(x, gy - 9, 11, 4, C_RICE_S);
    sp_ellipse(x, gy - 10, 10, 4, C_RICE);
    /* glistening marbled salmon nigiri slice draped over rice */
    sp_ellipse(x, gy - 14, 13, 5, C_SALMON_D);
    sp_ellipse(x, gy - 15, 12, 4, C_SALMON);
    /* crisp white salmon marbling stripes */
    sp_line(x - 7, gy - 18, x - 4, gy - 11, RGB(255, 224, 198));
    sp_line(x - 1, gy - 19, x + 2, gy - 11, RGB(255, 224, 198));
    sp_line(x + 5, gy - 18, x + 8, gy - 12, RGB(255, 224, 198));
    /* dark nori waist band + glossy highlight */
    sp_fill(x - 2, gy - 19, 4, 12, C_NORI);
    sp_fill(x - 1, gy - 18, 1, 10, C_NORI_H);
    sp_fill(x - 6, gy - 17, 3, 1, SP_WHITE);
    /* cute little kawaii blush/glint on the right-facing front */
    sp_px(x + 6, gy - 10, C_NORI);
    sp_px(x + 9, gy - 10, C_NORI);
    sp_px(x + 8, gy - 9, RGB(255, 136, 150));
}

#ifdef SP_HOST
/* for the test player: what = 0 cursor, 1 number of cards, 2 columns,
 * 3 phase of card i, 4 symbol of card i, 5 card i is (turning) face up,
 * 6 a match is being resolved */
int fluxpair_peek(int what, int i);
int fluxpair_peek(int what, int i)
{
    switch (what) {
    case 0: return cur;
    case 1: return ncards;
    case 2: return cols;
    case 3: return cards[i].phase;
    case 4: return cards[i].sym;
    case 5: return cards[i].target;
    case 6: return res_timer > 0 && res_type == RES_MATCH;
    case 7: return (int)(energy * 100);
    case 8:                             /* for pictures: every plate uncovered, dishes i, i + 1, ... */
        for (int k = 0; k < ncards; k++) {
            cards[k].sym = (int8_t)((i + k) % NSYM);
            cards[k].phase = PH_READY; cards[k].target = 1; cards[k].flip = 1;
        }
        return 0;
    }
    return 0;
}
#endif

/* ---- the world ------------------------------------------------------------------ */
static const sp_pal_t pal[3] = {
    /* accent             bright              bg              bg2 */
    { { 255, 138, 104 }, { 255, 240, 214 }, { 38, 24, 16 }, { 72, 46, 30 } },    /* lunch: salmon on wood */
    { { 236, 70, 54 },   { 255, 228, 200 }, { 32, 12, 10 }, { 68, 26, 22 } },    /* dinner: red lacquer */
    { { 232, 186, 90 },  { 255, 244, 214 }, { 12, 12, 18 }, { 34, 34, 46 } },    /* late: gold on black */
};

/* five notes, plucked: sixteen bars */
static const sp_song_t song = {
    .bpm = 104, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 8, 8 },
    .ch = {
        "l8 o5 e g a4 g e d4 | e d c4 d2 | g a >c4< a g e4 | g e d4 e2 |"
        " >c< a g4 a >c d4< | >e d c4< a2 | g a g e d4 c d | e g d4 c2 |"
        " a4 >c4< a g e4 | g4 a g e2 | d e g4 a g e4 | d4 e d c2 |"
        " a4 >c4< a g e4 | >d4 e d c2< | a g e g a4 >c4< | >d c< a g >c2<",
        "l4 o3 c g >c< g | c g >c< g | a >e a e< | g >d g d< |"
        " a >e a e< | c g >c< g | g >d g d< | c g >c2< |"
        " a >e a e< | c g >c< g | g >d g d< | c g >c< g |"
        " a >e a e< | g >d g d< | a >e a e< | c g >c2<",
    },
};

const sp_game_t game_fluxpair = {
    .name = "SUSHI MATCH", .sub = "PAIR THE PLATES",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "STICK: MOVE THE FRAME", "B: LIFT THE LID", "PAIRS KEEP THE APPETITE UP" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
