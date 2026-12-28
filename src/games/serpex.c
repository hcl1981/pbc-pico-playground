/* serpex.c -- JADE SERPENT: LANTERN GARDEN VIPER (SPARKADE's SERPEX).
 *
 * A scaled emerald-and-gold serpent gliding across a 14 x 14 Zen temple stone
 * courtyard framed in dark-cedar lacquer and gold trim. Every glowing lantern
 * fruit lengthens the serpent; swift bites chain up to x8; every fifth summons
 * an Imperial Golden Orb that awards a bonus and sheds three scales.
 *
 * Three atmospheric moods: moonlit bamboo jade, autumn maple crimson, midnight ink.
 */
#include <math.h>
#include <stdlib.h>
#include "../sp.h"

#define GRID  14
#define CELLS (GRID * GRID)
#define CS    16                    /* pixels per cell */
#define AX    8                     /* the arena: 224 x 224 */
#define AY    44
#define ASZ   (GRID * CS)
#define CAP   512                   /* ring of segments, a power of two */

#define C_LANTERN RGB(255, 84, 72)   /* crimson lantern sparks */
#define C_GOLD    RGB(255, 212, 74)
#define C_JADE    RGB(112, 246, 178)
#define C_CRASH   RGB(244, 62, 62)

#define NSPARK 128
#define NRING  8
#define NBOLT  6
#define NPOP   6
#define NPULSE 6
#define NCIRC  6
#define NMOTE  30

/* 0 up, 1 right, 2 down, 3 left */
static const int8_t DX[4] = { 0, 1, 0, -1 }, DY[4] = { -1, 0, 1, 0 };
#define OPP(d) (((d) + 2) & 3)

typedef struct {
    float base_hz, max_hz, accel, window, jag;
    int bolt_rate, bpm;
} diff_t;
static const diff_t DIFFS[3] = {
    {  7.4f, 13.5f, 0.14f, 5.5f, 1.00f, 12, 122 },
    { 10.2f, 17.5f, 0.19f, 4.5f, 1.38f, 16, 142 },
    { 13.4f, 21.5f, 0.23f, 3.8f, 1.78f, 21, 164 },
};

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t big; } spark_t;
typedef struct { float x, y, max_r, life; px_t col; } ring_t;
typedef struct { int16_t x0, y0, x1, y1; float life, max; } bolt_t;
typedef struct { float x, y, life, max; px_t col; char text[16]; } pop_t;
typedef struct { float pos; px_t col; bool on; } pulse_t;
typedef struct { float pos, speed, len; int8_t dir; uint8_t horiz, line; } circ_t;
typedef struct { float x, y, vx, vy, phase; uint8_t big; } mote_t;

enum { ST_READY, ST_PLAY, ST_DYING, ST_OVER };

typedef struct {
    uint8_t sx[CAP], sy[CAP];       /* the snake, head first, from hd on */
    uint8_t mark[CELLS];            /* scratch: finding a free cell */
    float glow[CELLS];              /* afterglow of the cells passed */
    spark_t sparks[NSPARK];
    ring_t rings[NRING];
    bolt_t bolts[NBOLT];
    pop_t pops[NPOP];
    pulse_t pulses[NPULSE];
    circ_t circ[NCIRC];
    mote_t motes[NMOTE];
} big_t;

static big_t *B;
static const diff_t *df;
static int mode_i;
static int state;
static float state_t;
static int hd, n;                   /* ring: head index, length */
static int dir, grow;
static int8_t q[2];
static int qn;
static int tpx, tpy;                /* the cell the tail is leaving */
static bool fresh;                  /* no step yet: nothing to interpolate */
static float acc, step_time;
static int food_x, food_y;
static bool bonus_on;
static int bonus_x, bonus_y;
static float bonus_t;
#define BONUS_TIME 7.2f
static int combo;
static float combo_t;
static int32_t pts;
static int cores;
static bool conquered;
static float shake, flash, beat, beat_acc, gtime;
static px_t flash_col;
static int beat_step;
static int ox, oy;                  /* this frame's shake */

#define SX(i) (B->sx[(hd + (i)) & (CAP - 1)])
#define SY(i) (B->sy[(hd + (i)) & (CAP - 1)])
static inline int cpx(int cx) { return AX + cx * CS + CS / 2; }
static inline int cpy(int cy) { return AY + cy * CS + CS / 2; }

/* ---- effects ------------------------------------------------------------------ */
static void sparks_add(float x, float y, px_t col, int count, float speed)
{
    for (int i = 0, k = 0; i < count && k < NSPARK; k++) {
        spark_t *s = &B->sparks[k];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = speed * (0.28f + sp_rndf() * 0.85f);
        s->x = x; s->y = y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.25f + sp_rndf() * 0.38f;
        s->col = col;
        s->big = sp_rnd(3) == 0;
        i++;
    }
}

static void ring_add(float x, float y, px_t col, float max_r)
{
    ring_t *best = &B->rings[0];
    for (int i = 0; i < NRING; i++)
        if (B->rings[i].life < best->life)
            best = &B->rings[i];
    best->x = x; best->y = y; best->col = col; best->max_r = max_r; best->life = 0.38f;
}

static void pop_add(float x, float y, const char *text, px_t col, float life)
{
    pop_t *best = &B->pops[0];
    for (int i = 0; i < NPOP; i++)
        if (B->pops[i].life < best->life)
            best = &B->pops[i];
    best->x = x; best->y = y; best->col = col; best->life = best->max = life;
    int k = 0;
    for (; text[k] && k < (int)sizeof best->text - 1; k++)
        best->text[k] = text[k];
    best->text[k] = 0;
}

static void pulse_add(px_t col)
{
    for (int i = 0; i < NPULSE; i++)
        if (!B->pulses[i].on) {
            B->pulses[i].on = true; B->pulses[i].pos = 0; B->pulses[i].col = col;
            return;
        }
}

static void circ_new(circ_t *c, bool anywhere)
{
    c->dir = sp_rnd(2) ? 1 : -1;
    c->horiz = (uint8_t)sp_rnd(2);
    c->line = (uint8_t)(1 + sp_rnd(GRID - 1));
    c->pos = anywhere ? sp_rndf() : (c->dir > 0 ? -0.15f : 1.15f);
    c->speed = 0.24f + sp_rndf() * 0.36f;
    c->len = 0.14f + sp_rndf() * 0.18f;
}

static void add_score(int p, float x, float y, px_t col)
{
    pts += p;
    pop_add(x, y, sp_fmt("+%d", p), col, 0.95f);
}

/* ---- the rules ---------------------------------------------------------------- */
static bool free_cell(int *x, int *y)
{
    for (int i = 0; i < CELLS; i++)
        B->mark[i] = 0;
    for (int i = 0; i < n; i++)
        B->mark[SY(i) * GRID + SX(i)] = 1;
    B->mark[food_y * GRID + food_x] = 1;
    if (bonus_on)
        B->mark[bonus_y * GRID + bonus_x] = 1;
    int cnt = 0;
    for (int i = 0; i < CELLS; i++)
        cnt += !B->mark[i];
    if (!cnt)
        return false;
    int k = sp_rnd(cnt);
    for (int i = 0; i < CELLS; i++)
        if (!B->mark[i] && k-- == 0) {
            *x = i % GRID; *y = i / GRID;
            return true;
        }
    return false;
}

