/* drainline.c -- WATERWORKS: GARDEN PIPE PUZZLE (SPARKADE's DRAINLINE in a garden).
 *
 * A bed of copper pipes (6x6, 7x7, 8x8 tiles). Turn them so that the water,
 * which the tap lets go when the countdown ends, finds its way to the
 * flower. A valve wheel (x2) doubles the bed's multiplier; two pipes that
 * cross, used both ways, pay a bonus. RUSH hurries the countdown and the
 * water. In the code the water is still "the current", the tap the source,
 * the flower the target, a valve a boost.
 */
#include "../sp.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

/* directions: 0 = N, 1 = E, 2 = S, 3 = W; port masks: bit d */
static const int8_t DX[4] = { 0, 1, 0, -1 }, DY[4] = { -1, 0, 1, 0 };
#define OPP(d) (((d) + 2) & 3)

enum { T_STRAIGHT, T_CORNER, T_CROSS, T_SOURCE, T_TARGET, T_BLOCK, T_NONE };
static const uint8_t PORTS[7] = { 5, 3, 15, 2, 8, 0, 0 };

enum { F_BOOST = 1, F_USED = 2, F_LIVE = 4, F_AXH = 8, F_AXV = 16 };

typedef struct {
    uint8_t type, rot, flags, nflow;
    struct { int8_t in, out; float p; } flow[2];
    float off;                  /* what the picture still lags behind rot (radians) */
} tile_t;

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t big; } spark_t;
typedef struct { float x, y, life, max; px_t col; char text[14]; } popup_t;
typedef struct { float x, y, vx, vy, ph; } mote_t;

enum { ST_PREP, ST_FLOW, ST_WIN, ST_FAIL };
#define MAXN 8
#define NSPARK 96
#define NPOPUP 6
#define NMOTE 16

static const float PREP[3] = { 8.0f, 6.2f, 5.0f };
static const float RATE[3] = { 0.42f, 0.56f, 0.72f };     /* cells per second */
static const uint8_t CELL[3] = { 32, 28, 24 };

static tile_t tiles[MAXN * MAXN];
static spark_t *sparks;
static popup_t popups[NPOPUP];
static mote_t motes[NMOTE];
static uint8_t path[MAXN * MAXN + 2];

static int md, N, cell, bx, by;
static int state, stage, lives, pts, mult, live_count, serial;
static int src_y, tgt_y, cur_x, cur_y;
static bool surge, over;
static float prep, state_t, gtime, shake, flash, intro;
static px_t flash_col;
static int shx, shy;
/* the head of the current */
static int hx, hy, hout, hflow, prev_tile;
static float hprog;

/* ---- Victorian Brass & Architectural Blueprint palettes ---------------------- */
#define WATER     RGB(44, 188, 255)
#define WATER_LT  RGB(206, 246, 255)
#define WATER_DK  RGB(12, 92, 168)
#define BRASS     RGB(222, 174, 72)
#define BRASS_LT  RGB(255, 232, 152)
#define BRASS_DK  RGB(110, 76, 26)
#define IRON      RGB(72, 84, 102)
#define IRON_DK   RGB(26, 32, 44)

/* Mode 0: Prussian-blueprint slate & gleaming copper/cyan
 * Mode 1: Dark workshop mahogany & burnished brass/amber
 * Mode 2: Industrial obsidian-teal & emerald-gold */
static px_t c_bg_top, c_bg_bot, c_grid, c_tile, c_tile_dk, c_wet;
static px_t c_frame, c_frame_dk, c_frame_lt, c_cu, c_cu_dk, c_cu_lt, c_cu_rim;
static int theme_mode;
static int pw = 4;              /* pipe half-width (total width 2*pw + 1) */

static void set_theme_cols(int mode)
{
    static const uint8_t C[3][13][3] = {
        /* 0: Prussian Blueprint Slate & Copper/Cyan */
        { { 16, 34, 58 },   { 10, 22, 42 },   { 32, 68, 104 },  { 20, 38, 62 },   { 12, 24, 42 },   { 18, 52, 82 },
          { 196, 150, 66 }, { 78, 52, 22 },   { 252, 220, 134 },
          { 210, 122, 62 }, { 126, 62, 28 },  { 255, 198, 142 }, { 64, 30, 14 } },
        /* 1: Dark Workshop Mahogany & Burnished Brass/Amber */
        { { 52, 24, 20 },   { 28, 12, 12 },   { 96, 54, 38 },   { 44, 24, 20 },   { 24, 12, 12 },   { 42, 44, 62 },
          { 216, 166, 68 }, { 88, 56, 20 },   { 255, 230, 148 },
          { 218, 152, 58 }, { 128, 78, 24 },  { 255, 224, 146 }, { 66, 38, 12 } },
        /* 2: Industrial Obsidian-Teal & Emerald-Gold */
        { { 12, 32, 36 },   { 6, 16, 22 },    { 28, 76, 78 },   { 16, 34, 40 },   { 8, 18, 24 },    { 16, 56, 68 },
          { 198, 168, 72 }, { 68, 54, 22 },   { 250, 228, 140 },
          { 192, 134, 68 }, { 104, 64, 28 },  { 248, 206, 138 }, { 52, 30, 14 } },
    };
    px_t *c[13] = { &c_bg_top, &c_bg_bot, &c_grid, &c_tile, &c_tile_dk, &c_wet,
                    &c_frame, &c_frame_dk, &c_frame_lt, &c_cu, &c_cu_dk, &c_cu_lt, &c_cu_rim };
    theme_mode = sp_clampi(mode, 0, 2);
    for (int i = 0; i < 13; i++)
        *c[i] = RGB(C[theme_mode][i][0], C[theme_mode][i][1], C[theme_mode][i][2]);
}

/* Mode 0: Prussian-blueprint slate & copper/cyan
 * Mode 1: Dark mahogany & burnished brass/amber
 * Mode 2: Obsidian-teal & emerald-gold */
static const sp_pal_t pal[3] = {
    /* accent             bright              bg              bg2 */
    { { 72, 204, 248 },   { 216, 246, 255 },  { 10, 22, 42 }, { 20, 42, 70 } },
    { { 236, 174, 72 },   { 255, 236, 184 },  { 30, 14, 12 }, { 62, 30, 24 } },
    { { 58, 214, 152 },   { 220, 250, 210 },  { 8, 20, 24 },  { 18, 44, 48 } },
};

/* a slow waltz for watering the flowers, in F */
static const sp_song_t song = {
    .bpm = 132, .wave = { SP_WV_TRI, SP_WV_SQUARE }, .vol = { 10, 4 },
    .ch = {
        "l4 o5 a >c< a | f2 a | g b- g | a2. | b- >d< b- | a >c< a | g e g | g2 r |"
        " a >c< a | >f2 d< | >c< b- g | a2 f | b- >d f< | >c< a f | g a e | f2 r",
        "l4 o3 f >c c< | f >c c< | c g g | f >c c< | b- >d d< | f >c c< | c g g | c g e |"
        " f >c c< | f >c c< | c g g | f >c c< | b- >d d< | f >c c< | c g g | f >c< f",
    },
};

