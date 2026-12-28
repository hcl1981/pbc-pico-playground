/* zapbrick.c -- TOFFEE BREAK: CANDY SHOP CRUNCH.
 *
 * SPARKADE's ZAPBRICK (the page's chain-lightning brick breaker, every
 * length 2/3 of the page at 360 x 420) in a sweet shop: the bricks are
 * chocolate, candy and peppermint rock, a gumball bounces off a waffle,
 * golden toffees pop their neighbours, wrapped sweets fall and give
 * 3x GUM, FIZZ, WIDE and SPRINKLE. The rules are ZAPBRICK's.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define COLS 9
#define ROWS 8
#define SC   (2.0f / 3.0f)          /* page pixels -> ours */

/* the arena: rails at x = 2 and 237 and y = 44 */
#define AL   3.0f
#define AR   237.0f
#define AT   45.0f
#define BX0  5                      /* bricks: 22 x 12, 4 apart */
#define BY0  54
#define BW   22
#define BH   12
#define PX   26
#define PYS  16
#define PADY 260.0f
#define BR   5.0f                   /* the orb */
#define MAXBALL 8
#define TRAIL 8
#define NPART 160
#define NCHAIN 16
#define NIMPACT 16
#define NLASER 16
#define NDROP 4
#define NMOTE 16

enum { K_NONE, K_STD, K_ARMOR, K_VOLT };
enum { P_MULTI, P_CHAIN, P_WIDE, P_LASER };

typedef struct {
    float speed, maxspeed, padw, drop;
    int hz;                         /* flicker */
    int jag, nseg;                  /* of a brick's edges */
    px_t a, b, armor, orb;          /* two sweets, peppermint rock, the gumball */
} cfg_t;

static const cfg_t cfgs[3] = {
    { 310 * SC, 470 * SC, 0.28f * 234, 0.22f, 16, 1, 4,
      RGB(122, 66, 40), RGB(238, 92, 138), RGB(255, 248, 242), RGB(248, 76, 136) },
    { 380 * SC, 550 * SC, 0.245f * 234, 0.24f, 24, 2, 4,
      RGB(92, 48, 30), RGB(224, 132, 44), RGB(255, 246, 232), RGB(58, 164, 246) },
    { 450 * SC, 630 * SC, 0.215f * 234, 0.26f, 34, 2, 6,
      RGB(72, 204, 158), RGB(164, 102, 236), RGB(248, 244, 250), RGB(252, 106, 164) },
};

#define C_VOLT  RGB(255, 208, 56)    /* gold foil */
#define C_CHAIN RGB(255, 224, 102)
#define C_CRUMB RGB(168, 104, 56)
#define C_WAFER RGB(234, 166, 76)

/* the patisserie in three moods: morning strawberry-cream, golden caramel bakery, midnight mint parlor */
typedef struct {
    px_t wall_a, wall_b, wall_bot, dot;  /* warm boutique wallpaper + lower gradient tone */
    px_t shade;                          /* soft shadow tint */
    px_t ink;                            /* readable text colour */
    px_t spark;                          /* sugar sparkle */
    px_t awn_a, awn_b, trim;             /* scalloped patisserie awning */
} look_t;
static const look_t looks[3] = {
    { RGB(252, 238, 222), RGB(248, 214, 222), RGB(234, 198, 204), RGB(236, 182, 198), RGB(196, 150, 158),
      RGB(102, 46, 38), RGB(255, 92, 148), RGB(228, 78, 118), RGB(255, 248, 240), RGB(242, 196, 98) },
    { RGB(250, 230, 196), RGB(240, 204, 154), RGB(220, 178, 128), RGB(224, 174, 114), RGB(184, 134, 86),
      RGB(92, 44, 20), RGB(242, 104, 52), RGB(204, 96, 38), RGB(255, 244, 220), RGB(248, 204, 96) },
    { RGB(38, 24, 42), RGB(50, 32, 54), RGB(26, 16, 32), RGB(76, 48, 82), RGB(18, 10, 22),
      RGB(255, 236, 208), RGB(255, 224, 112), RGB(44, 158, 132), RGB(232, 248, 240), RGB(240, 198, 96) },
};

static const char *const pw_label[4] = { "3X GUM", "FIZZ", "WIDE", "SPRINKLE" };
static const char *const pw_sign[4] = { "3", "F", "W", "S" };
static const px_t pw_col[4] = { RGB(70, 170, 250), RGB(255, 206, 60), RGB(70, 204, 130), RGB(244, 76, 106) };

typedef struct { uint8_t kind, hp; float flash; } brick_t;
typedef struct {
    float x, y, vx, vy;
    bool stuck;
    uint8_t tn;
    int16_t tx[TRAIL], ty[TRAIL];
} ball_t;
typedef struct { float x, y; uint8_t type; } drop_t;
typedef struct { float x, y; } laser_t;
typedef struct { int16_t x0, y0, x1, y1; float life, max; uint16_t seed; uint8_t gold; } bolt_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; } part_t;
typedef struct { float x, y, vx, vy, ph; } mote_t;

static const cfg_t *cfg;
static int mode_now;
static brick_t bricks[ROWS][COLS];
static int nbricks;
static ball_t balls[MAXBALL];
static int nballs;
static drop_t drops[NDROP];
static int ndrops;
static laser_t lasers[NLASER];
static int nlasers;
static bolt_t chains[NCHAIN], impacts[NIMPACT], ambient;
static part_t *parts;               /* NPART, from sp_alloc */
static int npart;
static mote_t motes[NMOTE];

static int level, pts, lives, combo;
static float tm, flash, shake, amb_t;
static float wide_t, chain_t, laser_t_, laser_cd;
static float pad_x, pad_w, pad_v;
static int pad_dir;
static bool over;
static char ban_txt[24];
static float ban_t;
static px_t ban_col;
static float snd_free;
static int snd_prio;

/* ---- sound: one voice, so the more important effect wins --------------------- */
static bool snd(int ms, int prio)
{
    if (tm < snd_free) {
        if (prio < snd_prio)
            return false;
        sp_snd_flush();
    }
    snd_free = tm + (float)ms * 0.001f;
    snd_prio = prio;
    return true;
}

/* a soft bop off the waffle */
static void snd_paddle(void) { if (snd(55, 1)) { sp_tone(392, 25); sp_tone(523, 30); } }

/* a music-box plink, one step up the scale with every sweet of a combo */
static void snd_brick(void)
{
    static const uint16_t base[13] = { 523, 587, 659, 784, 880, 1047, 1175, 1319, 1568, 1760, 2093, 2349, 2637 };
    unsigned b = base[combo > 12 ? 12 : combo];
    if (snd(60, 1)) { sp_tone(b, 20); sp_tone(b * 2, 40); }
}

/* popping candy */
static void snd_chain(void)
{
    if (!snd(126, 2))
        return;
    for (unsigned i = 0; i < 9; i++) {
        sp_tone(600 + i * 90 + (i & 1) * 300, 9);
        sp_noise(5);
    }
}

static void snd_laser(void) { if (snd(40, 0)) { sp_tone(1760, 15); sp_tone(2217, 25); } }
static void snd_power(void)
{
    if (snd(140, 2)) { sp_tone(659, 35); sp_tone(784, 35); sp_tone(1047, 35); sp_tone(1319, 35); }
}
static void snd_lose(void)
{
    if (snd(360, 3)) { sp_sweep(523, 392, 120); sp_sweep(392, 262, 120); sp_sweep(262, 131, 120); }
}
static void snd_clear(void)
{
    if (snd(280, 3)) { sp_tone(523, 65); sp_tone(659, 65); sp_tone(784, 65); sp_tone(1047, 85); }
}