static void die(bool won)
{
    state = ST_DYING;
    state_t = 0.95f;
    conquered = won;
    float hx = (float)cpx(SX(0)), hy = (float)cpy(SY(0));
    sparks_add(hx, hy, sp_th.bright, 34, 160);
    sparks_add(hx, hy, C_CRASH, 20, 127);
    ring_add(hx, hy, C_CRASH, CS * 5.2f);
    for (int i = 0; i < 4 && i < NBOLT; i++) {
        float a = sp_rndf() * SP_TAU;
        bolt_t *b = &B->bolts[i];
        b->x0 = (int16_t)hx; b->y0 = (int16_t)hy;
        b->x1 = (int16_t)(hx + sp_cos(a) * CS * 5); b->y1 = (int16_t)(hy + sp_sin(a) * CS * 5);
        b->life = b->max = 0.4f;
    }
    shake = 9;
    flash = 0.5f;
    flash_col = C_CRASH;
    sp_snd_flush();
    sp_noise(40); sp_tone(196, 50); sp_noise(25); sp_tone(147, 60);
    sp_noise(20); sp_sweep(160, 60, 180);
}

static void spawn_food(void)
{
    int x, y;
    if (!free_cell(&x, &y)) {
        pts += 10000;
        die(true);
        return;
    }
    food_x = x; food_y = y;
    ring_add((float)cpx(x), (float)cpy(y), C_LANTERN, CS * 2.4f);
}

static void spawn_bonus(void)
{
    int x, y;
    if (!free_cell(&x, &y))
        return;
    bonus_on = true;
    bonus_x = x; bonus_y = y;
    bonus_t = BONUS_TIME;
    ring_add((float)cpx(x), (float)cpy(y), C_GOLD, CS * 3.2f);
}

static void step(void)
{
    fresh = false;
    if (qn) {
        int d = q[0];
        q[0] = q[1];
        qn--;
        if (d != OPP(dir) && d != dir) {
            dir = d;
            sp_tone(294, 10); sp_tone(392, 10);
            sparks_add((float)cpx(SX(0)), (float)cpy(SY(0)), sp_th.bright, 5, 57);
        }
    }
    int nx = SX(0) + DX[dir], ny = SY(0) + DY[dir];
    tpx = SX(n - 1); tpy = SY(n - 1);
    if (nx < 0 || nx >= GRID || ny < 0 || ny >= GRID) {
        die(false);
        return;
    }
    int check = grow > 0 ? n : n - 1;
    for (int i = 0; i < check; i++)
        if (SX(i) == nx && SY(i) == ny) {
            die(false);
            return;
        }

    hd = (hd - 1) & (CAP - 1);
    B->sx[hd] = (uint8_t)nx; B->sy[hd] = (uint8_t)ny;
    n++;
    B->glow[ny * GRID + nx] = 1.0f;
    if (grow > 0)
        grow--;
    else
        n--;

    float px = (float)cpx(nx), py = (float)cpy(ny);
    if (nx == food_x && ny == food_y) {
        cores++;
        grow++;
        combo = combo_t > 0 ? (combo < 8 ? combo + 1 : 8) : 1;
        combo_t = df->window;
        add_score(100 * combo, px, py - 8, combo >= 3 ? C_GOLD : sp_th.bright);
        sparks_add(px, py, C_LANTERN, 18, 117);
        ring_add(px, py, C_LANTERN, CS * 2.8f);
        pulse_add(C_GOLD);
        if (shake < 3) shake = 3;
        unsigned base = 360u + (unsigned)(combo - 1) * 75u;
        sp_snd_flush();
        sp_noise(10);
        sp_tone(base * 2, 40);
        sp_tone(base * 3, 65);

        float hz = df->base_hz + (float)cores * df->accel;
        if (hz > df->max_hz) hz = df->max_hz;
        step_time = 1.0f / hz;

        spawn_food();
        if (!bonus_on && cores % 5 == 0)
            spawn_bonus();
    }

    if (bonus_on && nx == bonus_x && ny == bonus_y) {
        bonus_on = false;
        add_score(400 * combo, px, py - 9, C_GOLD);
        sparks_add(px, py, C_GOLD, 28, 147);
        ring_add(px, py, C_GOLD, CS * 4.2f);
        pulse_add(C_GOLD);
        if (combo_t < df->window) combo_t = df->window;
        flash = 0.24f;
        flash_col = C_GOLD;
        shake = 5;
        sp_snd_flush();
        sp_tone(1175, 50); sp_tone(1480, 50); sp_tone(1760, 50); sp_tone(2349, 90);

        if (n > 11) {
            for (int k = 0; k < 3; k++) {
                n--;
                tpx = SX(n); tpy = SY(n);
                sparks_add((float)cpx(tpx), (float)cpy(tpy), C_GOLD, 8, 80);
            }
            pop_add(px, py + 9, "3 SCALES SHED!", C_JADE, 1.0f);
        }
    }
}

static void queue_turn(int d)
{
    int last = qn ? q[qn - 1] : dir;
    if (d == last || d == OPP(last))
        return;
    if (qn < 2) q[qn++] = (int8_t)d;
    else q[1] = (int8_t)d;
}