/* the sounds: copper, drops and a gurgle */
static void snd_turn(void)   { sp_tone(1800, 12); sp_tone(1250, 20); }
static void snd_stuck(void)  { sp_noise(8); sp_tone(120, 25); }
static void snd_drop(unsigned f) { sp_sweep(f, f * 2u, 40); }
static void snd_valve(void)  { sp_sweep(600, 1200, 50); sp_sweep(900, 1800, 60); sp_tone(2100, 40); }
static void snd_rush(void)   { sp_sweep(200, 520, 50); sp_sweep(340, 820, 50); }
static void snd_burst(void)  { sp_noise(120); sp_sweep(520, 80, 300); }
static void snd_bloom(void)  { sp_tone(523, 70); sp_tone(659, 70); sp_tone(784, 70); sp_tone(1047, 170); }
static void snd_drain(void)  { sp_sweep(420, 200, 150); sp_sweep(220, 90, 260); }

static int rot_mask(int m, int rot)
{
    for (int i = 0; i < (rot & 3); i++)
        m = ((m << 1) & 15) | ((m >> 3) & 1);
    return m;
}

static inline int cx_of(int x) { return bx + x * cell + cell / 2; }
static inline int cy_of(int y) { return by + y * cell + cell / 2; }

/* ---- effects ---------------------------------------------------------------- */
static void spawn_sparks(int x, int y, px_t col, int count, float speed)
{
    if (!sparks)
        return;
    for (int i = 0; i < NSPARK && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = speed * (0.3f + sp_rndf() * 0.85f);
        s->x = (float)x; s->y = (float)y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->col = col;
        s->big = sp_rnd(3) == 0;
        count--;
    }
}

static void popup(int x, int y, const char *text, px_t col, float life)
{
    popup_t *p = &popups[0];
    for (int i = 0; i < NPOPUP; i++) {
        if (popups[i].life <= 0) { p = &popups[i]; break; }
        if (popups[i].life < p->life) p = &popups[i];
    }
    p->x = (float)sp_clampi(x, 44, SP_W - 44);
    p->y = (float)y;
    p->life = p->max = life;
    p->col = col;
    strncpy(p->text, text, sizeof p->text - 1);
    p->text[sizeof p->text - 1] = 0;
}

static void add_score(int n, int x, int y, px_t col)
{
    pts += n;
    if (x >= 0)
        popup(x, y, sp_fmt("+%d", n), col, 0.95f);
}

/* ---- a new grid: a path that can be solved, scrambled, and filler ------------- */
static int dir_between(int a, int b)
{
    int ax = a % N, ay = a / N, bx_ = b % N, by_ = b / N;
    if (by_ < ay) return 0;
    if (bx_ > ax) return 1;
    if (by_ > ay) return 2;
    return 3;
}

static void set_tile(int i, int type, int rot, bool boost)
{
    tile_t *t = &tiles[i];
    memset(t, 0, sizeof *t);
    t->type = (uint8_t)type;
    t->rot = (uint8_t)rot;
    if (boost) t->flags = F_BOOST;
}

static void generate(void)
{
    int len = 0;
    src_y = 1 + sp_rnd(N - 2);
    tgt_y = 1 + sp_rnd(N - 2);
    int src = src_y * N, tgt = tgt_y * N + N - 1;

    bool found = false;
    for (int attempt = 0; attempt < 40 && !found; attempt++) {
        uint8_t seen[MAXN * MAXN] = { 0 };
        seen[src] = seen[tgt] = 1;
        len = 0;
        path[len++] = (uint8_t)src;
        int x = 1, y = src_y;
        path[len++] = (uint8_t)(y * N + x);
        seen[y * N + x] = 1;
        for (int steps = 0; (x != N - 2 || y != tgt_y) && steps < N * N * 2; steps++) {
            int cand[4], wt[4], nc = 0, total = 0;
            int now = abs(x - (N - 2)) + abs(y - tgt_y);
            for (int d = 0; d < 4; d++) {
                int nx = x + DX[d], ny = y + DY[d];
                if (nx < 1 || nx > N - 2 || ny < 0 || ny >= N || seen[ny * N + nx])
                    continue;
                int next = abs(nx - (N - 2)) + abs(ny - tgt_y);
                cand[nc] = ny * N + nx;
                wt[nc] = next < now ? 3 : 2;    /* towards the drain, with detours */
                total += wt[nc++];
            }
            if (!nc)
                break;
            int r = sp_rnd(total), k = 0;
            while (r >= wt[k]) r -= wt[k++];
            seen[cand[k]] = 1;
            path[len++] = (uint8_t)cand[k];
            x = cand[k] % N; y = cand[k] / N;
        }
        if (x == N - 2 && y == tgt_y) {
            path[len++] = (uint8_t)tgt;
            found = true;
        }
    }
    if (!found) {                               /* the plain way: always works */
        len = 0;
        path[len++] = (uint8_t)src;
        int x = 1, y = src_y;
        path[len++] = (uint8_t)(y * N + x);
        while (x < N / 2) { x++; path[len++] = (uint8_t)(y * N + x); }
        while (y != tgt_y) { y += tgt_y > y ? 1 : -1; path[len++] = (uint8_t)(y * N + x); }
        while (x < N - 2) { x++; path[len++] = (uint8_t)(y * N + x); }
        path[len++] = (uint8_t)tgt;
    }

    for (int i = 0; i < N * N; i++)
        set_tile(i, T_NONE, 0, false);
    set_tile(src, T_SOURCE, 0, false);
    set_tile(tgt, T_TARGET, 0, false);

    int nboost = 1 + stage / 2, bi[3] = { -1, -1, -1 };
    if (nboost > 3) nboost = 3;
    if (len > 4)
        for (int b = 0; b < nboost; b++)
            bi[b] = 2 + (int)(((float)b + 0.5f) / (float)nboost * (float)(len - 4));

    for (int i = 1; i < len - 1; i++) {
        int d1 = dir_between(path[i], path[i - 1]), d2 = dir_between(path[i], path[i + 1]);
        int type = OPP(d1) == d2 ? T_STRAIGHT : T_CORNER;
        if (type == T_STRAIGHT && sp_rndf() < 0.20f)
            type = T_CROSS;
        set_tile(path[i], type, type == T_CROSS ? 0 : sp_rnd(4), i == bi[0] || i == bi[1] || i == bi[2]);
    }

    int cap = (int)((float)(stage - 1) * 0.9f), blocks = 0;
    if (cap > N - 2) cap = N - 2;
    static const uint8_t pool[6] = { T_STRAIGHT, T_STRAIGHT, T_CORNER, T_CORNER, T_CORNER, T_CROSS };
    for (int i = 0; i < N * N; i++) {
        if (tiles[i].type != T_NONE)
            continue;
        int x = i % N;
        if (blocks < cap && x > 0 && x < N - 1 && sp_rndf() < 0.14f) {
            set_tile(i, T_BLOCK, 0, false);
            blocks++;
        } else {
            int t = pool[sp_rnd(6)];
            set_tile(i, t, t == T_CROSS ? 0 : sp_rnd(4), false);
        }
    }

    prep = PREP[md] - (float)(stage - 1) * 0.35f;
    if (prep < 3.2f) prep = 3.2f;
    surge = false;
    mult = 1;
    live_count = 1;
    tiles[src].flags |= F_LIVE;
    hx = 0; hy = src_y; hout = 1; hprog = 1; hflow = -1;
    prev_tile = -1;
    cur_x = 1; cur_y = src_y;
    state = ST_PREP;
    serial++;
}

