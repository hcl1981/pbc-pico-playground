/* slingz.c -- VINE TIME: a monkey swings through the jungle.
 *
 * Hold B: the monkey grabs the vine of the next bough and swings on it; let
 * go to fly. Below is the river, wasps hover in the way, bananas can be
 * collected. The score is the distance in metres. (The rules are those of
 * SPARKADE's SLINGZ.)
 *
 * All physics run in the original's world units (the jungle is 600 high);
 * only the drawing is scaled to the panel.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

/* ---- the world (units of the original) ---------------------------------- */
#define WORLD_H 600.0f
#define CEIL_Y  38.0f
#define FLOOR_Y (WORLD_H - 42.0f)

/* world -> screen: the ceiling at y = 47, the world's bottom at y = 280 */
#define SC      ((280.0f - 47.0f) / (WORLD_H - CEIL_Y))
#define Y0      (47.0f - CEIL_Y * SC)
#define VIEW_W  ((float)SP_W / SC)          /* about 579 world units */

typedef struct {
    float gravity, boost;
    float gap_min, gap_max;
    float haz_chance, haz_start;
    float max_dist;
    float bpm;
    int jag;                                /* unused in this world */
    float flicker;                          /* Hz */
    float snd;                              /* pitch of the grab */
} cfg_t;

static const cfg_t cfgs[3] = {
    { 780, 290, 215, 280, 0.24f, 1100, 420, 132, 4, 16, 1.00f },
    { 960, 365, 235, 310, 0.42f, 800,  440, 146, 5, 24, 1.12f },
    { 1140, 430, 255, 340, 0.58f, 650, 460, 158, 6, 34, 1.25f },
};

#define N_ANCH  16
#define N_COIN  16
#define N_HAZ   16
#define N_PART  96
#define N_SPARK 45
#define N_TRAIL 18

typedef struct { float x, y; int id; } anchor_t;
typedef struct { float x, y; bool taken; } coin_t;
typedef struct { float x, y, base, amp, freq, phase; } hazard_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; uint8_t big; } part_t;
typedef struct { float x, y, vx; uint8_t big, alpha; } spark_t;

enum { PLAYING, DYING };

typedef struct {
    const cfg_t *cfg;
    int state;
    float dead_t;
    const char *why;

    float cam, time;
    int dist, next_mile, volts;
    float beat_acc;
    int beat_step;
    float pulse, flash, shake;
    float tip_t, mile_t;
    int mile_shown;

    anchor_t anch[N_ANCH];
    int n_anch, next_id;
    coin_t coin[N_COIN];
    int n_coin;
    hazard_t haz[N_HAZ];
    int n_haz;
    float next_x;

    bool holding;
    /* the monkey */
    float x, y, vx, vy;
    bool hooked;
    float ax, ay, rope;                     /* the bough it hangs on */
    int aid;
    float trail[N_TRAIL][2];
    int n_trail;

    part_t part[N_PART];
    spark_t spark[N_SPARK];
} game_t;

static game_t *G;
static int final_dist;
static const char *final_why;
#ifdef SP_HOST
static bool sim;                            /* the test looks ahead: no sound */
#define SND(code) do { if (!sim) { code; } } while (0)
#else
#define SND(code) do { code; } while (0)
#endif

static const sp_pal_t pal[3] = {
    /* accent            bright             bg               bg2 */
    { { 255, 200, 60 },  { 255, 244, 200 }, { 10, 36, 22 },  { 22, 64, 38 } },
    { { 255, 130, 80 },  { 255, 226, 200 }, { 40, 16, 34 },  { 74, 34, 50 } },
    { { 120, 220, 170 }, { 220, 255, 236 }, { 4, 18, 30 },   { 12, 40, 56 } },
};

static const sp_song_t song = {
    .bpm = 126, .wave = { SP_WV_PULSE, SP_WV_SQUARE }, .vol = { 9, 6 },
    .ch = {
        /* a calypso: the tune skips, the drum goes three, three, two */
        "l8 o5 e g r e g r a g | f a r f a r >c< a | g b r g b r >d< b | g e r c e4 r4 |"
        "      >c r c< a r g e r | f r f a r >c< a r | g r b >d< r b g f | e d c r c4 r4",
        "l8 o3 c r r c r r g r | f r r f r r >c< r | g r r g r r >d< r | c r r c r r g r |"
        "      c r r c r r g r | f r r f r r >c< r | g r r g r r >d< r | c r r c r r c r",
    },
};

/* the colours of the hour, see set_pal() */
static struct {
    int mode;
    px_t sky_top, sky_bot, sun;
    px_t canopy, canopy_hi, far, far2, bush;
    px_t trunk, trunk_dk, bark, knot, leaf, leaf_hi, vine, vine_dk;
    px_t water, water_hi, water_dk, croc;
} P;
static void set_pal(int mode);
static const char W_RIVER[] = "RIVER DIP", W_WASP[] = "STUNG!";

/* ---- the endless jungle -------------------------------------------------- */
static void world_ahead(void)
{
    const cfg_t *c = G->cfg;
    float limit = G->cam + VIEW_W + 700.0f;
    while (G->next_x < limit) {
        float gap = sp_rnd_range(c->gap_min, c->gap_max);
        float ay = CEIL_Y + 62.0f + sp_rndf() * 185.0f;
        if (G->n_anch == N_ANCH) {
            memmove(G->anch, G->anch + 1, sizeof(anchor_t) * (N_ANCH - 1));
            G->n_anch--;
        }
        G->anch[G->n_anch++] = (anchor_t){ G->next_x, ay, G->next_id++ };

        /* a banana on the natural arc between two boughs */
        if (sp_rndf() < 0.55f) {
            float cy = ay + 110.0f + sp_rndf() * 120.0f;
            if (cy > FLOOR_Y - 85.0f) cy = FLOOR_Y - 85.0f;
            if (G->n_coin == N_COIN) {
                memmove(G->coin, G->coin + 1, sizeof(coin_t) * (N_COIN - 1));
                G->n_coin--;
            }
            G->coin[G->n_coin++] = (coin_t){ G->next_x + gap * (0.2f + sp_rndf() * 0.5f), cy, false };
        }

        /* a wasp, after the safe beginning */
        if (G->next_x > c->haz_start && sp_rndf() < c->haz_chance) {
            float hy = sp_clampf(ay + 145.0f + sp_rndf() * 130.0f, CEIL_Y + 130.0f, FLOOR_Y - 75.0f);
            if (hy > FLOOR_Y - 75.0f) hy = FLOOR_Y - 75.0f;
            if (G->n_haz == N_HAZ) {
                memmove(G->haz, G->haz + 1, sizeof(hazard_t) * (N_HAZ - 1));
                G->n_haz--;
            }
            G->haz[G->n_haz++] = (hazard_t){ G->next_x + gap * 0.5f, hy, hy, 20.0f + sp_rndf() * 48.0f,
                                             1.6f + sp_rndf() * 1.8f, sp_rndf() * SP_TAU };
        }
        G->next_x += gap;
    }

    /* forget what lies far behind */
    float min_x = G->cam - 450.0f;
    int k = 0;
    while (k < G->n_anch && G->anch[k].x < min_x) k++;
    if (k) { memmove(G->anch, G->anch + k, sizeof(anchor_t) * (size_t)(G->n_anch - k)); G->n_anch -= k; }
    k = 0;
    while (k < G->n_coin && G->coin[k].x < min_x) k++;
    if (k) { memmove(G->coin, G->coin + k, sizeof(coin_t) * (size_t)(G->n_coin - k)); G->n_coin -= k; }
    k = 0;
    while (k < G->n_haz && G->haz[k].x < min_x) k++;
    if (k) { memmove(G->haz, G->haz + k, sizeof(hazard_t) * (size_t)(G->n_haz - k)); G->n_haz -= k; }
}