static void start(int mode)
{
    df = &DIFFS[sp_clampi(mode, 0, 2)];
    mode_i = sp_clampi(mode, 0, 2);
    B = sp_alloc(sizeof *B);
    state = ST_READY;
    state_t = 0.8f;
    pts = 0; cores = 0; combo = 1; combo_t = 0;
    conquered = false;
    dir = 1; qn = 0; grow = 0; acc = 0; fresh = true;
    step_time = 1.0f / df->base_hz;
    bonus_on = false;
    shake = 0; flash = 0; beat = 0; beat_acc = 0; beat_step = 0; gtime = 0;
    ox = oy = 0;
    hd = 0; n = 4;
    food_x = GRID / 2 + 5; food_y = GRID / 2;
    if (!B)
        return;
    for (int i = 0; i < 4; i++) {
        B->sx[i] = (uint8_t)(GRID / 2 - 1 - i);
        B->sy[i] = GRID / 2;
    }
    tpx = SX(3); tpy = SY(3);
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &B->motes[i];
        m->x = sp_rndf(); m->y = sp_rndf();
        m->vx = (sp_rndf() - 0.5f) * 0.025f;
        m->vy = -0.008f - sp_rndf() * 0.022f;
        m->big = sp_rnd(3) == 0;
        m->phase = sp_rndf() * SP_TAU;
    }
    for (int i = 0; i < NCIRC; i++)
        circ_new(&B->circ[i], true);
    sp_voice(SP_WV_PULSE);
    sp_tone(784, 70); sp_quiet(30); sp_tone(784, 120);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!B)
        return false;
    gtime += dt;
    if (shake > 0) { shake -= dt * 19; if (shake < 0) shake = 0; }
    if (flash > 0) { flash -= dt * 1.8f; if (flash < 0) flash = 0; }
    if (beat > 0) { beat -= dt * 3.4f; if (beat < 0) beat = 0; }
    ox = oy = 0;
    if (shake > 0.2f) {
        ox = (int)lroundf((sp_rndf() - 0.5f) * shake);
        oy = (int)lroundf((sp_rndf() - 0.5f) * shake);
    }

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &B->motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f;
        else if (m->x > 1.02f) m->x = -0.02f;
    }
    float cmul = 1.0f + (float)(combo - 1) * 0.14f;
    for (int i = 0; i < NCIRC; i++) {
        circ_t *c = &B->circ[i];
        c->pos += (float)c->dir * c->speed * cmul * dt;
        if (c->pos < -0.35f || c->pos > 1.35f)
            circ_new(c, false);
    }
    for (int i = 0; i < CELLS; i++)
        if (B->glow[i] > 0) {
            B->glow[i] -= dt * 1.15f;
            if (B->glow[i] < 0) B->glow[i] = 0;
        }
    float fr = expf(-3.71f * dt);
    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &B->sparks[i];
        if (s->life <= 0)
            continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= fr; s->vy *= fr;
        s->life -= dt;
    }
    for (int i = 0; i < NRING; i++)
        if (B->rings[i].life > 0) B->rings[i].life -= dt;
    for (int i = 0; i < NBOLT; i++)
        if (B->bolts[i].life > 0) B->bolts[i].life -= dt;
    for (int i = 0; i < NPOP; i++)
        if (B->pops[i].life > 0) { B->pops[i].y -= dt * 21; B->pops[i].life -= dt; }
    for (int i = 0; i < NPULSE; i++)
        if (B->pulses[i].on) {
            B->pulses[i].pos += dt * 18;
            if (B->pulses[i].pos >= (float)(n - 1)) B->pulses[i].on = false;
        }

    if (state == ST_READY || state == ST_PLAY) {
        for (int pass = 0; pass < 2; pass++)
            for (int d = 0; d < 4; d++) {
                static const uint8_t bit[4] = { SP_UP, SP_RIGHT, SP_DOWN, SP_LEFT };
                if (in->pressed & bit[d])
                    queue_turn(d);
            }
    }

    if (state == ST_READY) {
        state_t -= dt;
        if (state_t <= 0)
            state = ST_PLAY;
    } else if (state == ST_PLAY) {
        float bpm = (float)df->bpm + fminf(24.0f, (float)cores * 0.7f);
        float bi = 60.0f / (bpm * 2);
        beat_acc += dt;
        if (beat_acc >= bi) {
            beat_acc -= bi;
            if (beat_step % 2 == 0) {
                float e = beat_step % 4 == 0 ? 1.0f : 0.55f;
                if (beat < e) beat = e;
            }
            beat_step++;
        }
        if (combo_t > 0) {
            combo_t -= dt;
            if (combo_t <= 0) { combo_t = 0; combo = 1; }
        }
        if (bonus_on) {
            bonus_t -= dt;
            if (bonus_t <= 0) bonus_on = false;
        }
        acc += dt;
        while (acc >= step_time && state == ST_PLAY) {
            acc -= step_time;
            step();
        }
    } else if (state == ST_DYING) {
        state_t -= dt;
        if (state_t <= 0) {
            state = ST_OVER;
            return false;
        }
    } else
        return false;
    return true;
}

/* ---- drawing: Moonlit Kyoto Temple Courtyard & Sinuous Jade Serpent ---------- */
typedef struct {
    px_t bg_top, bg_bot;            /* outer moonlit bamboo surround */
    px_t bamboo, bamboo_hi;         /* subtle outer bamboo silhouettes */
    px_t frame, frame_hi, frame_lo; /* carved lacquer timber veranda border */
    px_t brass, brass_hi;           /* burnished gold-leaf corner brackets */
    px_t tile_a, tile_b, tile_mid;  /* temple flagstones (edge + moonlit centre) */
    px_t seam, carve;               /* mortar seam + carved stone medallion */
    px_t moss, petal;               /* moss tufts & fallen blossoms */
    px_t trail;                     /* soft spirit mist on visited tiles */
} look_t;

static const look_t looks[3] = {
    /* Mode 0: Moonlit Bamboo Temple */
    { RGB(6, 16, 14),  RGB(14, 30, 24),
      RGB(14, 40, 30), RGB(26, 68, 48),
      RGB(76, 36, 26), RGB(122, 62, 42), RGB(32, 14, 10),
      RGB(224, 176, 68), RGB(255, 232, 148),
      RGB(20, 36, 32), RGB(25, 44, 39), RGB(34, 60, 52),
      RGB(12, 23, 20), RGB(48, 82, 70),
      RGB(36, 86, 56), RGB(242, 152, 168), RGB(16, 54, 40) },
    /* Mode 1: Autumn Shrine Maple & Lacquer */
    { RGB(20, 8, 10),  RGB(38, 15, 16),
      RGB(52, 20, 18), RGB(84, 34, 24),
      RGB(98, 28, 22), RGB(154, 54, 38), RGB(40, 10, 8),
      RGB(238, 182, 64), RGB(255, 234, 144),
      RGB(34, 24, 24), RGB(42, 30, 28), RGB(58, 40, 34),
      RGB(22, 14, 14), RGB(86, 56, 44),
      RGB(88, 52, 30), RGB(248, 118, 54), RGB(54, 24, 14) },
    /* Mode 2: Midnight Indigo Pavilion & Silver Moon */
    { RGB(6, 10, 24),  RGB(14, 22, 44),
      RGB(18, 28, 58), RGB(34, 52, 92),
      RGB(38, 46, 76), RGB(72, 86, 128), RGB(16, 20, 38),
      RGB(168, 202, 232), RGB(232, 246, 255),
      RGB(18, 24, 42), RGB(24, 32, 54), RGB(34, 48, 78),
      RGB(11, 15, 28), RGB(56, 76, 116),
      RGB(36, 68, 88), RGB(178, 218, 255), RGB(18, 38, 64) },
};

/* imperial emerald-and-gold serpent palette (shared by gameplay, icon & mascot) */
#define S_INK     RGB(6, 32, 22)
#define S_DEEP    RGB(16, 86, 58)
#define S_MID     RGB(34, 158, 102)
#define S_BRIGHT  RGB(76, 216, 146)
#define S_HI      RGB(172, 252, 204)
#define S_GOLD    RGB(246, 198, 72)
#define S_GOLD_HI RGB(255, 244, 178)
#define S_TONGUE  RGB(252, 54, 78)

/* Outer silhouette of the sculpted dragon/viper head (drawn in Pass 2 BEFORE body fills
 * so there is NEVER a dark dividing line between head and neck!) */