/* ---- the current -------------------------------------------------------------- */
static int dead_x, dead_y;

static void short_circuit(void)
{
    state = ST_FAIL;
    state_t = 1.45f;
    surge = false;
    spawn_sparks(cx_of(dead_x), cy_of(dead_y), RGB(120, 190, 255), 32, 150);   /* water sprays */
    shake = 9;
    flash = 0.48f; flash_col = RGB(60, 110, 255);
    sp_snd_flush();
    snd_burst();
}

/* the head has crossed its tile: into the next. 0 on, 1 won, 2 dead */
static int advance(void)
{
    int nx = hx + DX[hout], ny = hy + DY[hout], in = OPP(hout);
    if (nx < 0 || nx >= N || ny < 0 || ny >= N) {
        dead_x = hx; dead_y = hy;
        return 2;
    }
    tile_t *t = &tiles[ny * N + nx];
    int mask = rot_mask(PORTS[t->type], t->rot);
    int px = cx_of(nx), py = cy_of(ny);
    dead_x = nx; dead_y = ny;
    if (!((mask >> in) & 1))
        return 2;

    if (t->type == T_TARGET) {
        t->flags |= F_LIVE;
        t->flow[0].in = (int8_t)in; t->flow[0].out = -1; t->flow[0].p = 1;
        t->nflow = 1;
        state = ST_WIN;
        state_t = 1.65f;
        surge = false;
        add_score((500 + stage * 150) * mult, px, py - 10, SP_GREEN);
        spawn_sparks(px, py, RGB(255, 236, 120), 30, 145);      /* pollen */
        flash = 0.36f; flash_col = SP_GREEN;
        shake = 5;
        sp_snd_flush();
        snd_bloom();
        return 1;
    }

    bool crossover = false;
    if (t->type == T_CROSS) {
        int ax = (in == 0 || in == 2) ? F_AXV : F_AXH;
        if (t->flags & ax)
            return 2;
        if (t->flags & (F_AXH | F_AXV))
            crossover = true;
        t->flags |= (uint8_t)ax;
    } else if (t->flags & F_LIVE) {
        return 2;
    }

    int out = -1;
    if (t->type == T_CROSS) {
        out = OPP(in);
    } else {
        for (int d = 0; d < 4 && out < 0; d++)
            if (d != in && ((mask >> d) & 1))
                out = d;
    }
    if (out < 0 || t->nflow >= 2)
        return 2;

    t->flags |= F_LIVE;
    t->off = 0;
    t->flow[t->nflow].in = (int8_t)in;
    t->flow[t->nflow].out = (int8_t)out;
    t->flow[t->nflow].p = 0;
    prev_tile = hy * N + hx;
    hx = nx; hy = ny; hout = out; hprog = 0; hflow = t->nflow++;
    live_count++;

    if (crossover) {
        spawn_sparks(px, py, RGB(196, 232, 255), 20, 120);
        snd_valve();
        add_score(300 * mult, px, py - 9, RGB(89, 240, 255));
        popup(px, py + 6, "CROSSOVER!", RGB(89, 240, 255), 1.0f);
    } else if ((t->flags & F_BOOST) && !(t->flags & F_USED)) {
        t->flags |= F_USED;
        mult = mult * 2 > 8 ? 8 : mult * 2;
        spawn_sparks(px, py, SP_GOLD, 22, 125);
        snd_valve();
        add_score(250 * mult, px, py - 9, SP_GOLD);
        popup(px, py + 6, sp_fmt("X%d VALVE!", mult), SP_GOLD, 1.0f);
    } else {
        spawn_sparks(px, py, RGB(150, 206, 255), 6, 62);
        snd_drop(360u + (unsigned)(live_count > 20 ? 20 : live_count) * 24u);
        pts += 50 * mult;
    }
    return 0;
}

/* ---- start, update ------------------------------------------------------------ */
static void start(int mode)
{
    md = sp_clampi(mode, 0, 2);
    N = 6 + md;
    cell = CELL[md];
    bx = (SP_W - N * cell) / 2;
    by = 45 + (198 - N * cell) / 2;
    sparks = sp_alloc(NSPARK * sizeof(spark_t));
    memset(popups, 0, sizeof popups);
    for (int i = 0; i < NMOTE; i++) {
        motes[i].x = sp_rndf() * SP_W; motes[i].y = sp_rndf() * SP_H;
        motes[i].vx = (sp_rndf() - 0.5f) * 4.5f;
        motes[i].vy = -1.6f - sp_rndf() * 4.5f;
        motes[i].ph = sp_rndf() * SP_TAU;
    }
    pts = 0; stage = 1; lives = 3;
    gtime = 0; shake = 0; flash = 0; shx = shy = 0;
    over = false;
    intro = 1.1f;
    set_theme_cols(md);
    pw = cell >= 28 ? 4 : 3;
    sp_voice(SP_WV_TRI);
    generate();
    sp_sweep(500, 1000, 50); sp_quiet(50); sp_sweep(700, 1400, 60);     /* drip, drip */
}

static void rotate(int dir)
{
    tile_t *t = &tiles[cur_y * N + cur_x];
    if ((t->flags & F_LIVE) || t->type > T_CORNER) {
        snd_stuck();                            /* fixed: cannot be turned */
        return;
    }
    t->rot = (uint8_t)((t->rot + dir) & 3);
    t->off += dir == 1 ? -SP_PI / 2 : SP_PI / 2;
    snd_turn();
    spawn_sparks(cx_of(cur_x), cy_of(cur_y), BRASS_LT, 6, 56);      /* brass glint sparks */
}

