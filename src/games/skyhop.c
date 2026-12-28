/* skyhop.c -- CLOUD CAT: a cat hops from cloud to cloud, up to the stars.
 *
 * The cat bounces by itself; steer it left and right (the edges wrap) from
 * cloud to cloud, ever higher. A trampoline throws it far up, grey rain
 * clouds burst after one bounce, pink clouds drift, a balloon carries it
 * for a while, crows are deadly from below and worth 300 when pounced on
 * from above. The pastel sky turns into a starry night on the way up.
 * (The rules are those of SPARKADE's SKYHOP.)
 *
 * All of the game is computed in the page's world units (420 wide, y grows
 * downwards, so heights are negative); S brings them to the screen.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define WORLD_W  420.0f
#define S        ((float)SP_W / WORLD_W)        /* 0.571 pixels per world unit */
#define VIEW_H   ((float)SP_H / S)              /* 490 world units are seen */
#define CAM_AT   0.50f          /* where the cat is held (the page: 0.44 of a taller view) */
#define JUMP_V   (-760.0f)
#define SPRING_V (-1380.0f)
#define GRAV     1780.0f        /* a jump peaks at 162 world units */
#define PR       16.0f          /* the cat's radius */

#define NPLAT  64
#define NDRONE 16
#define NSPARK 96
#define NPOP   4
#define NTRAIL 14

#define C_MOVE    RGB(255, 170, 214)    /* fluff of a pink cloud */
#define C_YELLOW  RGB(255, 225, 77)
#define C_SPRING  RGB(255, 120, 130)    /* the trampoline's red */
#define C_FLUFF   RGB(255, 255, 255)
#define C_RAIN    RGB(120, 176, 250)
#define C_FEATHER RGB(60, 54, 90)

enum { T_SOLID, T_MOVE, T_GLASS };

typedef struct {
    float plat_w, move, glass, drone, speed, mult, jag;
    uint8_t bolt_rate;
} cfg_t;

/* DIFFS of the page */
static const cfg_t cfgs[3] = {
    { 78, 0.16f, 0.14f, 0.040f, 1.00f, 1.00f, 0.5f, 12 },
    { 66, 0.28f, 0.22f, 0.075f, 1.12f, 1.35f, 3.0f, 22 },
    { 58, 0.38f, 0.28f, 0.110f, 1.24f, 1.75f, 5.4f, 30 },
};

static const sp_pal_t pal[3] = {
    /* accent            bright             bg               bg2 */
    { { 120, 190, 255 }, { 255, 246, 220 }, { 14, 24, 56 },  { 30, 48, 98 } },
    { { 255, 150, 120 }, { 255, 232, 214 }, { 46, 20, 50 },  { 84, 40, 78 } },
    { { 170, 150, 255 }, { 230, 226, 255 }, { 8, 8, 30 },    { 24, 22, 62 } },
};

static const sp_song_t song = {
    .bpm = 116, .wave = { SP_WV_TRI, SP_WV_SQUARE }, .vol = { 10, 4 },
    .ch = {
        /* broken chords drifting up in G */
        "l8 o5 g b >d< b g b >d4< | e g >c< g e g >c4< | d f+ a f+ d f+ a4 | g4 b4 >d2< |"
        "      >e d< b g >d< b g4 | >c< b a g a b >c4< | b a g f+ e f+ g a | g2 r2",
        "l2 o3 g >d< | c g | d a | g >d< | e b | c g | d a | g r",
    },
};

typedef struct {
    float x, y, w, vx;
    float regen;                /* a burst rain cloud comes back after this, see update */
    uint8_t type, broken, spring, jet;
    uint16_t id;
} plat_t;
typedef struct { float x, y, vx; uint16_t id; } drone_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; } spark_t;
typedef struct { float x, y, life; const char *text; px_t col; } pop_t;

static const cfg_t *cfg;
static plat_t plats[NPLAT];
static drone_t drones[NDRONE];
static spark_t sparks[NSPARK];
static pop_t pops[NPOP];
static float trail[NTRAIL][2];
static int nplat, ndrone, ntrail;
static uint16_t next_id;

static struct { float x, y, vx, vy, jet, stretch; int facing; } pl;
static float cam_y, top_y, max_h, time_t_, shake, dead_t;
static int bonus, stomps;
static bool last_glass, dead, crashed;

#ifdef SP_HOST
int skyhop_god;                 /* set by the test: nothing kills */
#endif

/* ---- effects ---------------------------------------------------------------- */
/* a soft paw on a cloud */
static void sfx_hop(void)
{
    sp_noise(6);
    sp_sweep(392, 660, 60);
}

static void spark1(float x, float y, float vx, float vy, float life, float max, px_t col)
{
    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        s->x = x; s->y = y; s->vx = vx; s->vy = vy;
        s->life = life; s->max = max; s->col = col;
        return;
    }
}

static void emit(float x, float y, px_t col, int n, float spd)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU, v = (0.3f + sp_rndf() * 0.85f) * spd;
        spark1(x, y, sp_cos(a) * v, sp_sin(a) * v, 0.25f + sp_rndf() * 0.25f, 0.5f, col);
    }
}

static void pop(float x, float y, const char *text, px_t col, float life)
{
    int k = 0;
    for (int i = 1; i < NPOP; i++)
        if (pops[i].life < pops[k].life) k = i;
    pops[k].x = x; pops[k].y = y; pops[k].text = text; pops[k].col = col; pops[k].life = life;
}