/* ---- small things ------------------------------------------------------------- */
static void banner(const char *s, px_t c)
{
    strncpy(ban_txt, s, sizeof ban_txt - 1);
    ban_txt[sizeof ban_txt - 1] = 0;
    ban_col = c;
    ban_t = 1.4f;
}

static void spark(float x, float y, float spd, float life, float max, px_t col)
{
    if (npart >= NPART || !parts)
        return;
    float a = sp_rndf() * SP_TAU;
    part_t *p = &parts[npart++];
    p->x = x; p->y = y;
    p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
    p->life = life; p->max = max; p->col = col;
}

static void impact_sparks(float x, float y, px_t col, int n)
{
    for (int i = 0; i < n; i++)
        spark(x, y, (60 + sp_rndf() * 140) * SC, 0.18f + sp_rndf() * 0.18f, 0.36f, col);
}

static void add_bolt(bolt_t *pool, int n, float x0, float y0, float x1, float y1, float life, bool gold)
{
    bolt_t *b = &pool[0];
    for (int i = 0; i < n; i++) {
        if (pool[i].life <= 0) { b = &pool[i]; break; }
        if (pool[i].life < b->life) b = &pool[i];
    }
    b->x0 = (int16_t)x0; b->y0 = (int16_t)y0; b->x1 = (int16_t)x1; b->y1 = (int16_t)y1;
    b->life = b->max = life;
    b->seed = (uint16_t)sp_rand();
    b->gold = gold;
}

static inline float brick_cx(int c) { return (float)(BX0 + c * PX) + BW * 0.5f; }
static inline float brick_cy(int r) { return (float)(BY0 + r * PYS) + BH * 0.5f; }

/* ---- levels: the page's six patterns ------------------------------------------- */
static void build_level(int lvl)
{
    ndrops = nlasers = 0;
    nbricks = 0;
    int pat = (lvl - 1) % 6;
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            brick_t *b = &bricks[r][c];
            b->kind = K_NONE; b->hp = 0; b->flash = 0;
            bool place = true;
            if (pat == 1) {                         /* diamond */
                int dc = c > 4 ? c - 4 : 4 - c;
                int dr2 = 2 * r - 7;                /* 2 * (r - 3.5) */
                if (dr2 < 0) dr2 = -dr2;
                place = 2 * dc + dr2 <= 9;
            } else if (pat == 2)                    /* twin cores */
                place = c != 4 && !(r == 0 && (c == 0 || c == 8));
            else if (pat == 3)                      /* chevron */
                place = (r + c) % 2 == 0 || r == 0 || r == ROWS - 1;
            else if (pat == 4)                      /* fortress ring */
                place = !(r >= 2 && r <= 5 && c >= 3 && c <= 5);
            else if (pat == 5)                      /* stripes */
                place = r % 2 == 0 || c % 2 == 1;
            if (!place)
                continue;
            b->kind = K_STD; b->hp = 1;
            if (sp_rndf() < 0.14f)
                b->kind = K_VOLT;
            else if (r < 2 + lvl / 3 && sp_rndf() < 0.35f + (float)lvl * 0.04f) {
                b->kind = K_ARMOR;
                b->hp = lvl >= 4 ? 3 : 2;
            }
            nbricks++;
        }
    }
}

static void ball_on_paddle(void)
{
    nballs = 1;
    ball_t *b = &balls[0];
    b->x = pad_x; b->y = PADY - 11;
    b->vx = b->vy = 0;
    b->stuck = true;
    b->tn = 0;
}

static void launch(void)
{
    float spd = cfg->speed + (float)(level - 1) * 18 * SC;
    if (spd > cfg->maxspeed) spd = cfg->maxspeed;
    bool any = false;
    for (int i = 0; i < nballs; i++) {
        ball_t *b = &balls[i];
        if (!b->stuck)
            continue;
        b->stuck = false;
        float ang = -SP_PI * 0.5f + (sp_rndf() - 0.5f) * 0.5f;
        b->vx = sp_cos(ang) * spd;
        b->vy = sp_sin(ang) * spd;
        any = true;
    }
    if (any)
        snd_paddle();
}

/* ---- a brick is hit -------------------------------------------------------------- */
static void damage(int r, int c, int depth)
{
    brick_t *b = &bricks[r][c];
    if (b->kind == K_NONE)
        return;
    b->hp--;
    b->flash = 1.0f;
    float cx = brick_cx(c), cy = brick_cy(r);

    if (b->hp > 0) {
        snd_brick();
        for (int i = 0; i < 6; i++)
            spark(cx, cy, 110 * SC, 0.25f, 0.25f, C_CRUMB);
        return;
    }

    int kind = b->kind;
    b->kind = K_NONE;
    nbricks--;
    add_bolt(impacts, NIMPACT, cx - 8, cy, cx + (sp_rndf() - 0.5f) * 12, cy + (sp_rndf() - 0.5f) * 18, 0.2f, false);
    add_bolt(impacts, NIMPACT, cx + 8, cy, cx + (sp_rndf() - 0.5f) * 12, cy + (sp_rndf() - 0.5f) * 18, 0.2f, false);
    combo++;
    int bonus = combo * 15;
    pts += (kind == K_VOLT ? 250 : kind == K_ARMOR ? 200 : 100) + (bonus > 200 ? 200 : bonus);

    for (int i = 0; i < 12; i++)
        spark(cx, cy, (60 + sp_rndf() * 190) * SC, 0.35f + sp_rndf() * 0.25f, 0.6f,
              kind == K_VOLT ? C_VOLT : (i & 1) ? sp_th.accent : C_CRUMB);

    if (sp_rndf() < cfg->drop && ndrops < NDROP) {
        drop_t *d = &drops[ndrops++];
        d->x = cx; d->y = cy;
        d->type = (uint8_t)sp_rnd(4);
    }

    /* the cascade: a capacitor, or any brick while CHAIN is on */
    bool chain = (kind == K_VOLT || (chain_t > 0 && depth == 0)) && depth < 3;
    if (chain && nbricks > 0) {
        snd_chain();
        if (shake < 0.14f) shake = 0.14f;
        int jump = kind == K_VOLT ? 3 : 2, n = 0;
        int8_t tr[3], tc[3];
        for (int k = 0; k < jump; k++) {            /* the nearest ones, within 150 page pixels */
            float best = 100.0f * 100.0f;
            int br = -1, bc = -1;
            for (int rr = 0; rr < ROWS; rr++)
                for (int cc = 0; cc < COLS; cc++) {
                    if (bricks[rr][cc].kind == K_NONE)
                        continue;
                    bool used = false;
                    for (int j = 0; j < n; j++)
                        if (tr[j] == rr && tc[j] == cc) used = true;
                    if (used)
                        continue;
                    float dx = (float)((cc - c) * PX), dy = (float)((rr - r) * PYS);
                    float d = dx * dx + dy * dy;
                    if (d < best) { best = d; br = rr; bc = cc; }
                }
            if (br < 0)
                break;
            tr[n] = (int8_t)br; tc[n] = (int8_t)bc; n++;
        }
        for (int j = 0; j < n; j++) {
            add_bolt(chains, NCHAIN, cx, cy, brick_cx(tc[j]), brick_cy(tr[j]), 0.28f, kind == K_VOLT);
            damage(tr[j], tc[j], depth + 1);
        }
    } else
        snd_brick();
}