static void draw_head_outline(int x, int y, int d)
{
    int fx = DX[d], fy = DY[d], sx = -DY[d], sy = DX[d];
    int16_t outer[10] = {
        (int16_t)(x + fx * 10 + sx * 2), (int16_t)(y + fy * 10 + sy * 2),
        (int16_t)(x + fx * 2 + sx * 8),  (int16_t)(y + fy * 2 + sy * 8),
        (int16_t)(x - fx * 6 + sx * 6),  (int16_t)(y - fy * 6 + sy * 6),
        (int16_t)(x - fx * 6 - sx * 6),  (int16_t)(y - fy * 6 - sy * 6),
        (int16_t)(x + fx * 2 - sx * 8),  (int16_t)(y + fy * 2 - sy * 8),
    };
    int16_t outer_tip[6] = {
        (int16_t)(x + fx * 11),          (int16_t)(y + fy * 11),
        (int16_t)(x + fx * 2 + sx * 7),  (int16_t)(y + fy * 2 + sy * 7),
        (int16_t)(x + fx * 2 - sx * 7),  (int16_t)(y + fy * 2 - sy * 7),
    };
    sp_poly_fill(outer, 5, S_INK);
    sp_poly_fill(outer_tip, 3, S_INK);
    for (int side = -1; side <= 1; side += 2) {
        int hx0 = x - fx * 1 + sx * side * 5, hy0 = y - fy * 1 + sy * side * 5;
        int hx1 = x - fx * 9 + sx * side * 8, hy1 = y - fy * 9 + sy * side * 8;
        sp_line(hx0, hy0, hx1, hy1, S_INK);
    }
}

/* Sculpted elongated imperial dragon/viper head fill, blending seamlessly into the neck */
static void draw_head(int x, int y, int d, bool strike, float t)
{
    int fx = DX[d], fy = DY[d], sx = -DY[d], sy = DX[d];

    /* animated flickering forked crimson tongue */
    bool show_tongue = strike || sp_sin(t * 7.5f) > 0.32f;
    if (show_tongue) {
        int tlen = strike ? 13 : 10 + (int)(sp_sin(t * 24.0f) * 2.0f);
        int tx0 = x + fx * 8, ty0 = y + fy * 8;
        int tx1 = x + fx * tlen, ty1 = y + fy * tlen;
        sp_line(tx0, ty0, tx1, ty1, S_TONGUE);
        sp_line(tx1, ty1, tx1 + fx * 3 + sx * 2, ty1 + fy * 3 + sy * 2, S_TONGUE);
        sp_line(tx1, ty1, tx1 + fx * 3 - sx * 2, ty1 + fy * 3 - sy * 2, S_TONGUE);
    }

    /* swept-back gilded dragon horns & cheek crests */
    for (int side = -1; side <= 1; side += 2) {
        int hx0 = x - fx * 1 + sx * side * 5, hy0 = y - fy * 1 + sy * side * 5;
        int hx1 = x - fx * 9 + sx * side * 8, hy1 = y - fy * 9 + sy * side * 8;
        sp_line(hx0 + fx, hy0 + fy, hx1 + fx, hy1 + fy, S_GOLD);
        sp_px(hx1 + fx, hy1 + fy, S_GOLD_HI);
        int cx0 = x + sx * side * 6, cy0 = y + sy * side * 6;
        int cx1 = x - fx * 4 + sx * side * 8, cy1 = y - fy * 4 + sy * side * 8;
        sp_line(cx0, cy0, cx1, cy1, S_BRIGHT);
    }

    /* seamless emerald skull & jaw bridging smoothly from the neck */
    int16_t base[10] = {
        (int16_t)(x + fx * 9),           (int16_t)(y + fy * 9),
        (int16_t)(x + fx * 2 + sx * 7),  (int16_t)(y + fy * 2 + sy * 7),
        (int16_t)(x - fx * 5 + sx * 5),  (int16_t)(y - fy * 5 + sy * 5),
        (int16_t)(x - fx * 5 - sx * 5),  (int16_t)(y - fy * 5 - sy * 5),
        (int16_t)(x + fx * 2 - sx * 7),  (int16_t)(y + fy * 2 - sy * 7),
    };
    int16_t mid[10] = {
        (int16_t)(x + fx * 9),           (int16_t)(y + fy * 9),
        (int16_t)(x + fx * 1 + sx * 6),  (int16_t)(y + fy * 1 + sy * 6),
        (int16_t)(x - fx * 6 + sx * 4),  (int16_t)(y - fy * 6 + sy * 4),
        (int16_t)(x - fx * 6 - sx * 4),  (int16_t)(y - fy * 6 - sy * 4),
        (int16_t)(x + fx * 1 - sx * 6),  (int16_t)(y + fy * 1 - sy * 6),
    };
    sp_poly_fill(base, 5, S_DEEP);
    sp_poly_fill(mid, 5, S_MID);

    /* luminous raised emerald snout bridge seamlessly meeting the dorsal spine highlight */
    int16_t crest[8] = {
        (int16_t)(x + fx * 8),           (int16_t)(y + fy * 8),
        (int16_t)(x + fx * 1 + sx * 3),  (int16_t)(y + fy * 1 + sy * 3),
        (int16_t)(x - fx * 6 + sx * 2),  (int16_t)(y - fy * 6 + sy * 2),
        (int16_t)(x - fx * 6 - sx * 2),  (int16_t)(y - fy * 6 - sy * 2),
    };
    int16_t crest2[6] = {
        (int16_t)(x + fx * 8),           (int16_t)(y + fy * 8),
        (int16_t)(x + fx * 1 - sx * 3),  (int16_t)(y + fy * 1 - sy * 3),
        (int16_t)(x - fx * 6 - sx * 2),  (int16_t)(y - fy * 6 - sy * 2),
    };
    sp_poly_fill(crest, 4, S_BRIGHT);
    sp_poly_fill(crest2, 3, S_BRIGHT);
    sp_line(x + fx * 2, y + fy * 2, x + fx * 7, y + fy * 7, S_HI);
    /* subtle nostril dots near tip */
    sp_px(x + fx * 7 + sx, y + fy * 7 + sy, S_INK);
    sp_px(x + fx * 7 - sx, y + fy * 7 - sy, S_INK);
    /* imperial gold diamond crown jewel between horns */
    sp_px(x - fx * 2, y - fy * 2, S_GOLD_HI);
    sp_px(x - fx * 3, y - fy * 3, S_GOLD);
    sp_px(x - fx * 1, y - fy * 1, S_GOLD);
    sp_px(x - fx * 2 + sx, y - fy * 2 + sy, S_GOLD);
    sp_px(x - fx * 2 - sx, y - fy * 2 - sy, S_GOLD);

    /* fierce slanted glowing amber dragon eyes */
    for (int side = -1; side <= 1; side += 2) {
        int ex = x + fx * 2 + sx * side * 4, ey = y + fy * 2 + sy * side * 4;
        sp_disc_add(ex, ey, 3, RGB(110, 68, 10));
        sp_fill(ex - 1, ey - 1, 3, 3, S_INK);
        sp_px(ex, ey, RGB(255, 194, 38));
        sp_px(ex + fx, ey + fy, RGB(255, 242, 160));
        sp_px(ex - fx, ey - fy, RGB(214, 118, 16));
    }
}