static bool update(const sp_in_t *in, float dt)
{
    gtime += dt;
    if (intro > 0) intro -= dt;
    if (shake > 0) {
        shake -= dt * 18;
        if (shake < 0) shake = 0;
        int s = (int)shake;
        shx = s ? sp_rnd(s + 1) - s / 2 : 0;
        shy = s ? sp_rnd(s + 1) - s / 2 : 0;
    } else {
        shx = shy = 0;
    }
    if (flash > 0) flash -= dt * 1.9f;

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -4) { m->y = SP_H + 4; m->x = sp_rndf() * SP_W; }
        if (m->x < -4) m->x = SP_W + 4; else if (m->x > SP_W + 4) m->x = -4;
    }
    float ease = dt * 18 > 1 ? 1 : dt * 18;
    for (int i = 0; i < N * N; i++) {
        tile_t *t = &tiles[i];
        if (t->off != 0) {
            t->off -= t->off * ease;
            if (fabsf(t->off) < 0.02f) t->off = 0;
        }
    }
    if (sparks) {
        float damp = 1 - 4.35f * dt;
        if (damp < 0) damp = 0;
        for (int i = 0; i < NSPARK; i++) {
            spark_t *s = &sparks[i];
            if (s->life <= 0) continue;
            s->x += s->vx * dt; s->y += s->vy * dt;
            s->vx *= damp; s->vy *= damp;
            s->life -= dt;
        }
    }
    for (int i = 0; i < NPOPUP; i++)
        if (popups[i].life > 0) {
            popups[i].y -= dt * 21;
            popups[i].life -= dt;
        }

    if (state == ST_PREP || state == ST_FLOW) {
        if (in->repeat & SP_LEFT)  { if (cur_x > 0) cur_x--; }
        if (in->repeat & SP_RIGHT) { if (cur_x < N - 1) cur_x++; }
        if (in->repeat & SP_UP)    { if (cur_y > 0) cur_y--; }
        if (in->repeat & SP_DOWN)  { if (cur_y < N - 1) cur_y++; }
        if (in->pressed & SP_B) rotate(1);
        if (in->pressed & SP_C) rotate(3);
        if (in->pressed & SP_A) {
            surge = !surge;
            snd_rush();
        }
    }

    if (state == ST_PREP) {
        prep -= dt * (surge ? 6 : 1);
        if (prep <= 0) {
            prep = 0;
            state = ST_FLOW;
            if (advance() == 2)
                short_circuit();
        }
    } else if (state == ST_FLOW) {
        float rate = (RATE[md] + (float)(stage - 1) * 0.045f) * (surge ? 4.2f : 1.0f);
        hprog += rate * dt;
        if (hprog > 1) hprog = 1;
        if (hflow >= 0)
            tiles[hy * N + hx].flow[hflow].p = hprog;
        if (hprog >= 1 && advance() == 2)
            short_circuit();
    } else if (state == ST_WIN) {
        state_t -= dt;
        if (state_t <= 0) {
            stage++;
            generate();
        }
    } else if (!over) {
        state_t -= dt;
        if (state_t <= 0) {
            if (--lives <= 0) {
                lives = 0;
                over = true;
                snd_drain();
                return false;
            }
            generate();
        }
    }
    return true;
}

/* ---- drawing ------------------------------------------------------------------ */
/* 3D cylindrical shaded copper/brass pipe arm from tile center (x0,y0) to edge
 * (x1,y1), with multi-tone metallic shading & flanged brass collar ring at the joint */
static void arm(int x0, int y0, int x1, int y1)
{
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1;
    int w = abs(x1 - x0) + 1, h = abs(y1 - y0) + 1;
    px_t sheen = sp_mix(c_cu_lt, SP_WHITE, 110);
    if (w > h) {
        /* cylindrical horizontal pipe: shadow rim -> dark -> mid -> highlight -> specular */
        sp_fill(x, y - pw, w, 2 * pw + 1, c_cu_rim);
        sp_fill(x, y - pw + 1, w, 2 * pw - 1, c_cu_dk);
        sp_fill(x, y - pw + 1, w, pw + 1, c_cu);
        sp_fill(x, y - pw + 1, w, 2, c_cu_lt);
        if (pw >= 4)
            sp_fill(x, y - pw + 2, w, 1, sheen);
        /* flanged brass collar ring at tile connection */
        int fx = x1 > x0 ? x1 - 3 : x1;
        sp_fill(fx, y - pw - 2, 4, 2 * pw + 5, c_cu_rim);
        sp_fill(fx + 1, y - pw - 1, 2, 2 * pw + 3, BRASS);
        sp_fill(fx + 1, y - pw - 1, 1, pw + 1, BRASS_LT);
        sp_px(fx + 2, y - pw, c_cu_rim);
        sp_px(fx + 2, y + pw, c_cu_rim);
    } else {
        /* cylindrical vertical pipe */
        sp_fill(x - pw, y, 2 * pw + 1, h, c_cu_rim);
        sp_fill(x - pw + 1, y, 2 * pw - 1, h, c_cu_dk);
        sp_fill(x - pw + 1, y, pw + 1, h, c_cu);
        sp_fill(x - pw + 1, y, 2, h, c_cu_lt);
        if (pw >= 4)
            sp_fill(x - pw + 2, y, 1, h, sheen);
        /* flanged brass collar ring */
        int fy = y1 > y0 ? y1 - 3 : y1;
        sp_fill(x - pw - 2, fy, 2 * pw + 5, 4, c_cu_rim);
        sp_fill(x - pw - 1, fy + 1, 2 * pw + 3, 2, BRASS);
        sp_fill(x - pw - 1, fy + 1, pw + 1, 1, BRASS_LT);
        sp_px(x - pw, fy + 2, c_cu_rim);
        sp_px(x + pw, fy + 2, c_cu_rim);
    }
}

/* sculpted cylindrical coupling hub in the center of a tile */
static void hub(int cx, int cy)
{
    sp_disc(cx, cy, pw + 1, c_cu_rim);
    sp_disc(cx, cy, pw, c_cu_dk);
    sp_disc(cx - 1, cy - 1, pw - 1 > 1 ? pw - 1 : 1, c_cu);
    sp_fill(cx - pw / 2, cy - pw / 2, 2, 2, c_cu_lt);
    sp_px(cx - pw / 2, cy - pw / 2, sp_mix(c_cu_lt, SP_WHITE, 140));
}

/* pressurized cyan-blue water rushing through a glass-gauge cutaway pipe core,
 * preserving the outer metallic copper/brass cylinder edges */
static void wet(int x0, int y0, int x1, int y1, px_t c)
{
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1;
    int w = abs(x1 - x0) + 1, h = abs(y1 - y0) + 1;
    if (w == 1 && h == 1)
        return;
    int ph = (int)(gtime * 42.0f) & 7;
    px_t core = sp_mix(c, WATER_LT, 90);
    if (w > h) {
        if (pw >= 4) {
            sp_fill(x, y - 2, w, 5, WATER_DK);
            sp_fill(x, y - 1, w, 3, c);
            sp_fill(x, y - 1, w, 1, core);
        } else {
            sp_fill(x, y - 1, w, 3, c);
            sp_fill(x, y - 1, w, 1, core);
            sp_fill(x, y + 2, w, 1, WATER_DK);
        }
        for (int k = ph; k < w - 2; k += 8) {
            int sx = x1 > x0 ? x0 + k : x0 - k - 2;
            sp_fill(sx, y, 3, 1, WATER_LT);
            sp_px(sx + 1, y - 1, SP_WHITE);
        }
    } else {
        if (pw >= 4) {
            sp_fill(x - 2, y, 5, h, WATER_DK);
            sp_fill(x - 1, y, 3, h, c);
            sp_fill(x - 1, y, 1, h, core);
        } else {
            sp_fill(x - 1, y, 3, h, c);
            sp_fill(x - 1, y, 1, h, core);
            sp_fill(x + 2, y, 1, h, WATER_DK);
        }
        for (int k = ph; k < h - 2; k += 8) {
            int sy = y1 > y0 ? y0 + k : y0 - k - 2;
            sp_fill(x, sy, 1, 3, WATER_LT);
            sp_px(x - 1, sy + 1, SP_WHITE);
        }
    }
}