/* the bough a grab would take now, or -1 */
static int best_anchor(void)
{
    int best = -1;
    float best_score = 1e9f;
    for (int i = 0; i < G->n_anch; i++) {
        float dx = G->anch[i].x - G->x, dy = G->anch[i].y - G->y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d > G->cfg->max_dist || dx < -55.0f)
            continue;
        /* prefer anchors ahead, not ones below */
        float s = d - (dx > 10.0f ? 95.0f : 0.0f) + (dy > 40.0f ? 110.0f : 0.0f);
        if (s < best_score) {
            best_score = s;
            best = i;
        }
    }
    return best;
}

static void sfx(void)
{
    if (G->mile_t < 1.1f)                   /* do not cut the milestone's jingle */
        SND(sp_snd_flush());
}

static void attach(void)
{
    int i = best_anchor();
    if (i < 0)
        return;
    G->hooked = true;
    G->ax = G->anch[i].x;
    G->ay = G->anch[i].y;
    G->aid = G->anch[i].id;
    float dx = G->x - G->ax, dy = G->y - G->ay;
    G->rope = sp_clampf(sqrtf(dx * dx + dy * dy), 70.0f, G->cfg->max_dist * 0.92f);
    sfx();
    /* a hand slaps the vine, and up goes the voice */
    SND(sp_noise(7); sp_sweep((unsigned)(330.0f * G->cfg->snd), (unsigned)(494.0f * G->cfg->snd), 55));
}

static void release(void)
{
    if (!G->hooked)
        return;
    G->hooked = false;
    /* a small lift when let go while swinging forward and up */
    if (G->vx > 120.0f && G->vy < 40.0f) {
        G->vy -= 55.0f;
        G->vx *= 1.04f;
    }
    sfx();
    SND(sp_sweep(784, 587, 45));           /* whee */
}

static void spawn(float x, float y, float vx, float vy, float life, float max, px_t col, bool big)
{
    part_t *best = &G->part[0];
    for (int i = 0; i < N_PART; i++) {
        if (G->part[i].life <= 0) { best = &G->part[i]; break; }
        if (G->part[i].life < best->life) best = &G->part[i];
    }
    *best = (part_t){ x, y, vx, vy, life, max, col, big };
}

static void die(const char *why)
{
    G->state = DYING;
    G->dead_t = 0;
    G->why = why;
    final_why = why;
    G->holding = false;
    G->hooked = false;
    if (why == W_RIVER)                     /* a splash, and bubbles */
        SND(sp_snd_flush(); sp_noise(90); sp_sweep(520, 130, 140); sp_tone(196, 40); sp_quiet(30); sp_tone(147, 60));
    else                                    /* a sting, and a howl */
        SND(sp_snd_flush(); sp_tone(1760, 30); sp_sweep(988, 330, 150); sp_sweep(440, 196, 140));
    G->flash = 0.72f;
    G->shake = 0.4f;
    for (int i = 0; i < 42; i++) {
        float a = sp_rndf() * SP_TAU, spd = 90.0f + sp_rndf() * 280.0f;
        spawn(G->x, G->y, sp_cos(a) * spd, sp_sin(a) * spd, 0.45f + sp_rndf() * 0.45f, 0.9f,
              why == W_RIVER ? (i & 1 ? P.water_hi : SP_WHITE) : (i & 1 ? P.leaf_hi : RGB(255, 226, 70)), sp_rnd(2));
    }
}

/* ---- start ------------------------------------------------------------------ */
static void start(int mode)
{
    G = sp_alloc(sizeof *G);
    final_dist = 0;
    final_why = NULL;
    if (!G)
        return;
    const cfg_t *c = G->cfg = &cfgs[mode];
    (void)c;
    set_pal(mode);
    sp_voice(SP_WV_TRI);
    G->state = PLAYING;

    G->anch[0] = (anchor_t){ 260.0f, 155.0f, 0 };
    G->n_anch = 1;
    G->next_id = 1;
    G->next_x = 500.0f;

    G->x = 120.0f;
    G->y = 265.0f;
    G->vx = 320.0f;
    G->vy = -120.0f;
    G->trail[0][0] = G->x;
    G->trail[0][1] = G->y;
    G->n_trail = 1;

    G->next_mile = 250;
    G->pulse = 0.8f;
    G->flash = 0.25f;
    G->tip_t = 3.5f;

    for (int i = 0; i < N_SPARK; i++)
        G->spark[i] = (spark_t){ sp_rndf() * (VIEW_W + 100.0f), CEIL_Y + sp_rndf() * (FLOOR_Y - CEIL_Y),
                                 -25.0f - sp_rndf() * 55.0f, sp_rnd(3) == 0,
                                 (uint8_t)(28 + sp_rnd(64)) };
    world_ahead();
}