/* segment j of the serpent (0 = head): interpolated screen position & facing */
static void seg_at(int j, float t, int *x, int *y, int *d)
{
    int bx = SX(j), by = SY(j);
    int ax = j + 1 < n ? SX(j + 1) : tpx, ay = j + 1 < n ? SY(j + 1) : tpy;
    if (ax == bx && ay == by && j > 0) {
        *d = SX(j - 1) > bx ? 1 : SX(j - 1) < bx ? 3 : SY(j - 1) > by ? 2 : 0;
    } else
        *d = bx > ax ? 1 : bx < ax ? 3 : by > ay ? 2 : by < ay ? 0 : dir;
    if (j == 0)
        *d = dir;
    *x = (int)lroundf(sp_lerp((float)cpx(ax), (float)cpx(bx), t)) + ox;
    *y = (int)lroundf(sp_lerp((float)cpy(ay), (float)cpy(by), t)) + oy;
}

/* uniform full body width right up until the very tail tip (tapers sharply only at the end!) */
static float seg_radf(int j, int len)
{
    int from_tail = len - 1 - j;
    if (from_tail <= 0) return 1.5f;
    if (from_tail == 1) return 5.2f;
    return 6.0f;
}

/* fast seamless tubular capsule from (x0,y0) to (x1,y1) of radius r0..r1:
 * uses a single sp_fill + 1 joint sp_disc on uniform axis-aligned segments (5x faster!) */
static void tube_seg(int x0, int y0, int x1, int y1, int r0, int r1, px_t col)
{
    if (r0 <= 0 && r1 <= 0)
        return;
    if (r0 == r1 && r0 > 0 && (x0 == x1 || y0 == y1)) {
        int r = r0;
        if (x0 == x1) {
            int ya = y0 < y1 ? y0 : y1, yb = y0 < y1 ? y1 : y0;
            sp_fill(x0 - r, ya, 2 * r + 1, yb - ya + 1, col);
        } else {
            int xa = x0 < x1 ? x0 : x1, xb = x0 < x1 ? x1 : x0;
            sp_fill(xa, y0 - r, xb - xa + 1, 2 * r + 1, col);
        }
        sp_disc(x0, y0, r, col);
        return;
    }
    for (int s = 0; s <= 3; s++) {
        float u = (float)s / 3.0f;
        int sx = x0 + (int)((float)(x1 - x0) * u);
        int sy = y0 + (int)((float)(y1 - y0) * u);
        int rr = (int)((float)r0 + (float)(r1 - r0) * u + 0.5f);
        if (rr > 0)
            sp_disc(sx, sy, rr, col);
    }
}

/* render a truly continuous, sleek tubular emerald-and-gold serpent from an array of
 * polyline points (pts[0] = head, pts[count-1] = tapered tail tip) */
static void draw_serpent_ribbon(const int16_t *px_arr, const int16_t *py_arr, const uint8_t *lit_arr,
                                int count, int head_dir, bool strike, bool draw_hd, float t)
{
    if (count <= 0)
        return;

    /* Pass 1: continuous soft drop shadow */
    for (int j = count - 1; j >= 1; j--) {
        int r0 = (int)(seg_radf(j, count) + 0.5f), r1 = (int)(seg_radf(j - 1, count) + 0.5f);
        int x0 = px_arr[j] + 2, y0 = py_arr[j] + 4, x1 = px_arr[j - 1] + 2, y1 = py_arr[j - 1] + 4;
        if (r0 == r1 && (x0 == x1 || y0 == y1)) {
            int xa = x0 < x1 ? x0 : x1, xb = x0 < x1 ? x1 : x0;
            int ya = y0 < y1 ? y0 : y1, yb = y0 < y1 ? y1 : y0;
            sp_dim_rect(xa - r0 + 1, ya - r0 + 2, xb - xa + 2 * r0 - 1, yb - ya + 2 * r0 - 3, 170);
        } else {
            sp_shadow_ellipse(x0, y0, r0, r0 > 2 ? r0 - 1 : 2, 165);
            sp_shadow_ellipse((x0 + x1) / 2, (y0 + y1) / 2, (r0 + r1) / 2, (r0 + r1) / 2 - 1, 165);
        }
    }
    sp_shadow_ellipse(px_arr[0] + 2, py_arr[0] + 4, 7, 6, 155);

    /* Pass 2: seamless dark-ink outer contour (body + head silhouette together!) */
    if (draw_hd)
        draw_head_outline(px_arr[0], py_arr[0], head_dir);
    for (int j = count - 1; j >= 1; j--) {
        int r0 = (int)(seg_radf(j, count) + 0.5f) + 1, r1 = (int)(seg_radf(j - 1, count) + 0.5f) + 1;
        px_t rim = (lit_arr && lit_arr[j]) ? S_GOLD_HI : S_INK;
        tube_seg(px_arr[j], py_arr[j], px_arr[j - 1], py_arr[j - 1], r0, r1, rim);
    }

    /* Pass 3: deep shaded jade underside/flank */
    for (int j = count - 1; j >= 1; j--) {
        int r0 = (int)(seg_radf(j, count) + 0.5f), r1 = (int)(seg_radf(j - 1, count) + 0.5f);
        tube_seg(px_arr[j], py_arr[j], px_arr[j - 1], py_arr[j - 1], r0, r1, S_DEEP);
    }

    /* Pass 4: rich mid-emerald tubular body shifted toward moonlight (top-left) */
    for (int j = count - 1; j >= 1; j--) {
        int r0 = (int)(seg_radf(j, count) + 0.5f) - 1, r1 = (int)(seg_radf(j - 1, count) + 0.5f) - 1;
        tube_seg(px_arr[j] - 1, py_arr[j] - 1, px_arr[j - 1] - 1, py_arr[j - 1] - 1, r0, r1, S_MID);
    }

    /* Pass 5: luminous celadon upper spine + sleek interlocking scale chevrons + golden dorsal nodes */
    for (int j = count - 1; j >= 1; j--) {
        int r0 = (int)(seg_radf(j, count) + 0.5f), r1 = (int)(seg_radf(j - 1, count) + 0.5f);
        int x0 = px_arr[j], y0 = py_arr[j], x1 = px_arr[j - 1], y1 = py_arr[j - 1];
        int dx = x1 - x0, dy = y1 - y0;
        int fx = dx > 2 ? 1 : dx < -2 ? -1 : 0;
        int fy = dy > 2 ? 1 : dy < -2 ? -1 : 0;
        int nx = -fy, ny = fx;
        bool lit = lit_arr && lit_arr[j];
        tube_seg(x0 - 1, y0 - 1, x1 - 1, y1 - 1, r0 - 3, r1 - 3, lit ? S_HI : S_BRIGHT);
        int mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
        if (r1 >= 5) {
            px_t sc_hi = lit ? SP_WHITE : S_HI;
            sp_px(mx - fx * 2 + nx * 3, my - fy * 2 + ny * 3, S_DEEP);
            sp_px(mx - fx * 2 - nx * 3, my - fy * 2 - ny * 3, S_DEEP);
            sp_px(mx + fx + nx * 2, my + fy + ny * 2, sc_hi);
            sp_px(mx + fx - nx * 2, my + fy - ny * 2, sc_hi);
            sp_px(mx, my, lit ? SP_WHITE : S_GOLD_HI);
            sp_px(x1, y1, lit ? SP_WHITE : S_GOLD);
            if (lit)
                sp_disc_add(mx, my, 4, sp_scale(S_GOLD, 95));
        } else if (r1 >= 3) {
            sp_px(mx, my, lit ? SP_WHITE : S_GOLD);
        }
    }

    if (draw_hd)
        draw_head(px_arr[0], py_arr[0], head_dir, strike, t);
}