static void tiny_x2(int cx, int cy, px_t c)
{
    static const uint8_t g[5] = { 0x06, 0x51, 0x22, 0x54, 0x07 };   /* "x2", 3 + 1 + 3 wide */
    for (int r = 0; r < 5; r++)
        for (int b = 0; b < 7; b++)
            if ((g[r] >> (6 - b)) & 1)
                sp_px(cx - 3 + b, cy - 2 + r, c);
}

/* detailed crimson/emerald-rimmed spoked brass valve wheel */
static void wheel(int cx, int cy, int r, float ang, px_t rim, px_t dk)
{
    sp_disc_add(cx, cy, r + 2, sp_scale(rim, 34));
    sp_circle(cx, cy, r + 1, dk);
    sp_circle(cx, cy, r, rim);
    sp_circle(cx, cy, r - 1, sp_mix(rim, SP_WHITE, 75));
    for (int k = 0; k < 4; k++) {
        float a = ang + (float)k * (SP_PI * 0.25f);
        int dx = (int)(sp_cos(a) * (float)(r - 1)), dy = (int)(sp_sin(a) * (float)(r - 1));
        sp_line(cx - dx, cy - dy, cx + dx, cy + dy, (k & 1) ? BRASS_DK : BRASS);
    }
}

/* ornate brass cistern / turbine basin exit: glows & spins when water arrives */
static void cistern(int cx, int cy, int r, bool live, float t)
{
    /* outer brass basin bezel */
    sp_disc(cx, cy, r + 1, IRON_DK);
    sp_disc(cx, cy, r, BRASS_DK);
    sp_circle(cx, cy, r, BRASS);
    sp_circle(cx, cy, r - 1, BRASS_LT);
    int ir = r - 2;
    if (ir < 3) ir = 3;
    if (live) {
        sp_ellipse_add(cx, cy, r + 4, r + 4, RGB(18, 70, 96));
        sp_disc(cx, cy, ir, WATER_DK);
        sp_disc(cx, cy, ir - 1, WATER);
        /* swirling animated water highlight ring */
        float ang = t * 5.2f;
        for (int k = 0; k < 6; k++) {
            float a = ang + (float)k * (SP_TAU / 6.0f);
            int dx = (int)(sp_cos(a) * (float)(ir - 1));
            int dy = (int)(sp_sin(a) * (float)(ir - 1));
            sp_line(cx, cy, cx + dx, cy + dy, (k & 1) ? BRASS_LT : WATER_LT);
        }
        sp_disc(cx, cy, 3, BRASS_DK);
        sp_disc(cx, cy, 2, BRASS_LT);
        sp_px(cx - 1, cy - 1, SP_WHITE);
    } else {
        /* dry recessed dark turbine chamber waiting for pressure */
        sp_disc(cx, cy, ir, IRON_DK);
        float ang = 0.4f + 0.08f * sp_sin(t * 1.5f);
        for (int k = 0; k < 6; k++) {
            float a = ang + (float)k * (SP_TAU / 6.0f);
            int dx = (int)(sp_cos(a) * (float)(ir - 1));
            int dy = (int)(sp_sin(a) * (float)(ir - 1));
            sp_line(cx, cy, cx + dx, cy + dy, (k & 1) ? BRASS_DK : BRASS);
        }
        sp_disc(cx, cy, 3, IRON_DK);
        sp_disc(cx, cy, 2, BRASS);
    }
    /* four rim bolts around cistern bezel */
    for (int k = 0; k < 4; k++) {
        float a = 0.785f + (float)k * (SP_PI * 0.5f);
        sp_px(cx + (int)(sp_cos(a) * (float)(r - 1)), cy + (int)(sp_sin(a) * (float)(r - 1)), IRON_DK);
    }
}

/* ornate brass inlet manifold with live pressure gauge dial */
static void manifold(int cx, int cy, int r, bool on, float t)
{
    sp_disc(cx, cy, r + 1, IRON_DK);
    sp_disc(cx, cy, r, BRASS_DK);
    sp_circle(cx, cy, r, BRASS_LT);
    int ir = r - 2;
    if (ir < 3) ir = 3;
    /* ivory pressure gauge face with brass bezel & live needle */
    sp_disc(cx, cy, ir, RGB(238, 234, 218));
    sp_circle(cx, cy, ir, BRASS_DK);
    /* gauge scale ticks */
    sp_px(cx - ir + 2, cy, IRON_DK);
    sp_px(cx + ir - 2, cy, RGB(210, 42, 42));
    sp_px(cx, cy - ir + 2, IRON_DK);
    /* needle sweeps up under pressure */
    float ang = on ? (-0.7f + 0.25f * sp_sin(t * 11.0f)) : (-2.3f + 0.12f * sp_sin(t * 3.0f));
    int nx = cx + (int)(sp_cos(ang) * (float)(ir - 1));
    int ny = cy + (int)(sp_sin(ang) * (float)(ir - 1));
    sp_line(cx, cy, nx, ny, RGB(216, 36, 40));
    sp_disc(cx, cy, 2, IRON_DK);
    sp_px(cx, cy, BRASS_LT);
    sp_px(cx - ir / 2, cy - ir / 2, SP_WHITE);
}

static void draw_flow(const tile_t *t, int f, int cx, int cy, int half, bool tip, px_t wc)
{
    float p = t->flow[f].p;
    int in = t->flow[f].in, out = t->flow[f].out;
    int ex = DX[in] * half, ey = DY[in] * half;
    float p1 = p * 2 > 1 ? 1 : p * 2;
    int mx = cx + ex - (int)((float)ex * p1), my = cy + ey - (int)((float)ey * p1);
    wet(cx + ex, cy + ey, mx, my, wc);
    int tx = mx, ty = my;
    if (p > 0.5f && out >= 0) {
        float p2 = (p - 0.5f) * 2;
        tx = cx + (int)((float)(DX[out] * half) * p2);
        ty = cy + (int)((float)(DY[out] * half) * p2);
        wet(cx, cy, tx, ty, wc);
    }
    if (tip) {
        sp_disc_add(tx, ty, pw + 1, RGB(24, 64, 96));
        sp_disc(tx, ty, pw >= 4 ? 3 : 2, WATER_LT);
        sp_px(tx - 1, ty - 1, SP_WHITE);
    }
}

