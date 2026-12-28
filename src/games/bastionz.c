/* bastionz.c -- SPOOK TOWER: A WIZARD'S LONG NIGHT (SPARKADE's BASTION Z).
 *
 * A wizard on his tower in the middle, spooks come for him from all sides:
 * bats, circling ghosts, pumpkins that split, gargoyles of stone. Joystick
 * left and right turn his wand (right is clockwise), B casts chain
 * lightning at the nearest spook inside the wand's cone (it jumps on to
 * neighbours), A speaks the great spell once it is brewed. The rules are
 * BASTION Z's (core, enemies, beam, EMP nova).
 *
 * Lengths are the original's times 0.6 (360 x 420 page -> 240 x 236 field).
 */
#include <math.h>
#include <stdio.h>
#include "../sp.h"

#define SC       0.6f
#define CX       120
#define CY       152
#define CORE_R   19.0f
#define SPAWN_R  196.0f         /* hypot(w, h) * 0.54 + 28, scaled: off screen everywhere */
#define CHAIN_D  93.0f          /* 155 */
#define CONE     0.436f         /* half angle of the lock-on cone (25 deg, as on the page) */
#define AIM_W    4.6f           /* rad/s the beam turns */

enum { K_SHARD, K_SPIRAL, K_SPLIT, K_ARMOR, K_MINI };

typedef struct {
    float x, y, r, speed, swirl, spin, flash;
    uint8_t kind, hp, mark;
} enemy_t;
typedef struct { float x0, y0, x1, y1, life, max; uint32_t seed; uint8_t gold; } bolt_t;
typedef struct { float r, max_r, life, max; px_t col; } wave_t;
typedef struct { float x, y, vx, vy, life; px_t col; } part_t;
typedef struct { float x, y, life; int pts; uint8_t gold; } pop_t;

#define MAX_E 40
#define MAX_B 24
#define MAX_W 4
#define MAX_P 96
#define MAX_POP 8

static const struct {
    float spawn, speed, beat;
    int shields, jumps, jag, flicker;
    uint8_t dr, dg, db;         /* the wings of the bats */
    uint8_t or_, og, ob;        /* the moon */
} cfgs[3] = {
    { 1.05f,  76 * SC, 60.0f / 134, 5, 2, 5, 18, 176, 112, 236, 255, 240, 190 },
    { 0.78f, 102 * SC, 60.0f / 148, 4, 2, 6, 26, 120, 150, 230, 214, 255, 170 },
    { 0.56f, 128 * SC, 60.0f / 160, 3, 3, 8, 34, 226, 96, 150,  255, 150, 110 },
};

static enemy_t en[MAX_E];
static bolt_t bolts[MAX_B];
static wave_t waves[MAX_W];
static part_t parts[MAX_P];
static pop_t pops[MAX_POP];
static int n_en, n_bolt, part_next, pop_next;

static int md, pts, wave, wave_kills, wave_target, shields, combo, lock;
static float combo_t, emp, spawn_t, tm, radar, beat_t, pulse, flash, shake;
static float aim, banner_t, dead_t;
static char banner[20];
static px_t banner_col;
static int shx, shy;            /* this frame's shake */

#define GOLD2 RGB(255, 224, 90)

static void say(const char *s, px_t c)
{
    snprintf(banner, sizeof banner, "%s", s);
    banner_col = c;
    banner_t = 1.4f;
}

static void add_bolt(float x0, float y0, float x1, float y1, float life, bool gold)
{
    if (n_bolt >= MAX_B)
        return;
    bolts[n_bolt++] = (bolt_t){ x0, y0, x1, y1, life, life, sp_rand(), gold };
}

static void add_wave(float max_r, float life, px_t col)
{
    for (int i = 0; i < MAX_W; i++)
        if (waves[i].life <= 0) {
            waves[i] = (wave_t){ CORE_R, max_r, life, life, col };
            return;
        }
}

static void burst(float x, float y, int n, float v0, float v1, px_t col)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU, v = sp_rnd_range(v0, v1);
        part_t *p = &parts[part_next];
        part_next = (part_next + 1) % MAX_P;
        *p = (part_t){ x, y, sp_cos(a) * v, sp_sin(a) * v, sp_rnd_range(0.35f, 0.65f),
                       (i & 1) ? col : SP_WHITE };
    }
}

/* ---- sounds ----------------------------------------------------------------- */
static void sfx_brewed(void)                /* the spell is ready: a twinkle */
{
    sp_tone(1175, 30); sp_tone(1568, 30); sp_tone(2349, 60);
}

static void sfx_candle(void)                /* a spook got through: a candle is blown out */
{
    sp_snd_flush();
    sp_noise(30);
    sp_sweep(392, 196, 110);
}

static void sfx_overrun(void)               /* the last candle: a sad little tune down the stairs */
{
    sp_snd_flush();
    sp_tone(392, 90); sp_tone(370, 90); sp_tone(349, 90); sp_tone(330, 90);
    sp_sweep(311, 80, 300);
}

static void spawn(int kind, float x, float y)
{
    if (n_en >= MAX_E)
        return;
    if (kind < 0) {
        float a = sp_rndf() * SP_TAU, r = sp_rndf();
        x = CX + sp_cos(a) * SPAWN_R;
        y = CY + sp_sin(a) * SPAWN_R;
        if (wave >= 3 && r < 0.2f) kind = K_ARMOR;
        else if (wave >= 2 && r < 0.42f) kind = K_SPLIT;
        else if (r < 0.65f) kind = K_SPIRAL;
        else kind = K_SHARD;
    }
    float spd = cfgs[md].speed * (1 + (float)(wave - 1) * 0.085f);
    int hp = 1;
    float rad = 14;
    switch (kind) {
    case K_ARMOR:  hp = 3; rad = 21; spd *= 0.62f; break;
    case K_SPLIT:  rad = 17; spd *= 0.85f; break;
    case K_SPIRAL: rad = 13; spd *= 0.95f; break;
    case K_MINI:   rad = 10; spd *= 1.25f; break;
    }
    enemy_t *e = &en[n_en++];
    *e = (enemy_t){ .x = x, .y = y, .r = rad * SC, .speed = spd, .spin = sp_rndf() * SP_TAU,
                    .kind = (uint8_t)kind, .hp = (uint8_t)hp };
    if (kind == K_SPIRAL)
        e->swirl = sp_rnd(2) ? 0.72f : -0.72f;
}