/* ---- the endless tower ------------------------------------------------------ */
static void spawn(void)
{
    float height_m = -top_y / 25.0f;
    if (height_m < 0) height_m = 0;
    float prog = height_m / 450.0f;
    if (prog > 1) prog = 1;
    /* the gap stays under 122, a jump reaches 162 */
    float min_gap = 56.0f + prog * 18.0f, max_gap = 92.0f + prog * 30.0f;
    top_y -= min_gap + sp_rndf() * (max_gap - min_gap);

    float w = cfg->plat_w - prog * 10.0f;
    if (w < 52) w = 52;
    float x = 14.0f + sp_rndf() * (WORLD_W - w - 28.0f);
    int type = T_SOLID;
    float r = sp_rndf();
    if (!last_glass && r < cfg->glass + prog * 0.08f) {
        type = T_GLASS;
        last_glass = true;
    } else {
        last_glass = false;
        if (r < cfg->glass + cfg->move + prog * 0.14f)
            type = T_MOVE;
    }
    bool spring = type != T_GLASS && sp_rndf() < 0.14f;
    bool jet = !spring && type == T_SOLID && height_m > 40 && sp_rndf() < 0.045f;
    float vx = type == T_MOVE ? (sp_rndf() < 0.5f ? 1.0f : -1.0f) * (65.0f + prog * 65.0f) * cfg->speed : 0;

    if (nplat < NPLAT) {
        plat_t *p = &plats[nplat++];
        p->x = x; p->y = top_y; p->w = w; p->vx = vx;
        p->type = (uint8_t)type; p->broken = 0; p->spring = spring; p->jet = jet;
        p->id = next_id++;
    }

    /* now and then a crow flies over the cloud */
    if (height_m > 70 && sp_rndf() < cfg->drone + prog * 0.03f) {
        float dx = 36.0f + sp_rndf() * (WORLD_W - 72.0f);
        float dv = (sp_rndf() < 0.5f ? 1.0f : -1.0f) * (55.0f + prog * 45.0f) * cfg->speed;
        if (ndrone < NDRONE) {
            drone_t *d = &drones[ndrone++];
            d->x = dx; d->y = top_y - 38.0f; d->vx = dv; d->id = next_id++;
        }
    }
}

static void start(int mode)
{
    cfg = &cfgs[mode];
    sp_voice(SP_WV_TRI);
    memset(plats, 0, sizeof plats);
    memset(sparks, 0, sizeof sparks);
    memset(pops, 0, sizeof pops);
    nplat = ndrone = ntrail = 0;
    next_id = 0;
    max_h = 0; bonus = 0; stomps = 0; shake = 0;
    time_t_ = 0; dead_t = 0;
    dead = crashed = false;
    last_glass = false;

    /* a wide cloud to start from */
    plats[0] = (plat_t){ .x = WORLD_W * 0.5f - 70, .y = 0, .w = 140, .type = T_SOLID, .id = next_id++ };
    nplat = 1;
    top_y = 0;
    for (int i = 0; i < 24; i++)
        spawn();

    pl.x = WORLD_W * 0.5f; pl.y = -24;
    pl.vx = 0; pl.vy = JUMP_V;
    pl.jet = 0; pl.stretch = 1; pl.facing = 1;
    cam_y = -VIEW_H * 0.65f;
    sfx_hop();
}

static int32_t score(void)
{
    float base = floorf(max_h / 10.0f) * 10.0f + (float)bonus;
    return (int32_t)floorf(base * cfg->mult + 0.5f);
}

static void end_game(bool crash)
{
    dead = true;
    crashed = crash;
    dead_t = crash ? 0.6f : 0.3f;
    sp_snd_flush();
    if (crash) {                        /* a caw, then the long way down */
        sp_sweep(760, 520, 60);
        sp_quiet(30);
    }
    sp_sweep(1320, 110, 420);
}