static void draw_serpent(void)
{
    static int16_t rx[CELLS], ry[CELLS];
    static uint8_t rlit[CELLS];
    float t = (state == ST_PLAY && !fresh) ? sp_clampf(acc / step_time, 0, 1) : 1.0f;
    int hd = dir;
    for (int j = 0; j < n; j++) {
        int x, y, d;
        seg_at(j, t, &x, &y, &d);
        rx[j] = (int16_t)x;
        ry[j] = (int16_t)y;
        if (j == 0) hd = d;
        uint8_t lit = 0;
        for (int k = 0; k < NPULSE; k++)
            if (B->pulses[k].on && (int)B->pulses[k].pos == j)
                lit = 1;
        rlit[j] = lit;
    }
    bool draw_hd = !(state == ST_DYING && ((int)(state_t * 12) & 1));
    int hx = SX(0) + DX[hd], hy = SY(0) + DY[hd];
    bool strike = state == ST_PLAY && ((hx == food_x && hy == food_y) || (bonus_on && hx == bonus_x && hy == bonus_y));
    draw_serpent_ribbon(rx, ry, rlit, n, hd, strike, draw_hd, gtime);
}

/* glowing Crimson Temple Paper Lantern */
static void draw_lantern_fruit(int fx, int fy, float t)
{
    int bob = (int)lroundf(sp_sin(t * 5.0f) * 1.4f);
    int y = fy + bob;
    sp_shadow_ellipse(fx, fy + 7, 5, 2, 150);
    /* warm multi-step crimson-amber lantern halo */
    sp_disc_add(fx, y, 12, RGB(46, 12, 8));
    sp_disc_add(fx, y, 8, RGB(96, 28, 14));
    /* trailing silk tassel under lantern */
    int sw = (int)lroundf(sp_sin(t * 6.0f + (float)fx) * 1.2f);
    sp_line(fx, y + 5, fx + sw, y + 8, S_GOLD);
    /* sculpted ribbed crimson paper lantern */
    sp_ellipse(fx, y, 6, 5, RGB(104, 14, 22));
    sp_ellipse(fx, y, 5, 4, RGB(232, 42, 52));
    sp_ellipse(fx, y, 3, 4, RGB(255, 110, 60));
    sp_fill(fx - 1, y - 2, 3, 3, RGB(255, 228, 134));
    sp_px(fx - 1, y - 2, SP_WHITE);
    /* gold lantern top & bottom caps */
    sp_fill(fx - 3, y - 5, 7, 1, S_GOLD);
    sp_fill(fx - 2, y - 6, 5, 1, S_GOLD_HI);
    sp_fill(fx - 2, y + 4, 5, 1, S_GOLD);
}

/* radiant Imperial Golden Dragon Pearl (bonus) */
static void draw_golden_orb(int bx, int by, float ratio, float t)
{
    int bob = (int)lroundf(sp_sin(t * 7.0f) * 1.5f);
    int y = by + bob;
    sp_shadow_ellipse(bx, by + 7, 6, 2, 150);
    int aura = 12 + ((int)(t * 8.0f) & 1);
    sp_disc_add(bx, y, aura, RGB(64, 48, 8));
    sp_disc_add(bx, y, 8, RGB(128, 92, 16));
    float ra = t * 1.8f;
    for (int k = 0; k < 4; k++) {
        float a = ra + (float)k * (SP_PI * 0.5f);
        sp_line_add(bx, y, bx + (int)(sp_cos(a) * 10.0f), y + (int)(sp_sin(a) * 10.0f), RGB(160, 128, 40));
    }
    for (float a = 0; a < ratio * SP_TAU; a += 0.11f)
        sp_px_add(bx + (int)lroundf(sp_sin(a) * 12.0f), by + (int)lroundf(-sp_cos(a) * 12.0f), S_GOLD_HI);
    sp_disc(bx, y, 6, RGB(148, 88, 10));
    sp_disc(bx, y, 5, C_GOLD);
    sp_disc(bx - 1, y - 1, 3, S_GOLD_HI);
    sp_fill(bx - 2, y - 2, 2, 2, SP_WHITE);
}

/* ornate burnished-gold temple corner bracket */
static void corner_bracket(int x, int y, int dx, int dy, px_t c, px_t hi)
{
    for (int k = 0; k < 10; k++) {
        sp_fill(x + dx * k, y, 2, 2, k < 4 ? hi : c);
        sp_fill(x, y + dy * k, 2, 2, k < 4 ? hi : c);
    }
    sp_fill(x + dx * 3, y + dy * 3, 2, 2, hi);
}