static void kill(int i, bool by_emp)
{
    enemy_t e = en[i];
    en[i] = en[--n_en];

    if (combo < 12) combo++;
    combo_t = 2.4f;
    int p = (e.kind == K_ARMOR ? 300 : e.kind == K_SPLIT ? 180 : 100) * combo;
    pts += p;
    if (!by_emp) {
        emp += e.kind == K_ARMOR ? 14.0f : 6.5f;
        if (emp >= 100) {
            if (emp - (e.kind == K_ARMOR ? 14.0f : 6.5f) < 100)
                sfx_brewed();
            emp = 100;
        }
    }
    burst(e.x, e.y, by_emp ? 5 : 9, 60 * SC, 270 * SC, sp_th.accent);
    pops[pop_next] = (pop_t){ e.x, e.y, 0.75f, p, combo >= 4 };
    pop_next = (pop_next + 1) % MAX_POP;

    if (e.kind == K_SPLIT && !by_emp)
        for (int k = 0; k < 2; k++) {
            float a = sp_rndf() * SP_TAU;
            spawn(K_MINI, e.x + sp_cos(a) * 26 * SC, e.y + sp_sin(a) * 26 * SC);
        }

    if (++wave_kills >= wave_target) {
        wave++;
        wave_kills = 0;
        wave_target = 14 + wave * 5;
        sp_tone(587, 55); sp_tone(698, 55); sp_tone(880, 55); sp_tone(1175, 110);   /* an organ chord, minor */
        flash = 0.32f;
        say(sp_fmt("NIGHT %d", wave), sp_th.bright);
    }
}

static float wrap(float a)
{
    while (a > SP_PI) a -= SP_TAU;
    while (a < -SP_PI) a += SP_TAU;
    return a;
}

/* The enemy the beam points at: on screen, inside the cone (or touched by
 * the beam itself), the one nearest to the core. */
static int find_lock(void)
{
    float ax = sp_cos(aim), ay = sp_sin(aim), best = 1e9f;
    int hit = -1;
    for (int i = 0; i < n_en; i++) {
        const enemy_t *e = &en[i];
        if (e->x < 4 || e->x > SP_W - 4 || e->y < 46 || e->y > SP_H - 4)
            continue;
        float dx = e->x - CX, dy = e->y - CY;
        float along = dx * ax + dy * ay, side = fabsf(dx * ay - dy * ax);
        if (along <= 0)
            continue;
        float d = sqrtf(dx * dx + dy * dy);
        if (fabsf(wrap(atan2f(dy, dx) - aim)) > CONE && side > e->r + 4)
            continue;
        if (d < best) { best = d; hit = i; }
    }
    return hit;
}

static void fire(void)
{
    int t = find_lock();
    if (t < 0) {                /* a miss still arcs out, and costs the combo */
        add_bolt(CX, CY, CX + sp_cos(aim) * 150, CY + sp_sin(aim) * 150, 0.16f, false);
        sp_sweep(700, 420, 26);             /* fizzle */
        combo = 1;
        return;
    }
    enemy_t *cur = &en[t];
    add_bolt(CX, CY, cur->x, cur->y, 0.22f, false);
    cur->hp--; cur->flash = 1; cur->mark = 1;

    bool chained = false;
    for (int j = 0; j < cfgs[md].jumps; j++) {
        enemy_t *nx = NULL;
        float min = CHAIN_D * CHAIN_D;
        for (int i = 0; i < n_en; i++) {
            enemy_t *c = &en[i];
            if (c->mark)
                continue;
            float d = (c->x - cur->x) * (c->x - cur->x) + (c->y - cur->y) * (c->y - cur->y);
            if (d < min) { min = d; nx = c; }
        }
        if (!nx)
            break;
        chained = true;
        add_bolt(cur->x, cur->y, nx->x, nx->y, 0.24f, true);
        nx->hp--; nx->flash = 1; nx->mark = 1;
        cur = nx;
    }
    if (chained) {
        sp_sweep(900, 2400, 30);            /* zap, and it leaps on */
        sp_sweep(2400, 1500, 24);
        if (shake < 0.1f) shake = 0.1f;
    } else
        sp_sweep(900, 1900, 28);            /* zap */
    if (pulse < 0.7f) pulse = 0.7f;

    /* from the back: kill() moves the last one into the gap, minis come behind */
    for (int i = n_en - 1; i >= 0; i--)
        if (en[i].mark) {
            en[i].mark = 0;
            if (en[i].hp == 0)
                kill(i, false);
        }
}

static void nova(void)
{
    emp = 0;
    sp_sweep(200, 2600, 130);               /* the great spell: up it goes, and bang */
    sp_noise(50);
    sp_sweep(1200, 300, 110);
    flash = 0.75f;
    shake = 0.45f;
    add_wave(230, 0.55f, RGB(150, 255, 70));
    for (int k = 0; k < 12; k++) {
        float a = (float)k / 12 * SP_TAU + sp_rndf() * 0.2f;
        add_bolt(CX, CY, CX + sp_cos(a) * 170, CY + sp_sin(a) * 170, 0.35f, true);
    }
    while (n_en)
        kill(n_en - 1, true);
    say("HOCUS POCUS!", GOLD2);
}

static void start(int mode)
{
    md = mode;
    pts = 0; wave = 1; wave_kills = 0; wave_target = 14;
    shields = cfgs[md].shields;
    combo = 1; combo_t = 0; emp = 0;
    spawn_t = 0.6f; tm = 0; radar = 0; beat_t = 0;
    pulse = 0.8f; flash = 0.28f; shake = 0;
    aim = -SP_PI / 2; dead_t = 0; lock = -1;
    n_en = n_bolt = part_next = pop_next = 0;
    for (int i = 0; i < MAX_W; i++) waves[i].life = 0;
    for (int i = 0; i < MAX_P; i++) parts[i].life = 0;
    for (int i = 0; i < MAX_POP; i++) pops[i].life = 0;
    say("NIGHT 1", sp_th.bright);
    sp_voice(SP_WV_PULSE);                  /* thin and eerie */
    sp_tone(294, 70); sp_tone(277, 70); sp_tone(294, 110);      /* a creak of the tower door */
}