static void draw_tile(int gx, int gy)
{
    int i = gy * N + gx;
    const tile_t *t = &tiles[i];
    int x0 = bx + shx + gx * cell, y0 = by + shy + gy * cell;
    int half = cell / 2, cx = x0 + half, cy = y0 + half, L = half - 1;
    bool live = t->flags & F_LIVE;
    int s = cell - 1;
    px_t wc = state == ST_WIN ? RGB(96, 224, 255) : WATER;

    /* recessed technical tile bed with subtle blueprint crosshair */
    px_t tbg = live && t->type != T_SOURCE && t->type != T_TARGET ? c_wet : c_tile;
    sp_fill(x0 + 1, y0 + 1, s - 1, s - 1, tbg);
    sp_fill(x0 + 1, y0 + 1, s - 1, 1, c_tile_dk);
    sp_fill(x0 + 1, y0 + 1, 1, s - 1, c_tile_dk);
    sp_fill(x0 + 1, y0 + s - 1, s - 1, 1, sp_mix(tbg, c_grid, 70));
    sp_fill(x0 + s - 1, y0 + 1, 1, s - 1, sp_mix(tbg, c_grid, 70));
    if (live && t->type != T_SOURCE && t->type != T_TARGET)
        sp_frame(x0 + 2, y0 + 2, s - 3, s - 3, sp_mix(c_wet, WATER, 70));
    else
        sp_px(cx, cy, c_grid);

    if (t->type == T_BLOCK) {
        /* bolted cast-iron bulkhead plate */
        sp_bevel(x0 + 2, y0 + 2, s - 3, s - 3, IRON, 85);
        sp_frame(x0 + 4, y0 + 4, s - 7, s - 7, IRON_DK);
        sp_line(x0 + 5, y0 + 5, x0 + s - 5, y0 + s - 5, IRON_DK);
        sp_line(x0 + s - 5, y0 + 5, x0 + 5, y0 + s - 5, IRON_DK);
        sp_line(x0 + 5, y0 + 6, x0 + s - 6, y0 + s - 5, sp_mix(IRON, SP_WHITE, 50));
        int o = 4;
        sp_fill(x0 + o, y0 + o, 2, 2, BRASS);
        sp_fill(x0 + s - o - 2, y0 + o, 2, 2, BRASS);
        sp_fill(x0 + o, y0 + s - o - 2, 2, 2, BRASS);
        sp_fill(x0 + s - o - 2, y0 + s - o - 2, 2, 2, BRASS);
        return;
    }

    if (t->type == T_SOURCE || t->type == T_TARGET) {
        px_t fc = t->type == T_SOURCE ? WATER : BRASS_LT;
        sp_frame(x0 + 1, y0 + 1, s - 1, s - 1, fc);
        sp_frame(x0 + 2, y0 + 2, s - 3, s - 3, sp_mix(c_tile, fc, 110));
    }

    if (t->type == T_CROSS) {
        /* vertical pipe passes beneath the horizontal bridge pipe */
        arm(cx, cy, cx, cy - L);
        arm(cx, cy, cx, cy + L);
        for (int f = 0; f < t->nflow; f++)
            if (!(t->flow[f].in & 1))
                draw_flow(t, f, cx, cy, half, state == ST_FLOW && gx == hx && gy == hy && f == hflow, wc);
        /* drop shadow of horizontal pipe over vertical pipe */
        sp_fill(cx - pw - 2, cy + pw + 1, 2 * pw + 5, 2, c_cu_rim);
        arm(cx, cy, cx - L, cy);
        arm(cx, cy, cx + L, cy);
        /* riveted bridge brackets */
        sp_fill(cx - pw - 3, cy - pw - 1, 2, 2 * pw + 3, BRASS_DK);
        sp_fill(cx - pw - 2, cy - pw, 1, 2 * pw + 1, BRASS_LT);
        sp_fill(cx + pw + 2, cy - pw - 1, 2, 2 * pw + 3, BRASS_DK);
        sp_fill(cx + pw + 2, cy - pw, 1, 2 * pw + 1, BRASS_LT);
        for (int f = 0; f < t->nflow; f++)
            if (t->flow[f].in & 1)
                draw_flow(t, f, cx, cy, half, state == ST_FLOW && gx == hx && gy == hy && f == hflow, wc);
    } else if (t->type == T_STRAIGHT || t->type == T_CORNER) {
        int base = PORTS[t->type];
        if (t->off == 0) {
            int m = rot_mask(base, t->rot);
            for (int d = 0; d < 4; d++)
                if ((m >> d) & 1)
                    arm(cx, cy, cx + DX[d] * L, cy + DY[d] * L);
        } else {                                /* turning: slanted shaded pipes */
            float a = (float)t->rot * (SP_PI / 2) + t->off;
            for (int pass = 0; pass < 3; pass++)
                for (int d = 0; d < 4; d++) {
                    if (!((base >> d) & 1))
                        continue;
                    float th = a + (float)d * (SP_PI / 2);
                    int ex = cx + (int)floorf(sp_sin(th) * (float)L + 0.5f);
                    int ey = cy - (int)floorf(sp_cos(th) * (float)L + 0.5f);
                    int k0 = pass == 0 ? pw : pass == 1 ? pw - 1 : 1;
                    px_t pc = pass == 0 ? c_cu_rim : pass == 1 ? c_cu : c_cu_lt;
                    for (int k = -k0; k <= k0; k++) {
                        sp_line(cx + k, cy, ex + k, ey, pc);
                        sp_line(cx, cy + k, ex, ey + k, pc);
                    }
                }
        }
        hub(cx, cy);
        for (int f = 0; f < t->nflow; f++)
            draw_flow(t, f, cx, cy, half, state == ST_FLOW && gx == hx && gy == hy && f == hflow, wc);
    }

    if (t->flags & F_BOOST) {
        /* crimson-rimmed spoked brass multiplier valve wheel */
        bool used = t->flags & F_USED;
        int br = cell * 33 / 100;
        if (br < 7) br = 7;
        wheel(cx, cy, br, used ? gtime * 5.2f : (float)i * 0.7f,
              used ? RGB(64, 224, 134) : RGB(224, 48, 52),
              used ? RGB(14, 72, 38) : RGB(94, 14, 18));
        sp_disc(cx, cy, 5, IRON_DK);
        sp_disc(cx, cy, 4, used ? RGB(196, 255, 214) : BRASS_LT);
        tiny_x2(cx, cy, IRON_DK);
    }

    if (t->type == T_SOURCE) {
        bool on = state == ST_FLOW || state == ST_WIN;
        arm(cx, cy, cx + L, cy);
        if (on)
            wet(cx, cy, cx + half, cy, wc);
        int r = cell * 36 / 100;
        if (r < 7) r = 7;
        manifold(cx, cy, r, on, gtime);
    } else if (t->type == T_TARGET) {
        arm(cx, cy, cx - L, cy);
        if (live)
            wet(cx - half, cy, cx, cy, wc);
        int r = cell * 38 / 100;
        if (r < 7) r = 7;
        cistern(cx, cy, r, live, gtime);
    }
}