/* ---- start ------------------------------------------------------------------------ */
static void start(int mode)
{
    mode_now = sp_clampi(mode, 0, 2);
    cfg = &cfgs[mode_now];
    parts = sp_alloc(sizeof(part_t) * NPART);
    npart = 0;
    level = 1; pts = 0; lives = 3; combo = 0;
    tm = 0; flash = 0; shake = 0; amb_t = 1.6f;
    wide_t = chain_t = laser_t_ = laser_cd = 0;
    pad_x = (AL + AR) * 0.5f; pad_w = cfg->padw; pad_v = 0; pad_dir = 0;
    over = false;
    snd_free = 0; snd_prio = 0;
    sp_voice(SP_WV_TRI);
    memset(chains, 0, sizeof chains);
    memset(impacts, 0, sizeof impacts);
    memset(&ambient, 0, sizeof ambient);
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x = sp_rndf() * SP_W; m->y = sp_rndf() * SP_H;
        m->vx = (sp_rndf() - 0.5f) * 0.02f * SP_W;
        m->vy = (-0.008f - sp_rndf() * 0.018f) * SP_H;
        m->ph = sp_rndf() * SP_TAU;
    }
    build_level(level);
    ball_on_paddle();
    static const char *const names[3] = { "NORMAL - SHELF 1", "FAST - SHELF 1", "EXTREME - SHELF 1" };
    banner(names[mode_now], sp_th.bright);
}

static void next_level(void)
{
    level++;
    snd_clear();
    flash = 0.45f;
    wide_t = chain_t = laser_t_ = 0;
    build_level(level);
    ball_on_paddle();
    banner(sp_fmt("SHELF %d!", level), C_CHAIN);
}

/* ---- one ball, one small step ------------------------------------------------------ */
static void ball_step(ball_t *b, float h)
{
    b->x += b->vx * h;
    b->y += b->vy * h;

    if (b->x - BR < AL) {
        b->x = AL + BR; b->vx = fabsf(b->vx);
        impact_sparks(AL, b->y, sp_th.accent, 6);
    }
    if (b->x + BR > AR) {
        b->x = AR - BR; b->vx = -fabsf(b->vx);
        impact_sparks(AR, b->y, sp_th.accent, 6);
    }
    if (b->y - BR < AT) {
        b->y = AT + BR; b->vy = fabsf(b->vy);
        impact_sparks(b->x, AT, sp_th.accent, 6);
    }

    /* the paddle: where it is hit sets the angle */
    if (b->vy > 0 && b->y + BR >= PADY - 5 && b->y - BR <= PADY + 7 &&
        b->x >= pad_x - pad_w * 0.5f - BR && b->x <= pad_x + pad_w * 0.5f + BR) {
        float hit = sp_clampf((b->x - pad_x) / (pad_w * 0.5f), -1, 1);
        float spd = sqrtf(b->vx * b->vx + b->vy * b->vy) * 1.006f;
        if (spd > cfg->maxspeed) spd = cfg->maxspeed;
        float ang = -SP_PI * 0.5f + hit * 1.12f;
        b->vx = sp_cos(ang) * spd;
        b->vy = sp_sin(ang) * spd;
        b->y = PADY - 5 - BR;
        combo = 0;
        impact_sparks(b->x, PADY - 3, C_WAFER, 9);
        add_bolt(impacts, NIMPACT, b->x, PADY, b->x + (sp_rndf() - 0.5f) * 30, PADY - 17, 0.16f, false);
        snd_paddle();
    }

    /* bricks: only those the orb can touch */
    int r0 = (int)floorf((b->y - BR - BY0) / PYS), r1 = (int)floorf((b->y + BR - BY0) / PYS);
    int c0 = (int)floorf((b->x - BR - BX0) / PX), c1 = (int)floorf((b->x + BR - BX0) / PX);
    if (r1 < 0 || r0 >= ROWS || c1 < 0 || c0 >= COLS)
        return;
    if (r0 < 0) r0 = 0;
    if (c0 < 0) c0 = 0;
    if (r1 > ROWS - 1) r1 = ROWS - 1;
    if (c1 > COLS - 1) c1 = COLS - 1;
    for (int r = r1; r >= r0; r--)
        for (int c = c1; c >= c0; c--) {
            if (bricks[r][c].kind == K_NONE)
                continue;
            float bx = (float)(BX0 + c * PX), by = (float)(BY0 + r * PYS);
            float nx = sp_clampf(b->x, bx, bx + BW), ny = sp_clampf(b->y, by, by + BH);
            float dx = b->x - nx, dy = b->y - ny;
            float d2 = dx * dx + dy * dy;
            if (d2 > BR * BR)
                continue;
            if (d2 > 0.0001f) {
                /* away from the brick, and out of it, so one touch is one hit */
                if (fabsf(dx) > fabsf(dy)) b->vx = dx > 0 ? fabsf(b->vx) : -fabsf(b->vx);
                else                       b->vy = dy > 0 ? fabsf(b->vy) : -fabsf(b->vy);
                float d = sqrtf(d2), push = (BR - d + 0.2f) / d;
                b->x += dx * push; b->y += dy * push;
            } else
                b->vy = -b->vy;
            if (fabsf(b->vy) < 95 * SC) b->vy = (b->vy >= 0 ? 1 : -1) * 95 * SC;
            damage(r, c, 0);
            return;
        }
}

/* ---- update ------------------------------------------------------------------------ */
static void age_bolts(bolt_t *p, int n, float dt)
{
    for (int i = 0; i < n; i++)
        if (p[i].life > 0) p[i].life -= dt;
}