/* ---- one frame of time ------------------------------------------------------ */
static bool update(const sp_in_t *in, float dt)
{
    if (!G)
        return false;
    const cfg_t *c = G->cfg;

    G->time += dt;
    G->pulse = fmaxf(0, G->pulse - dt * 4.5f);
    G->flash = fmaxf(0, G->flash - dt * 2.2f);
    G->shake = fmaxf(0, G->shake - dt);
    G->tip_t = fmaxf(0, G->tip_t - dt);
    G->mile_t = fmaxf(0, G->mile_t - dt);

    for (int i = 0; i < N_SPARK; i++) {
        spark_t *s = &G->spark[i];
        s->x += s->vx * dt;
        if (s->x < 0) s->x += VIEW_W + 100.0f;
    }
    float damp = expf(-3.712f * dt);        /* 0.94 per 1/60 s */
    for (int i = 0; i < N_PART; i++) {
        part_t *p = &G->part[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->vx *= damp;
        p->vy *= damp;
        p->life -= dt;
    }

    if (G->state == DYING) {                /* let the burst play, then the frame's box */
        G->dead_t += dt;
        return G->dead_t < 0.7f;
    }

    /* the page's beat (nothing shows it in this world) */
    float step = 60.0f / c->bpm / 4.0f;
    G->beat_acc += dt;
    while (G->beat_acc >= step) {
        G->beat_acc -= step;
        if (G->beat_step % 4 == 0) G->pulse = 1.0f;
        G->beat_step++;
    }

    /* B held: grab; held while flying: latch as soon as an anchor is in reach */
    if (in->pressed & SP_B)
        G->holding = true;
    if (!(in->held & SP_B)) {
        G->holding = false;
        release();
    }
    if (G->holding && !G->hooked)
        attach();

    G->vy += c->gravity * dt;

    /* the pendulum, with its push forward */
    if (G->hooked) {
        float dx = G->x - G->ax, dy = G->y - G->ay;
        float d = sqrtf(dx * dx + dy * dy);
        if (d < 1e-6f) d = 1.0f;

        /* reel in a little when hanging low over the river */
        if (G->y > FLOOR_Y - 120.0f && G->rope > 90.0f)
            G->rope -= 130.0f * dt;

        if (d >= G->rope) {
            float nx = dx / d, ny = dy / d;
            G->x = G->ax + nx * G->rope;
            G->y = G->ay + ny * G->rope;
            float radial = G->vx * nx + G->vy * ny;
            if (radial > 0) {
                G->vx -= radial * nx;
                G->vy -= radial * ny;
            }
            float tx = ny, ty = -nx;
            float fwd = tx >= 0 ? 1.0f : -1.0f;
            G->vx += tx * fwd * c->boost * dt;
            G->vy += ty * fwd * c->boost * dt;
        }
    }

    G->vx = sp_clampf(G->vx, 95.0f, 760.0f);
    G->x += G->vx * dt;
    G->y += G->vy * dt;

    /* the ceiling bounces */
    if (G->y < CEIL_Y + 12.0f) {
        G->y = CEIL_Y + 12.0f;
        G->vy = fabsf(G->vy) * 0.45f;
    }
    /* the river does not */
    if (G->y > FLOOR_Y - 8.0f) {
        G->y = FLOOR_Y - 8.0f;
        die(W_RIVER);
        return true;
    }

    if (G->n_trail == N_TRAIL) {
        memmove(G->trail, G->trail + 1, sizeof G->trail[0] * (N_TRAIL - 1));
        G->n_trail--;
    }
    G->trail[G->n_trail][0] = G->x;
    G->trail[G->n_trail][1] = G->y;
    G->n_trail++;

    float target = G->x - VIEW_W * 0.28f;
    G->cam += (target - G->cam) * fminf(1.0f, dt * 8.0f);
    world_ahead();

    int m = (int)floorf((G->x - 120.0f) / 14.0f);
    if (m > G->dist) {
        G->dist = m;
        final_dist = m;
        if (G->dist >= G->next_mile) {
            SND(sp_snd_flush(); sp_tone(523, 55); sp_tone(659, 55); sp_tone(784, 55); sp_tone(1047, 130));
            G->flash = 0.36f;
            G->mile_shown = G->next_mile;
            G->mile_t = 1.4f;
            G->next_mile += 250;
        }
    }

    for (int i = 0; i < G->n_coin; i++) {
        coin_t *k = &G->coin[i];
        if (k->taken)
            continue;
        float dx = G->x - k->x, dy = G->y - k->y;
        if (dx * dx + dy * dy < 28.0f * 28.0f) {
            k->taken = true;
            G->volts++;
            if (G->mile_t < 1.1f) SND(sp_tone(988, 40); sp_tone(1319, 65));
            for (int j = 0; j < 14; j++) {
                float a = sp_rndf() * SP_TAU, spd = 60.0f + sp_rndf() * 140.0f;
                spawn(k->x, k->y, sp_cos(a) * spd, sp_sin(a) * spd, 0.35f, 0.35f, RGB(255, 226, 70), false);
            }
        }
    }

    for (int i = 0; i < G->n_haz; i++) {
        hazard_t *h = &G->haz[i];
        h->y = h->base + sp_sin(G->time * h->freq + h->phase) * h->amp;
        float dx = G->x - h->x, dy = G->y - h->y;
        if (dx * dx + dy * dy < 26.0f * 26.0f) {
            die(W_WASP);
            return true;
        }
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static int shx, shy;                        /* the shake of this frame */

static inline int sx(float wx) { return (int)floorf((wx - G->cam) * SC + 0.5f) + shx; }
static inline int sy(float wy) { return (int)floorf(Y0 + wy * SC + 0.5f) + shy; }

/* The jungle at an hour of the evening: 3-stop sky gradient + lighting */
static const struct {
    uint8_t top[3], mid[3], bot[3], sun[3];
    uint16_t mul[3];
    uint8_t add[3];
} hours[3] = {
    /* Golden tropical sunset: soft warm violet-peach -> golden amber -> warm apricot */
    { { 166, 108, 154 }, { 255, 174, 106 }, { 255, 224, 134 }, { 255, 250, 208 }, { 256, 256, 256 }, { 0, 0, 0 } },
    /* Tropical twilight dusk: deep violet -> coral-rose -> golden peach */
    { { 68, 36, 106 }, { 196, 84, 114 }, { 255, 146, 94 }, { 255, 210, 140 }, { 236, 174, 192 }, { 10, 0, 16 } },
    /* Starlit moonlit jungle: deep midnight -> misty indigo -> cyan-teal mist */
    { { 6, 14, 48 }, { 16, 46, 86 }, { 34, 96, 118 }, { 242, 246, 232 }, { 92, 148, 182 }, { 0, 6, 26 } },
};

static px_t C(int r, int g, int b)
{
    const uint16_t *m = hours[P.mode].mul;
    const uint8_t *a = hours[P.mode].add;
    r = (r * m[0] >> 8) + a[0]; g = (g * m[1] >> 8) + a[1]; b = (b * m[2] >> 8) + a[2];
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}

static void set_pal(int mode)
{
    P.mode = mode;
    P.sky_top = RGB(hours[mode].top[0], hours[mode].top[1], hours[mode].top[2]);
    P.sky_bot = RGB(hours[mode].bot[0], hours[mode].bot[1], hours[mode].bot[2]);
    P.sun = RGB(hours[mode].sun[0], hours[mode].sun[1], hours[mode].sun[2]);
    px_t haze = sp_mix(P.sky_top, P.sky_bot, 140);
    P.canopy = C(18, 86, 44);
    P.canopy_hi = C(62, 158, 66);
    P.far = sp_mix(haze, C(26, 74, 68), 165);
    P.far2 = sp_mix(haze, C(46, 86, 108), 110);
    P.bush = C(24, 104, 54);
    P.trunk = C(116, 66, 38);
    P.trunk_dk = C(68, 36, 22);
    P.bark = C(164, 106, 62);
    P.knot = C(194, 138, 82);
    P.leaf = C(54, 162, 58);
    P.leaf_hi = C(142, 218, 82);
    P.vine = C(92, 196, 66);
    P.vine_dk = C(34, 106, 42);
    P.water = sp_mix(C(24, 126, 148), P.sky_bot, 56);
    P.water_hi = sp_mix(C(144, 224, 228), P.sun, 110);
    P.water_dk = C(14, 72, 98);
    P.croc = C(52, 112, 52);
}

/* clip a line horizontally to [xmin, xmax] so parallax palms scroll smoothly off-edge */
static void line_clip_x(int x0, int y0, int x1, int y1, int xmin, int xmax, px_t col)
{
    if ((x0 < xmin && x1 < xmin) || (x0 > xmax && x1 > xmax))
        return;
    if (x0 != x1) {
        if (x0 < xmin) { y0 += (y1 - y0) * (xmin - x0) / (x1 - x0); x0 = xmin; }
        else if (x0 > xmax) { y0 += (y1 - y0) * (xmax - x0) / (x1 - x0); x0 = xmax; }
        if (x1 < xmin) { y1 += (y0 - y1) * (xmin - x1) / (x0 - x1); x1 = xmin; }
        else if (x1 > xmax) { y1 += (y0 - y1) * (xmax - x1) / (x0 - x1); x1 = xmax; }
    }
    if (x0 < xmin || x0 > xmax || x1 < xmin || x1 > xmax)
        return;
    sp_line(x0, y0, x1, y1, col);
}

/* filled disc clipped horizontally to [xmin, xmax] */
static void disc_clip_x(int cx, int cy, int r, int xmin, int xmax, px_t col)
{
    if (r <= 0 || cx + r < xmin || cx - r > xmax)
        return;
    float rr = (float)r + 0.35f;
    for (int dy = -r; dy <= r; dy++) {
        float q = rr * rr - (float)(dy * dy);
        if (q <= 0.0f) continue;
        int dx = (int)sqrtf(q);
        int lx = cx - dx, rx = cx + dx;
        if (lx < xmin) lx = xmin;
        if (rx > xmax) rx = xmax;
        if (rx >= lx)
            sp_fill(lx, cy + dy, rx - lx + 1, 1, col);
    }
}

/* curved silhouette palm tree for mid-ground depth, smoothly clipped to [xmin, xmax] */
static void draw_palm(int bx, int by, int h, int lean, int xmin, int xmax, px_t col)
{
    int tx = bx + lean, ty = by - h;
    int mx = bx + lean / 3, my = by - h / 2;
    line_clip_x(bx - 1, by, mx - 1, my, xmin, xmax, col);
    line_clip_x(bx, by, mx, my, xmin, xmax, col);
    line_clip_x(bx + 1, by, mx, my, xmin, xmax, col);
    line_clip_x(mx - 1, my, tx, ty, xmin, xmax, col);
    line_clip_x(mx, my, tx, ty, xmin, xmax, col);
    /* graceful arching palm fronds */
    static const int8_t fx[6] = { -16, -13, -6, 6, 14, 17 };
    static const int8_t fy[6] = { 4, -3, -7, -7, -2, 5 };
    for (int i = 0; i < 6; i++) {
        int ex = tx + fx[i], ey = ty + fy[i];
        int cx_ = tx + fx[i] * 2 / 3, cy_ = ty + fy[i] / 2 - 4;
        line_clip_x(tx, ty, cx_, cy_, xmin, xmax, col);
        line_clip_x(cx_, cy_, ex, ey, xmin, xmax, col);
        line_clip_x(tx, ty + 1, cx_, cy_ + 1, xmin, xmax, col);
    }
}

/* upper-half organic rounded mountain silhouette clipped cleanly to [x, x+w) x [y, y+h) */
static void draw_hill(int x, int y, int w, int h, int cx, int base_y, int rx, int ry, px_t col)
{
    if (rx <= 0 || ry <= 0 || cx + rx < x || cx - rx >= x + w)
        return;
    int y0 = base_y - ry, y1 = base_y;
    if (y0 < y) y0 = y;
    if (y1 > y + h - 1) y1 = y + h - 1;
    float inv_ry = 1.0f / ((float)ry + 0.35f);
    for (int py = y0; py <= y1; py++) {
        float ny = (float)(py - base_y) * inv_ry;
        float q = 1.0f - ny * ny;
        if (q <= 0.0f) continue;
        int dx = (int)((float)rx * sqrtf(q) + 0.5f);
        int lx = cx - dx, rx_ = cx + dx;
        if (lx < x) lx = x;
        if (rx_ > x + w - 1) rx_ = x + w - 1;
        if (rx_ >= lx)
            sp_fill(lx, py, rx_ - lx + 1, 1, col);
    }
    if (base_y + 1 <= y + h - 1) {
        int lx = cx - rx, rx_ = cx + rx;
        if (lx < x) lx = x;
        if (rx_ > x + w - 1) rx_ = x + w - 1;
        if (rx_ >= lx)
            sp_fill(lx, base_y + 1, rx_ - lx + 1, y + h - 1 - base_y, col);
    }
}

/* lush multi-layered tropical sunset sky, sun/moon aura, soft rolling misty mountains,
 * silhouetted mid-ground canopy & curved palm trees */
static void draw_far(int x, int y, int w, int h, float scroll)
{
    px_t sky_mid = RGB(hours[P.mode].mid[0], hours[P.mode].mid[1], hours[P.mode].mid[2]);
    int h1 = h * 5 / 9;
    sp_vgrad(x, y, w, h1, P.sky_top, sky_mid);
    sp_vgrad(x, y + h1, w, h - h1, sky_mid, P.sky_bot);

    int cx = x + w * 5 / 8, cy = y + h * 4 / 9, r = h / 9 + 5;
    if (P.mode == 2) {
        r = r * 2 / 3;
        cy = y + h / 3;
        for (int i = 0; i < 18; i++) {
            uint32_t hs = sp_hash((uint32_t)i * 613u + 19u);
            int sx_ = x + (int)(hs % (uint32_t)w), sy_ = y + (int)((hs >> 8) % (uint32_t)(h * 2 / 3));
            sp_px_add(sx_, sy_, sp_scale(RGB(210, 232, 255), 110 + (int)(hs >> 16 & 127)));
        }
        sp_disc_add(cx, cy, r + 14, sp_scale(P.sun, 22));
        sp_disc_add(cx, cy, r + 7, sp_scale(P.sun, 42));
        sp_disc(cx, cy, r, P.sun);
        sp_disc(cx - r / 3, cy - r / 4, r / 4, RGB(204, 212, 204));
        sp_disc(cx + r / 3, cy + r / 5, r / 5, RGB(204, 212, 204));
    } else {
        sp_disc_add(cx, cy, r + 18, sp_scale(P.sun, 24));
        sp_disc_add(cx, cy, r + 10, sp_scale(P.sun, 44));
        sp_disc_add(cx, cy, r + 4, sp_scale(P.sun, 72));
        sp_disc(cx, cy, r, P.sun);
        px_t beam = sp_scale(P.sun, 16);
        for (int b = -2; b <= 2; b++) {
            int bx0 = cx + b * 26 - 16, bx1 = bx0 - 44;
            if (bx0 < x || bx1 < x || bx0 >= x + w) continue;
            for (int k = 0; k < 4; k++)
                sp_line_add(bx0 + k, y, bx1 + k, y + h - 1, beam);
        }
    }

    /* Layer 1: soft rolling misty teal/indigo mountain silhouettes, persistent world indices */
    int base_y = y + h - 1;
    px_t mist_far = sp_mix(P.sky_bot, P.far2, 160);
    {
        float s = scroll * 0.14f;
        int i0 = (int)floorf((s - 72.0f) / 55.0f);
        int i1 = (int)floorf((s + (float)w + 72.0f) / 55.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int mx = (int)floorf((float)idx * 55.0f - s + 0.5f);
            uint32_t hm = sp_hash((uint32_t)idx * 193u + 7u);
            int mh = h * 3 / 10 + (int)(hm % (uint32_t)(h / 7 + 1));
            int mw = 54 + (int)(hm >> 8 & 15);
            draw_hill(x, y, w, h, x + mx, base_y - h / 12, mw, mh, mist_far);
        }
    }
    {
        float s = scroll * 0.22f;
        int i0 = (int)floorf((s - 62.0f) / 46.0f);
        int i1 = (int)floorf((s + (float)w + 62.0f) / 46.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int mx = (int)floorf((float)idx * 46.0f - s + 0.5f);
            uint32_t hm = sp_hash((uint32_t)idx * 271u + 13u);
            int mh = h / 4 + (int)(hm % (uint32_t)(h / 9 + 1));
            int mw = 44 + (int)(hm >> 8 & 15);
            draw_hill(x, y, w, h, x + mx, base_y - h / 14, mw, mh, P.far2);
        }
    }

    /* Layer 2: mid-ground silhouetted rolling jungle canopy & graceful curved palm trees */
    int hill_y = base_y - h / 6;
    {
        float s = scroll * 0.34f;
        int i0 = (int)floorf((s - 28.0f) / 24.0f);
        int i1 = (int)floorf((s + (float)w + 28.0f) / 24.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int hx = (int)floorf((float)idx * 24.0f - s + 0.5f);
            uint32_t hh = sp_hash((uint32_t)idx * 317u + 11u);
            int r_ = 16 + (int)(hh & 7);
            draw_hill(x, y, w, h, x + hx, hill_y + (int)(hh >> 4 & 7), r_, r_, P.far);
        }
    }
    sp_fill(x, hill_y, w, y + h - hill_y, P.far);

    {
        float s = scroll * 0.44f;
        int i0 = (int)floorf((s - 32.0f) / 92.0f);
        int i1 = (int)floorf((s + (float)w + 32.0f) / 92.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int px_ = (int)floorf((float)idx * 92.0f + 20.0f - s + 0.5f);
            uint32_t hp = sp_hash((uint32_t)idx * 521u + 29u);
            int ph = h / 4 + (int)(hp % (uint32_t)(h / 9 + 1));
            int lean = (hp & 1) ? 10 : -10;
            draw_palm(x + px_, hill_y + 2, ph, lean, x, x + w - 1, P.far);
        }
    }
}

/* lush multi-layered emerald canopy foliage along top, and reflective sunset river below */
static void draw_frame(int x, int w, int top, int y, int fy, int bottom, float scroll, float t)
{
    int xmax = x + w - 1;
    px_t can_dk = sp_scale(P.canopy, 158);
    sp_vgrad(x, top, w, y - 4 - top, can_dk, P.canopy);
    /* deep shadow canopy puffs (persistent world indices, clipped cleanly to [x, xmax]) */
    {
        int i0 = (int)floorf((scroll - 12.0f) / 13.0f);
        int i1 = (int)floorf((scroll + (float)w + 12.0f) / 13.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int lx = (int)floorf((float)idx * 13.0f - scroll + 0.5f);
            int k = idx & 3, r = 7 + (k == 1 ? 2 : 0);
            disc_clip_x(x + lx, y - 5 + (k == 2 ? -2 : 1), r, x, xmax, can_dk);
        }
    }
    /* mid emerald foliage puffs + sunlit lime highlights + hanging flowering lianas */
    {
        int i0 = (int)floorf((scroll - 10.0f) / 11.0f);
        int i1 = (int)floorf((scroll + (float)w + 10.0f) / 11.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int lx = (int)floorf((float)idx * 11.0f - scroll + 0.5f);
            int k = idx & 3, r = 5 + (k == 1 ? 2 : 0);
            disc_clip_x(x + lx, y - 7 + (k == 2 ? -2 : 0), r, x, xmax, P.canopy);
            if ((k & 1) && lx >= 3 && lx <= w - 4)
                sp_ellipse(x + lx - 1, y - 9, 3, 1, P.canopy_hi);
            if (k == 0 && lx >= 3 && lx <= w - 4) {
                int len = 7 + ((int)(sp_hash((uint32_t)idx * 37u) & 3)) * 3;
                int sw = (int)(sp_sin(t * 2.0f + (float)idx * 0.9f) * 2.0f);
                line_clip_x(x + lx, y - 2, x + lx + sw, y - 2 + len, x, xmax, P.vine_dk);
                if (x + lx + sw >= x + 2 && x + lx + sw <= xmax - 2)
                    sp_ellipse(x + lx + sw, y - 2 + len, 2, 1, P.leaf_hi);
            }
        }
    }

    /* lush riverbank fern/bush layer */
    {
        float s = scroll * 0.72f;
        int i0 = (int)floorf((s - 12.0f) / 16.0f);
        int i1 = (int)floorf((s + (float)w + 12.0f) / 16.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int bx = (int)floorf((float)idx * 16.0f - s + 0.5f);
            int k = (int)((uint32_t)idx % 3u), r = 6 + k;
            disc_clip_x(x + bx, fy - 1, r, x, xmax, P.bush);
            if (k == 1 && bx >= 3 && bx <= w - 4)
                sp_ellipse(x + bx - 1, fy - r + 2, 3, 1, P.canopy_hi);
        }
    }

    /* glistening reflective river with smooth gradient & sunlit ripples */
    int rh = bottom - fy;
    if (rh > 0) {
        sp_vgrad(x, fy, w, rh, P.water, P.water_dk);
        sp_fill(x, fy, w, 1, P.water_hi);
        /* shimmering sunset/moonlight column reflection on water */
        int rx = x + w * 5 / 8;
        for (int row = 2; row < rh; row += 3) {
            int sw = (int)(sp_sin(t * 3.5f + (float)row * 0.8f) * 3.0f);
            int rw = 18 - row / 2;
            if (rw > 4)
                sp_fill_add(rx - rw / 2 + sw, fy + row, rw, 1, sp_scale(P.sun, 95));
        }
        float ws = scroll + t * 16.0f;
        int i0 = (int)floorf((ws - 16.0f) / 28.0f);
        int i1 = (int)floorf((ws + (float)w + 16.0f) / 28.0f);
        for (int idx = i0; idx <= i1; idx++) {
            int wx = (int)floorf((float)idx * 28.0f - ws + 0.5f);
            int a = wx < 0 ? 0 : wx, b = wx + 8 > w ? w : wx + 8;
            if (b > a)
                sp_fill(x + a, fy + 4, b - a, 1, P.water_hi);
            if (wx + 3 >= 0 && wx + 3 < w)
                sp_px(x + wx + 3, fy + 4, SP_WHITE);
            int a2 = wx + 14 < 0 ? 0 : wx + 14, b2 = wx + 20 > w ? w : wx + 20;
            if (b2 > a2)
                sp_fill(x + a2, fy + 9, b2 - a2, 1, P.water_hi);
        }
    }
}

/* a shaded crocodile lurks in the river */
static void draw_croc(int x, int y, float t)
{
    int bob = (int)(sp_sin(t * 1.4f) * 1.5f);
    y += bob;
    px_t hi = sp_mix(P.croc, P.leaf_hi, 90);
    px_t dk = sp_scale(P.croc, 150);
    sp_fill(x - 13, y + 3, 30, 1, P.water_dk);
    sp_fill(x - 12, y + 1, 26, 3, P.croc);
    sp_fill(x + 10, y, 8, 2, P.croc);
    sp_fill(x + 4, y - 2, 4, 3, P.croc);
    sp_px(x + 5, y - 1, RGB(255, 236, 90));
    sp_px(x + 17, y, dk);
    for (int k = 0; k < 4; k++)
        sp_px(x - 10 + k * 4, y, hi);
}

/* Richly shaded organic mahogany tree trunk with fluted roots, canopy flare, moss & anchor bough */
static void draw_tree(int x, int y, int top, int bottom, int id, int state, float t)
{
    int side = id & 1 ? 1 : -1, tx = x + side * (14 + id % 3 * 2);
    int th = bottom - top;
    px_t rim_hi = sp_mix(P.bark, P.sun, 86);
    px_t dk_edge = sp_scale(P.trunk_dk, 145);
    /* fluted buttress root flare at riverbank & crown flare into upper canopy */
    sp_tri(tx - 11, bottom, tx + 11, bottom, tx, bottom - 22, P.trunk);
    sp_tri(tx - 11, bottom, tx - 3, bottom, tx - 3, bottom - 20, P.bark);
    sp_tri(tx + 3, bottom, tx + 11, bottom, tx + 3, bottom - 20, P.trunk_dk);
    sp_tri(tx - 9, top, tx + 9, top, tx, top + 16, P.trunk);
    /* sculpted cylindrical trunk with subtle organic curve & vertical bark lighting */
    for (int row = 0; row < th; row += 2) {
        int yy = top + row;
        int bend = (int)(sp_sin((float)row * 0.032f + (float)id) * 1.6f);
        int cx_ = tx + bend;
        int hh = row + 2 > th ? th - row : 2;
        sp_fill(cx_ - 5, yy, 11, hh, P.trunk);
        sp_fill(cx_ - 5, yy, 2, hh, P.bark);
        sp_fill(cx_ - 5, yy, 1, hh, rim_hi);
        sp_fill(cx_ + 3, yy, 2, hh, P.trunk_dk);
        sp_fill(cx_ + 5, yy, 1, hh, dk_edge);
    }
    /* bark grooves, diagonal liana wrap & mossy patches */
    for (int k = 0; k < 6; k++) {
        uint32_t h = sp_hash((uint32_t)(id * 16 + k));
        int by = top + 10 + (int)(h % (uint32_t)(th > 28 ? th - 26 : 1));
        int bend = (int)(sp_sin((float)(by - top) * 0.032f + (float)id) * 1.6f);
        sp_fill(tx + bend - 2 + (int)(h >> 8 & 4), by, 1, 5, P.trunk_dk);
        if (k == 1 || k == 4) {
            sp_line(tx + bend - 5, by, tx + bend + 5, by + 5, P.vine_dk);
            sp_line(tx + bend - 5, by - 1, tx + bend + 4, by + 4, P.vine);
            sp_ellipse(tx + bend - 5, by + 1, 2, 1, P.leaf_hi);
        }
    }
    /* sturdy mossy wooden anchor branch */
    for (int k = -2; k <= 2; k++) {
        px_t bc = k == -2 ? P.bark : k >= 1 ? P.trunk_dk : P.trunk;
        sp_line(tx, y + 7 + k, x, y + k, bc);
    }
    /* leafy epiphyte cluster & moss on branch */
    sp_line(tx - side * 2, y + 5, x + side * 2, y - 2, P.leaf);
    sp_tri(x - 2, y - 2, x - 10, y - 8, x - 3, y - 10, P.leaf);
    sp_tri(x + 1, y - 2, x + 10, y - 7, x + 3, y - 11, P.leaf_hi);
    sp_tri(x - side * 3, y + 2, x - side * 12, y + 1, x - side * 8, y - 5, P.leaf);
    sp_disc(x, y, 4, P.trunk_dk);
    sp_disc(x, y, 3, P.knot);
    sp_px(x - 1, y - 1, P.sun);
    if (state == 2)
        return;
    /* twisted hanging emerald vine with alternating leaves */
    int len = 22 + id % 4 * 3;
    int sway = (int)(sp_sin(t * 1.7f + (float)id * 1.3f) * 3.0f);
    sp_line(x, y + 2, x + sway / 2, y + len / 2, P.vine_dk);
    sp_line(x + sway / 2, y + len / 2, x + sway, y + len, P.vine_dk);
    sp_line(x + 1, y + 2, x + sway / 2 + 1, y + len / 2, P.vine);
    sp_line(x + sway / 2 + 1, y + len / 2, x + sway + 1, y + len, P.vine);
    sp_ellipse(x + sway / 2 + 3, y + len / 2 - 1, 2, 1, P.leaf_hi);
    sp_ellipse(x + sway - 2, y + len, 2, 1, P.leaf_hi);
    if (state == 1) {                           /* glowing grab-ready target halo */
        float rr = (22.0f + sp_sin(t * 8.0f) * 3.0f) * SC;
        sp_disc_add(x, y, (int)rr + 2, sp_scale(RGB(255, 224, 90), 28));
        for (int k = 0; k < 8; k++) {
            float a0 = (float)k * (SP_TAU / 8) + t, a1 = a0 + SP_TAU / 16;
            int x0 = x + (int)(sp_cos(a0) * rr), y0 = y + (int)(sp_sin(a0) * rr);
            int x1 = x + (int)(sp_cos(a1) * rr), y1 = y + (int)(sp_sin(a1) * rr);
            sp_line(x0, y0, x1, y1, RGB(255, 244, 130));
            sp_line(x0, y0 + 1, x1, y1 + 1, RGB(120, 70, 20));
        }
    }
}

/* detailed twisted emerald vine with alternating small leaves */
static void draw_vine(int hx, int hy, int ax, int ay)
{
    sp_line(hx - 1, hy, ax - 1, ay, P.vine_dk);
    sp_line(hx, hy, ax, ay, P.vine);
    sp_line(hx + 1, hy, ax + 1, ay, P.vine_dk);
    int dx = hx - ax, dy = hy - ay;
    int len = (int)sqrtf((float)(dx * dx + dy * dy));
    if (len < 1) len = 1;
    for (int d = 8, k = 0; d < len - 4; d += 10, k++) {
        int lx = ax + dx * d / len, ly = ay + dy * d / len;
        int side = (k & 1) ? 3 : -3;
        sp_px(lx, ly, P.leaf_hi);
        sp_ellipse(lx + side, ly, 2, 1, (k & 1) ? P.leaf_hi : P.leaf);
    }
}

/* expressive, well-proportioned shaded brown-and-tan monkey */
static void draw_monkey(int x, int y, bool hooked, int ax, int ay, float lean, float t)
{
    const px_t fur = RGB(154, 94, 50), hi = RGB(194, 132, 78), dark = RGB(96, 54, 30);
    const px_t face = RGB(248, 208, 158), face_sh = RGB(220, 174, 122), ink = RGB(48, 26, 18);
    int hx = x + 1, hy = y - 5;
    /* gracefully curling shaded tail */
    int tw = (int)(sp_sin(t * 6.0f) * 2.0f);
    sp_line(x - 3, y + 4, x - 9, y + 6 + tw, ink);
    sp_line(x - 9, y + 6 + tw, x - 11, y + 1 + tw, ink);
    sp_line(x - 11, y + 1 + tw, x - 8, y - 1 + tw, ink);
    sp_line(x - 3, y + 3, x - 8, y + 5 + tw, fur);
    sp_line(x - 8, y + 5 + tw, x - 10, y + 1 + tw, fur);
    /* athletic legs */
    int lg = (int)(lean * 3.0f);
    for (int k = 0; k < 2; k++) {
        sp_line(x - 2 + k, y + 5, x - 4 - lg + k, y + 10, k ? dark : fur);
        sp_line(x + 2 + k, y + 5, x + 3 - lg + k, y + 10, k ? dark : fur);
    }
    sp_fill(x - 5 - lg, y + 10, 3, 2, face);
    sp_fill(x + 3 - lg, y + 10, 3, 2, face);
    /* clinging or reaching arms */
    int h1x, h1y;
    if (hooked) {
        float dx = (float)(ax - x), dy = (float)(ay - (y - 2));
        float d = sqrtf(dx * dx + dy * dy);
        if (d < 1) d = 1;
        h1x = x + (int)(dx / d * 9.0f);
        h1y = y - 2 + (int)(dy / d * 9.0f);
        draw_vine(h1x, h1y, ax, ay);
    } else {
        h1x = x + 7;
        h1y = y - 8;
    }
    for (int k = 0; k < 2; k++) {
        sp_line(x + k, y - 1, h1x + k, h1y, k ? dark : fur);
        sp_line(x - 2 + k, y, hooked ? x - 5 + k : x - 6 + k, hooked ? y + 4 : y - 6, dark);
    }
    sp_disc(h1x, h1y, 2, face);
    /* sculpted body & sunlit chest/head */
    sp_ellipse(x, y + 2, 5, 6, ink);
    sp_disc(hx, hy, 5, ink);
    sp_disc(hx - 5, hy - 1, 2, ink);
    sp_disc(hx + 5, hy - 1, 2, ink);
    sp_disc(hx - 5, hy - 1, 1, face);
    sp_disc(hx + 5, hy - 1, 1, face);
    sp_ellipse(x, y + 2, 4, 5, dark);
    sp_ellipse(x, y + 1, 3, 4, fur);
    sp_ellipse(x + 1, y + 3, 2, 3, face);
    sp_disc(hx, hy, 4, fur);
    sp_fill(hx - 2, hy - 4, 4, 1, hi);              /* head fur highlight */
    /* expressive tan heart-face, eyes with catchlight, cheerful smile */
    sp_fill(hx - 2, hy - 2, 6, 3, face);
    sp_fill(hx - 3, hy + 1, 8, 3, face);
    sp_fill(hx - 2, hy + 3, 6, 1, face_sh);
    sp_fill(hx - 1, hy - 2, 2, 2, ink);
    sp_fill(hx + 2, hy - 2, 2, 2, ink);
    sp_px(hx - 1, hy - 2, SP_WHITE);
    sp_px(hx + 2, hy - 2, SP_WHITE);
    sp_fill(hx, hy + 2, 3, 1, dark);
}

/* gleaming shaded golden banana with warm sparkle */
static void draw_banana(int x, int y, float t)
{
    const px_t yel = RGB(255, 228, 66), hi = RGB(255, 252, 186), shade = RGB(212, 146, 22), tip = RGB(88, 52, 24);
    sp_disc_add(x, y, 7, sp_scale(RGB(255, 210, 60), 34));
    for (int k = 0; k < 3; k++) {
        px_t c = k == 0 ? hi : k == 2 ? shade : yel;
        sp_line(x - 5, y - 3 + k, x - 2, y + 1 + k, c);
        sp_line(x - 2, y + 1 + k, x + 2, y + 2 + k, c);
        sp_line(x + 2, y + 2 + k, x + 5, y - 1 + k, c);
    }
    sp_fill(x - 6, y - 5, 2, 2, tip);
    sp_fill(x + 5, y - 2, 2, 1, tip);
    if (sp_sin(t * 7.0f + (float)x) > 0.1f) {
        sp_px(x - 3, y - 2, SP_WHITE);
        sp_px_add(x - 3, y - 3, SP_WHITE);
        sp_px_add(x - 3, y - 1, SP_WHITE);
        sp_px_add(x - 4, y - 2, SP_WHITE);
        sp_px_add(x - 2, y - 2, SP_WHITE);
    }
}

/* menacing shaded striped wasp/hornet with buzzing translucent wings & amber glow */
static void draw_wasp(int x, int y, float t, uint32_t id)
{
    const px_t amb_c = RGB(255, 198, 36), amb_hi = RGB(255, 244, 150), ink = RGB(36, 22, 28);
    const px_t wing = RGB(222, 244, 255);
    uint32_t h = sp_hash((uint32_t)(t * 30.0f) + id * 7u);
    x += (int)(h & 3) - 1;
    y += (int)(h >> 2 & 1);
    bool up = (int)(t * 24.0f) & 1;
    /* warm menacing amber glow */
    sp_disc_add(x, y, 9, sp_scale(RGB(255, 168, 28), 38));
    /* fluttering translucent veined wings */
    sp_tri(x - 1, y - 3, x + 3, y - 3, x + (up ? 3 : 9), y - (up ? 13 : 9), wing);
    sp_tri(x - 3, y - 3, x + 1, y - 3, x - (up ? 2 : 7), y - (up ? 12 : 8), wing);
    sp_line(x, y - 4, x + (up ? 2 : 7), y - (up ? 10 : 7), SP_WHITE);
    /* sharp stinger */
    sp_tri(x + 4, y - 2, x + 4, y + 2, x + 11, y + 1, ink);
    /* sculpted striped abdomen */
    sp_ellipse(x, y, 6, 5, ink);
    sp_ellipse(x, y, 5, 4, amb_c);
    sp_fill(x - 2, y - 4, 2, 9, ink);
    sp_fill(x + 2, y - 3, 2, 7, ink);
    sp_fill(x - 1, y - 3, 4, 1, amb_hi);            /* glossy carapace highlight */
    /* fierce head & eyes */
    sp_disc(x - 6, y - 1, 3, ink);
    sp_fill(x - 8, y - 2, 2, 2, SP_WHITE);
    sp_px(x - 8, y - 1, RGB(230, 34, 44));
    sp_line(x - 7, y - 4, x - 10, y - 7, ink);
    sp_line(x - 5, y - 4, x - 6, y - 8, ink);
}

static void draw_world(void)
{
    int top = sy(CEIL_Y), bottom = sy(FLOOR_Y);
    int target_id = -1;
    if (G->state == PLAYING) {
        if (G->hooked)
            target_id = G->aid;
        else {
            int i = best_anchor();
            if (i >= 0) target_id = G->anch[i].id;
        }
    }

    for (int i = 0; i < G->n_anch; i++) {
        const anchor_t *a = &G->anch[i];
        if (a->x < G->cam - 110.0f || a->x > G->cam + VIEW_W + 110.0f)
            continue;
        bool active = G->hooked && a->id == G->aid;
        draw_tree(sx(a->x), sy(a->y), top - 4, bottom + 2, a->id, active ? 2 : a->id == target_id ? 1 : 0, G->time);
    }

    /* bananas */
    for (int i = 0; i < G->n_coin; i++) {
        const coin_t *k = &G->coin[i];
        if (k->taken || k->x < G->cam - 40.0f || k->x > G->cam + VIEW_W + 40.0f)
            continue;
        draw_banana(sx(k->x), sy(k->y + sp_sin(G->time * 5.0f + k->x) * 5.0f), G->time);
    }

    /* wasps */
    for (int i = 0; i < G->n_haz; i++) {
        const hazard_t *h = &G->haz[i];
        if (h->x < G->cam - 50.0f || h->x > G->cam + VIEW_W + 50.0f)
            continue;
        draw_wasp(sx(h->x), sy(h->y), G->time, (uint32_t)h->x);
    }

    if (G->state == PLAYING) {
        float lean = sp_clampf(G->vx / 500.0f, 0, 1);
        draw_monkey(sx(G->x), sy(G->y), G->hooked, sx(G->ax), sy(G->ay), lean, G->time);
    }

    /* leaves and splashes */
    for (int i = 0; i < N_PART; i++) {
        const part_t *p = &G->part[i];
        if (p->life <= 0)
            continue;
        int x = sx(p->x), y = sy(p->y);
        if (p->big && p->life > p->max * 0.3f)
            sp_fill(x - 1, y - 1, 3, 3, p->col);
        else
            sp_fill(x, y, 2, p->life > p->max * 0.25f ? 2 : 1, p->col);
    }
}

static void draw(void)
{
    if (!G) {
        sp_clear(sp_th.bg);
        sp_banner(SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }

    shx = shy = 0;
    if (G->shake > 0) {
        int m = (int)(6.0f * G->shake / 0.4f) + 1;
        shx = sp_rnd(2 * m + 1) - m;
        shy = sp_rnd(2 * m + 1) - m;
    }

    int cy = sy(CEIL_Y), fy = sy(FLOOR_Y);
    float scroll = G->cam * SC;
    draw_far(0, 0, SP_W, SP_H, scroll);

    /* pollen in the golden light; fireflies at night */
    for (int i = 0; i < N_SPARK; i++) {
        const spark_t *s = &G->spark[i];
        int x = (int)(s->x * SC) + shx, y = sy(s->y);
        if (P.mode == 2) {
            int a = s->alpha + 60 + (int)(sp_sin(G->time * 3.0f + (float)i) * 60.0f);
            px_t col = sp_scale(RGB(200, 255, 110), a);
            sp_px_add(x, y, col);
            if (s->big) sp_disc_add(x, y, 2, sp_scale(col, 90));
        } else {
            px_t col = sp_scale(RGB(255, 250, 200), s->alpha + 40);
            sp_px_add(x, y, col);
            if (s->big) sp_px_add(x + 1, y, col);
        }
    }

    draw_frame(0, SP_W, 0, cy, fy, SP_H, scroll, G->time);
    for (float wx = floorf((G->cam - 60.0f) / 700.0f) * 700.0f + 400.0f; wx < G->cam + VIEW_W + 60.0f; wx += 700.0f)
        draw_croc(sx(wx), fy + 5, G->time + wx);

    draw_world();

    if (G->flash > 0.008f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(255, 246, 220), (int)(G->flash * 256.0f)));

    sp_hud_row("DIST", sp_fmt("%dm", G->dist), "BANANAS", sp_fmt("%d", G->volts), NULL, NULL);

    if (G->mile_t > 0)
        sp_banner(SP_W / 2, 58, sp_fmt("%dm!", G->mile_shown), SP_GOLD);
    else if (G->tip_t > 0 && G->state == PLAYING)
        sp_banner(SP_W / 2, 58, "HOLD B: GRAB A VINE", sp_th.bright);
}

static int32_t score(void) { return final_dist; }
static const char *verdict(void) { return final_why; }

/* a lush mini tropical sunset jungle: the monkey swinging on its vine */
static void icon(int cx, int cy, float t)
{
    int mode = sp_th.accent == RGB(pal[1].accent[0], pal[1].accent[1], pal[1].accent[2]) ? 1 :
               sp_th.accent == RGB(pal[2].accent[0], pal[2].accent[1], pal[2].accent[2]) ? 2 : 0;
    set_pal(mode);
    int x0 = cx - 100, y0 = cy - 48;
    draw_far(x0, y0, 200, 96, t * 20.0f);
    draw_frame(x0, 200, y0, y0 + 14, cy + 38, cy + 48, 0, t);

    static const int8_t an[3][2] = { { -62, -8 }, { 4, -16 }, { 70, -4 } };
    for (int i = 0; i < 3; i++)
        draw_tree(cx + an[i][0], cy + an[i][1], y0 + 10, cy + 40, i + 1, i == 1 ? 2 : 0, t);
    draw_croc(cx - 50, cy + 42, t);
    draw_banana(cx + 50, cy + 16 + (int)(sp_sin(t * 5.0f) * 2.0f), t);
    draw_wasp(cx - 58, cy + 22 + (int)(sp_sin(t * 2.0f) * 4.0f), t, 3);

    float ang = 1.0f * sp_sin(t * 2.6f);
    int ox = cx + 4 + (int)(sp_sin(ang) * 36.0f), oy = cy - 16 + (int)(sp_cos(ang) * 36.0f);
    draw_monkey(ox, oy, true, cx + 4, cy - 16, sp_cos(t * 2.6f) > 0 ? 0.8f : 0.0f, t);
}

#ifdef SP_HOST
/* for the test's own player: orb x, y, vx, vy, hooked, anchor x, y, rope,
 * target (would-be anchor) valid, x, y, gravity, then the nearest hazard
 * ahead: valid, x, y */
void slingz_peek(float *v);
void slingz_peek(float *v)
{
    memset(v, 0, sizeof(float) * 16);
    if (!G || G->state != PLAYING)
        return;
    v[0] = G->x; v[1] = G->y; v[2] = G->vx; v[3] = G->vy;
    v[4] = G->hooked; v[5] = G->ax; v[6] = G->ay; v[7] = G->rope;
    int i = best_anchor();
    if (i >= 0) { v[8] = 1; v[9] = G->anch[i].x; v[10] = G->anch[i].y; }
    v[11] = G->cfg->gravity;
    for (int k = 0; k < G->n_haz; k++)
        if (G->haz[k].x > G->x - 40.0f) {
            v[12] = 1; v[13] = G->haz[k].x; v[14] = G->haz[k].y;
            break;
        }
    v[15] = 1;
}

/* Plays `frames` frames ahead on a copy: `first` are the buttons of the first
 * frame, policy() gives the rest. Returns the frames survived; *endx = how far. */
int slingz_sim(uint32_t prev, uint32_t first, uint32_t (*policy)(void), int frames, float *endx);
int slingz_sim(uint32_t prev, uint32_t first, uint32_t (*policy)(void), int frames, float *endx)
{
    static game_t keep;
    if (!G || G->state != PLAYING)
        return 0;
    keep = *G;
    int kd = final_dist;
    const char *kw = final_why;
    sim = true;
    int n = 0;
    for (; n < frames; n++) {
        uint32_t b = n ? policy() : first;
        sp_in_t in = { .held = b, .pressed = b & ~prev, .released = ~b & prev };
        prev = b;
        update(&in, 1.0f / 60);
        if (G->state != PLAYING)
            break;
    }
    *endx = G->x;
    sim = false;
    *G = keep;
    final_dist = kd;
    final_why = kw;
    return n;
}
#endif

/* for the start picture: the agile monkey scampers right with curled tail (no sp_th) */
static void mascot(int x, int y, float t)
{
    float hop = fabsf(sp_sin(t * 7.0f));
    sp_shadow_ellipse(x, y - 1, (int)(9.0f - hop * 2.0f), 3, 165);
    draw_monkey(x, y - 10 - (int)(hop * 5.0f), false, 0, 0, 0.35f, t);
}

const sp_game_t game_slingz = {
    .name = "VINE TIME", .sub = "SWING THROUGH THE JUNGLE",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "HOLD B: GRAB A VINE, SWING", "LET GO: FLY", "MIND THE RIVER AND WASPS" },
    .unit = "m", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