static void draw_courtyard(const look_t *L, int x0, int y0)
{
    /* subtle moonlit bamboo silhouettes in outer surround behind HUD & bottom */
    for (int i = 0; i < 6; i++) {
        int bx = 10 + i * 44 + (i & 1) * 8;
        sp_fill(bx, 0, 3, SP_H, L->bamboo);
        sp_fill(bx, 0, 1, SP_H, L->bamboo_hi);
        for (int ny = 12 + (i * 19) % 24; ny < SP_H; ny += 34)
            sp_fill(bx - 1, ny, 5, 1, L->bamboo_hi);
    }

    /* carved dark-cedar lacquer veranda border with brass brackets */
    sp_rrect(x0 - 6, y0 - 6, ASZ + 12, ASZ + 12, 6, L->frame_lo);
    sp_rrect(x0 - 5, y0 - 5, ASZ + 10, ASZ + 10, 5, L->frame);
    sp_rrect_frame(x0 - 4, y0 - 4, ASZ + 8, ASZ + 8, 4, L->frame_hi);
    sp_rrect_frame(x0 - 3, y0 - 3, ASZ + 6, ASZ + 6, 3, L->brass);
    sp_frame(x0 - 1, y0 - 1, ASZ + 2, ASZ + 2, L->frame_lo);
    corner_bracket(x0 - 4, y0 - 4, 1, 1, L->brass, L->brass_hi);
    corner_bracket(x0 + ASZ + 2, y0 - 4, -1, 1, L->brass, L->brass_hi);
    corner_bracket(x0 - 4, y0 + ASZ + 2, 1, -1, L->brass, L->brass_hi);
    corner_bracket(x0 + ASZ + 2, y0 + ASZ + 2, -1, -1, L->brass, L->brass_hi);
    sp_fill(x0 + ASZ / 2 - 14, y0 - 5, 28, 2, L->brass);
    sp_fill(x0 + ASZ / 2 - 14, y0 - 5, 28, 1, L->brass_hi);
    sp_fill(x0 + ASZ / 2 - 14, y0 + ASZ + 3, 28, 2, L->brass);

    /* 14 x 14 moonlit temple flagstones with soft radial courtyard lighting */
    for (int r = 0; r < GRID; r++) {
        int ty = y0 + r * CS;
        int dr = r * 2 - (GRID - 1);
        for (int c = 0; c < GRID; c++) {
            int tx = x0 + c * CS;
            int dc = c * 2 - (GRID - 1);
            int d2 = dr * dr + dc * dc;
            int lit = 256 - d2 * 220 / 340;
            if (lit < 0) lit = 0;
            px_t base = ((r + c) & 1) ? L->tile_b : L->tile_a;
            px_t col = sp_mix(base, L->tile_mid, lit * 165 >> 8);
            px_t hi = sp_mix(col, SP_WHITE, 18);
            sp_fill(tx, ty, CS, CS, col);
            sp_fill(tx, ty, CS - 1, 1, hi);
            sp_fill(tx, ty, 1, CS - 1, hi);
            sp_fill(tx, ty + CS - 1, CS, 1, L->seam);
            sp_fill(tx + CS - 1, ty, 1, CS, L->seam);
            uint32_t th = sp_hash((uint32_t)(r * 31 + c * 17 + 5));
            if ((th & 15) == 0) {
                int cx_ = tx + 3 + (int)(th >> 4 & 7), cy_ = ty + 3 + (int)(th >> 8 & 7);
                sp_line(cx_, cy_, cx_ + 3, cy_ + 2, L->seam);
            }
        }
    }

    /* carved central Zen Temple Compass Medallion subtly etched into center stones */
    int mcx = x0 + ASZ / 2, mcy = y0 + ASZ / 2;
    sp_circle(mcx, mcy, 34, L->seam);
    sp_circle(mcx, mcy, 33, L->carve);
    sp_circle(mcx, mcy, 22, L->seam);
    sp_circle(mcx, mcy, 21, L->carve);
    sp_circle(mcx, mcy, 7, L->carve);
    for (int k = 0; k < 8; k++) {
        float a = (float)k * (SP_TAU / 8.0f);
        int x1 = mcx + (int)(sp_cos(a) * 10.0f), y1 = mcy + (int)(sp_sin(a) * 10.0f);
        int x2 = mcx + (int)(sp_cos(a) * 31.0f), y2 = mcy + (int)(sp_sin(a) * 31.0f);
        sp_line(x1, y1, x2, y2, k & 1 ? L->seam : L->carve);
    }
    sp_disc(mcx, mcy, 2, sp_mix(L->carve, L->brass, 110));

    /* sunken courtyard inner drop shadow cast by top & left veranda rim */
    sp_dim_rect(x0, y0, ASZ, 3, 165);
    sp_dim_rect(x0, y0 + 3, 3, ASZ - 3, 178);

    /* lush corner moss clusters & delicate fallen cherry/maple blossoms */
    for (int i = 0; i < 24; i++) {
        uint32_t h = sp_hash((uint32_t)i * 2246822519u + 17u);
        int gx = x0 + 4 + (int)(h % (uint32_t)(ASZ - 8));
        int gy = y0 + 4 + (int)((h >> 9) % (uint32_t)(ASZ - 8));
        if (i % 4 == 0) {
            sp_px(gx, gy, L->petal);
            sp_px(gx + 1, gy, sp_mix(L->petal, SP_WHITE, 80));
            sp_px(gx, gy + 1, sp_scale(L->petal, 160));
        } else {
            int mx = x0 + ((gx - x0) / CS) * CS + 1;
            int my = y0 + ((gy - y0) / CS) * CS + 1;
            sp_fill(mx, my, 3, 2, L->moss);
            sp_px(mx + 1, my, sp_mix(L->moss, S_BRIGHT, 50));
        }
    }
}

static void draw(void)
{
    const look_t *L = &looks[mode_i];
    sp_vgrad(0, 0, SP_W, SP_H, L->bg_top, L->bg_bot);
    if (!B) {
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    const int x0 = AX + ox, y0 = AY + oy;

    draw_courtyard(L, x0, y0);

    /* drifting moonlit garden fireflies outside the courtyard */
    for (int i = 0; i < NMOTE; i++) {
        const mote_t *m = &B->motes[i];
        int mx = (int)(m->x * SP_W), my = (int)(m->y * SP_H);
        if (mx > x0 - 4 && mx < x0 + ASZ + 4 && my > y0 - 4 && my < y0 + ASZ + 4)
            continue;
        int tw = 90 + (int)(sp_sin(gtime * 2.8f + m->phase) * 70.0f);
        sp_px_add(mx, my, sp_scale(L->brass_hi, tw));
        if (i & 1)
            sp_disc_add(mx, my, 2, sp_scale(L->brass, tw / 3));
    }

    /* subtle jade/gold chi mist where the serpent glided */
    for (int i = 0; i < CELLS; i++) {
        float g = B->glow[i];
        if (g > 0.05f && i != SY(0) * GRID + SX(0))
            sp_fill_add(x0 + (i % GRID) * CS + 2, y0 + (i / GRID) * CS + 2, CS - 4, CS - 4,
                        sp_scale(L->trail, (int)(g * 220)));
    }

    /* glowing crimson lantern fruit */
    draw_lantern_fruit(cpx(food_x) + ox, cpy(food_y) + oy, gtime);

    /* radiant Imperial Golden Pearl */
    if (bonus_on)
        draw_golden_orb(cpx(bonus_x) + ox, cpy(bonus_y) + oy, sp_clampf(bonus_t / BONUS_TIME, 0, 1), gtime);

    /* expanding spirit rings */
    for (int i = 0; i < NRING; i++) {
        ring_t *r = &B->rings[i];
        if (r->life <= 0.06f)
            continue;
        float a = r->life / 0.38f;
        float rad = 3 + (r->max_r - 3) * (1 - a);
        sp_circle_add((int)r->x + ox, (int)r->y + oy, (int)rad, sp_scale(r->col, (int)(a * 220)));
    }

    draw_serpent();

    for (int i = 0; i < NBOLT; i++) {
        bolt_t *b = &B->bolts[i];
        if (b->life <= 0)
            continue;
        float f = 1 - b->life / b->max, f0 = 0.2f + f * 0.5f, f1 = 0.5f + f * 0.5f;
        sp_glow_line(b->x0 + ox + (int)((float)(b->x1 - b->x0) * f0),
                     b->y0 + oy + (int)((float)(b->y1 - b->y0) * f0),
                     b->x0 + ox + (int)((float)(b->x1 - b->x0) * f1),
                     b->y0 + oy + (int)((float)(b->y1 - b->y0) * f1), C_GOLD);
    }

    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &B->sparks[i];
        if (s->life <= 0)
            continue;
        int x = (int)s->x + ox, y = (int)s->y + oy;
        if (s->big && s->life > 0.16f) sp_fill_add(x, y, 2, 2, s->col);
        else sp_px_add(x, y, s->col);
    }

    for (int i = 0; i < NPOP; i++) {
        pop_t *p = &B->pops[i];
        if (p->life <= 0)
            continue;
        int w = sp_text_w(SP_F_S, p->text);
        int x = sp_clampi((int)p->x - w / 2, AX + 2, AX + ASZ - 2 - w);
        int y = (int)p->y - 5;
        if (y < AY + 2) y = AY + 2;
        sp_text_ink(SP_F_S, x + ox + 1, y + oy + 1, p->text, RGB(8, 12, 10));
        sp_text_ink(SP_F_S, x + ox, y + oy, p->text, p->col);
    }

    if (flash > 0.02f)
        sp_fill_add(AX, AY, ASZ, ASZ, sp_scale(flash_col, (int)(flash * 180)));

    sp_hud_row("SCORE", sp_fmt("%ld", (long)pts), "LENGTH", sp_fmt("%d", n),
               "CHAIN", sp_fmt("x%d", combo));
    if (combo >= 2 && combo_t > 0 && state <= ST_PLAY) {
        px_t cc = combo >= 3 ? C_GOLD : sp_th.bright;
        sp_rrect_frame(158, 14, 64, 24, 6, cc);
        sp_bar(185, 26, 31, 6, combo_t / df->window, cc);
    }
    if (state == ST_READY)
        sp_banner(SP_W / 2, 118, "AWAKEN!", sp_th.bright);
}