static bool update(const sp_in_t *in, float dt)
{
    tm += dt;
    radar -= dt * 42 * SC;
    if (radar < 0) radar += 80 * SC;
    pulse = fmaxf(0, pulse - dt * 4.5f);
    flash = fmaxf(0, flash - dt * 2.2f);
    shake = fmaxf(0, shake - dt);
    banner_t -= dt;

    for (int i = n_bolt - 1; i >= 0; i--)
        if ((bolts[i].life -= dt) <= 0)
            bolts[i] = bolts[--n_bolt];
    for (int i = 0; i < MAX_W; i++)
        if (waves[i].life > 0) waves[i].life -= dt;
    float damp = fmaxf(0, 1 - 3.7f * dt);       /* 0.94 per frame at 60 Hz */
    for (int i = 0; i < MAX_P; i++) {
        part_t *p = &parts[i];
        if (p->life <= 0) continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
    }
    for (int i = 0; i < MAX_POP; i++)
        if (pops[i].life > 0) { pops[i].y -= 32 * SC * dt; pops[i].life -= dt; }

    if (dead_t > 0) {           /* the core has burst: let it be seen, then end */
        dead_t -= dt;
        return dead_t > 0;
    }

    beat_t += dt;
    if (beat_t >= cfgs[md].beat) { beat_t -= cfgs[md].beat; pulse = 1; }

    if (combo_t > 0 && (combo_t -= dt) <= 0)
        combo = 1;

    /* left and right turn the beam: right is clockwise */
    if (in->dx)
        aim = wrap(aim + (float)in->dx * AIM_W * dt);

    if (in->pressed & SP_B)     /* one press, one shot: holding B does nothing */
        fire();
    if ((in->pressed & SP_A) && emp >= 100)
        nova();

    if ((spawn_t -= dt) <= 0) {
        spawn(-1, 0, 0);
        float wf = fmaxf(0.36f, 1 - (float)(wave - 1) * 0.08f);
        spawn_t = cfgs[md].spawn * wf * sp_rnd_range(0.75f, 1.25f);
    }

    for (int i = n_en - 1; i >= 0; i--) {
        enemy_t *e = &en[i];
        e->spin += dt * 3.5f;
        e->flash = fmaxf(0, e->flash - dt * 6);
        float dx = CX - e->x, dy = CY - e->y;
        float dist = sqrtf(dx * dx + dy * dy);
        if (dist < 1) dist = 1;
        float nx = dx / dist, ny = dy / dist;
        e->x += (nx - ny * e->swirl) * e->speed * dt;
        e->y += (ny + nx * e->swirl) * e->speed * dt;

        if (dist < CORE_R + e->r) {
            en[i] = en[--n_en];
            shields--;
            combo = 1;
            flash = 0.62f;
            shake = 0.35f;
            add_wave(150 * SC, 0.35f, SP_RED);
            if (shields <= 0) {
                sfx_overrun();
                burst(CX, CY, 40, 40, 190, sp_th.accent);
                add_wave(200, 0.7f, sp_th.bright);
                flash = 0.9f;
                shake = 0.6f;
                dead_t = 0.8f;
                lock = -1;
                return true;
            }
            sfx_candle();
        }
    }
    lock = find_lock();
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */
/* The look: a spooky night. A stone tower stands on a hill before a big
 * moon; on its top the wizard, his wand following the stick. Bats (plain),
 * ghosts (the ones that circle), pumpkins (they split into small ones) and
 * stone gargoyles (three hits) come for him from all sides. */
#define C_SPELL  RGB(150, 255, 70)          /* poison green: the wizard's magic */
#define C_STONE  RGB(64, 56, 88)
#define C_STONE2 RGB(42, 36, 62)
#define C_STONE3 RGB(96, 86, 124)

static px_t moon_col(void)
{
    return RGB(cfgs[md].or_, cfgs[md].og, cfgs[md].ob);
}

/* sky, moon, stars, misty hills with dead oak tree and moonlit graveyard */
static void scene(float t, px_t moon)
{
    px_t mid = sp_mix(sp_th.bg, sp_th.bg2, 165);
    px_t lo = sp_mix(sp_th.bg2, sp_th.accent, 52);
    sp_vgrad(0, 0, SP_W, 136, sp_th.bg, mid);
    sp_vgrad(0, 136, SP_W, SP_H - 136, mid, lo);

    /* twinkling starfield with occasional cross-flare stars */
    for (uint32_t i = 0; i < 34; i++) {
        uint32_t h = sp_hash(i * 40503u + 11u);
        int sx = (int)(h % SP_W), sy = 44 + (int)((h >> 8) % 156);
        int tw = 110 + (int)(110.0f * sp_sin(t * (1.8f + (float)(h & 7) * 0.35f) + (float)i));
        px_t sc = (h & 8) ? RGB(255, 240, 200) : RGB(214, 224, 255);
        sp_px_add(sx, sy, sp_scale(sc, tw));
        if ((h & 31) == 0) {
            sp_px_add(sx - 1, sy, sp_scale(sc, tw / 3));
            sp_px_add(sx + 1, sy, sp_scale(sc, tw / 3));
            sp_px_add(sx, sy - 1, sp_scale(sc, tw / 3));
            sp_px_add(sx, sy + 1, sp_scale(sc, tw / 3));
        }
    }

    /* big harvest/spook moon with multi-tier atmospheric halo & sculpted craters */
    int mx = 184, my = 92;
    sp_disc_add(mx, my, 38, sp_scale(moon, 12));
    sp_disc_add(mx, my, 30, sp_scale(moon, 22));
    sp_disc_add(mx, my, 24, sp_scale(moon, 36));
    sp_disc(mx, my, 20, moon);
    sp_disc(mx - 2, my - 2, 18, sp_mix(moon, SP_WHITE, 55));
    px_t cr = sp_mix(moon, sp_th.bg2, 68), cr_hi = sp_mix(moon, SP_WHITE, 120);
    sp_disc(mx - 7, my - 6, 4, cr);  sp_px(mx - 9, my - 8, cr_hi);
    sp_disc(mx + 6, my + 3, 5, cr);  sp_px(mx + 4, my, cr_hi);
    sp_disc(mx - 4, my + 10, 3, cr);
    sp_disc(mx + 9, my - 8, 2, cr);
    sp_disc(mx - 12, my + 3, 2, cr);

    /* soft drifting smoky clouds before the moon */
    int clx = 122 + (int)(sp_sin(t * 0.11f) * 66.0f);
    px_t cl1 = sp_mix(sp_th.bg2, sp_th.bg, 105), cl2 = sp_mix(sp_th.bg2, moon, 34);
    sp_ellipse(clx, 103, 28, 4, cl1);
    sp_ellipse(clx - 10, 99, 16, 3, cl2);
    sp_ellipse(clx + 14, 105, 18, 3, cl1);

    /* layered haunted hills with subtle moonlit rim */
    static const int16_t far[] = { -20, 280, -20, 248, 42, 224, 112, 220, 174, 234, 224, 280 };
    static const int16_t near[] = { 116, 280, 152, 250, 200, 238, 260, 244, 260, 280 };
    px_t h1 = sp_mix(sp_th.bg, sp_th.bg2, 76), h2 = sp_scale(sp_th.bg, 165);
    px_t rim = sp_mix(h1, moon, 45);
    sp_poly_fill(far, 6, h1);
    sp_line(42, 224, 112, 220, rim);
    sp_line(112, 220, 174, 234, rim);

    /* gnarled dead oak tree on the left ridge */
    sp_tri(32, 230, 39, 230, 35, 194, h2);
    sp_line(35, 206, 23, 192, h2); sp_line(23, 192, 20, 180, h2);
    sp_line(28, 197, 17, 195, h2); sp_line(24, 188, 27, 179, h2);
    sp_line(36, 200, 48, 186, h2); sp_line(48, 186, 46, 174, h2);
    sp_line(42, 191, 54, 187, h2); sp_line(35, 195, 34, 177, h2);
    sp_line(36, 200, 48, 186, sp_mix(h2, moon, 32));

    /* moonlit-edged graves & cemetery cross */
    sp_rrect(64, 213, 8, 13, 3, h2); sp_fill(71, 215, 1, 9, rim);
    sp_fill(82, 211, 2, 13, h2); sp_fill(78, 215, 10, 2, h2); sp_px(83, 212, rim);
    sp_rrect(195, 230, 8, 11, 3, h2); sp_fill(202, 232, 1, 7, rim);
    sp_poly_fill(near, 5, h2);
    sp_line(152, 250, 200, 238, sp_mix(h2, moon, 36));
    /* subtle nocturnal mist near the ground */
    sp_ellipse_add(58, 268, 72, 12, sp_scale(sp_th.bg2, 42));
    sp_ellipse_add(186, 272, 76, 10, sp_scale(sp_th.bg2, 36));
}

/* detailed stone-masonry wizard tower: cylindrical shading, beveled bricks, corbels, candlelit arched window */
static void tower(int cx, int y, float t)
{
    px_t deep = RGB(28, 22, 46);
    int th = SP_H - y - 6;
    /* cylindrical shaft lit from the moon on the right */
    sp_fill(cx - 13, y + 6, 26, th, C_STONE);
    sp_fill(cx - 13, y + 6, 6, th, C_STONE2);
    sp_fill(cx - 13, y + 6, 2, th, deep);
    sp_fill(cx + 7, y + 6, 4, th, sp_mix(C_STONE, C_STONE3, 140));
    sp_fill(cx + 11, y + 6, 2, th, C_STONE3);
    /* masonry courses & beveled stone blocks */
    for (int row = 0; row < 10; row++) {
        int by = y + 12 + row * 12;
        if (by >= SP_H) break;
        sp_fill(cx - 12, by, 24, 1, C_STONE2);
        int off = (row & 1) ? 4 : -2;
        for (int bx = cx - 9 + off; bx < cx + 10; bx += 8) {
            sp_fill(bx, by + 1, 1, 11, C_STONE2);
            if (bx + 2 < cx + 10)
                sp_fill(bx + 1, by + 1, 5, 1, sp_mix(C_STONE, C_STONE3, 95));
        }
    }
    /* warm candlelit arched lancet window with additive glow spill */
    int fl = (int)(sp_hash((uint32_t)(t * 10.0f)) & 31);
    px_t glow = RGB(255, 198 + fl, 68);
    sp_disc_add(cx, y + 35, 14, sp_scale(RGB(255, 170, 48), 28 + fl / 2));
    sp_rrect(cx - 4, y + 28, 8, 13, 3, deep);
    sp_rrect(cx - 3, y + 29, 6, 11, 2, glow);
    sp_fill(cx - 2, y + 31, 4, 6, RGB(255, 242, 170));
    sp_fill(cx - 3, y + 35, 6, 1, deep);
    sp_fill(cx, y + 29, 1, 11, deep);
    /* carved stone corbel brackets under the parapet */
    for (int k = 0; k < 4; k++) {
        int kx = cx - 15 + k * 9;
        sp_fill(kx, y + 7, 3, 4, C_STONE2);
        sp_fill(kx + 2, y + 7, 1, 3, C_STONE3);
    }
    /* platform & crenellated battlements */
    sp_bevel(cx - 18, y, 36, 7, C_STONE, 64);
    sp_fill(cx - 18, y, 36, 1, C_STONE3);
    sp_fill(cx - 18, y + 6, 36, 1, deep);
    for (int k = 0; k < 4; k++) {
        int bx = cx - 18 + k * 10 - (k > 1 ? 1 : 0);
        sp_bevel(bx, y - 5, 6, 5, C_STONE, 68);
        sp_fill(bx, y - 5, 6, 1, C_STONE3);
    }
}

/* the classic wizard, faithful starry purple robe, white beard, bent pointed hat & radiant wand */
static void wizard(int x, int y, float c, float s, float glow)
{
    px_t robe = RGB(88, 68, 220), robe_hi = RGB(128, 108, 248), robe_dk = RGB(44, 32, 138);
    px_t gold = RGB(255, 224, 92), beard = RGB(242, 244, 255), beard_sh = RGB(182, 190, 224);
    /* shaded starry wizard cloak */
    sp_tri(x - 9, y + 9, x + 9, y + 9, x, y - 6, robe);
    sp_tri(x - 9, y + 9, x - 1, y + 9, x, y - 6, robe_dk);
    sp_line(x + 1, y - 4, x + 8, y + 9, robe_hi);
    sp_fill(x - 8, y + 8, 17, 1, gold);
    sp_px(x + 3, y + 5, gold); sp_px(x - 3, y + 3, gold); sp_px(x + 1, y + 2, gold);
    /* sleeve, hand and carved oak wand */
    int hx = x + (int)(c * 6.0f), hy = y - 1 + (int)(s * 6.0f);
    int wx = x + (int)(c * 15.0f), wy = y - 1 + (int)(s * 15.0f);
    sp_line(x, y - 1, hx, hy, robe_hi);
    sp_line(x, y, hx, hy + 1, robe_dk);
    sp_line(hx, hy, wx, wy, RGB(186, 128, 68));
    sp_line(hx, hy - 1, wx, wy - 1, RGB(230, 178, 112));
    sp_disc_add(wx, wy, 7, sp_scale(C_SPELL, 32 + (int)(glow * 70)));
    sp_disc_add(wx, wy, 4, sp_scale(C_SPELL, 85 + (int)(glow * 120)));
    sp_disc(wx, wy, 2, C_SPELL);
    sp_px(wx, wy, SP_WHITE);
    /* head, shaded white beard & expressive eyes */
    sp_disc(x, y - 7, 3, RGB(246, 206, 168));
    sp_tri(x - 3, y - 6, x + 4, y - 6, x, y + 3, beard_sh);
    sp_tri(x - 2, y - 6, x + 3, y - 6, x, y + 2, beard);
    sp_px(x - 1, y - 8, RGB(22, 16, 46));
    sp_px(x + 1, y - 8, RGB(22, 16, 46));
    /* iconic pointed bent-tip starry hat */
    sp_tri(x - 6, y - 9, x + 6, y - 9, x + 3, y - 22, robe);
    sp_tri(x - 6, y - 9, x, y - 9, x + 3, y - 22, robe_dk);
    sp_tri(x + 3, y - 22, x + 1, y - 16, x + 9, y - 18, robe_hi);
    sp_fill(x - 8, y - 10, 17, 2, robe_dk);
    sp_fill(x - 7, y - 10, 15, 1, robe_hi);
    sp_fill(x - 5, y - 11, 10, 1, gold);
    sp_px(x + 2, y - 15, gold);
}

/* ---- the spooks: faithful to the classic cast, richly shaded ---------------- */
static void bat(int x, int y, int r, float ph, bool hit)
{
    px_t wing = hit ? SP_WHITE : RGB(cfgs[md].dr, cfgs[md].dg, cfgs[md].db);
    px_t wing_hi = hit ? SP_WHITE : sp_mix(wing, SP_WHITE, 72);
    px_t body = hit ? SP_WHITE : sp_mix(wing, RGB(18, 8, 36), 145);
    px_t rib = hit ? SP_WHITE : sp_scale(wing, 145);
    int flap = (int)(sp_sin(ph * 4.0f) * (float)r * 0.72f);
    int w = r * 2 + 1;
    for (int k = -1; k <= 1; k += 2) {
        sp_tri(x, y - 2, x + k * w, y - 2 - flap, x + k * (r + 1), y + 4, wing);
        sp_tri(x, y - 1, x + k * (r + 1), y - 3 - flap / 2, x + k * (r / 2 + 1), y + 4, rib);
        sp_line(x, y - 2, x + k * w, y - 2 - flap, wing_hi);
    }
    sp_disc(x, y, r / 2 + 1, body);
    sp_tri(x - 3, y - 2, x - 1, y - 2, x - 3, y - r / 2 - 4, body);
    sp_tri(x + 3, y - 2, x + 1, y - 2, x + 3, y - r / 2 - 4, body);
    if (!hit) {
        sp_px(x - 1, y - 1, RGB(255, 236, 90));
        sp_px(x + 1, y - 1, RGB(255, 236, 90));
    }
}

static void ghost(int x, int y, int r, float ph, bool hit)
{
    px_t c = hit ? SP_WHITE : RGB(224, 238, 255), hi = hit ? SP_WHITE : SP_WHITE;
    px_t sh = hit ? SP_WHITE : RGB(136, 160, 218);
    int sway = (int)(sp_sin(ph * 2.0f) * 2.0f);
    sp_disc_add(x, y, r + 7, RGB(14, 22, 42));
    sp_disc_add(x, y, r + 4, RGB(24, 34, 62));
    sp_disc(x, y - 2, r, c);
    sp_fill(x - r, y - 2, 2 * r + 1, r, c);
    sp_fill(x + r - 3, y - 2, 4, r, sh);
    sp_disc(x - 2, y - 4, r / 2, hi);
    for (int k = -1; k <= 1; k++)
        sp_tri(x + k * (r - 1) - 3 + sway, y + r - 2, x + k * (r - 1) + 3 + sway, y + r - 2,
               x + k * (r - 1) + sway * 2, y + r + 4, k == 1 ? sh : c);
    if (!hit) {
        px_t ink = RGB(20, 14, 46);
        sp_fill(x - 3, y - 4, 2, 3, ink);
        sp_fill(x + 2, y - 4, 2, 3, ink);
        sp_px(x - 3, y - 4, RGB(120, 170, 255));
        sp_px(x + 2, y - 4, RGB(120, 170, 255));
        sp_ellipse(x, y + 2, 2, 1, ink);
    }
}

static void pumpkin(int x, int y, int r, float ph, bool hit, bool face)
{
    px_t c = hit ? SP_WHITE : RGB(255, 134, 24), hi = hit ? SP_WHITE : RGB(255, 186, 72);
    px_t d = hit ? SP_WHITE : RGB(188, 70, 8), fire = RGB(255, 240, 118);
    y += (int)(sp_sin(ph * 2.5f) * 1.5f);
    int rr = r * 3 / 4;
    if (!hit)
        sp_disc_add(x, y, r + 4, sp_scale(RGB(255, 130, 20), 34));
    sp_disc(x - r / 2, y, rr, d);
    sp_disc(x + r / 2, y, rr, d);
    sp_disc(x, y, rr, c);
    sp_ellipse(x - 1, y - rr / 2, rr / 2 + 1, 2, hi);
    /* curled green stem */
    sp_fill(x - 1, y - rr - 3, 2, 4, hit ? SP_WHITE : RGB(78, 158, 52));
    sp_px(x + 1, y - rr - 3, hit ? SP_WHITE : RGB(130, 206, 86));
    if (hit)
        return;
    if (face) {
        sp_tri(x - 5, y - 1, x - 1, y - 1, x - 3, y - 5, fire);
        sp_tri(x + 5, y - 1, x + 1, y - 1, x + 3, y - 5, fire);
        sp_px(x - 3, y - 2, SP_WHITE);
        sp_px(x + 3, y - 2, SP_WHITE);
        sp_fill(x - 4, y + 2, 9, 2, fire);
        sp_fill(x - 2, y + 2, 1, 1, d);
        sp_fill(x + 2, y + 3, 1, 1, d);
    } else {
        sp_fill(x - 2, y - 2, 2, 2, fire);
        sp_fill(x + 1, y - 2, 2, 2, fire);
        sp_fill(x - 2, y + 1, 5, 1, fire);
    }
}

static void gargoyle(int x, int y, int r, float ph, int hp, bool hit)
{
    px_t c = hit ? SP_WHITE : RGB(132, 138, 162), hi = hit ? SP_WHITE : RGB(178, 184, 210);
    px_t d = hit ? SP_WHITE : RGB(76, 80, 104), crack = RGB(24, 20, 42);
    int flap = (int)(sp_sin(ph * 2.0f) * 3.0f);
    /* beveled stone wings */
    sp_tri(x - r + 3, y - 2, x - r - 10, y - 8 - flap, x - r - 4, y + 6, d);
    sp_line(x - r + 3, y - 2, x - r - 10, y - 8 - flap, hi);
    sp_tri(x + r - 3, y - 2, x + r + 10, y - 8 - flap, x + r + 4, y + 6, d);
    sp_line(x + r - 3, y - 2, x + r + 10, y - 8 - flap, hi);
    /* horns */
    sp_tri(x - r + 2, y - r + 5, x - r / 2, y - r + 2, x - r - 1, y - r - 6, d);
    sp_tri(x + r - 2, y - r + 5, x + r / 2, y - r + 2, x + r + 1, y - r - 6, d);
    sp_disc(x, y, r, d);
    sp_disc(x - 1, y - 1, r - 2, c);
    sp_ellipse(x - 2, y - r / 2 - 1, r / 2, 2, hi);
    if (hit)
        return;
    sp_disc_add(x - 4, y - 3, 4, sp_scale(C_SPELL, 45));
    sp_disc_add(x + 4, y - 3, 4, sp_scale(C_SPELL, 45));
    sp_fill(x - 6, y - 4, 4, 3, C_SPELL);
    sp_fill(x + 3, y - 4, 4, 3, C_SPELL);
    sp_px(x - 4, y - 3, crack); sp_px(x + 4, y - 3, crack);
    sp_fill(x - 5, y + 4, 11, 3, crack);
    sp_tri(x - 4, y + 4, x - 2, y + 4, x - 3, y + 7, SP_WHITE);
    sp_tri(x + 2, y + 4, x + 4, y + 4, x + 3, y + 7, SP_WHITE);
    if (hp < 3) {
        sp_line(x - 2, y - r, x + 1, y - r + 5, crack);
        sp_line(x + 1, y - r + 5, x - 1, y - r + 8, crack);
    }
    if (hp < 2) {
        sp_line(x + r - 1, y + 2, x + r - 6, y + 1, crack);
        sp_line(x + r - 6, y + 1, x + r - 8, y + 5, crack);
        sp_line(x - r + 1, y - 3, x - r + 6, y, crack);
    }
}

static void spook(const enemy_t *e, int x, int y)
{
    bool hit = e->flash > 0.1f;
    int r = (int)(e->r + 0.5f);
    switch (e->kind) {
    case K_SHARD:  bat(x, y, r, e->spin, hit); break;
    case K_SPIRAL: ghost(x, y, r, e->spin, hit); break;
    case K_SPLIT:  pumpkin(x, y, r + 1, e->spin, hit, true); break;
    case K_MINI:   pumpkin(x, y, r + 1, e->spin, hit, false); break;
    default:       gargoyle(x, y, r, e->spin, e->hp, hit); break;
    }
}

static void draw(void)
{
    uint32_t tick = (uint32_t)(tm * (float)cfgs[md].flicker);
    px_t moon = moon_col();
    scene(tm, moon);

    shx = shy = 0;
    if (shake > 0) {
        int m = (int)(10 * SC * shake / 0.35f) + 1;
        shx = sp_rnd(2 * m + 1) - m;
        shy = sp_rnd(2 * m + 1) - m;
    }
    int cx = CX + shx, cy = CY + shy;
    bool alive = dead_t <= 0 && shields > 0;

    tower(cx, cy + 10, tm);

    /* where the wand points: a trail of sparks, and the edges of its cone */
    if (dead_t <= 0) {
        float c = sp_cos(aim), s = sp_sin(aim);
        for (int k = -1; k <= 1; k += 2) {
            float a = aim + (float)k * CONE, ec = sp_cos(a), es = sp_sin(a);
            sp_line_add(cx + (int)(ec * 30), cy + (int)(es * 30),
                        cx + (int)(ec * 180), cy + (int)(es * 180), sp_scale(C_SPELL, 26));
        }
        px_t dot = lock >= 0 ? C_SPELL : sp_scale(C_SPELL, 90);
        int run = (int)(tm * 30) % 10;
        for (int d = 22 + run; d < 180; d += 10)
            sp_fill_add(cx + (int)(c * (float)d), cy - 1 + (int)(s * (float)d), 2, 2, dot);
    }

    for (int i = 0; i < MAX_W; i++) {
        const wave_t *w = &waves[i];
        if (w->life <= 0) continue;
        float t = 1 - w->life / w->max;
        int r = (int)(w->r + (w->max_r - w->r) * t);
        px_t c = sp_scale(w->col, (int)((1 - t) * 220));
        sp_circle_add(cx, cy, r, c);
        sp_circle_add(cx, cy, r - 1, c);
        if (t < 0.6f)
            sp_circle_add(cx, cy, r - 3, sp_scale(c, 120));
    }

    for (int i = 0; i < n_en; i++) {
        const enemy_t *e = &en[i];
        int ex = (int)e->x + shx, ey = (int)e->y + shy;
        if (ex < -30 || ex > SP_W + 30 || ey < -30 || ey > SP_H + 30)
            continue;
        spook(e, ex, ey);
        if (e->kind == K_ARMOR && e->hp > 1)
            sp_text_ink(SP_F_S, ex - 2, ey + (int)e->r + 1, e->hp == 3 ? "3" : "2", SP_WHITE);
        if (i == lock) {        /* the spell has found it: four sparks around it */
            int q = (int)e->r + 6;
            for (int k = 0; k < 4; k++) {
                int sx = (k & 1) ? 1 : -1, sy = (k & 2) ? 1 : -1;
                sp_fill(ex + sx * q - 1, ey + sy * q, 3, 1, C_SPELL);
                sp_fill(ex + sx * q, ey + sy * q - 1, 1, 3, C_SPELL);
            }
        }
    }

    for (int i = 0; i < n_bolt; i++) {
        const bolt_t *b = &bolts[i];
        int a = (int)(b->life / b->max * 256);
        px_t c = sp_scale(b->gold ? GOLD2 : C_SPELL, a < 60 ? 60 : a);
        sp_bolt((int)b->x0 + shx, (int)b->y0 + shy, (int)b->x1 + shx, (int)b->y1 + shy,
                cfgs[md].jag, b->seed + tick * 13u, c);
    }

    float cr = CORE_R * (1 + pulse * 0.07f);
    if (alive) {
        /* his ward: touch it and a candle goes out */
        sp_circle_add(cx, cy, (int)cr, sp_scale(C_SPELL, 60 + (int)(pulse * 60)));
        if (emp > 0) {          /* the spell brewing, as sparks around the ward */
            px_t c = emp >= 100 ? GOLD2 : sp_scale(C_SPELL, 200);
            int n = (int)(emp * 0.24f), rr = (int)cr + 5;
            for (int k = 0; k < n; k++) {
                float a = -SP_PI / 2 + (float)k / 24 * SP_TAU + (emp >= 100 ? tm * 2 : 0);
                sp_fill(cx + (int)(sp_cos(a) * (float)rr), cy + (int)(sp_sin(a) * (float)rr), 2, 2, c);
            }
        }
        wizard(cx, cy, sp_cos(aim), sp_sin(aim), pulse);
    }

    for (int i = 0; i < MAX_P; i++) {
        const part_t *p = &parts[i];
        if (p->life <= 0) continue;
        int a = (int)(p->life / 0.65f * 256);
        sp_fill_add((int)p->x + shx, (int)p->y + shy, 2, 2, sp_scale(p->col, a > 256 ? 256 : a));
    }
    for (int i = 0; i < MAX_POP; i++) {
        const pop_t *p = &pops[i];
        if (p->life <= 0) continue;
        int x = sp_clampi((int)p->x, 24, SP_W - 24), y = sp_clampi((int)p->y - 10, 58, SP_H - 34);
        sp_text_c(SP_F_S, x, y, sp_fmt("+%d", p->pts),
                  sp_scale(p->gold ? GOLD2 : SP_WHITE, (int)(p->life / 0.75f * 256)));
    }

    if (flash > 0.02f) {
        int v = (int)(flash * 150);
        sp_fill_add(0, 0, SP_W, SP_H, RGB(v * 3 / 4, v, v * 2 / 3));
    }

    /* ---- HUD ---- */
    char sc[12], cb[8];
    if (pts < 1000000)
        snprintf(sc, sizeof sc, "%d", pts);
    else                        /* seven digits do not fit the box */
        snprintf(sc, sizeof sc, "%d.%02dM", pts / 1000000, pts / 10000 % 100);
    snprintf(cb, sizeof cb, "%dx", combo);
    sp_hud_row("SCORE", sc, "COMBO", cb, "CANDLES", "");
    for (int i = 0; i < shields; i++) {         /* a row of burning candles with soft flame glow */
        int x = 166 + i * 10, y = 27;
        bool flick = (((int)(tm * 8) + i) & 1) != 0;
        sp_disc_add(x + 2, y + 1, 4, sp_scale(RGB(255, 180, 40), flick ? 54 : 38));
        sp_fill(x, y + 3, 4, 7, RGB(244, 236, 214));
        sp_fill(x, y + 3, 1, 7, SP_WHITE);
        sp_fill(x + 3, y + 3, 1, 7, RGB(176, 166, 146));
        sp_fill(x + 1, y, 2, 3, flick ? RGB(255, 160, 32) : GOLD2);
        sp_px(x + 1, y + 1, SP_WHITE);
    }
    sp_text(SP_F_S, 16, 47, sp_fmt("NIGHT %d", wave), sp_th.bright);

    if (alive) {
        bool ready = emp >= 100;
        px_t c = ready ? GOLD2 : C_SPELL;
        if (ready) {
            if ((int)(tm * 4) & 1)
                sp_text_c(SP_F_S, SP_W / 2, 251, "SPELL READY: A", GOLD2);
        } else
            sp_text_c(SP_F_S, SP_W / 2, 251, sp_fmt("SPELL %d%%", (int)emp), sp_th.bright);
        sp_bar(70, 263, 100, 4, emp / 100, c);
    }
    if (banner_t > 0)
        sp_banner(SP_W / 2, 66, banner, banner_col);
}

static int32_t score(void) { return pts; }
static const char *verdict(void) { return "TOWER OVERRUN"; }

/* the card: the wizard on his stone tower before the glowing moon, spooks all around */
static void icon(int cx, int cy, float t)
{
    int x0 = cx - 100, y0 = cy - 50;
    px_t moon = sp_th.bright;
    px_t sky_lo = sp_mix(sp_th.bg2, sp_th.accent, 52);
    sp_vgrad(x0, y0, 200, 100, sp_th.bg, sky_lo);
    /* twinkling stars */
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t h = sp_hash(i * 2654435761u + 7u);
        int sx = x0 + 6 + (int)(h % 188u), sy = y0 + 5 + (int)((h >> 8) % 62u);
        sp_px_add(sx, sy, sp_scale(RGB(220, 226, 255), 110 + (int)(h >> 16 & 95)));
    }
    /* cratered moon with halo */
    int mx = cx + 52, my = cy - 20;
    sp_disc_add(mx, my, 25, sp_scale(moon, 22));
    sp_disc(mx, my, 17, moon);
    sp_disc(mx - 1, my - 1, 15, sp_mix(moon, SP_WHITE, 45));
    sp_disc(mx - 5, my - 5, 4, sp_mix(moon, sp_th.bg2, 68));
    sp_disc(mx + 6, my + 4, 3, sp_mix(moon, sp_th.bg2, 68));
    /* distant hill silhouette */
    sp_fill(x0, cy + 36, 200, 14, sp_scale(sp_th.bg, 165));
    /* detailed stone tower */
    sp_fill(cx - 11, cy + 22, 22, 28, C_STONE);
    sp_fill(cx - 11, cy + 22, 6, 28, C_STONE2);
    sp_fill(cx + 8, cy + 22, 3, 28, C_STONE3);
    sp_bevel(cx - 16, cy + 16, 32, 6, C_STONE, 64);
    sp_fill(cx - 16, cy + 16, 32, 1, C_STONE3);
    for (int k = 0; k < 4; k++) {
        int bx = cx - 16 + k * 9 - (k > 1 ? 1 : 0);
        sp_bevel(bx, cy + 12, 5, 4, C_STONE, 64);
    }
    sp_disc_add(cx, cy + 34, 9, sp_scale(RGB(255, 186, 56), 34));
    sp_rrect(cx - 3, cy + 29, 6, 9, 2, RGB(28, 20, 42));
    sp_rrect(cx - 2, cy + 30, 4, 7, 1, RGB(255, 214, 76));

    int struck = (int)(t * 1.6f) % 5;
    float wa = 0;
    for (int i = 0; i < 5; i++) {
        float ph = t * 0.22f + (float)i * 0.37f;
        ph -= floorf(ph);
        float a = (float)i * 1.9f + 3.4f, d = 76.0f - ph * 48.0f;
        int ex = sp_clampi(cx + (int)(sp_cos(a) * d), cx - 84, cx + 84);
        int ey = sp_clampi(cy + 4 + (int)(sp_sin(a) * d * 0.32f), cy - 34, cy + 32);
        if (i == struck) {
            wa = atan2f((float)(ey - cy - 6), (float)(ex - cx));
            sp_bolt(cx + (int)(sp_cos(wa) * 14), cy + 5 + (int)(sp_sin(wa) * 14), ex, ey, 4,
                    (uint32_t)(t * 14), C_SPELL);
        }
        switch (i % 3) {
        case 0: bat(ex, ey, 6, t * 3.5f + (float)i, false); break;
        case 1: ghost(ex, ey, 7, t * 3.5f, false); break;
        default: pumpkin(ex, ey, 9, t * 3.5f, false, true); break;
        }
    }
    wizard(cx, cy + 6, sp_cos(wa), sp_sin(wa), 0.6f);
}