static bool update(const sp_in_t *in, float dt)
{
    if (over)
        return false;
    tm += dt;
    flash -= dt * 2.2f; if (flash < 0) flash = 0;
    shake -= dt; if (shake < 0) shake = 0;
    if (ban_t > 0) ban_t -= dt;

    float damp = 1.0f - 3.7f * dt;              /* 0.94 per frame of the page */
    if (damp < 0) damp = 0;
    for (int i = npart - 1; i >= 0; i--) {
        part_t *p = &parts[i];
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
        if (p->life <= 0) parts[i] = parts[--npart];
    }
    age_bolts(chains, NCHAIN, dt);
    age_bolts(impacts, NIMPACT, dt);
    age_bolts(&ambient, 1, dt);
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -4) { m->y = SP_H + 4; m->x = sp_rndf() * SP_W; }
        if (m->x < -4) m->x = SP_W + 4; else if (m->x > SP_W + 4) m->x = -4;
    }
    amb_t -= dt;
    if (amb_t <= 0) {                           /* a distant arc at one of the rails */
        amb_t = 1.5f + sp_rndf() * 2.6f;
        bool left = sp_rnd(2) == 0;
        float y1 = AT + sp_rndf() * (SP_H * 0.65f);
        float x1 = left ? AL + 6 + sp_rndf() * 26 : AR - 6 - sp_rndf() * 26;
        add_bolt(&ambient, 1, x1, y1, left ? AL - 1 : AR, y1 + (sp_rndf() - 0.5f) * 93, 0.22f, false);
    }
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
            if (bricks[r][c].flash > 0) {
                bricks[r][c].flash -= dt * 5;
                if (bricks[r][c].flash < 0) bricks[r][c].flash = 0;
            }

    if (wide_t > 0)   { wide_t -= dt;   if (wide_t < 0) wide_t = 0; }
    if (chain_t > 0)  { chain_t -= dt;  if (chain_t < 0) chain_t = 0; }
    if (laser_t_ > 0) { laser_t_ -= dt; if (laser_t_ < 0) laser_t_ = 0; }

    float target = cfg->padw * (wide_t > 0 ? 1.48f : 1.0f);
    float k = dt * 10; if (k > 1) k = 1;
    pad_w += (target - pad_w) * k;

    /* the paddle: slow at first for aiming, then a little faster than the page's keys
     * (there is no mouse here) */
    int dir = in->dx;
    if (dir) {
        if (dir != pad_dir) pad_v = 60;
        pad_v += 1100 * dt;
        if (pad_v > 330) pad_v = 330;
        pad_x += (float)dir * pad_v * dt;
    } else
        pad_v = 0;
    pad_dir = dir;
    float half = pad_w * 0.5f;
    pad_x = sp_clampf(pad_x, AL + half, AR - half);

    if (in->pressed & (SP_B | SP_C))
        launch();

    bool flying = false;
    for (int i = 0; i < nballs; i++)
        if (!balls[i].stuck) flying = true;

    /* twin lasers fire by themselves */
    if (laser_t_ > 0 && flying) {
        laser_cd -= dt;
        if (laser_cd <= 0) {
            laser_cd = 0.28f;
            for (int s = -1; s <= 1; s += 2)
                if (nlasers < NLASER) {
                    lasers[nlasers].x = pad_x + (float)s * pad_w * 0.42f;
                    lasers[nlasers].y = PADY - 7;
                    nlasers++;
                }
            snd_laser();
        }
    }
    for (int i = nlasers - 1; i >= 0; i--) {
        laser_t *l = &lasers[i];
        bool gone = false;
        for (int s = 0; s < 4 && !gone; s++) {
            l->y -= 760 * SC * dt * 0.25f;
            if (l->y < AT) { gone = true; break; }
            int c = (int)floorf((l->x - BX0) / PX), r = (int)floorf((l->y - BY0) / PYS);
            if (r >= 0 && r < ROWS && c >= 0 && c < COLS && bricks[r][c].kind != K_NONE &&
                l->x <= (float)(BX0 + c * PX + BW) && l->y <= (float)(BY0 + r * PYS + BH)) {
                damage(r, c, 0);
                gone = true;
            }
        }
        if (gone) lasers[i] = lasers[--nlasers];
    }

    /* capsules */
    for (int i = ndrops - 1; i >= 0; i--) {
        drop_t *d = &drops[i];
        d->y += 175 * SC * dt;
        if (d->y > SP_H + 20) { drops[i] = drops[--ndrops]; continue; }
        if (fabsf(d->y - PADY) < 12 && fabsf(d->x - pad_x) < pad_w * 0.5f + 9) {
            snd_power();
            banner(pw_label[d->type], pw_col[d->type]);
            if (d->type == P_WIDE) wide_t = 12;
            else if (d->type == P_CHAIN) chain_t = 10;
            else if (d->type == P_LASER) laser_t_ = 9;
            else {
                int cur = nballs;
                float cs = sp_cos(0.32f), sn = sp_sin(0.32f);
                for (int j = 0; j < cur && nballs < 7; j++) {
                    ball_t *src = &balls[j];
                    if (src->stuck)
                        continue;
                    for (int s = -1; s <= 1; s += 2) {
                        if (nballs >= MAXBALL)
                            break;
                        ball_t *nb = &balls[nballs++];
                        *nb = *src;
                        nb->tn = 0;
                        nb->vx = src->vx * cs - src->vy * sn * (float)s;
                        nb->vy = src->vy * cs + src->vx * sn * (float)s;
                    }
                }
            }
            drops[i] = drops[--ndrops];
        }
    }

    /* the orbs */
    for (int i = nballs - 1; i >= 0; i--) {
        ball_t *b = &balls[i];
        if (b->stuck) {
            b->x = pad_x; b->y = PADY - 11;
            continue;
        }
        float spd = sqrtf(b->vx * b->vx + b->vy * b->vy);
        int n = (int)(spd * dt / 2.5f) + 1;
        float h = dt / (float)n;
        for (int s = 0; s < n; s++)
            ball_step(b, h);
        if (b->tn < TRAIL) b->tn++;
        for (int j = TRAIL - 1; j > 0; j--) { b->tx[j] = b->tx[j - 1]; b->ty[j] = b->ty[j - 1]; }
        b->tx[0] = (int16_t)b->x; b->ty[0] = (int16_t)b->y;
        if (b->y - BR > SP_H + 13)
            balls[i] = balls[--nballs];
    }

    if (nballs == 0) {
        lives--;
        snd_lose();
        shake = 0.3f;
        flash = 0.45f;
        if (lives <= 0) {
            over = true;
            return false;
        }
        wide_t = chain_t = laser_t_ = 0;
        ball_on_paddle();
        banner(sp_fmt("%d LEFT", lives), RGB(255, 77, 109));
        return true;
    }
    if (nbricks == 0)
        next_level();
    return true;
}

/* ---- drawing ------------------------------------------------------------------------- */
static int ox, oy;                              /* the shake */

static inline void pset(int x, int y, px_t c)
{
    if ((unsigned)x < SP_W && (unsigned)y < SP_H)
        sp_fb[y * SP_W + x] = c;
}

/* a sugar glint: four points, r pixels long */
static void glint(int x, int y, int r, px_t c)
{
    sp_fill(x - r, y, 2 * r + 1, 1, c);
    sp_fill(x, y - r, 1, 2 * r + 1, c);
    if (r > 2)
        sp_fill(x - 1, y - 1, 3, 3, c);
}

/* the soft shadow a sweet of w x h casts onto the patisserie wall */
static void shadow(int x, int y, int w, int h, px_t c)
{
    (void)c;
    sp_dim_rect(x + 2, y + h, w - 1, 2, 200);
    sp_dim_rect(x + w, y + 2, 2, h - 1, 206);
}

/* sculpted artisanal Belgian chocolate bar: twin bevelled moulded squares with caramel sheen */
static void sweet_choc(int x, int y, int w, int h, px_t c, px_t light, px_t dark)
{
    px_t deep = sp_scale(dark, 185);
    px_t glint_c = sp_mix(light, SP_WHITE, 120);
    sp_bevel(x, y, w, h, c, 72);
    sp_frame(x, y, w, h, deep);
    sp_fill(x + 1, y + 1, w - 2, 1, light);
    /* centre groove dividing the two moulded pillows */
    int mid = x + w / 2;
    sp_fill(mid - 1, y + 1, 1, h - 2, deep);
    sp_fill(mid, y + 1, 1, h - 2, light);
    /* twin raised inner chocolate facets */
    int pw = w / 2 - 4;
    if (pw > 3 && h > 6) {
        sp_bevel(x + 2, y + 2, pw, h - 4, sp_mix(c, light, 55), 88);
        sp_bevel(mid + 1, y + 2, pw, h - 4, sp_mix(c, light, 55), 88);
        pset(x + 3, y + 3, glint_c);
        pset(mid + 2, y + 3, glint_c);
    }
}