static bool update(const sp_in_t *in, float dt)
{
    time_t_ += dt;
    if (shake > 0) {
        shake -= dt * 2.5f;
        if (shake < 0) shake = 0;
    }
    for (int i = 0; i < NSPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        s->life -= dt;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vy += 420.0f * dt;
    }
    for (int i = 0; i < NPOP; i++)
        if (pops[i].life > 0) {
            pops[i].life -= dt;
            pops[i].y -= 38.0f * dt;
        }

    if (dead) {
        /* let the fluff fly, then hand over to the frame */
        dead_t -= dt;
        return dead_t > 0;
    }

    /* 1. steering: quick to pick up, quick to stop; the edges wrap */
    int dir = ((in->dx > 0 || (in->held & SP_B)) ? 1 : 0) - ((in->dx < 0 || (in->held & SP_A)) ? 1 : 0);
    if (dir) {
        pl.vx = sp_clampf(pl.vx + (float)dir * 2400.0f * dt, -440, 440);
        pl.facing = dir;
    } else
        pl.vx *= powf(0.0012f, dt);

    float prev_y = pl.y;
    float dtp = dt * cfg->speed;

    /* 2. balloon or gravity */
    if (pl.jet > 0) {
        pl.jet -= dt;
        pl.vy = -1240;
        if (sp_rndf() < 0.85f * dt * 60.0f)
            spark1(pl.x + (sp_rndf() - 0.5f) * 10.0f, pl.y + 18, (sp_rndf() - 0.5f) * 60.0f, 220, 0.25f, 0.25f,
                   sp_rndf() < 0.5f ? C_YELLOW : C_FLUFF);
    } else
        pl.vy += GRAV * dtp;

    pl.x += pl.vx * dt;
    pl.y += pl.vy * dtp;
    float k = dt * 12.0f;
    pl.stretch += (1.0f - pl.stretch) * (k > 1 ? 1 : k);

    if (pl.x < -14) pl.x = WORLD_W + 14;
    else if (pl.x > WORLD_W + 14) pl.x = -14;

    /* 3. the clouds move; landing on one from above bounces */
    for (int i = 0; i < nplat; i++) {
        plat_t *p = &plats[i];
        if (p->vx != 0) {
            p->x += p->vx * dt;
            if (p->x < 8) { p->x = 8; p->vx = fabsf(p->vx); }
            else if (p->x + p->w > WORLD_W - 8) { p->x = WORLD_W - 8 - p->w; p->vx = -fabsf(p->vx); }
        }
        if (p->broken) {
            /* Not in the page: glass the cat fell back under returns after
             * 5 s. Without it a gap of two steps can be out of reach for
             * good, and there is no restart button here. */
            if (pl.y > p->y + 40) {
                p->regen -= dt;
                if (p->regen <= 0) {
                    p->broken = 0;
                    emit(p->x + p->w * 0.5f, p->y, C_RAIN, 6, 90);
                }
            }
            continue;
        }

        if (p->jet) {
            float jx = pl.x - (p->x + p->w * 0.5f), jy = pl.y - (p->y - 16);
            if (jx * jx + jy * jy < 26.0f * 26.0f) {
                p->jet = 0;
                pl.jet = 1.65f;
                bonus += 250;
                sp_snd_flush();
                sp_tone(784, 45); sp_tone(988, 45); sp_tone(1175, 45); sp_tone(1568, 90);
                pop(pl.x, pl.y - 18, "BALLOON RIDE! +250", C_YELLOW, 1.0f);
            }
        }

        if (pl.vy > 0 && pl.jet <= 0) {
            float foot_prev = prev_y + PR, foot_now = pl.y + PR;
            if (foot_prev <= p->y + 12 && foot_now >= p->y && pl.x + 12 >= p->x && pl.x - 12 <= p->x + p->w) {
                pl.y = p->y - PR;
                pl.stretch = 1.35f;
                if (p->spring) {
                    pl.vy = SPRING_V;
                    bonus += 100;
                    sp_sweep(262, 1047, 110); sp_sweep(1047, 784, 40);   /* boing */
                    emit(pl.x, p->y, C_SPRING, 16, 220);
                    pop(pl.x, p->y - 16, "BOING!", RGB(255, 190, 200), 0.75f);
                } else if (p->type == T_GLASS) {
                    pl.vy = JUMP_V;
                    p->broken = 1;
                    p->regen = 5.0f;
                    sp_noise(40);                   /* the cloud bursts */
                    sp_sweep(880, 330, 70);
                    emit(p->x + p->w * 0.5f, p->y, C_RAIN, 14, 180);
                } else {
                    pl.vy = JUMP_V;
                    sfx_hop();
                    emit(pl.x, p->y, p->type == T_MOVE ? C_MOVE : C_FLUFF, 6, 120);
                }
            }
        }
    }

    /* 4. crows: pounced on from above (or rammed with the balloon) +300, else the end */
    for (int i = ndrone - 1; i >= 0; i--) {
        drone_t *d = &drones[i];
        d->x += d->vx * dt;
        if (d->x < 24) { d->x = 24; d->vx = fabsf(d->vx); }
        else if (d->x > WORLD_W - 24) { d->x = WORLD_W - 24; d->vx = -fabsf(d->vx); }

        float dx = pl.x - d->x, dy = pl.y - d->y, reach = PR + 15.0f - 2.0f;
        if (dx * dx + dy * dy >= reach * reach)
            continue;
        if (pl.jet > 0 || (pl.vy > 0 && prev_y < d->y - 4)) {
            float ex = d->x, ey = d->y;
            drones[i] = drones[--ndrone];
            if (pl.jet <= 0) pl.vy = JUMP_V * 1.18f;
            bonus += 300; stomps++; shake = 0.25f;
            sp_sweep(700, 480, 45);         /* caw! */
            sp_sweep(820, 560, 60);
            emit(ex, ey, C_FEATHER, 18, 220);
            pop(ex, ey - 12, "SHOO! +300", C_YELLOW, 0.9f);
        } else {
#ifdef SP_HOST
            if (skyhop_god)
                continue;
#endif
            shake = 0.5f;
            emit(pl.x, pl.y, RGB(246, 158, 58), 22, 240);
            end_game(true);
            return true;
        }
    }

    /* 5. the camera follows upwards only; clouds are made ahead of it */
    if (-pl.y > max_h) max_h = -pl.y;
    float target = pl.y - VIEW_H * CAM_AT;
    if (target < cam_y) {
        k = dt * 10.0f;
        cam_y += (target - cam_y) * (k > 1 ? 1 : k);
    }
    while (top_y > cam_y - 260)
        spawn();

    float cull = cam_y + VIEW_H + 80;
    int gone = 0;
    while (gone < nplat && plats[gone].y > cull)
        gone++;
    if (gone) {
        nplat -= gone;
        memmove(plats, plats + gone, sizeof plats[0] * (size_t)nplat);
    }
    for (int i = ndrone - 1; i >= 0; i--)
        if (drones[i].y > cull)
            drones[i] = drones[--ndrone];

    if (ntrail == NTRAIL)
        memmove(trail[0], trail[1], sizeof trail[0] * (NTRAIL - 1));
    else
        ntrail++;
    trail[ntrail - 1][0] = pl.x;
    trail[ntrail - 1][1] = pl.y;

    /* 6. fallen out of the picture */
    if (pl.y - PR > cam_y + VIEW_H + 18) {
#ifdef SP_HOST
        if (skyhop_god) {
            pl.vy = SPRING_V * 1.3f;
            return true;
        }
#endif
        end_game(false);
    }
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
static int shx, shy;
static inline int X(float wx) { return (int)floorf(wx * S + 0.5f) + shx; }
static inline int Y(float wy) { return (int)floorf((wy - cam_y) * S + 0.5f) + shy; }

/* Dreamy Studio-Ghibli altitude-reactive 3-stop sky gradients:
 * low (top, mid, bot) -> high stratosphere (top, mid, bot) */
static const uint8_t skies[3][6][3] = {
    /* Mode 0: vivid cerulean -> soft azure -> warm golden-hour peach horizon  => starry indigo stratosphere */
    { { 64, 156, 238 }, { 142, 206, 252 }, { 255, 224, 188 },
      { 6, 10, 42 },    { 24, 28, 86 },    { 76, 52, 134 } },
    /* Mode 1: dreamy twilight violet -> rose-gold -> apricot sunset => deep violet-cosmos */
    { { 98, 70, 166 },  { 206, 118, 154 }, { 255, 178, 114 },
      { 12, 8, 38 },    { 42, 22, 76 },    { 94, 42, 104 } },
    /* Mode 2: deep moonlit sapphire -> indigo -> misty lavender => starlit midnight cosmos */
    { { 16, 26, 78 },   { 42, 54, 122 },   { 90, 94, 168 },
      { 2, 4, 22 },     { 12, 14, 48 },    { 30, 26, 76 } },
};
static px_t sky_top, sky_mid, sky_bot;
static int sky_dark;

static inline px_t sky_at(int y)
{
    int cy = sp_clampi(y, 0, SP_H - 1);
    int h1 = SP_H * 5 / 9;
    if (cy < h1)
        return sp_mix(sky_top, sky_mid, cy * 256 / h1);
    return sp_mix(sky_mid, sky_bot, (cy - h1) * 256 / (SP_H - h1));
}

static void draw_sky(int mode, int x, int y, int w, int h, int dark)
{
    const uint8_t (*s)[3] = skies[mode];
    sky_dark = dark;
    sky_top = sp_mix(RGB(s[0][0], s[0][1], s[0][2]), RGB(s[3][0], s[3][1], s[3][2]), dark);
    sky_mid = sp_mix(RGB(s[1][0], s[1][1], s[1][2]), RGB(s[4][0], s[4][1], s[4][2]), dark);
    sky_bot = sp_mix(RGB(s[2][0], s[2][1], s[2][2]), RGB(s[5][0], s[5][1], s[5][2]), dark);
    int h1 = h * 5 / 9;
    sp_vgrad(x, y, w, h1, sky_top, sky_mid);
    sp_vgrad(x, y + h1, w, h - h1, sky_mid, sky_bot);
}

/* cheerful striped hot-air balloon (crimson & warm cream) with wicker basket & warm burner glow */
static void draw_hot_balloon(int x, int y, int r, float t)
{
    const px_t red = RGB(230, 56, 78), red_dk = RGB(158, 28, 48), cream = RGB(255, 240, 206);
    const px_t basket = RGB(178, 122, 62), basket_dk = RGB(116, 74, 34);
    /* warm burner glow under envelope */
    sp_disc_add(x, y + r + 3, 4, sp_scale(RGB(255, 190, 60), 95 + (int)(sp_sin(t * 16.0f) * 35.0f)));
    /* envelope */
    sp_disc(x, y, r + 1, red_dk);
    sp_disc(x, y, r, red);
    sp_ellipse(x, y, r / 2, r, cream);              /* vertical cream stripe */
    sp_ellipse(x, y, r / 5 > 1 ? r / 5 : 1, r, red);/* center crimson rib */
    sp_fill(x - r / 2, y - r / 2, 2, 2, SP_WHITE);  /* specular sunlit gleam */
    /* skirt & rigging ropes */
    sp_fill(x - 3, y + r, 7, 2, red_dk);
    sp_line(x - 2, y + r + 2, x - 3, y + r + 6, basket_dk);
    sp_line(x + 2, y + r + 2, x + 3, y + r + 6, basket_dk);
    /* glowing burner flame */
    sp_fill(x - 1, y + r + 2, 3, 2, RGB(255, 224, 90));
    /* wicker basket */
    sp_fill(x - 4, y + r + 6, 9, 5, basket);
    sp_frame(x - 4, y + r + 6, 9, 5, basket_dk);
    sp_fill(x - 3, y + r + 8, 7, 1, basket_dk);
}

/* super clean, adorable shaded ginger tabby cat with striped tail & perked ears */
static void draw_cat(int x, int y, float stretch, int f, bool balloon, float t)
{
    const px_t fur = RGB(246, 152, 52), hi = RGB(255, 198, 108), dark = RGB(188, 92, 24);
    const px_t cream = RGB(255, 240, 210), ink = RGB(74, 38, 24), pink = RGB(255, 138, 162);
    float ky = stretch, kx = 1.0f / sqrtf(stretch);
    int rb = (int)(6.0f * kx + 0.5f), rh = 6;
    int by = y + (int)(3.0f * ky + 0.5f), hy = y - (int)(4.0f * ky + 0.5f), hx = x + f;
    int foot = y + (int)(9.0f * ky + 0.5f);

    if (balloon) {                      /* riding a cheerful striped hot-air balloon */
        int bx = x + (int)(sp_sin(t * 7.0f) * 2.0f), top = hy - 28;
        sp_line(x - 3, hy - 7, bx - 3, top + 15, ink);
        sp_line(x + 3, hy - 7, bx + 3, top + 15, ink);
        draw_hot_balloon(bx, top, 9, t);
    }
    /* gracefully waving striped ginger tail */
    int wv = (int)(sp_sin(t * 9.0f) * 2.5f);
    int tx0 = x - f * (rb - 1), tx1 = x - f * (rb + 5), tx2 = x - f * (rb + 6) + wv;
    for (int k = 0; k < 2; k++) {
        sp_line(tx0, by + 3 + k, tx1, by + k, k ? dark : fur);
        sp_line(tx1 + k * f, by, tx2 + k * f, by - 7, k ? dark : fur);
    }
    sp_px((tx1 + tx2) / 2, by - 3, dark);           /* tail stripe */
    sp_fill(tx2 - 1, by - 9, 3, 3, cream);
    /* sculpted body & head with warm highlight & shaded lower curve */
    sp_disc(x, by, rb + 1, ink);
    sp_disc(hx, hy, rh + 1, ink);
    for (int e = -1; e <= 1; e += 2) {  /* perked pink-lined ears */
        sp_tri(hx + e * 7, hy - 1, hx + e * 6, hy - 11, hx + e, hy - 5, ink);
        sp_tri(hx + e * 6, hy - 2, hx + e * 5, hy - 9, hx + e * 2, hy - 5, fur);
        sp_tri(hx + e * 5, hy - 4, hx + e * 5, hy - 7, hx + e * 3, hy - 5, pink);
    }
    sp_disc(x, by, rb, dark);
    sp_disc(x, by - 1, rb - 1 > 1 ? rb - 1 : 1, fur);
    sp_ellipse(x + f, by + 1, rb - 2 > 1 ? rb - 2 : 1, rb - 3 > 1 ? rb - 3 : 1, cream);
    /* back tabby stripes */
    sp_fill(x - f * 3, by - 2, 2, 1, dark);
    sp_fill(x - f * 3, by + 1, 2, 1, dark);
    sp_disc(hx, hy, rh, dark);
    sp_disc(hx, hy - 1, rh - 1, fur);
    sp_fill(hx - 2, hy - 5, 5, 1, hi);              /* sunlit head gleam */
    /* classic ginger tabby forehead 'M' stripes */
    sp_fill(hx - 1, hy - 6, 1, 3, dark);
    sp_fill(hx + 1, hy - 6, 1, 3, dark);
    sp_fill(hx - 3, hy - 5, 1, 2, dark);
    sp_fill(hx + 3, hy - 5, 1, 2, dark);
    /* expressive face with bright eyes, white catchlights & whiskers */
    int ex = hx + f;
    sp_fill(ex - 3, hy - 1, 2, 3, ink);
    sp_fill(ex + 2, hy - 1, 2, 3, ink);
    sp_px(ex - 3, hy - 1, SP_WHITE);
    sp_px(ex + 2, hy - 1, SP_WHITE);
    sp_px(ex - 2, hy + 1, RGB(126, 224, 108));      /* emerald iris tint */
    sp_px(ex + 3, hy + 1, RGB(126, 224, 108));
    sp_fill(ex - 2, hy + 2, 5, 3, cream);
    sp_px(ex, hy + 2, pink);
    sp_px(ex, hy + 3, ink);
    sp_fill(ex - 6, hy + 2, 3, 1, cream);
    sp_fill(ex + 4, hy + 2, 3, 1, cream);
    /* tucked or reaching paws */
    if (balloon) {
        sp_fill(x - 4, hy - 8, 3, 4, cream);
        sp_fill(x + 2, hy - 8, 3, 4, cream);
    }
    sp_fill(x - 5, foot - 2, 4, 3, ink);
    sp_fill(x + 2, foot - 2, 4, 3, ink);
    sp_fill(x - 4, foot - 2, 2, 2, cream);
    sp_fill(x + 3, foot - 2, 2, 2, cream);
}

/* Sculpted pillowy Ghibli cumulus clouds:
 * - Normal: warm creamy-white sunlit tops, periwinkle-lavender shaded undersides
 * - Moving: rosy-gold sunlit sunset clouds with airy wind streaks
 * - Raincloud: dramatic slate-indigo storm clouds with darker belly, rain & yellow lightning glint */
static void draw_cloud(int x, int y, int w, int type, int dir, uint32_t id, float t)
{
    px_t body, shade, deep, lite;
    if (type == T_GLASS) {
        body  = RGB(118, 128, 162);
        shade = RGB(74, 82, 118);
        deep  = RGB(48, 52, 86);
        lite  = RGB(182, 192, 222);
    } else if (type == T_MOVE) {
        body  = RGB(255, 196, 186);
        shade = RGB(224, 134, 166);
        deep  = RGB(182, 98, 142);
        lite  = RGB(255, 240, 196);
    } else {
        body  = RGB(252, 250, 244);
        shade = RGB(192, 200, 236);
        deep  = RGB(154, 164, 214);
        lite  = SP_WHITE;
    }
    int mid = x + w / 2;
    int skew = (int)(id & 3) - 1;
    /* shaded bottom base for pillowy volume */
    sp_ellipse(mid, y + 6, w / 2 - 1, 4, deep);
    sp_ellipse(mid, y + 5, w / 2, 4, shade);
    /* organic asymmetrical cumulus puffs: side puffs, shoulder puffs, tall sunlit crown */
    int r_edge = 4 + (int)(id >> 2 & 1);
    int r_mid  = 6 + (int)(id >> 3 & 1);
    int r_top  = 7 + (int)(id >> 4 & 1);
    if (w < 34) { r_mid--; r_top--; }
    /* outer edge puffs */
    sp_disc(x + 5, y + 4, r_edge, shade);
    sp_disc(x + w - 5, y + 4, r_edge, shade);
    sp_disc(x + 5, y + 3, r_edge - 1, body);
    sp_disc(x + w - 5, y + 3, r_edge - 1, body);
    /* shoulder puffs */
    int sx1 = x + w * 3 / 10, sx2 = x + w * 7 / 10;
    sp_disc(sx1, y + 2, r_mid, shade);
    sp_disc(sx2, y + 2, r_mid, shade);
    sp_disc(sx1, y + 1, r_mid - 1, body);
    sp_disc(sx2, y + 1, r_mid - 1, body);
    /* tall center cumulus dome */
    sp_disc(mid + skew, y + 1, r_top, shade);
    sp_disc(mid + skew, y, r_top - 1, body);
    /* smooth body merge & bright sunlit top crescents */
    sp_ellipse(mid, y + 3, w / 2 - 3, 3, body);
    sp_ellipse(mid + skew - 1, y - r_top + 3, r_top / 2, 1, lite);
    sp_ellipse(sx1 - 1, y - r_mid + 3, r_mid / 2 - 1 > 1 ? r_mid / 2 - 1 : 1, 1, lite);
    sp_ellipse(sx2 - 1, y - r_mid + 3, r_mid / 2 - 1 > 1 ? r_mid / 2 - 1 : 1, 1, lite);

    if (type == T_GLASS) {              /* rain droplets + occasional golden lightning glint */
        for (int i = 0; i < 4; i++) {
            int dx = x + 6 + i * (w - 12) / 3;
            int fall = (int)(t * 28.0f + (float)(id % 7u) + (float)i * 3.7f) % 10;
            sp_line(dx, y + 9 + fall, dx - 1, y + 12 + fall, RGB(124, 184, 252));
        }
        if (((int)(t * 5.0f) + (int)(id & 7)) % 9 == 0) {
            int lx = mid;
            sp_line(lx, y + 4, lx - 3, y + 8, C_YELLOW);
            sp_line(lx - 3, y + 8, lx + 2, y + 9, C_YELLOW);
            sp_line(lx + 2, y + 9, lx - 1, y + 14, SP_WHITE);
        }
    } else if (type == T_MOVE) {        /* airy sunset wind streaks */
        int bx = dir > 0 ? x - 11 : x + w + 3;
        sp_fill(bx, y + 2, 8, 1, lite);
        sp_fill(bx + (dir > 0 ? -3 : 3), y + 5, 7, 1, body);
    }
}

/* crisp coiled steel-and-crimson bounce pad with beveled deck */
static void draw_tramp(int cx, int y)
{
    const px_t steel = RGB(182, 198, 224), steel_dk = RGB(96, 108, 142);
    /* coiled steel spring zig-zag underneath */
    sp_line(cx - 5, y + 1, cx + 5, y - 1, steel_dk);
    sp_line(cx + 5, y - 1, cx - 5, y - 3, steel);
    sp_line(cx - 5, y - 3, cx + 5, y - 5, steel_dk);
    /* beveled crimson & gold bounce deck */
    sp_bevel(cx - 10, y - 8, 20, 4, RGB(236, 56, 78), 110);
    sp_fill(cx - 7, y - 7, 14, 1, RGB(255, 230, 100));
}

/* cheerful striped hot-air balloon tied to a cloud */
static void draw_balloon(int x, int y, float t)
{
    int sw = (int)(sp_sin(t * 3.0f) * 1.5f);
    sp_line(x, y + 10, x + sw, y + 5, RGB(96, 68, 52));
    draw_hot_balloon(x + sw, y - 8, 7, t);
}

/* sleek animated dark crow with iridescent wing sheen, sharp golden beak & tail */
static void draw_crow(int x, int y, int dir, float t, uint32_t id)
{
    const px_t rim = RGB(154, 146, 212), black = RGB(30, 28, 48), sheen = RGB(84, 76, 138);
    float fl = sp_sin(t * 13.0f + (float)(id & 7));
    int wy = (int)(fl * 7.0f), hx = x + dir * 6, hy = y - 3;
    /* light rim for crisp contrast against night sky */
    sp_disc(x, y, 6, rim);
    sp_disc(hx, hy, 5, rim);
    /* far wing */
    sp_tri(x - 3, y - 1, x + 4, y - 1, x - dir * 6, y - 2 - wy - 4, rim);
    sp_tri(x - 3, y - 1, x + 3, y - 1, x - dir * 5, y - 2 - wy - 2, black);
    /* fanned tail */
    sp_tri(x - dir * 4, y - 2, x - dir * 4, y + 3, x - dir * 13, y + 1 + (int)(fl * 2.0f), black);
    sp_line(x - dir * 4, y, x - dir * 11, y + (int)(fl * 2.0f), sheen);
    /* body & head */
    sp_disc(x, y, 5, black);
    sp_disc(hx, hy, 4, black);
    sp_px(hx - dir, hy - 3, sheen);
    /* sharp golden beak */
    sp_tri(hx + dir * 3, hy - 2, hx + dir * 3, hy + 2, hx + dir * 10, hy + 1, RGB(255, 194, 48));
    sp_line(hx + dir * 3, hy - 1, hx + dir * 9, hy, RGB(255, 240, 140));
    /* fierce eye */
    sp_fill(hx + dir, hy - 2, 2, 2, SP_WHITE);
    sp_px(hx + dir + (dir > 0 ? 1 : 0), hy - 1, RGB(220, 32, 46));
    /* near wing with iridescent indigo sheen */
    sp_tri(x - 4, y, x + 3, y, x - dir * 2, y + wy + (wy > 0 ? 5 : -5), sheen);
    sp_line(x - 2, y, x - dir * 2, y + wy + (wy > 0 ? 4 : -4), rim);
    sp_fill(x - 1, y + 5, 1, 3, RGB(255, 194, 48));
    sp_fill(x + 2, y + 5, 1, 3, RGB(255, 194, 48));
}

static void text_sky(int cx, int y, const char *s, px_t c)
{
    int x = cx - sp_text_w(SP_F_S, s) / 2;
    sp_text_ink(SP_F_S, x + 1, y + 1, s, RGB(30, 24, 60));
    sp_text_ink(SP_F_S, x, y, s, c);
}

static void draw(void)
{
    int mode = (int)(cfg - cfgs);
    float alt = (-cam_y - VIEW_H * 0.65f) / 25.0f;
    draw_sky(mode, 0, 0, SP_W, SP_H, (int)(sp_clampf(alt / 340.0f, 0, 1) * 256));

    shx = shy = 0;
    if (shake > 0) {
        float m = shake * 12.0f * S * 0.5f;
        shx = (int)floorf(sp_rnd_range(-m, m) + 0.5f);
        shy = (int)floorf(sp_rnd_range(-m, m) + 0.5f);
    }

    /* 1. celestial backdrop: glowing sun or crescent moon, constellations, distant misty cloudbank */
    {
        int py = 68 + (int)(alt * 25.0f * S * 0.06f);
        if (py < SP_H + 24) {
            if (mode == 2 || sky_dark > 150) {
                /* glowing crescent moon with soft halo */
                sp_disc_add(186, py, 22, sp_scale(RGB(230, 236, 255), 24));
                sp_disc_add(186, py, 16, sp_scale(RGB(238, 242, 255), 38));
                sp_disc(186, py, 12, RGB(248, 248, 230));
                sp_disc(180, py - 4, 10, sky_at(py - 4));
            } else {
                px_t sun = mode ? RGB(255, 214, 144) : RGB(255, 250, 206);
                sp_disc_add(186, py, 26, sp_scale(sun, 24));
                sp_disc_add(186, py, 18, sp_scale(sun, 46));
                sp_disc(186, py, mode ? 13 : 10, sun);
            }
        }
        int starry = sky_dark + (mode == 2 ? 150 : 0);
        if (starry > 30) {
            if (starry > 256) starry = 256;
            int par = (int)(-cam_y * S * 0.1f);
            int sx_p[6], sy_p[6];
            for (int i = 0; i < 36; i++) {
                uint32_t h = sp_hash((uint32_t)i * 613u + 17u);
                int x = (int)(h % 240u), y = (int)(((h >> 8) % 280u + (uint32_t)par) % 280u);
                int tw = 150 + (int)(sp_sin(time_t_ * 3.0f + (float)i) * 100.0f);
                px_t c = sp_scale(i % 5 == 0 ? RGB(255, 240, 190) : RGB(220, 232, 255), starry * tw >> 8);
                sp_px_add(x, y, c);
                if (i % 4 == 0) {
                    sp_fill_add(x - 1, y, 3, 1, sp_scale(c, 110));
                    sp_fill_add(x, y - 1, 1, 3, sp_scale(c, 110));
                }
                if (i < 6) { sx_p[i] = x; sy_p[i] = y; }
            }
            /* subtle constellation lines high in the stratosphere */
            if (starry > 110) {
                px_t lc = sp_scale(RGB(140, 170, 235), (starry - 110) / 3);
                for (int i = 0; i < 5; i++) {
                    int dx = sx_p[i + 1] - sx_p[i], dy = sy_p[i + 1] - sy_p[i];
                    if (dx * dx + dy * dy < 95 * 95)
                        sp_line_add(sx_p[i], sy_p[i], sx_p[i + 1], sy_p[i + 1], lc);
                }
            }
        }
        /* distant misty cloudbank silhouette at low altitude */
        if (alt < 60.0f) {
            int bank_y = SP_H - 12 + (int)(alt * 1.4f);
            if (bank_y < SP_H + 34) {
                px_t mist = sp_mix(sky_bot, SP_WHITE, 70);
                for (int cx_ = -10; cx_ < SP_W + 24; cx_ += 26) {
                    int r = 18 + ((cx_ * 7) & 7);
                    sp_disc(cx_, bank_y + ((cx_ / 26) & 1) * 5, r, mist);
                }
            }
        }
        /* drifting hazy background clouds */
        if (sky_dark < 230) {
            int par = (int)(-cam_y * S * 0.3f);
            for (int i = 0; i < 5; i++) {
                uint32_t h = sp_hash((uint32_t)i * 271u + 5u);
                int w = 36 + (int)(h % 28u);
                int x = (int)((h >> 5) % 300u + (uint32_t)(time_t_ * (3.0f + (float)i))) % 300 - 50;
                int y = (int)(((h >> 14) % 340u + (uint32_t)par) % 340u) - 30;
                px_t c = sp_mix(sky_at(y), SP_WHITE, 82 - sky_dark / 4);
                sp_ellipse(x + w / 2, y + 4, w / 2, 5, c);
                sp_disc(x + w / 3, y + 1, 7, c);
                sp_disc(x + w * 2 / 3, y + 2, 6, c);
            }
        }
    }

    /* 2. sculpted clouds, coiled trampolines, striped hot-air balloons */
    for (int i = 0; i < nplat; i++) {
        const plat_t *p = &plats[i];
        if (p->broken)
            continue;
        int sy = Y(p->y);
        if (sy < -24 || sy > SP_H + 24)
            continue;
        int x = X(p->x), w = (int)floorf(p->w * S + 0.5f);
        draw_cloud(x, sy, w, p->type, p->vx > 0 ? 1 : -1, sp_hash(p->id), time_t_);
        if (p->spring)
            draw_tramp(X(p->x + p->w * 0.5f), sy);
        if (p->jet)
            draw_balloon(X(p->x + p->w * 0.5f), sy - 9 + (int)floorf(sp_sin(time_t_ * 6.0f) * 1.7f + 0.5f), time_t_);
    }

    /* 3. sleek animated crows */
    for (int i = 0; i < ndrone; i++) {
        const drone_t *d = &drones[i];
        int sy = Y(d->y);
        if (sy < -20 || sy > SP_H + 20)
            continue;
        draw_crow(X(d->x), sy, d->vx > 0 ? 1 : -1, time_t_, d->id);
    }

    /* 4. adorable ginger tabby cat */
    if (!dead) {
        float tremble = pl.jet > 0 ? sp_rndf() * 0.25f : 0;
        draw_cat(X(pl.x), Y(pl.y), pl.stretch, pl.facing, pl.jet > 0, time_t_ + tremble);
    }

    /* 5. fluff, feathers & floating popups */
    for (int i = 0; i < NSPARK; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        float a = s->life / s->max;
        int sx = X(s->x), sy = Y(s->y);
        if (a > 0.5f)
            sp_fill(sx - 1, sy - 1, 3, 3, s->col);
        else
            sp_fill(sx - 1, sy - 1, 2, a > 0.2f ? 2 : 1, s->col);
    }
    for (int i = 0; i < NPOP; i++) {
        const pop_t *p = &pops[i];
        if (p->life <= 0)
            continue;
        int w = sp_text_w(SP_F_S, p->text), cx = sp_clampi(X(p->x), w / 2 + 6, SP_W - w / 2 - 6);
        int y = Y(p->y) - 8;
        if (y < 46) y = 46;
        text_sky(cx, y, p->text, p->col);
    }

    sp_hud_row("SCORE", sp_fmt("%ld", (long)score()), "HEIGHT", sp_fmt("%dm", (int)(max_h / 25.0f)), NULL, NULL);
    if (time_t_ < 1.6f && !dead)
        sp_banner(SP_W / 2, 52, "UP YOU GO!", sp_th.bright);
}

static const char *verdict(void) { return crashed ? "PECKED!" : "FELL DOWN"; }

/* ---- the card in the launcher: dreamy Ghibli sky, sculpted clouds, crow, ginger cat -- */
static void icon(int cx, int cy, float t)
{
    int mode = sp_th.accent == RGB(pal[1].accent[0], pal[1].accent[1], pal[1].accent[2]) ? 1 :
               sp_th.accent == RGB(pal[2].accent[0], pal[2].accent[1], pal[2].accent[2]) ? 2 : 0;
    draw_sky(mode, cx - 100, cy - 48, 200, 96, 0);
    if (mode == 2) {
        sp_disc_add(cx + 74, cy - 24, 16, sp_scale(RGB(230, 236, 255), 32));
        sp_disc(cx + 74, cy - 24, 9, RGB(246, 246, 228));
        sp_disc(cx + 70, cy - 27, 8, sp_mix(sky_top, sky_mid, 60));
        for (int i = 0; i < 14; i++) {
            uint32_t h = sp_hash((uint32_t)i * 613u + 17u);
            sp_px_add(cx - 96 + (int)(h % 192u), cy - 46 + (int)((h >> 8) % 60u), RGB(210, 222, 255));
        }
    } else {
        px_t sun = mode ? RGB(255, 214, 144) : RGB(255, 250, 206);
        sp_disc_add(cx + 74, cy - 24, 17, sp_scale(sun, 38));
        sp_disc(cx + 74, cy - 24, 10, sun);
    }

    float sway = sp_sin(t * 1.6f) * 14.0f;
    const float deck[3][2] = { { (float)cx - 48, (float)cy + 34 }, { (float)cx + 22 + sway, (float)cy + 12 },
                               { (float)cx - 30, (float)cy - 10 } };
    const int w = 40;
    draw_cloud((int)deck[0][0] - w / 2, (int)deck[0][1], w, T_SOLID, 1, 5, t);
    draw_cloud((int)deck[1][0] - w / 2, (int)deck[1][1], w, T_MOVE, sp_cos(t * 1.6f) > 0 ? 1 : -1, 2, t);
    draw_cloud((int)deck[2][0] - w / 2, (int)deck[2][1], w, T_SOLID, 1, 9, t);
    draw_tramp((int)deck[2][0], (int)deck[2][1]);
    draw_hot_balloon(cx - 76, cy - 16 + (int)(sp_sin(t * 2.0f) * 3.0f), 7, t);
    draw_crow(cx + 60 + (int)(sp_sin(t * 0.9f) * 12.0f), cy + 30, sp_cos(t * 0.9f) > 0 ? 1 : -1, t, 0);

    static const uint8_t from[4] = { 0, 0, 1, 2 }, to[4] = { 0, 1, 2, 0 };
    static const float peak[4] = { 22, 16, 14, 16 };
    float ph = fmodf(t, 2.8f) / 0.7f;
    int k = (int)ph;
    if (k > 3) k = 3;
    float u = ph - (float)k;
    float x = sp_lerp(deck[from[k]][0], deck[to[k]][0], u);
    float y = sp_lerp(deck[from[k]][1], deck[to[k]][1], u) - 4.0f * peak[k] * u * (1.0f - u) - 9;
    float st = u < 0.2f ? 1.35f - u * 1.75f : 1.0f;
    draw_cat((int)x, (int)y, st, to[k] == 0 && k ? -1 : 1, false, t);
}

/* for the start picture: adorable ginger tabby cat bounding right with waving tail (no sp_th) */
static void mascot(int x, int y, float t)
{
    float hop = fabsf(sp_sin(t * 5.0f));
    sp_shadow_ellipse(x, y - 1, (int)(10.0f - hop * 3.0f), 3, 165);
    draw_cat(x, y - 10 - (int)(hop * 14.0f), 1.0f + hop * 0.15f, 1, false, t);
}

const sp_game_t game_skyhop = {
    .name = "CLOUD CAT", .sub = "HOP INTO THE SKY",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK OR A/B: STEER", "SCREEN EDGES WRAP AROUND", "POUNCE ON CROWS: +300" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};

#ifdef SP_HOST
/* for the test that plays by itself */
void skyhop_player(float *x, float *y, float *vx, float *vy, float *jet, int *is_dead);
int skyhop_plat(int i, float *x, float *y, float *w, float *vx, int *flags);
int skyhop_drone(int i, float *x, float *y, float *vx);
float skyhop_speed(void);
int skyhop_stomps(void);

void skyhop_player(float *x, float *y, float *vx, float *vy, float *jet, int *is_dead)
{
    *x = pl.x; *y = pl.y; *vx = pl.vx; *vy = pl.vy; *jet = pl.jet; *is_dead = dead;
}

/* flags: 1 broken, 2 spring, 4 jetpack, 8 glass */
int skyhop_plat(int i, float *x, float *y, float *w, float *vx, int *flags)
{
    if (i < 0 || i >= nplat)
        return 0;
    const plat_t *p = &plats[i];
    *x = p->x; *y = p->y; *w = p->w; *vx = p->vx;
    *flags = (p->broken ? 1 : 0) | (p->spring ? 2 : 0) | (p->jet ? 4 : 0) | (p->type == T_GLASS ? 8 : 0);
    return 1;
}

int skyhop_drone(int i, float *x, float *y, float *vx)
{
    if (i < 0 || i >= ndrone)
        return 0;
    *x = drones[i].x; *y = drones[i].y; *vx = drones[i].vx;
    return 1;
}

float skyhop_speed(void) { return cfg ? cfg->speed : 1.0f; }
int skyhop_stomps(void) { return stomps; }
#endif