/* parade mascot: the starry purple wizard striding right with his glowing wand (no sp_th) */
static void mascot(int x, int y, float t)
{
    float bob = fabsf(sp_sin(t * 5.0f)) * 2.5f;
    float wa = -0.35f + sp_sin(t * 3.5f) * 0.25f;
    wizard(x, y - 9 - (int)bob, sp_cos(wa), sp_sin(wa), 0.5f + 0.5f * sp_sin(t * 6.0f));
}

#ifdef SP_HOST
/* for the self-playing test: the angle to the most urgent enemy on screen,
 * the beam's angle, whether something is locked, whether the EMP is ready */
int bastionz_probe(float *want, float *beam, int *ready, int *count)
{
    float best = 1e9f;
    int hit = 0;
    for (int i = 0; i < n_en; i++) {
        float dx = en[i].x - CX, dy = en[i].y - CY, d = dx * dx + dy * dy;
        if (en[i].x < 0 || en[i].x > SP_W || en[i].y < 44 || en[i].y > SP_H)
            continue;
        if (d < best) { best = d; *want = atan2f(dy, dx); hit = 1; }
    }
    *beam = aim;
    *ready = emp >= 100;
    *count = n_en;
    return hit | (lock >= 0 ? 2 : 0);
}
#endif

/* the same night three times: pumpkin dusk, witching hour, blood moon */
static const sp_pal_t pal[3] = {
    /* accent            bright             bg              bg2 */
    { { 255, 140, 40 },  { 255, 228, 176 }, { 12, 7, 28 },  { 40, 24, 74 } },
    { { 124, 230, 76 },  { 216, 255, 184 }, { 5, 13, 16 },  { 16, 42, 46 } },
    { { 255, 76, 84 },   { 255, 208, 192 }, { 18, 5, 12 },  { 58, 16, 34 } },
};

/* a creepy little organ tune in D minor that does not take itself seriously (8 bars) */
static const sp_song_t song = {
    .bpm = 116, .wave = { SP_WV_SQUARE, SP_WV_TRI }, .vol = { 8, 8 },
    .ch = {
        "l8 o5 d4 f a g+4 a4 | b-4 a g+ a2 | >d4< b- g f4 e4 | f4 e c+ d2 |"
        " d4 f a g+4 a4 | b-4 a b- >c+2< | >d4 c+ c< b4 b-4 | a4 g+ a d2",
        "l4 o3 d a f a | d a f a | g >d< b- >d< | a >e c+ e< |"
        " d a f a | g >d< b- >d< | a >e c+ e< | d a d2",
    },
};

const sp_game_t game_bastionz = {
    .name = "SPOOK TOWER", .sub = "A WIZARD'S LONG NIGHT",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "LEFT/RIGHT: TURN THE WAND", "B: CHAIN LIGHTNING", "A: GREAT SPELL WHEN BREWED" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