/* glossy artisan glazed bonbon: rounded dome with vertical sheen and sugar-glaze highlight */
static void sweet_candy(int x, int y, int w, int h, px_t c, px_t light, px_t dark)
{
    px_t rim = sp_scale(dark, 175);
    px_t top_c = sp_mix(c, light, 75);
    px_t bot_c = sp_mix(c, dark, 110);
    sp_rrect(x, y, w, h, 4, rim);
    sp_rrect(x + 1, y + 1, w - 2, h - 2, 3, c);
    if (h > 4)
        sp_vgrad(x + 2, y + 1, w - 4, h - 2, top_c, bot_c);
    /* bright curved sugar-glaze reflection along top-left & warm rim bounce at bottom */
    sp_fill(x + 3, y + 2, w - 8, 2, light);
    sp_fill(x + 3, y + 2, 4, 1, SP_WHITE);
    pset(x + 8, y + 2, SP_WHITE);
    sp_fill(x + 4, y + h - 3, w - 8, 1, sp_mix(c, light, 90));
}

/* peppermint swirl rock: glossy cream candy with two-tone diagonal crimson stripes,
 * gleaming gold-foil band when whole (hp 3), sugar crystal cracks when worn (hp 1) */
static void sweet_rock(int x, int y, int w, int h, px_t c, int hp, int slide)
{
    const px_t red = RGB(224, 48, 76), rose = RGB(248, 128, 152);
    px_t rim = hp >= 3 ? RGB(204, 146, 22) : RGB(178, 108, 122);
    sp_rrect(x, y, w, h, 3, rim);
    sp_rrect(x + 1, y + 1, w - 2, h - 2, 2, c);
    for (int j = 1; j < h - 1; j++)
        for (int i = -((j + slide) % 7); i < w - 1; i += 7) {
            int a = i < 1 ? 1 : i, b = i + 3 > w - 1 ? w - 1 : i + 3;
            if (b > a) {
                sp_fill(x + a, y + j, b - a, 1, red);
                if (b - a >= 2)
                    pset(x + a, y + j, rose);
            }
        }
    /* curved glossy highlight across the candy */
    sp_fill_add(x + 2, y + 2, w - 5, 1, RGB(70, 70, 70));
    sp_fill(x + 3, y + 2, 4, 1, SP_WHITE);
    if (hp >= 3) {
        /* gold foil top & bottom bands */
        sp_fill(x + 1, y, w - 2, 2, RGB(246, 198, 66));
        sp_fill(x + 2, y, w - 4, 1, RGB(255, 240, 168));
        sp_fill(x + 1, y + h - 2, w - 2, 2, RGB(206, 144, 24));
    } else if (hp == 1) {
        const px_t ink = RGB(86, 16, 36);
        sp_line(x + 5, y + 1, x + 9, y + 5, ink);
        sp_line(x + 9, y + 5, x + 7, y + 8, ink);
        sp_line(x + 7, y + 8, x + 13, y + h - 2, ink);
        sp_line(x + w - 4, y + 2, x + w - 8, y + 6, ink);
        pset(x + 10, y + 5, SP_WHITE);
    }
}

/* golden foil caramel toffee: faceted pillow with crinkled flared wrapper twists & warm aura */
static void sweet_toffee(int x, int y, int w, int h, int beat)
{
    const px_t gold = C_VOLT, deep = RGB(166, 98, 12), mid = RGB(228, 158, 28), light = RGB(255, 244, 176);
    int m = y + h / 2;
    sp_ellipse_add(x + w / 2, m, w / 2 + 2, h / 2 + 2, sp_scale(RGB(255, 200, 48), beat ? 44 : 24));
    /* crinkled flared foil twist wings on left and right */
    sp_tri(x, y, x, y + h - 1, x + 6, m, mid);
    sp_tri(x + w - 1, y, x + w - 1, y + h - 1, x + w - 7, m, mid);
    sp_line(x, y + 1, x + 5, m - 1, light);
    sp_line(x + w - 1, y + 1, x + w - 6, m - 1, light);
    sp_fill(x, y, 1, h, deep);
    sp_fill(x + w - 1, y, 1, h, deep);
    /* sculpted central caramel foil cushion */
    sp_rrect(x + 4, y, w - 8, h, 3, deep);
    sp_vgrad(x + 5, y + 1, w - 10, h - 2, light, mid);
    sp_fill(x + 5, y + 3, w - 10, h - 6, gold);
    sp_fill(x + 6, y + 1, w - 12, 1, SP_WHITE);
    sp_fill(x + 5, y + h - 2, w - 10, 1, deep);
    /* pinched wrapper pleats */
    sp_fill(x + 4, y + 2, 1, h - 4, deep);
    sp_fill(x + w - 5, y + 2, 1, h - 4, deep);
    glint(x + w / 2, m, 2 + beat, SP_WHITE);
    if (beat) {
        pset(x + w / 2 + 3, m - 3, light);
        pset(x + w / 2 - 3, m + 3, light);
    }
}

static void draw_bricks(const look_t *lk)
{
    px_t base[2] = { cfg->a, cfg->b }, light[2], dark[2];
    for (int i = 0; i < 2; i++) {
        light[i] = sp_mix(base[i], SP_WHITE, 108);
        dark[i] = sp_scale(base[i], 162);
    }
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            const brick_t *b = &bricks[r][c];
            if (b->kind == K_NONE)
                continue;
            int x = BX0 + c * PX + ox, y = BY0 + r * PYS + oy;
            shadow(x, y, BW, BH, lk->shade);
            if (b->flash > 0.1f) {                  /* just hit: sugar flash */
                sweet_candy(x, y, BW, BH, SP_WHITE, SP_WHITE, RGB(255, 200, 214));
                continue;
            }
            if (b->kind == K_VOLT)
                sweet_toffee(x, y, BW, BH, sp_sin(tm * 11 + (float)c) > 0.3f);
            else if (b->kind == K_ARMOR)
                sweet_rock(x, y, BW, BH, cfg->armor, b->hp, r * 3 + c * 2);
            else if ((r + c) & 1)
                sweet_candy(x, y, BW, BH, base[1], light[1], dark[1]);
            else
                sweet_choc(x, y, BW, BH, base[0], light[0], dark[0]);
        }
}

/* Parisian patisserie parlor: softly shaded vertical striped wallpaper with damask dots,
 * 3D-shaded scalloped awning with gold braid trim and soft drop shadow */
static void draw_shop(const look_t *lk, int x0, int y0, int w, int h, int awn)
{
    for (int i = 0; i * 16 < w; i++) {
        int sw = w - i * 16 < 16 ? w - i * 16 : 16;
        px_t top_c = (i & 1) ? lk->wall_b : lk->wall_a;
        px_t bot_c = sp_mix(top_c, lk->wall_bot, 150);
        sp_vgrad(x0 + i * 16, y0, sw, h, top_c, bot_c);
        /* delicate hairline seam between wallpaper strips */
        if (i > 0)
            sp_fill(x0 + i * 16, y0, 1, h, sp_mix(lk->wall_a, lk->dot, 90));
        if ((i & 1) && sw == 16)
            for (int y = y0 + 14 + (i & 2) * 6; y < y0 + h - 4; y += 26) {
                /* dainty diamond damask motif */
                pset(x0 + i * 16 + 8, y - 2, lk->dot);
                sp_fill(x0 + i * 16 + 7, y - 1, 3, 1, lk->dot);
                sp_fill(x0 + i * 16 + 6, y, 5, 1, lk->dot);
                sp_fill(x0 + i * 16 + 7, y + 1, 3, 1, lk->dot);
                pset(x0 + i * 16 + 8, y + 2, lk->dot);
            }
    }
    if (awn <= 0)
        return;
    /* soft awning shadow on the wall below */
    sp_dim_rect(x0, y0 + awn - 2, w, 5, 200);
    for (int i = 0; i * 20 < w; i++) {
        int sx = x0 + i * 20;
        int sw = w - i * 20 < 20 ? w - i * 20 : 20;
        px_t c = (i & 1) ? lk->awn_b : lk->awn_a;
        px_t hi = sp_mix(c, SP_WHITE, 55);
        px_t dk = sp_scale(c, 196);
        sp_vgrad(sx, y0, sw, awn - 9, hi, c);
        if (sw >= 10) {
            sp_disc(sx + 10, y0 + awn - 9, 10, dk);
            sp_disc(sx + 10, y0 + awn - 10, 9, c);
        }
        sp_fill(sx, y0, 1, awn - 9, dk);
    }
    /* gold braid trim along awning hem */
    sp_fill(x0, y0 + awn - 11, w, 1, lk->trim);
}