/* technical blueprint / brass workshop background grid */
static void draw_blueprint_bg(int x0, int y0, int w, int h)
{
    sp_vgrad(x0, y0, w, h, c_bg_top, c_bg_bot);
    px_t g_maj = c_grid;
    px_t g_min = sp_mix(c_bg_top, c_grid, 90);
    for (int x = x0 + 8; x < x0 + w; x += 16)
        sp_fill(x, y0, 1, h, ((x - x0) % 32 == 8) ? g_maj : g_min);
    for (int y = y0 + 8; y < y0 + h; y += 16)
        sp_fill(x0, y, w, 1, ((y - y0) % 32 == 8) ? g_maj : g_min);
    /* crisp blueprint intersection ticks */
    for (int y = y0 + 8; y < y0 + h; y += 32)
        for (int x = x0 + 8; x < x0 + w; x += 32)
            sp_px_add(x, y, sp_scale(c_frame_lt, 70));
}

/* ornate beveled brass-and-iron workshop border with corner & edge rivets */
static void draw_brass_frame(int fx, int fy, int fw, int fh)
{
    /* soft drop shadow beneath frame */
    sp_dim_rect(fx + 3, fy + 3, fw, fh, 120);
    /* outer iron casing -> beveled burnished brass -> inner iron recess */
    sp_fill(fx, fy, fw, fh, IRON_DK);
    sp_bevel(fx + 1, fy + 1, fw - 2, fh - 2, c_frame, 95);
    sp_fill(fx + 2, fy + 2, fw - 4, 1, c_frame_lt);
    sp_fill(fx + 2, fy + 2, 1, fh - 4, c_frame_lt);
    sp_frame(fx + 4, fy + 4, fw - 8, fh - 8, c_frame_dk);
    sp_frame(fx + 5, fy + 5, fw - 10, fh - 10, IRON_DK);
    /* ornate brass rivets in corners and midpoints */
    static const int8_t RV[8][2] = {
        { 0, 0 }, { 2, 0 }, { 0, 2 }, { 2, 2 },
        { 1, 0 }, { 1, 2 }, { 0, 1 }, { 2, 1 },
    };
    for (int k = 0; k < 8; k++) {
        int rx = fx + (RV[k][0] == 0 ? 3 : RV[k][0] == 1 ? fw / 2 : fw - 4);
        int ry = fy + (RV[k][1] == 0 ? 3 : RV[k][1] == 1 ? fh / 2 : fh - 4);
        sp_fill(rx - 1, ry - 1, 3, 3, IRON_DK);
        sp_fill(rx - 1, ry - 1, 2, 2, c_frame_lt);
        sp_px(rx - 1, ry - 1, SP_WHITE);
    }
}

static void draw(void)
{
    draw_blueprint_bg(0, 0, SP_W, SP_H);

    /* subtle rising steam / condensation motes */
    for (int i = 0; i < NMOTE; i++) {
        int x = (int)motes[i].x, y = (int)motes[i].y;
        int tw = (int)(55.0f + 45.0f * sp_sin(gtime * 2.4f + motes[i].ph));
        sp_px_add(x, y, sp_scale(sp_th.bright, tw));
        if ((i & 3) == 0)
            sp_px_add(x + 1, y, sp_scale(sp_th.accent, tw / 2));
    }

    sp_hud_row("SCORE", sp_fmt("%d", (int)pts), "STAGE", sp_fmt("%d", stage), "RESERVE", "");
    for (int i = 0; i < lives; i++) {
        int x = 170 + i * 15, y = 30;
        sp_disc(x, y + 1, 3, WATER);
        sp_tri(x - 2, y - 1, x + 2, y - 1, x, y - 5, WATER);
        sp_px(x - 1, y, WATER_LT);
    }

    /* ornate beveled brass-and-iron pipework table */
    int bs = N * cell, fx = bx + shx - 6, fy = by + shy - 6, fs = bs + 12;
    draw_brass_frame(fx, fy, fs, fs);
    sp_fill(bx + shx, by + shy, bs, bs, c_tile_dk);

    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
            draw_tile(x, y);

    /* crisp glowing brass-and-cyan selection cursor */
    if (state == ST_PREP || state == ST_FLOW) {
        const tile_t *t = &tiles[cur_y * N + cur_x];
        bool can = !(t->flags & F_LIVE) && t->type <= T_CORNER;
        int k = 160 + (int)(90 * sp_sin(gtime * 9.0f));
        px_t c = can ? sp_mix(BRASS_LT, WATER_LT, k / 2) : sp_scale(RGB(170, 180, 198), k);
        px_t c2 = can ? WATER : RGB(110, 120, 140);
        int x0 = bx + shx + cur_x * cell, y0 = by + shy + cur_y * cell;
        int x1 = x0 + cell - 1, y1 = y0 + cell - 1, arm_l = cell / 3;
        sp_frame(x0, y0, cell, cell, sp_scale(c2, 170));
        /* crisp brass-and-cyan corner brackets */
        for (int b = 0; b < 2; b++) {
            sp_fill(x0 - b, y0 - b, arm_l, 1, c);           sp_fill(x0 - b, y0 - b, 1, arm_l, c);
            sp_fill(x1 - arm_l + 1 + b, y0 - b, arm_l, 1, c); sp_fill(x1 + b, y0 - b, 1, arm_l, c);
            sp_fill(x0 - b, y1 + b, arm_l, 1, c);           sp_fill(x0 - b, y1 - arm_l + 1 + b, 1, arm_l, c);
            sp_fill(x1 - arm_l + 1 + b, y1 + b, arm_l, 1, c); sp_fill(x1 + b, y1 - arm_l + 1 + b, 1, arm_l, c);
        }
    }

    if (sparks)
        for (int i = 0; i < NSPARK; i++) {
            const spark_t *s = &sparks[i];
            if (s->life <= 0) continue;
            int x = (int)s->x + shx, y = (int)s->y + shy;
            if (s->big && s->life > 0.12f) sp_fill(x, y, 2, 2, s->col);
            else sp_px(x, y, s->col);
        }
    for (int i = 0; i < NPOPUP; i++) {
        const popup_t *p = &popups[i];
        if (p->life <= 0) continue;
        int a = (int)(p->life / p->max * 1.4f * 256);
        int w = sp_text_w(SP_F_S, p->text);
        sp_fill((int)p->x - w / 2 - 3, (int)p->y - 1, w + 6, sp_text_h(SP_F_S) + 2, sp_th.bg);
        sp_text_c(SP_F_S, (int)p->x, (int)p->y, p->text, sp_scale(p->col, a > 256 ? 256 : a));
    }

    /* below: pressure status & rush valve */
    const char *msg;
    px_t mc;
    if (state == ST_PREP) {
        int ds = (int)(prep * 10 + 0.5f);
        msg = sp_fmt("PRESSURE %d.%ds", ds / 10, ds % 10);
        mc = prep < 2 ? SP_GOLD : SP_TEXT;
    } else if (state == ST_FLOW) {
        msg = mult > 1 ? sp_fmt("FLOWING  X%d", mult) : "WATER FLOWING";
        mc = mult > 1 ? SP_GOLD : sp_th.bright;
    } else if (state == ST_WIN) {
        msg = "CISTERN FULL!"; mc = SP_GREEN;
    } else {
        msg = "PIPE BURST!"; mc = RGB(255, 110, 110);
    }
    sp_banner(86, 251, msg, mc);
    if (surge) {
        sp_box_full(163, 251, 56, 21, WATER_LT);
        sp_text_ink(SP_F_S, 174, 256, "A:RUSH", RGB(8, 20, 50));
    } else {
        sp_box(163, 251, 56, 21, WATER);
        sp_text(SP_F_S, 174, 256, "A:RUSH", WATER_LT);
    }

    if (intro > 0 && state == ST_PREP && stage == 1)
        sp_banner(SP_W / 2, by + bs / 2 - 10, "LINK INLET TO CISTERN", sp_th.bright);

    if (flash > 0.02f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash * 150)));
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "PRESSURE LOST"; }