static int32_t score(void) { return pts; }

static const char *verdict(void) { return conquered ? "GARDEN MASTERED" : "COILED OUT"; }

/* ---- the card in the launcher: sinuous Jade Serpent in moonlit temple court -- */
/* Exact perimeter: 152 + 52 + 50 + 28 + 52 + 28 + 50 + 52 = 464 */
enum { ICON_NW = 8, ICON_TOTAL = 464 };
static const int16_t icon_wp[ICON_NW][2] = {
    { -76, -26 }, { 76, -26 }, { 76, 26 }, { 26, 26 }, { 26, -2 }, { -26, -2 }, { -26, 26 }, { -76, 26 },
};

static void icon_pt(float s, int *x, int *y, int *d)
{
    s = fmodf(s, (float)ICON_TOTAL);
    if (s < 0) s += (float)ICON_TOTAL;
    for (int k = 0; k < ICON_NW; k++) {
        int j = (k + 1) % ICON_NW;
        int ddx = icon_wp[j][0] - icon_wp[k][0], ddy = icon_wp[j][1] - icon_wp[k][1];
        float l = (float)(abs(ddx) + abs(ddy));
        if (s <= l || k == ICON_NW - 1) {
            float u = sp_clampf(s / l, 0.0f, 1.0f);
            *x = icon_wp[k][0] + (int)((float)ddx * u);
            *y = icon_wp[k][1] + (int)((float)ddy * u);
            *d = ddx > 0 ? 1 : ddx < 0 ? 3 : ddy > 0 ? 2 : 0;
            return;
        }
        s -= l;
    }
}

static const sp_pal_t pal[3];

static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const look_t *L = &looks[m];
    static const int16_t stops[] = { 56, 184, 300, 392 };
    float head = fmodf(t * 68.0f, (float)ICON_TOTAL);
    int x, y, d;

    /* carved lacquer frame & moonlit stone courtyard with central medallion */
    sp_bevel(cx - 98, cy - 46, 196, 92, L->frame, 70);
    sp_frame(cx - 96, cy - 44, 192, 88, L->brass);
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 11; c++) {
            int tx = cx - 93 + c * 17, ty = cy - 42 + r * 17;
            int tw = tx + 17 > cx + 94 ? cx + 94 - tx : 17;
            int th = ty + 17 > cy + 43 ? cy + 43 - ty : 17;
            int d2 = (r - 2) * (r - 2) * 3 + (c - 5) * (c - 5);
            int lit = 256 - d2 * 180 / 37;
            if (lit < 0) lit = 0;
            px_t col = sp_mix(((r + c) & 1) ? L->tile_b : L->tile_a, L->tile_mid, lit * 160 >> 8);
            sp_fill(tx, ty, tw, th, col);
            sp_fill(tx, ty + th - 1, tw, 1, L->seam);
            sp_fill(tx + tw - 1, ty, 1, th, L->seam);
        }
    sp_circle(cx, cy, 24, L->carve);
    sp_circle(cx, cy, 14, L->seam);
    sp_dim_rect(cx - 93, cy - 42, 187, 3, 170);

    /* glowing crimson lantern fruit ahead */
    for (int i = 0; i < 4; i++) {
        float dd = (float)stops[i] - head;
        if (dd < 0) dd += ICON_TOTAL;
        if (dd > 120)
            continue;
        icon_pt((float)stops[i], &x, &y, &d);
        draw_lantern_fruit(cx + x, cy + y, t);
        break;
    }

    int16_t ix[8], iy[8];
    int hd = 1;
    for (int k = 0; k < 8; k++) {
        icon_pt(head - (float)k * 10.0f, &x, &y, &d);
        ix[k] = (int16_t)(cx + x);
        iy[k] = (int16_t)(cy + y);
        if (k == 0) hd = d;
    }
    draw_serpent_ribbon(ix, iy, NULL, 8, hd, false, true, t);
}

/* ---- the world ---------------------------------------------------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright             bg               bg2 */
    { { 56, 212, 140 },  { 246, 218, 128 }, { 7, 18, 14 },   { 16, 38, 30 } },   /* moonlit bamboo jade */
    { { 232, 92, 62 },   { 255, 214, 124 }, { 22, 10, 10 },  { 48, 22, 20 } },   /* autumn maple crimson */
    { { 96, 196, 240 },  { 220, 240, 255 }, { 8, 12, 24 },   { 18, 28, 52 } },   /* midnight ink-indigo */
};

static const sp_song_t song = {
    .bpm = 120, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 8, 8 },
    .ch = {
        "o5 e4 g4 >c4< g4 | a8 g8 e8 g8 e2 | f4 a4 >c4< a4 | g8 e8 c8 e8 g2 |"
        ">d4< b4 g4 b4 | a8 >c8< a8 f8 a2 | g8 e8 g8 >c8< b8 g8 a8 b8 | >c4< g8 g8 >c4< r4",
        "l8 o3 c g e g c g e g | c g e g c g e g | f >c< a >c< f >c< a >c< | c g e g c g e g |"
        "g >d< b >d< g >d< b >d< | f >c< a >c< f >c< a >c< | c g e g g b >d< b | c g c g c4 r4",
    },
};

/* parade mascot: sinuous emerald-and-gold serpent gliding right (own colors only, no sp_th) */
static void mascot(int x, int y, float t)
{
    int16_t mx[7], my[7];
    for (int k = 0; k < 7; k++) {
        mx[k] = (int16_t)(x + 6 - k * 6);
        my[k] = (int16_t)(y - 9 + (int)(sp_sin(t * 6.5f - (float)k * 0.85f) * 3.0f));
    }
    draw_serpent_ribbon(mx, my, NULL, 7, 1, false, true, t);
}

const sp_game_t game_serpex = {
    .name = "JADE SERPENT", .sub = "LANTERN GARDEN VIPER",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: GUIDE THE SERPENT", "SWIFT BITES: CHAIN TO X8", "GOLD ORB: BONUS, -3 SCALES" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};

#ifdef SP_HOST
/* for the test that plays by itself */
int serpex_peek(int what, int i);
int serpex_peek(int what, int i)
{
    switch (what) {
    case 0: return n;
    case 1: return dir;
    case 2: return food_x | food_y << 8;
    case 3: return bonus_on ? (bonus_x | bonus_y << 8) : -1;
    case 4: return qn;
    case 5: return state;
    case 6: return B ? (SX(i) | SY(i) << 8) : 0;
    case 7: return grow;
    case 8: return cores;
    case 9: return combo;
    }
    return 0;
}
#endif