/* 3D cylindrical peppermint candy-cane rails down both sides */
static void draw_canes(void)
{
    const px_t red = RGB(222, 46, 74), red_hi = RGB(255, 136, 158), red_dk = RGB(144, 22, 46);
    const px_t cr = RGB(255, 248, 240), cr_dk = RGB(214, 194, 186);
    int s = (int)(tm * 8) % 8;
    for (int y = 44 - 8; y < SP_H; y += 8) {
        int yy = y + s;
        /* left rail (x = 0..3) */
        sp_fill(0 + ox, yy, 1, 4, red_hi);
        sp_fill(1 + ox, yy, 1, 4, red);
        sp_fill(2 + ox, yy, 1, 4, red_dk);
        sp_fill(0 + ox, yy + 4, 1, 4, SP_WHITE);
        sp_fill(1 + ox, yy + 4, 1, 4, cr);
        sp_fill(2 + ox, yy + 4, 1, 4, cr_dk);
        /* right rail (x = 237..239) */
        sp_fill(237 + ox, yy, 1, 4, SP_WHITE);
        sp_fill(238 + ox, yy, 1, 4, cr);
        sp_fill(239 + ox, yy, 1, 4, cr_dk);
        sp_fill(237 + ox, yy + 4, 1, 4, red_hi);
        sp_fill(238 + ox, yy + 4, 1, 4, red);
        sp_fill(239 + ox, yy + 4, 1, 4, red_dk);
    }
}

/* popping-candy chain burst: crisp luminous sugar-starlight stream + fizzy bubbles
 * + expanding pop ring at the hit sweet (a = 256 .. 0) */
static void strand(int x0, int y0, int x1, int y1, int a, bool gold, px_t spark)
{
    px_t c = gold ? RGB(255, 198, 44) : RGB(255, 92, 168);
    px_t hi = gold ? RGB(255, 248, 188) : RGB(255, 224, 240);
    px_t halo = sp_scale(c, a * 95 >> 8);
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1.0f) len = 1.0f;
    float nx = -dy / len, ny = dx / len;

    /* crisp glowing sugar-fizz energy beam while fresh */
    if (a > 70) {
        sp_line_add(x0, y0 - 1, x1, y1 - 1, halo);
        sp_line_add(x0, y0 + 1, x1, y1 + 1, halo);
        sp_line(x0, y0, x1, y1, sp_mix(c, SP_WHITE, a > 170 ? 150 : 60));
        if (a > 150)
            sp_line_add(x0, y0, x1, y1, sp_scale(hi, a));
    }

    /* lively popping-candy fizz bubbles & tiny sugar stars sparkling along the arc */
    int steps = 5;
    for (int i = 1; i < steps; i++) {
        float u = (float)i / (float)steps;
        uint32_t h = sp_hash((uint32_t)(x0 * 31 + y0 * 17 + x1 * 13 + i * 97));
        float spread = ((float)(h & 15) / 7.5f - 1.0f) * (3.0f + (float)(256 - a) * 0.03f);
        int bx = x0 + (int)(dx * u + nx * spread);
        int by = y0 + (int)(dy * u + ny * spread);
        if (a > 120 && (i & 1)) {
            glint(bx, by, 1 + (a > 190 ? 1 : 0), (i == 3) ? SP_WHITE : hi);
        } else {
            int r = (a > 160 && (h & 16)) ? 2 : 1;
            sp_disc(bx, by, r, (h & 32) ? hi : c);
            if (r >= 2)
                pset(bx - 1, by - 1, SP_WHITE);
        }
    }

    /* crisp popping starburst ring at the target sweet */
    int pr = 3 + (256 - a) / 28;
    sp_circle_add(x1, y1, pr, sp_scale(c, a));
    if (a > 110)
        glint(x1, y1, 2 + a / 75, SP_WHITE);
    else
        glint(x1, y1, 1 + a / 70, spark);
}

/* glossy twisted-wrapper sweet powerup with specular arc & embossed emblem */
static void draw_drop(int x, int y, int type, const look_t *lk)
{
    (void)lk;
    px_t c = pw_col[type], dark = sp_scale(c, 150), light = sp_mix(c, SP_WHITE, 138);
    int tw = (int)(tm * 6) & 1;
    sp_shadow_ellipse(x + 1, y + 8, 10, 2, 195);
    /* flared twisted foil ends */
    sp_tri(x - 15, y - 5 + tw, x - 15, y + 5 - tw, x - 7, y, c);
    sp_tri(x + 15, y - 5 + tw, x + 15, y + 5 - tw, x + 7, y, c);
    sp_line(x - 14, y - 4 + tw, x - 8, y - 1, light);
    sp_line(x + 14, y - 4 + tw, x + 8, y - 1, light);
    sp_fill(x - 15, y - 4 + tw, 1, 9 - 2 * tw, dark);
    sp_fill(x + 15, y - 4 + tw, 1, 9 - 2 * tw, dark);
    /* glossy rounded candy body */
    sp_rrect(x - 9, y - 7, 19, 15, 5, dark);
    sp_rrect(x - 8, y - 6, 17, 13, 4, c);
    sp_vgrad(x - 6, y - 5, 13, 11, sp_mix(c, light, 90), sp_mix(c, dark, 105));
    sp_fill(x - 5, y - 5, 9, 1, SP_WHITE);
    sp_fill(x - 7, y - 3, 1, 4, light);
    const char *s = pw_sign[type];
    int w = sp_text_w(SP_F_S, s);
    sp_text_ink(SP_F_S, x - w / 2 + 1, y - 4, s, RGB(48, 20, 18));
    sp_text_ink(SP_F_S, x - w / 2, y - 5, s, SP_WHITE);
}