static void icon(int cx, int cy, float t)
{
    static const int8_t pt[8][2] = {
        { -76, 12 }, { -40, 12 }, { -40, -22 }, { -2, -22 }, { -2, 22 }, { 36, 22 }, { 36, -8 }, { 74, -8 },
    };
    int mode = 0;
    for (int m = 1; m < 3; m++)
        if (sp_th.accent == RGB(pal[m].accent[0], pal[m].accent[1], pal[m].accent[2]))
            mode = m;
    set_theme_cols(mode);
    gtime = t;
    pw = 4;

    draw_blueprint_bg(cx - 100, cy - 50, 200, 100);
    draw_brass_frame(cx - 94, cy - 44, 188, 88);
    sp_fill(cx - 88, cy - 38, 176, 76, c_tile);
    /* recessed blueprint tiles inside frame */
    for (int gx = cx - 88; gx < cx + 88; gx += 22)
        sp_fill(gx, cy - 38, 1, 76, c_tile_dk);
    for (int gy = cy - 38; gy < cy + 38; gy += 19)
        sp_fill(cx - 88, gy, 176, 1, c_tile_dk);

    float seg[7], total = 0;
    for (int i = 0; i < 7; i++) {
        seg[i] = (float)(abs(pt[i + 1][0] - pt[i][0]) + abs(pt[i + 1][1] - pt[i][1]));
        total += seg[i];
    }
    float ph = t * 0.45f;
    ph -= floorf(ph);
    float run = ph * 1.35f * total;
    bool done = run >= total;
    for (int i = 0; i < 7; i++)
        arm(cx + pt[i][0], cy + pt[i][1], cx + pt[i + 1][0], cy + pt[i + 1][1]);
    for (int i = 1; i < 7; i++)
        hub(cx + pt[i][0], cy + pt[i][1]);
    for (int i = 0; i < 7 && run > 0; i++) {
        int x0 = cx + pt[i][0], y0 = cy + pt[i][1], x1 = cx + pt[i + 1][0], y1 = cy + pt[i + 1][1];
        float f = run >= seg[i] ? 1 : run / seg[i];
        int mx = x0 + (int)((float)(x1 - x0) * f), my = y0 + (int)((float)(y1 - y0) * f);
        wet(x0, y0, mx, my, WATER);
        if (f < 1) {
            sp_disc_add(mx, my, 5, RGB(20, 60, 90));
            sp_disc(mx, my, 3, WATER_LT);
        }
        run -= seg[i];
    }
    /* crimson-rimmed brass valve wheel, pressure-gauge manifold, brass turbine cistern */
    wheel(cx - 2, cy + 2, 9, done ? t * 5.0f : 0.4f,
          done ? RGB(64, 224, 134) : RGB(224, 48, 52),
          done ? RGB(14, 72, 38) : RGB(94, 14, 18));
    sp_disc(cx - 2, cy + 2, 4, IRON_DK);
    sp_disc(cx - 2, cy + 2, 3, BRASS_LT);
    manifold(cx - 76, cy + 12, 10, true, t);
    cistern(cx + 74, cy - 8, 12, done, t);
}

/* Parade mascot: gleaming brass pipe-valve / steam-water wheel rolling right
 * with splashing cyan water droplets. Own colours only (no sp_th). */
static void mascot(int x, int y, float t)
{
    int r = 13, cy = y - r - 1;
    float ang = t * 4.5f;
    /* splashing cyan water droplets trailing behind */
    for (int k = 0; k < 4; k++) {
        float f = fmodf(t * 2.2f + (float)k * 0.25f, 1.0f);
        int dx = x - 12 - (int)(f * 16.0f);
        int dy = cy + 8 - (int)(sp_sin(f * SP_PI) * 10.0f) + (k & 1) * 2;
        sp_disc(dx, dy, f < 0.5f ? 2 : 1, (k & 1) ? WATER_LT : WATER);
        if (f < 0.4f)
            sp_px(dx - 1, dy - 1, SP_WHITE);
    }
    /* brass & crimson spoked valve wheel */
    sp_circle(x, cy, r + 1, IRON_DK);
    sp_circle(x, cy, r, RGB(210, 44, 48));
    sp_circle(x, cy, r - 1, RGB(246, 94, 86));
    sp_circle(x, cy, r - 2, BRASS_DK);
    sp_circle(x, cy, r - 3, BRASS);
    for (int k = 0; k < 6; k++) {
        float a = ang + (float)k * (SP_TAU / 6.0f);
        int sx = x + (int)(sp_cos(a) * (float)(r - 2));
        int sy = cy + (int)(sp_sin(a) * (float)(r - 2));
        sp_line(x, cy, sx, sy, (k & 1) ? BRASS_LT : BRASS);
    }
    /* center brass pressure hub */
    sp_disc(x, cy, 5, IRON_DK);
    sp_disc(x, cy, 4, BRASS);
    sp_disc(x - 1, cy - 1, 2, BRASS_LT);
    sp_px(x - 2, cy - 2, SP_WHITE);
    /* top specular highlight on valve rim */
    sp_fill(x - 4, cy - r, 5, 1, RGB(255, 210, 200));
}

const sp_game_t game_drainline = {
    .name = "WATERWORKS", .sub = "BRASS PIPEWORK PUZZLE",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "STICK: MOVE   B: TURN PIPE", "STICK PRESS: TURN BACK", "A: RUSH THE WATER ON/OFF" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};

#ifdef SP_HOST
/* for the self-playing test */
int drainline_peek(int what, int i)
{
    switch (what) {
    case 0: return N;
    case 1: return state;
    case 2: return cur_x;
    case 3: return cur_y;
    case 4: return src_y;
    case 5: return tgt_y;
    case 6: return serial;
    case 7: return tiles[i].type;
    case 8: return tiles[i].rot;
    case 9: return (tiles[i].flags & F_LIVE) != 0;
    case 10: return surge;
    case 11: return stage;
    case 12: return lives;
    }
    return 0;
}
#endif