/* toasted golden Belgian waffle paddle with deeply shaded square pockets & caramel crust */
static void draw_waffle(int pl, int pr, int py, px_t shade, bool shooters)
{
    (void)shade;
    const px_t crust = RGB(144, 78, 28), body = C_WAFER, hi = RGB(255, 224, 152);
    const px_t honey = RGB(246, 192, 102), pit = RGB(188, 118, 46), pit_dk = RGB(132, 72, 24);
    int w = pr - pl;
    sp_shadow_ellipse((pl + pr) / 2, py + 7, w / 2 - 1, 2, 190);
    sp_rrect(pl, py - 5, w, 12, 4, crust);
    sp_rrect(pl + 1, py - 4, w - 2, 10, 3, body);
    sp_vgrad(pl + 3, py - 4, w - 6, 10, honey, body);
    sp_fill(pl + 4, py - 4, w - 8, 1, hi);
    for (int x = pl + 4; x + 4 <= pr - 3; x += 6) {
        /* top row waffle pit */
        sp_fill(x, py - 3, 4, 3, pit);
        sp_fill(x, py - 3, 4, 1, pit_dk);
        sp_fill(x, py - 3, 1, 3, pit_dk);
        sp_fill(x + 1, py, 3, 1, hi);
        /* bottom row waffle pit */
        sp_fill(x, py + 1, 4, 3, pit);
        sp_fill(x, py + 1, 4, 1, pit_dk);
        sp_fill(x, py + 1, 1, 3, pit_dk);
        sp_fill(x + 1, py + 4, 3, 1, hi);
    }
    if (shooters) {                                         /* twin patisserie sprinkle shakers */
        for (int s = 0; s < 2; s++) {
            int x = s ? pr - 7 : pl + 2;
            sp_bevel(x, py - 11, 5, 7, RGB(236, 68, 102), 68);
            sp_rrect(x - 1, py - 13, 7, 3, 1, RGB(244, 240, 236));
            sp_fill(x + 1, py - 13, 3, 1, SP_WHITE);
            pset(x + 1, py - 12, RGB(140, 146, 160));
            pset(x + 3, py - 12, RGB(140, 146, 160));
        }
    }
}

/* glossy marbled gumball with specular crescent & rim shading */
static void gumball(int x, int y, px_t c)
{
    px_t rim = sp_scale(c, 130), mid = c, hi = sp_mix(c, SP_WHITE, 128);
    sp_disc(x, y, 5, rim);
    sp_disc(x, y, 4, mid);
    sp_disc(x - 1, y - 1, 3, sp_mix(mid, hi, 95));
    sp_fill(x - 3, y - 3, 2, 2, SP_WHITE);
    pset(x - 1, y - 3, hi);
    pset(x - 3, y - 1, hi);
    pset(x + 2, y + 2, sp_mix(mid, SP_WHITE, 70));
}

static void text_ink_c(int font, int cx, int y, const char *s, px_t c)
{
    sp_text_ink(font, cx - sp_text_w(font, s) / 2, y, s, c);
}

static void draw_lives(void)
{
    /* glossy mini gumballs in the GUM box */
    for (int i = 0; i < lives && i < 4; i++) {
        int x = 100 + i * 12, y = 30;
        sp_disc(x, y, 4, sp_scale(cfg->orb, 140));
        sp_disc(x, y, 3, cfg->orb);
        sp_fill(x - 2, y - 2, 2, 1, SP_WHITE);
    }
    if (lives <= 0)
        sp_text(SP_F_M, 94, 23, "-", SP_GOLD);
}

static void draw(void)
{
    if (!cfg) {
        sp_clear(sp_th.bg);
        return;
    }
    const look_t *lk = &looks[mode_now];
    px_t acc = sp_th.accent;

    draw_shop(lk, 0, 0, SP_W, SP_H, 45);

    /* occasional sugar sparkle & floating pastel sprinkles */
    if (ambient.life > 0) {
        int a = (int)(ambient.life / ambient.max * 5);
        glint(ambient.x1, ambient.y1, a, lk->spark);
        glint(ambient.x1, ambient.y1, a / 2, SP_WHITE);
    }
    {
        static const px_t sprinkle[4] = { RGB(255, 110, 160), RGB(90, 190, 250), RGB(250, 190, 50), RGB(90, 210, 140) };
        for (int i = 0; i < NMOTE; i++) {
            const mote_t *m = &motes[i];
            px_t c = sp_mix(lk->wall_b, sprinkle[i & 3], 130);
            if (sp_sin(tm * 2 + m->ph) > 0)
                sp_fill((int)m->x, (int)m->y, 3, 1, c);
            else
                sp_fill((int)m->x + 1, (int)m->y - 1, 1, 3, c);
        }
    }

    ox = oy = 0;
    if (shake > 0) {
        float m = 5.3f * (shake / 0.3f);
        ox = (int)((sp_rndf() * 2 - 1) * m);
        oy = (int)((sp_rndf() * 2 - 1) * m);
    }

    draw_canes();
    draw_bricks(lk);

    for (int i = 0; i < NCHAIN; i++) {
        const bolt_t *b = &chains[i];
        if (b->life <= 0)
            continue;
        strand(b->x0 + ox, b->y0 + oy, b->x1 + ox, b->y1 + oy, (int)(b->life / b->max * 256), b->gold, lk->spark);
    }
    for (int i = 0; i < NIMPACT; i++) {                     /* sugar crystals flying off */
        const bolt_t *b = &impacts[i];
        if (b->life <= 0)
            continue;
        float f = 1.0f - b->life / b->max;
        int x = b->x0 + (int)((float)(b->x1 - b->x0) * f) + ox, y = b->y0 + (int)((float)(b->y1 - b->y0) * f) + oy;
        glint(x, y, 1 + (int)(b->life / b->max * 2.9f), b->seed & 1 ? lk->spark : SP_WHITE);
    }

    for (int i = 0; i < ndrops; i++) {
        int x = (int)drops[i].x + ox;
        draw_drop(x < 19 ? 19 : x > 220 ? 220 : x, (int)drops[i].y + oy, drops[i].type, lk);
    }

    {                                                       /* vibrant sprinkles shot upwards */
        static const px_t col[3] = { RGB(244, 76, 106), RGB(70, 170, 250), RGB(250, 190, 40) };
        for (int i = 0; i < nlasers; i++) {
            int x = (int)lasers[i].x + ox, y = (int)lasers[i].y + oy;
            sp_rrect(x - 1, y, 3, 10, 1, col[(i >> 1) % 3]);
            sp_fill(x - 1, y + 1, 1, 6, SP_WHITE);
        }
    }

    draw_waffle((int)(pad_x - pad_w * 0.5f) + ox, (int)(pad_x + pad_w * 0.5f) + ox, (int)PADY + oy,
                lk->shade, laser_t_ > 0);

    /* the gumballs and their glossy sweet comet trails */
    {
        px_t orb = chain_t > 0 ? C_VOLT : cfg->orb;
        px_t tr1 = sp_mix(lk->wall_b, orb, 85), tr2 = sp_mix(lk->wall_b, orb, 175);
        for (int i = 0; i < nballs; i++) {
            const ball_t *b = &balls[i];
            int bx = (int)b->x + ox, by = (int)b->y + oy;
            if (!b->stuck && b->tn > 1)
                for (int k = b->tn - 1; k >= 1; k--) {
                    int t = TRAIL - k;
                    sp_disc(b->tx[k] + ox, b->ty[k] + oy, (t + 1) / 2, t > 4 ? tr2 : tr1);
                }
            if (!b->stuck)
                sp_shadow_ellipse(bx + 2, by + 4, 4, 3, 195);
            gumball(bx, by, orb);
        }
    }

    for (int i = 0; i < npart; i++) {                       /* chocolate & sugar crumbs */
        const part_t *p = &parts[i];
        int big = p->life * 2 > p->max;
        sp_fill((int)p->x + ox, (int)p->y + oy, 1 + big, 1 + big, p->col);
    }

    if (flash > 0.02f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(RGB(255, 236, 244), (int)(flash * 256)));

    /* the HUD does not shake */
    const char *sc = pts < 1000 ? sp_fmt("%d", pts)
                   : pts < 1000000 ? sp_fmt("%d,%03d", pts / 1000, pts % 1000)
                   : sp_fmt("%d", pts);
    sp_hud_row("SCORE", sc, "GUM", "", "SHELF", sp_fmt("%d", level));
    draw_lives();
    (void)acc;

    if (ban_t > 0)
        sp_banner(SP_W / 2, 188, ban_txt, ban_col);
    if (!over && nballs && balls[0].stuck)
        text_ink_c(SP_F_S, SP_W / 2, 216, "PRESS B TO LAUNCH", lk->ink);
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "GUM OVER"; }

/* ---- the card in the launcher: gourmet patisserie showcase ------------------- */
static const sp_pal_t pal[3];

static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const look_t *lk = &looks[m];
    const cfg_t *cf = &cfgs[m];
    const int bw = 22, bh = 11, px = 26, py = 15, x0 = cx - 89, y0 = cy - 35;
    draw_shop(lk, cx - 100, cy - 50, 200, 100, 0);
    /* mini shaded scalloped patisserie awning */
    sp_dim_rect(cx - 100, cy - 42, 200, 3, 204);
    for (int i = 0; i < 10; i++) {
        px_t c = (i & 1) ? lk->awn_b : lk->awn_a;
        px_t dk = sp_scale(c, 196);
        sp_fill(cx - 100 + i * 20, cy - 50, 20, 6, c);
        sp_disc(cx - 90 + i * 20, cy - 45, 6, dk);
        sp_disc(cx - 90 + i * 20, cy - 46, 5, c);
    }
    sp_fill(cx - 100, cy - 45, 200, 1, lk->trim);

    float cyc = t * 0.5f;
    int phase = (int)cyc;
    float f = cyc - (float)phase;
    uint32_t h = sp_hash((uint32_t)phase * 31u + 5u);
    int vc = 1 + (int)(h % 5), vr = 1 + (int)(h >> 8 & 1);
    bool zap = f > 0.5f && f < 0.72f;
    bool gone = f >= 0.5f;
    px_t light[2] = { sp_mix(cf->a, SP_WHITE, 108), sp_mix(cf->b, SP_WHITE, 108) };
    px_t dark[2] = { sp_scale(cf->a, 162), sp_scale(cf->b, 162) };
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 7; c++) {
            int x = x0 + c * px, y = y0 + r * py;
            bool volt = r == vr && c == vc;
            bool near = r == vr && (c == vc - 1 || c == vc + 1);
            if (gone && (volt || near))
                continue;
            shadow(x, y, bw, bh, lk->shade);
            if (volt)
                sweet_toffee(x, y, bw, bh, (int)(t * 4) & 1);
            else if (r == 0 && (c == 2 || c == 5))
                sweet_rock(x, y, bw, bh, cf->armor, 3, c);
            else if ((r + c) & 1)
                sweet_candy(x, y, bw, bh, cf->b, light[1], dark[1]);
            else
                sweet_choc(x, y, bw, bh, cf->a, light[0], dark[0]);
        }
    int vx = x0 + vc * px + bw / 2, vy = y0 + vr * py + bh / 2;
    if (zap) {
        int a = (int)((0.72f - f) / 0.22f * 256);
        strand(vx, vy, vx - px, vy, a, true, lk->spark);
        strand(vx, vy, vx + px, vy, a, true, lk->spark);
        glint(vx, vy, 5, SP_WHITE);
    }
    float u = f < 0.5f ? f * 2 : 2 - f * 2;
    int padx = cx + (int)(48 * sp_sin((float)phase * 2.1f));
    int pyy = cy + 39;
    int bx = padx + (int)((float)(vx - padx) * u), by = pyy - 10 + (int)((float)(vy + 8 - (pyy - 10)) * u);
    draw_waffle(padx - 18, padx + 18, pyy, lk->shade, false);
    sp_shadow_ellipse(bx + 2, by + 3, 4, 3, 195);
    gumball(bx, by, cf->orb);
}

/* parade mascot: a glossy pink gumball bouncing joyfully on a toasted waffle (no sp_th) */
static void mascot(int x, int y, float t)
{
    float hop = fabsf(sp_sin(t * 5.5f));
    int by = y - 16 - (int)(hop * 14.0f);
    draw_waffle(x - 14, x + 14, y - 6, RGB(40, 20, 20), false);
    gumball(x, by, RGB(248, 76, 136));
    if (hop > 0.7f)
        glint(x + 5, by - 5, 2, RGB(255, 236, 140));
}

#ifdef SP_HOST
/* for the test that plays by itself: where the paddle is, and where the
 * lowest falling orb will arrive. Returns 1 while an orb waits on the paddle. */
int zapbrick_probe(float *padx, float *aim, float *bally);
int zapbrick_probe(float *padx, float *aim, float *bally)
{
    *padx = pad_x; *aim = pad_x; *bally = 0;
    float besty = -1;
    for (int i = 0; i < nballs; i++) {
        const ball_t *b = &balls[i];
        if (b->stuck)
            return 1;
        if (b->vy <= 0 || b->y > PADY)
            continue;
        float eta = -(PADY - 10 - b->y) / b->vy;    /* the soonest one */
        if (besty > -1 && eta < besty)
            continue;
        besty = eta;
        float x = b->x + b->vx * (PADY - 10 - b->y) / b->vy;
        for (int k = 0; k < 8; k++) {
            if (x < AL + BR) x = 2 * (AL + BR) - x;
            else if (x > AR - BR) x = 2 * (AR - BR) - x;
            else break;
        }
        *aim = x; *bally = b->y;
    }
    return 0;
}
#endif

#ifdef SP_HOST
/* for long test runs: more lives, and what level the game is in */
int zapbrick_cheat(int more_lives);
int zapbrick_cheat(int more_lives) { lives += more_lives; return level; }
#endif

/* ---- the world -------------------------------------------------------------------------- */
static const sp_pal_t pal[3] = {
    /* accent             bright              bg              bg2 */
    { { 255, 130, 175 }, { 255, 238, 220 }, { 46, 24, 20 }, { 82, 44, 36 } },    /* morning: pink and cream */
    { { 255, 172, 64 },  { 255, 238, 196 }, { 50, 28, 10 }, { 90, 52, 20 } },    /* afternoon: caramel */
    { { 110, 232, 190 }, { 216, 255, 238 }, { 24, 16, 26 }, { 54, 36, 52 } },    /* after closing: mint */
};

/* a music box in three-four time, sixteen bars */
static const sp_song_t song = {
    .bpm = 138, .wave = { SP_WV_TRI, SP_WV_TRI }, .vol = { 10, 7 },
    .ch = {
        "l8 o5 e g >c4< g4 | f a >c4< a4 | g b >d4< b4 | >c< g e2 |"
        " a >c e4 c4< | >c< a f4 a4 | g b >d4 f4< | >e c< g2 |"
        " >e4 c< g e4 | >f4 c< a f4 | >d4< b g d4 | e g >c2< |"
        " a4 >c e4.< | a4 >d f4.< | >g f d< b g f | >c2.<",
        "l4 o3 c g >e< | f >c a< | g >d b< | c g >e< |"
        " a >e a< | f >c a< | g >d b< | c g >e< |"
        " c g >e< | f >c a< | g >d b< | c g >e< |"
        " a >e a< | d a >f< | g >d b< | c g >c<",
    },
};

const sp_game_t game_zapbrick = {
    .name = "TOFFEE BREAK", .sub = "CANDY SHOP CRUNCH",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: MOVE THE WAFFLE", "B: LAUNCH THE GUMBALL", "GOLD TOFFEES POP NEIGHBORS" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
