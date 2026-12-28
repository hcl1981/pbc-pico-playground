/* shmup.c -- two side-scrolling shoot-'em-ups that share their rules:
 *
 *   DEAD ORBIT   a salvage ship inside a huge dead spacecraft: hangars and
 *                reactor shafts in emergency light, the defences still awake
 *   NEON RAIN    a police glider between the towers of a megacity at night,
 *                in the rain, against a corporation's drones and gunships
 *
 * These two are new in PICO PLAYGROUND (not from sparkade.de).
 *
 * The world scrolls by on its own. The stick flies, B fires (hold it), A
 * sets off a pulse once three pieces of scrap have filled the charge: it
 * wipes the enemy's shots and hurts everything on the screen. Touching
 * walls, enemies, shots or a live beam costs one point of hull. At the end
 * of every sector waits a boss; beating it mends one point of hull.
 *
 * The enemies: drones in a swaying line, turrets on floors and ceilings,
 * heavy hunters that follow slowly, and beam gates that switch on and off
 * (fly through while they are dark, or shoot an emitter).
 */
#include <math.h>
#include <string.h>
#include "../sp.h"
#ifdef SP_HOST
#include <stdlib.h>                 /* SHMUP_GOD=1: a test that cannot be hit, to see the bosses */
#endif

#define TOP   44                    /* the field: from under the HUD ... */
#define BOT   278                   /* ... to the bottom */
#define COLW  16                    /* the world is made of columns */
#define NCOL  (SP_W / COLW + 2)
#define MINGAP 104

enum { T_WRECK, T_CITY };
enum { K_DRONE, K_TURRET, K_HUNTER, K_GATE, K_BOSS };

typedef struct {
    float scroll;                   /* pixels per second */
    uint8_t turret_pct, gate_pct;   /* per column that comes in */
    float wave_s, hunter_s;         /* seconds between drone waves, between hunters */
    float bullet, turret_cool;
    uint8_t hull, drone_fire;
} cfg_t;

static const cfg_t CFG[3] = {
    { 48, 7, 4, 3.2f, 6.5f, 70, 2.2f, 4, 0 },
    { 62, 9, 5, 2.6f, 5.0f, 88, 1.8f, 3, 1 },
    { 76, 11, 6, 2.1f, 4.0f, 104, 1.4f, 3, 1 },
};

typedef struct {
    uint8_t on, kind, up;           /* up: a turret hanging from the ceiling */
    int8_t hp;
    float wx, y, y0, t, cool, flash;
} foe_t;
typedef struct { uint8_t on; float x, y, vx, vy; } shot_t;
typedef struct { float x, y, vx, vy, life; px_t c; } part_t;
typedef struct { uint8_t on; float wx, y; } scrap_t;

#define NFOE   20
#define NEB    40
#define NPS    10
#define NPART  56
#define NSCRAP 6

static const cfg_t *cfg;
static int theme, mode_i;
static uint32_t seed;
static foe_t foes[NFOE];
static shot_t eb[NEB], ps[NPS];
static part_t parts[NPART];
static scrap_t scraps[NSCRAP];
static float scroll, tm, px, py, fire_cool, inv, wave_t, hunter_t, death_t, banner_t, hit_flash, pulse_fx;
static int32_t flat_until, arena_from;
static int hull, charge, sector;
static int32_t pts;
static bool alive, boss_on;
static int boss_max;

#define SECTOR_COLS 130

/* ---- the world: how far ceiling and floor reach into the field at column c -- */
static void terr(int32_t c, int *ce, int *fl)
{
    if (c < flat_until || c >= arena_from) {
        *ce = theme == T_CITY ? 0 : 6;
        *fl = theme == T_CITY ? 14 : 6;
        return;
    }
    uint32_t hb = sp_hash((uint32_t)(c / 5) * 2654435761u + seed);     /* a block of five columns */
    uint32_t hc = sp_hash((uint32_t)c * 40503u + seed * 7u);
    if (theme == T_WRECK) {
        static const uint8_t st[4] = { 6, 16, 28, 44 };
        *ce = st[hb & 3];
        *fl = st[hb >> 2 & 3];
        if ((hc & 15) == 0) {                   /* a girder */
            if (hc & 16) *ce += 50;
            else *fl += 50;
        }
    } else {
        static const uint8_t st[8] = { 14, 30, 30, 52, 52, 76, 100, 124 };
        *ce = (hb >> 8 & 7) == 0 ? 22 : 0;      /* a road bridge overhead */
        *fl = c % 5 == 4 ? 14 : st[hb & 7];     /* a tower, an alley after it */
        if ((hc & 31) == 0 && c % 5 != 4)
            *fl += 24;                          /* a mast on the roof */
    }
    int gap = (BOT - TOP) - *ce - *fl;
    if (gap < MINGAP)
        *fl -= MINGAP - gap;
}

static inline int32_t col_of(float sx) { return (int32_t)floorf((scroll + sx) / (float)COLW); }

/* is the screen point inside a wall? */
static bool solid(float sx, float sy)
{
    int ce, fl;
    terr(col_of(sx), &ce, &fl);
    return sy < (float)(TOP + ce) || sy > (float)(BOT - fl);
}

/* ---- effects ------------------------------------------------------------------ */
static void sparks(float x, float y, px_t c, int n, float v)
{
    for (int i = 0, k = 0; i < NPART && k < n; i++) {
        part_t *p = &parts[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, s = v * (0.3f + sp_rndf() * 0.7f);
        p->x = x; p->y = y; p->vx = sp_cos(a) * s; p->vy = sp_sin(a) * s;
        p->life = 0.25f + sp_rndf() * 0.4f;
        p->c = c;
        k++;
    }
}

static void bullet(float x, float y, float vx, float vy)
{
    for (int i = 0; i < NEB; i++)
        if (!eb[i].on) {
            eb[i].on = 1; eb[i].x = x; eb[i].y = y; eb[i].vx = vx; eb[i].vy = vy;
            return;
        }
}

static void aimed(float x, float y, float speed, float spread)
{
    float dx = px - x, dy = py - y, d = sqrtf(dx * dx + dy * dy);
    if (d < 1) d = 1;
    float a = atan2f(dy, dx) + spread;
    (void)d;
    bullet(x, y, sp_cos(a) * speed - cfg->scroll * 0.3f, sp_sin(a) * speed);
}

static foe_t *foe_new(int kind, float wx, float y, int hp)
{
    for (int i = 0; i < NFOE; i++)
        if (!foes[i].on) {
            foe_t *f = &foes[i];
            memset(f, 0, sizeof *f);
            f->on = 1; f->kind = (uint8_t)kind; f->wx = wx; f->y = f->y0 = y; f->hp = (int8_t)hp;
            return f;
        }
    return NULL;
}

static void player_hit(void)
{
    if (inv > 0 || !alive)
        return;
#ifdef SP_HOST
    if (getenv("SHMUP_GOD"))
        return;
#endif
    hull--;
    inv = 1.6f;
    hit_flash = 1;
    sparks(px, py, SP_ORANGE, 14, 120);
    sp_snd_flush();
    if (hull <= 0) {
        alive = false;
        death_t = 1.3f;
        sparks(px, py, SP_WHITE, 20, 160);
        sparks(px, py, SP_RED, 20, 90);
        sp_music(NULL);
        sp_noise(90); sp_sweep(420, 60, 380);
    } else {
        sp_noise(40); sp_sweep(520, 180, 120);
    }
}

static void next_sector(int32_t from_col)
{
    flat_until = from_col;
    arena_from = from_col + SECTOR_COLS;
    banner_t = 2.2f;
}

static void foe_kill(foe_t *f)
{
    static const int16_t worth[5] = { 100, 150, 250, 200, 0 };
    float sx = f->wx - scroll;
    f->on = 0;
    pts += worth[f->kind];
    sparks(sx, f->y, sp_th.bright, 12, 130);
    sparks(sx, f->y, SP_ORANGE, 8, 80);
    if (f->kind == K_GATE)
        sparks(sx, f->y0, SP_ORANGE, 10, 100);
    if (f->kind == K_BOSS) {
        pts += 2000 * sector;
        boss_on = false;
        for (int k = 0; k < 4; k++)
            sparks(sx + sp_rnd_range(-18, 18), f->y + sp_rnd_range(-18, 18), k & 1 ? SP_WHITE : SP_ORANGE, 12, 170);
        for (int i = 0; i < NEB; i++)
            eb[i].on = 0;
        hit_flash = 0.6f;
        sector++;
        if (hull < cfg->hull)
            hull++;
        next_sector(col_of((float)SP_W) + 3);
        sp_snd_flush();
        sp_noise(120); sp_sweep(200, 60, 200);
        sp_tone(523, 70); sp_tone(659, 70); sp_tone(784, 70); sp_tone(1047, 160);
        return;
    }
    if (sp_rnd(100) < 38)
        for (int i = 0; i < NSCRAP; i++)
            if (!scraps[i].on) {
                scraps[i].on = 1; scraps[i].wx = f->wx; scraps[i].y = f->y;
                break;
            }
    sp_noise(22); sp_sweep(300, 120, 50);
}

static void foe_damage(foe_t *f, int n)
{
    f->hp = (int8_t)(f->hp - n);
    f->flash = 0.12f;
    if (f->hp <= 0)
        foe_kill(f);
}

/* ---- what comes in with a new column at the right edge ------------------------ */
static void column_enters(int32_t c)
{
    if (c < flat_until + 2 || c >= arena_from - 2)
        return;
    int ce, fl;
    terr(c, &ce, &fl);
    float wx = (float)(c * COLW + COLW / 2);
    int r = sp_rnd(100);
    if (r < cfg->turret_pct) {
        bool up = theme == T_WRECK ? sp_rnd(2) != 0 : (ce > 0 && sp_rnd(3) == 0);
        foe_t *f = foe_new(K_TURRET, wx, up ? (float)(TOP + ce + 5) : (float)(BOT - fl - 5), 2);
        if (f) { f->up = up; f->cool = 0.6f + sp_rndf(); }
    } else if (r < cfg->turret_pct + cfg->gate_pct && ce > 0 && c % 5 != 0) {
        foe_t *f = foe_new(K_GATE, wx, (float)(TOP + ce + 4), 3);
        if (f) { f->y0 = (float)(BOT - fl - 4); f->t = sp_rndf() * 2.2f; }
    }
}

static void start_theme(int th, int mode)
{
    theme = th;
    mode_i = sp_clampi(mode, 0, 2);
    cfg = &CFG[mode_i];
    seed = sp_rand();
    memset(foes, 0, sizeof foes);
    memset(eb, 0, sizeof eb);
    memset(ps, 0, sizeof ps);
    memset(parts, 0, sizeof parts);
    memset(scraps, 0, sizeof scraps);
    scroll = 0; tm = 0;
    px = 44; py = (float)(TOP + BOT) / 2;
    fire_cool = 0; inv = 1.0f; wave_t = 2.0f; hunter_t = cfg->hunter_s; hit_flash = 0; pulse_fx = 0;
    hull = cfg->hull; charge = 0; sector = 1; pts = 0;
    alive = true; boss_on = false; boss_max = 1;
    next_sector(18);
    sp_voice(th == T_WRECK ? SP_WV_THIN : SP_WV_PULSE);
    sp_sweep(200, 600, 120);
}

static void start_city(int mode) { start_theme(T_CITY, mode); }

static void update_foes(float dt)
{
    for (int i = 0; i < NFOE; i++) {
        foe_t *f = &foes[i];
        if (!f->on)
            continue;
        f->t += dt;
        if (f->flash > 0) f->flash -= dt;
        float sx = f->wx - scroll, rad = 8;
        int ce, fl;
        switch (f->kind) {
        case K_DRONE:
            f->wx -= 55 * dt;
            terr(col_of(sx), &ce, &fl);
            f->y = sp_clampf(f->y0 + sp_sin(f->t * 3.2f) * 34, (float)(TOP + ce + 9), (float)(BOT - fl - 9));
            if (cfg->drone_fire && sx < 232 && sx > px + 30) {
                f->cool -= dt;
                if (f->cool <= 0) {
                    f->cool = 2.4f + sp_rndf();
                    bullet(sx - 6, f->y, -cfg->bullet - cfg->scroll * 0.4f, 0);
                }
            }
            break;
        case K_TURRET:
            if (sx < 236 && sx > 24) {
                f->cool -= dt;
                if (f->cool <= 0) {
                    f->cool = cfg->turret_cool;
                    aimed(sx, f->y + (f->up ? 5.0f : -5.0f), cfg->bullet, 0);
                    sp_tone(180, 14);
                }
            }
            break;
        case K_HUNTER:
            f->wx -= 22 * dt;
            f->y += (py > f->y + 2 ? 1.0f : py < f->y - 2 ? -1.0f : 0) * 30 * dt;
            terr(col_of(sx), &ce, &fl);
            f->y = sp_clampf(f->y, (float)(TOP + ce + 9), (float)(BOT - fl - 9));
            rad = 10;
            break;
        case K_GATE: {
            bool live = fmodf(f->t, 2.2f) < 1.1f;
            if (live && fabsf(px - sx) < 5 && py > f->y && py < f->y0)
                player_hit();
            rad = 0;
            break;
        }
        case K_BOSS: {
            float want = scroll + 196;
            f->wx = f->wx > want ? fmaxf(want, f->wx - 60 * dt) : want;
            f->y = (float)(TOP + BOT) / 2 + sp_sin(f->t * 0.9f) * 72;
            sx = f->wx - scroll;
            f->cool -= dt;
            if (f->cool <= 0 && sx < 220) {
                int phase = (int)(f->t / 4.0f) & 1;
                if (phase == 0) {               /* three aimed at once */
                    f->cool = 1.25f - 0.12f * (float)mode_i;
                    for (int k = -1; k <= 1; k++)
                        aimed(sx - 16, f->y, cfg->bullet, (float)k * 0.24f);
                } else {                        /* a wall with one hole */
                    f->cool = 1.9f - 0.15f * (float)mode_i;
                    int hole = sp_rnd(6);
                    for (int k = 0; k < 7; k++)
                        if (k != hole && k != hole + 1)
                            bullet(sx - 16, (float)(TOP + 26 + k * 30), -cfg->bullet * 0.8f, 0);
                }
                sp_tone(150, 20); sp_tone(110, 24);
            }
            rad = 20;
            break;
        }
        }
        if (sx < -28) {
            f->on = 0;
            continue;
        }
        if (rad > 0) {
            float dx = px - sx, dy = py - f->y;
            if (dx * dx + dy * dy < (rad + 3) * (rad + 3) && inv <= 0) {
                player_hit();
                if (f->kind == K_DRONE || f->kind == K_HUNTER)
                    foe_damage(f, 9);
            }
        }
    }
}

static bool shot_hits(shot_t *s)
{
    for (int i = 0; i < NFOE; i++) {
        foe_t *f = &foes[i];
        if (!f->on)
            continue;
        float sx = f->wx - scroll, dx = s->x - sx;
        float rad = f->kind == K_BOSS ? 20.0f : f->kind == K_HUNTER ? 10.0f : 8.0f;
        if (fabsf(dx) > rad + 3)
            continue;
        float dy = s->y - f->y, dy2 = f->kind == K_GATE ? s->y - f->y0 : 999.0f;
        if (dx * dx + dy * dy < rad * rad || dx * dx + dy2 * dy2 < rad * rad) {
            sparks(s->x, s->y, SP_WHITE, 3, 60);
            foe_damage(f, 1);
            return true;
        }
    }
    return false;
}

static bool update(const sp_in_t *in, float dt)
{
    for (int i = 0; i < NPART; i++) {
        part_t *p = &parts[i];
        if (p->life > 0) {
            p->x += p->vx * dt; p->y += p->vy * dt;
            p->life -= dt;
        }
    }
    if (hit_flash > 0) hit_flash -= dt * 2.5f;
    if (pulse_fx > 0) pulse_fx -= dt * 2.2f;
    if (!alive) {
        death_t -= dt;
        return death_t > 0;
    }
    tm += dt;
    if (banner_t > 0) banner_t -= dt;
    if (inv > 0) inv -= dt;

    float speed = fminf(cfg->scroll + (float)(sector - 1) * 5, cfg->scroll * 1.5f);
    int32_t c0 = col_of((float)SP_W);
    scroll += speed * dt;
    int32_t c1 = col_of((float)SP_W);
    for (int32_t c = c0 + 1; c <= c1; c++)
        column_enters(c);

    /* the ship */
    px = sp_clampf(px + (float)in->dx * 118 * dt, 12, 176);
    py = sp_clampf(py + (float)in->dy * 118 * dt, (float)(TOP + 6), (float)(BOT - 6));
    {
        int ce, fl, cmax = 0, fmax = 0;
        for (int k = -1; k <= 1; k++) {
            terr(col_of(px + (float)k * 7), &ce, &fl);
            if (ce > cmax) cmax = ce;
            if (fl > fmax) fmax = fl;
        }
        float lo = (float)(TOP + cmax + 4), hi = (float)(BOT - fmax - 4);
        if (py < lo || py > hi) {
            player_hit();
            /* out of the wall, towards the nearer free side */
            py = py < lo ? lo : hi;
        }
    }
    fire_cool -= dt;
    if ((in->held & SP_B) && fire_cool <= 0)
        for (int i = 0; i < NPS; i++)
            if (!ps[i].on) {
                ps[i].on = 1; ps[i].x = px + 10; ps[i].y = py; ps[i].vx = 300; ps[i].vy = 0;
                fire_cool = 0.16f;
                sp_sweep(1300, 800, 14);
                break;
            }
    if ((in->pressed & SP_A) && charge >= 3) {      /* the pulse */
        charge = 0;
        pulse_fx = 1;
        for (int i = 0; i < NEB; i++)
            if (eb[i].on) {
                sparks(eb[i].x, eb[i].y, sp_th.accent, 2, 50);
                eb[i].on = 0;
            }
        for (int i = 0; i < NFOE; i++)
            if (foes[i].on && foes[i].wx - scroll < (float)SP_W + 8)
                foe_damage(&foes[i], foes[i].kind == K_BOSS ? 6 : 2);
        sp_snd_flush();
        sp_sweep(120, 1600, 160); sp_noise(60);
    }

    /* what comes flying */
    if (!boss_on && c1 < arena_from - 6 && c1 > flat_until + 4) {
        wave_t -= dt;
        if (wave_t <= 0) {
            wave_t = cfg->wave_s;
            int ce, fl, n = 3 + sp_rnd(3);
            terr(c1, &ce, &fl);
            float mid = (float)(TOP + ce + BOT - fl) / 2 + sp_rnd_range(-24, 24);
            for (int k = 0; k < n; k++) {
                foe_t *f = foe_new(K_DRONE, scroll + (float)SP_W + 12 + (float)k * 24, mid, 1);
                if (f) { f->t = (float)k * 0.42f; f->cool = 1.0f + sp_rndf() * 2; }
            }
        }
        hunter_t -= dt;
        if (hunter_t <= 0) {
            hunter_t = cfg->hunter_s;
            int ce, fl;
            terr(c1, &ce, &fl);
            foe_new(K_HUNTER, scroll + (float)SP_W + 14,
                    sp_rnd_range((float)(TOP + ce + 14), (float)(BOT - fl - 14)), 3);
        }
    }
    if (!boss_on && c1 >= arena_from + 15) {
        boss_max = 34 + sector * 14;
        foe_t *f = foe_new(K_BOSS, scroll + (float)SP_W + 40, (float)(TOP + BOT) / 2, 1);
        if (f) {
            f->hp = (int8_t)sp_clampi(boss_max, 1, 120);
            boss_max = f->hp;
            f->cool = 1.5f;
            boss_on = true;
            banner_t = 1.8f;
            sp_snd_flush();
            for (int k = 0; k < 3; k++) { sp_tone(880, 90); sp_quiet(60); }
        }
    }

    update_foes(dt);

    for (int i = 0; i < NPS; i++) {
        shot_t *s = &ps[i];
        if (!s->on)
            continue;
        s->x += s->vx * dt;
        if (s->x > (float)SP_W + 4) s->on = 0;
        else if (solid(s->x, s->y)) { sparks(s->x, s->y, SP_MUTED, 2, 40); s->on = 0; }
        else if (shot_hits(s)) s->on = 0;
    }
    for (int i = 0; i < NEB; i++) {
        shot_t *s = &eb[i];
        if (!s->on)
            continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        if (s->x < -4 || s->x > (float)SP_W + 4 || s->y < (float)TOP || s->y > (float)BOT || solid(s->x, s->y))
            s->on = 0;
        else if (fabsf(s->x - px) < 5 && fabsf(s->y - py) < 4 && inv <= 0) {
            s->on = 0;
            player_hit();
        }
    }
    for (int i = 0; i < NSCRAP; i++) {
        scrap_t *s = &scraps[i];
        if (!s->on)
            continue;
        float sx = s->wx - scroll, dx = sx - px, dy = s->y - py;
        if (dx * dx + dy * dy < 40 * 40) {      /* drawn in when near */
            s->wx -= dx * 4 * dt; s->y -= dy * 4 * dt;
        }
        if (dx * dx + dy * dy < 11 * 11) {
            s->on = 0;
            pts += 50;
            if (charge < 3) charge++;
            sp_tone(charge >= 3 ? 1320 : 990, 30); sp_tone(charge >= 3 ? 1760 : 1320, 40);
        } else if (sx < -8)
            s->on = 0;
    }
    return true;
}

/* ---- drawing ------------------------------------------------------------------ */
static px_t c_wall, c_edge, c_dark;

static void draw_player(int x, int y, float t, bool city)
{
    int fl = (int)(t * 32) & 1;
    int fl2 = (int)(t * 18) & 1;
    if (city) {                                 /* aerodynamic cyber-noir police spinner */
        /* subtle atmospheric forward headlight beam slicing through the rain */
        sp_line_add(x + 11, y + 1, x + 44, y - 5, RGB(10, 22, 34));
        sp_line_add(x + 11, y + 1, x + 46, y + 1, RGB(18, 36, 52));
        sp_line_add(x + 11, y + 1, x + 44, y + 7, RGB(10, 22, 34));
        sp_line_add(x + 12, y + 1, x + 32, y - 2, RGB(14, 28, 42));
        sp_line_add(x + 12, y + 1, x + 32, y + 4, RGB(14, 28, 42));
        /* thruster bloom & dual-stage vector plasma tail */
        sp_disc_add(x - 11, y, 8 + fl, RGB(12, 52, 86));
        sp_tri(x - 10, y - 2, x - 18 - fl * 3, y, x - 10, y + 2, RGB(48, 190, 255));
        sp_tri(x - 10, y - 1, x - 14 - fl2 * 2, y, x - 10, y + 1, SP_WHITE);
        /* subtle downward anti-grav hover-vent glow under belly */
        sp_ellipse_add(x - 1, y + 6, 6, 2, RGB(10, 34, 58));
        /* dark cobalt underbelly & armored side intake */
        sp_tri(x - 10, y + 1, x + 11, y + 2, x - 10, y + 5, RGB(20, 42, 108));
        sp_fill(x - 10, y + 1, 14, 2, RGB(34, 70, 162));
        /* sculpted pearl-white & cool-silver main fuselage with rain-wet sheen */
        sp_tri(x - 10, y - 4, x + 13, y + 1, x - 10, y + 2, RGB(204, 218, 238));
        sp_tri(x - 9, y - 4, x + 12, y, x - 9, y - 1, RGB(240, 246, 255));
        sp_line(x - 9, y - 4, x + 12, y, SP_WHITE);
        sp_fill(x - 4, y - 2, 1, 4, RGB(118, 138, 168));    /* hull panel seam */
        /* side wing strake & glowing position tip */
        sp_fill(x - 10, y + 2, 7, 2, RGB(12, 22, 54));
        sp_line(x - 10, y + 4, x - 2, y + 3, RGB(96, 158, 244));
        sp_px(x + 12, y + 1, RGB(210, 248, 255));           /* headlight lens */
        /* dark tinted wrap-around canopy with glass reflection */
        sp_tri(x - 2, y - 3, x + 6, y - 1, x - 2, y, RGB(12, 20, 38));
        sp_line(x - 1, y - 2, x + 3, y - 1, RGB(112, 226, 255));
        sp_px(x, y - 2, SP_WHITE);
        /* thruster nozzle housing */
        sp_fill(x - 11, y - 2, 2, 5, RGB(46, 56, 82));
        /* alternating red/blue strobe lightbar casting subtle wet reflection on hull */
        bool b = ((int)(t * 7) & 1) != 0;
        px_t c1 = b ? RGB(255, 36, 60) : RGB(40, 120, 255);
        px_t c2 = b ? RGB(40, 120, 255) : RGB(255, 36, 60);
        sp_disc_add(x - 6, y - 5, 9, b ? RGB(52, 6, 14) : RGB(8, 22, 68));
        sp_disc_add(x - 6, y - 5, 5, b ? RGB(88, 12, 24) : RGB(14, 40, 104));
        sp_fill(x - 8, y - 6, 3, 2, c1);
        sp_fill(x - 5, y - 6, 3, 2, c2);
        sp_px(x - 7, y - 6, SP_WHITE);
        sp_px(x - 4, y - 6, SP_WHITE);
        sp_px_add(x - 6, y - 3, b ? RGB(110, 18, 30) : RGB(20, 56, 130));
    } else {                                    /* armored derelict salvage ship */
        /* soft engine bloom & twin-layered plasma flame */
        sp_disc_add(x - 12, y, 8 + fl, RGB(72, 26, 4));
        sp_tri(x - 11, y - 3, x - 19 - fl * 3, y, x - 11, y + 3, RGB(255, 96, 20));
        sp_tri(x - 11, y - 1, x - 15 - fl2 * 2, y, x - 11, y + 1, RGB(255, 244, 180));
        /* articulated mechanical salvage grapple arm underneath */
        sp_line(x, y + 4, x + 4, y + 7, RGB(94, 102, 114));
        sp_line(x + 4, y + 7, x + 8, y + 6, RGB(166, 174, 186));
        sp_px(x + 4, y + 7, RGB(236, 176, 40));             /* elbow joint */
        sp_px(x + 9, y + 5, RGB(214, 222, 232));            /* upper claw */
        sp_px(x + 9, y + 7, RGB(144, 152, 166));            /* lower claw */
        /* gunmetal rear engine cowl & dorsal fin */
        sp_bevel(x - 11, y - 4, 4, 8, RGB(68, 74, 86), 80);
        sp_tri(x - 9, y - 4, x - 5, y - 7, x - 3, y - 4, RGB(92, 98, 110));
        /* sculpted armored yellow-gold fuselage with highlight & underbelly shadow */
        sp_fill(x - 8, y - 4, 14, 8, RGB(224, 162, 32));
        sp_tri(x + 6, y - 4, x + 13, y, x + 6, y + 4, RGB(224, 162, 32));
        sp_fill(x - 8, y - 4, 14, 2, RGB(255, 214, 96));    /* top highlight */
        sp_line(x + 6, y - 4, x + 12, y - 1, RGB(255, 226, 128));
        sp_fill(x - 8, y + 2, 14, 2, RGB(132, 82, 16));     /* shadowed underbelly */
        sp_line(x + 6, y + 4, x + 12, y + 1, RGB(112, 68, 12));
        /* dark armor vent & panel seam */
        sp_fill(x - 6, y - 2, 4, 3, RGB(46, 38, 28));
        sp_fill(x - 5, y - 1, 2, 1, RGB(120, 108, 92));
        sp_fill(x - 1, y - 3, 1, 6, RGB(120, 78, 18));
        /* beveled turquoise cockpit canopy with crisp glare */
        sp_fill(x + 1, y - 3, 6, 4, RGB(30, 120, 152));
        sp_fill(x + 2, y - 3, 4, 3, RGB(96, 228, 250));
        sp_line(x + 2, y - 2, x + 5, y - 2, SP_WHITE);
    }
}

static void draw_foe(const foe_t *f, int sx, bool city)
{
    int y = (int)f->y;
    bool hit = f->flash > 0;
    px_t dark = hit ? SP_WHITE : city ? RGB(34, 40, 68) : RGB(62, 68, 78);
    px_t body = hit ? SP_WHITE : city ? RGB(66, 74, 114) : RGB(116, 124, 136);
    px_t lite = hit ? SP_WHITE : city ? RGB(144, 158, 212) : RGB(194, 202, 214);
    px_t eye = city ? RGB(255, 56, 166) : RGB(255, 48, 36);
    px_t eye_hi = city ? RGB(255, 190, 232) : RGB(255, 200, 180);
    switch (f->kind) {
    case K_DRONE:
        if (city) {                             /* security quadcopter with rotor blur */
            int rw = ((int)(f->t * 48) & 1) ? 8 : 5;
            /* rotor struts */
            sp_fill(sx - 6, y - 4, 2, 3, dark);
            sp_fill(sx + 5, y - 4, 2, 3, dark);
            /* spinning translucent rotor blur discs */
            sp_fill_add(sx - 6 - rw / 2, y - 5, rw + 1, 1, RGB(120, 190, 255));
            sp_fill_add(sx + 6 - rw / 2, y - 5, rw + 1, 1, RGB(120, 190, 255));
            sp_fill(sx - 7, y - 5, 3, 1, lite);
            sp_fill(sx + 5, y - 5, 3, 1, lite);
            /* beveled body & armor underside */
            sp_bevel(sx - 6, y - 2, 13, 5, body, 80);
            sp_fill(sx - 4, y + 3, 9, 1, dark);
            /* scanning crimson/magenta sensor eye + faint downward patrol cone */
            sp_line_add(sx - 5, y + 1, sx - 16, y + 9, sp_scale(eye, 34));
            sp_line_add(sx - 5, y + 1, sx - 12, y + 11, sp_scale(eye, 26));
            sp_disc_add(sx - 4, y, 5, sp_scale(eye, 55));
            sp_fill(sx - 5, y - 1, 3, 3, eye);
            sp_px(sx - 4, y - 1, SP_WHITE);
        } else {                                /* armored derelict sentry drone */
            /* dual armored pincers with bright inner edges */
            sp_fill(sx - 11, y - 6, 7, 3, dark);
            sp_fill(sx - 11, y - 6, 6, 1, lite);
            sp_fill(sx - 11, y + 4, 7, 3, dark);
            sp_fill(sx - 11, y + 4, 6, 1, lite);
            /* shaded spherical hull */
            sp_disc(sx, y, 6, dark);
            sp_disc(sx, y - 1, 5, body);
            sp_fill(sx - 2, y - 5, 5, 2, lite);
            /* glowing crimson sensor lens */
            sp_disc_add(sx - 3, y, 5, sp_scale(eye, 65));
            sp_disc(sx - 3, y, 2, eye);
            sp_px(sx - 4, y - 1, eye_hi);
        }
        break;
    case K_TURRET: {
        int d = f->up ? -1 : 1;                 /* base towards its wall */
        int by = y + (d > 0 ? 1 : -6);
        sp_bevel(sx - 8, by, 16, 5, dark, 70);
        sp_px(sx - 6, by + 2, lite);
        sp_px(sx + 5, by + 2, lite);
        /* aimed dual-tone shaded barrel */
        float dx = px - (float)sx, dy = py - f->y, l = sqrtf(dx * dx + dy * dy);
        if (l < 1) l = 1;
        int bx = sx + (int)(dx / l * 11), by2 = y + (int)(dy / l * 11);
        sp_line(sx, y + 1, bx, by2 + 1, dark);
        sp_line(sx, y, bx, by2, body);
        sp_line(sx, y - 1, bx, by2 - 1, lite);
        /* muzzle charge glow right before firing */
        if (f->cool < 0.35f)
            sp_disc_add(bx, by2, 4, sp_scale(eye, 110));
        /* armored turret dome */
        sp_disc(sx, y, 5, dark);
        sp_disc(sx, y - (d > 0 ? 1 : 0), 4, body);
        sp_px(sx - 1, y - 3, lite);
        sp_fill(sx - 1, y - 1, 3, 3, eye);
        sp_px(sx - 1, y - 1, SP_WHITE);
        break;
    }
    case K_HUNTER:
        if (city) {                             /* sleek armored corporate gunship */
            int fl = (int)(f->t * 32) & 1;
            /* engine plume */
            sp_disc_add(sx + 12, y, 6, RGB(90, 32, 8));
            sp_tri(sx + 10, y - 2, sx + 17 + fl * 3, y, sx + 10, y + 2, RGB(255, 130, 40));
            sp_tri(sx + 10, y - 1, sx + 14 + fl, y, sx + 10, y + 1, SP_WHITE);
            /* tail fin & ventral cannon */
            sp_tri(sx + 5, y - 4, sx + 11, y - 9, sx + 10, y - 3, dark);
            sp_line(sx + 5, y - 4, sx + 11, y - 9, lite);
            sp_fill(sx - 10, y + 4, 8, 2, dark);
            sp_fill(sx - 12, y + 4, 3, 1, lite);
            /* angular armored hull */
            sp_bevel(sx - 10, y - 4, 21, 8, body, 85);
            sp_tri(sx - 10, y - 4, sx - 17, y + 1, sx - 10, y + 4, body);
            sp_line(sx - 10, y - 4, sx - 17, y + 1, lite);
            sp_line(sx - 10, y + 4, sx - 17, y + 1, dark);
            /* dark tinted visor & glowing scanner */
            sp_fill(sx - 11, y - 2, 6, 2, RGB(14, 18, 36));
            sp_fill(sx - 10, y - 2, 4, 1, RGB(90, 170, 240));
            sp_fill(sx - 8, y + 1, 14, 1, eye);
            sp_disc_add(sx - 12, y + 1, 4, sp_scale(eye, 70));
            /* subtle smoke trail when heavily damaged */
            if (f->hp == 1) {
                for (int sm = 0; sm < 2; sm++) {
                    float su = fmodf(f->t * 2.4f + (float)sm * 0.5f, 1.0f);
                    sp_disc(sx + 8 + (int)(su * 16), y - 2 - (int)(su * 8), 2 + (int)(su * 2), RGB(34, 38, 52));
                }
            }
        } else {                                /* menacing rotating naval mine */
            for (int k = 0; k < 8; k++) {
                float a = (float)k * (SP_TAU / 8) + f->t * 1.1f;
                float ca = sp_cos(a), sa = sp_sin(a);
                int tx = sx + (int)(ca * 13), ty = y + (int)(sa * 13);
                int ox = (int)(-sa * 2), oy = (int)(ca * 2);
                sp_tri(sx + ox, y + oy, sx - ox, y - oy, tx, ty, dark);
                sp_line(sx, y, tx, ty, lite);
            }
            sp_disc(sx, y, 8, dark);
            sp_disc(sx - 1, y - 1, 7, body);
            sp_circle(sx, y, 7, dark);
            sp_fill(sx - 4, y - 6, 5, 2, lite);
            /* pulsing crimson core */
            int p = 75 + (int)(55 * sp_sin(f->t * 8));
            sp_disc(sx, y, 4, RGB(18, 16, 22));
            sp_disc_add(sx, y, 7, sp_scale(eye, p));
            sp_disc(sx, y, 2, eye);
            sp_px(sx - 1, y - 1, SP_WHITE);
        }
        break;
    case K_GATE: {
        int y1 = (int)f->y0;
        float ph = fmodf(f->t, 2.2f);
        if (ph < 1.1f) {
            sp_fill_add(sx - 4, y, 9, y1 - y, sp_scale(eye, 48));
            sp_fill_add(sx - 2, y, 5, y1 - y, sp_scale(eye, 100));
            sp_fill(sx - 1, y, 3, y1 - y, sp_mix(eye, SP_WHITE, 165));
            sp_bolt(sx, y + 2, sx, y1 - 2, 4, (uint32_t)(f->t * 24) + (uint32_t)sx, eye_hi);
        } else if (ph > 1.70f && ((int)(f->t * 18) & 1)) {      /* charging warning */
            for (int yy = y; yy < y1; yy += 6)
                sp_fill(sx, yy, 1, 3, eye);
            sp_disc_add(sx, y + 3, 5, sp_scale(eye, 90));
            sp_disc_add(sx, y1 - 3, 5, sp_scale(eye, 90));
        } else {
            for (int yy = y + 4; yy < y1 - 4; yy += 12)
                sp_px_add(sx, yy, sp_scale(eye, 95));
        }
        /* heavy beveled emitter housings */
        sp_bevel(sx - 7, y - 6, 14, 10, body, 85);
        sp_bevel(sx - 7, y1 - 4, 14, 10, body, 85);
        sp_fill(sx - 5, y - 4, 10, 2, dark);
        sp_fill(sx - 5, y1 + 2, 10, 2, dark);
        sp_fill(sx - 3, y + 1, 6, 3, dark);
        sp_fill(sx - 3, y1 - 4, 6, 3, dark);
        sp_fill(sx - 2, y + 2, 4, 2, eye);
        sp_fill(sx - 2, y1 - 4, 4, 2, eye);
        break;
    }
    case K_BOSS:
        if (city) {                             /* heavy corporate Dropship Boss */
            int fl = (int)(f->t * 36) & 1;
            /* dual roaring orange-to-blue thruster plumes */
            for (int e = 0; e < 2; e++) {
                int ey = y + (e ? 5 : -4);
                sp_disc_add(sx + 28, ey, 8 + fl, RGB(88, 30, 8));
                sp_tri(sx + 25, ey - 3, sx + 37 + fl * 5, ey, sx + 25, ey + 3, RGB(255, 118, 32));
                sp_tri(sx + 25, ey - 2, sx + 32 + fl * 3, ey, sx + 25, ey + 2, RGB(140, 224, 255));
                sp_fill(sx + 24, ey - 3, 3, 6, dark);
            }
            /* dorsal bridge tower with lit command windows */
            sp_bevel(sx - 6, y - 19, 24, 10, dark, 75);
            sp_fill(sx - 4, y - 17, 18, 3, body);
            for (int wx = -2; wx <= 10; wx += 4)
                sp_fill(sx + wx, y - 15, 2, 2, RGB(110, 230, 255));
            /* ventral weapon bays */
            sp_bevel(sx - 14, y + 10, 12, 7, dark, 70);
            sp_bevel(sx + 8, y + 10, 12, 7, dark, 70);
            sp_fill(sx - 17, y + 13, 4, 2, lite);
            sp_fill(sx + 5, y + 13, 4, 2, lite);
            /* massive beveled main hull & angular nose */
            sp_bevel(sx - 24, y - 10, 50, 21, body, 85);
            sp_tri(sx - 24, y - 10, sx - 39, y + 2, sx - 24, y + 11, body);
            sp_line(sx - 24, y - 10, sx - 39, y + 2, lite);
            sp_line(sx - 24, y + 11, sx - 39, y + 2, dark);
            /* layered armor panel seams */
            sp_fill(sx - 8, y - 9, 1, 19, dark);
            sp_fill(sx + 10, y - 9, 1, 19, dark);
            sp_fill(sx - 22, y - 8, 44, 2, lite);
            sp_fill(sx - 30, y - 1, 12, 3, RGB(14, 20, 38));
            sp_line(sx - 29, y - 1, sx - 20, y - 1, RGB(100, 200, 255));
            /* pulsing targeting scanner strip & bow halo */
            int pulse = 75 + (int)(50 * sp_sin(f->t * 8));
            sp_fill(sx - 20, y + 4, 38, 2, eye);
            sp_fill_add(sx - 20, y + 3, 38, 4, sp_scale(eye, 45));
            sp_disc_add(sx - 27, y + 2, 10, sp_scale(eye, pulse));
            sp_disc(sx - 27, y + 2, 2, SP_WHITE);
            /* rising smoke plumes from damaged armor plates below half hull */
            if (f->hp <= boss_max / 2) {
                for (int sm = 0; sm < 3; sm++) {
                    float su = fmodf(f->t * 2.0f + (float)sm * 0.33f, 1.0f);
                    int smx = sx - 6 + sm * 10 + (int)(su * 16);
                    int smy = y - 10 - (int)(su * 14);
                    sp_disc(smx, smy, 2 + (int)(su * 3), RGB(28, 32, 46));
                    if (su < 0.25f) sp_px_add(smx, smy + 1, RGB(255, 160, 48));
                }
            }
        } else {                                /* massive hexagonal Warden Boss */
            int16_t h[12], hi[12];
            for (int k = 0; k < 6; k++) {
                float a = (float)k * (SP_TAU / 6) + 0.5f;
                float ca = sp_cos(a), sa = sp_sin(a);
                h[2 * k] = (int16_t)(sx + (int)(ca * 25));
                h[2 * k + 1] = (int16_t)(y + (int)(sa * 25));
                hi[2 * k] = (int16_t)(sx + (int)(ca * 19));
                hi[2 * k + 1] = (int16_t)(y + (int)(sa * 19));
            }
            /* twin heavy dorsal/ventral plasma cannons */
            sp_bevel(sx - 33, y - 23, 18, 6, dark, 75);
            sp_fill(sx - 35, y - 21, 4, 2, lite);
            sp_bevel(sx - 33, y + 18, 18, 6, dark, 75);
            sp_fill(sx - 35, y + 20, 4, 2, lite);
            /* glowing rear coolant vents */
            int vp = 140 + (int)(80 * sp_sin(f->t * 6));
            sp_fill(sx + 18, y - 10, 5, 4, sp_scale(RGB(255, 140, 40), vp));
            sp_fill(sx + 18, y + 6, 5, 4, sp_scale(RGB(255, 140, 40), vp));
            /* outer & inner beveled hexagonal armor segments */
            sp_poly_fill(h, 6, dark);
            sp_poly_fill(hi, 6, body);
            for (int k = 0; k < 6; k++) {
                sp_line(h[2 * k], h[2 * k + 1], hi[2 * k], hi[2 * k + 1], k < 3 ? dark : lite);
            }
            sp_poly(h, 6, lite);
            sp_poly(hi, 6, dark);
            /* multi-ring pulsing crimson reactor eye */
            int er = 6 + (int)(2 * sp_sin(f->t * 7));
            sp_disc(sx - 4, y, 12, RGB(16, 16, 22));
            sp_circle(sx - 4, y, 12, lite);
            sp_circle(sx - 4, y, 9, sp_scale(eye, 140));
            sp_disc_add(sx - 5, y, 17, sp_scale(eye, 58));
            sp_disc(sx - 5, y, er, eye);
            sp_disc(sx - 5, y, er > 3 ? er - 3 : 2, eye_hi);
            sp_disc(sx - 6, y - 1, 2, SP_WHITE);
        }
        break;
    }
}

/* the dead ship: hull-void gradient, riveted steel ribs, cross-bracing trusses,
 * glowing reactor pipes, starfield viewports, volumetric emergency beacons & dust */
static void back_wreck(float sc, float t)
{
    px_t bg_top = sp_scale(sp_th.bg, 160);
    px_t bg_mid = sp_mix(sp_th.bg, sp_th.bg2, 115);
    int mid_y = (TOP + BOT) / 2;
    sp_vgrad(0, TOP, SP_W, mid_y - TOP, bg_top, bg_mid);
    sp_vgrad(0, mid_y, SP_W, BOT - mid_y, bg_mid, bg_top);

    px_t far = sp_mix(sp_th.bg, sp_th.bg2, 165);
    px_t rib = sp_mix(sp_th.bg2, RGB(86, 98, 112), 70);
    px_t rib_hi = sp_mix(rib, RGB(165, 180, 198), 85);
    px_t rib_lo = sp_scale(sp_th.bg, 180);

    /* distant horizontal reactor conduits with glowing coolant valves */
    int o_far = (int)(sc * 0.25f);
    for (int p = 0; p < 2; p++) {
        int py_ = p ? 206 : 114;
        sp_fill(0, py_, SP_W, 5, far);
        sp_fill(0, py_, SP_W, 1, rib_hi);
        sp_fill(0, py_ + 4, SP_W, 1, rib_lo);
        for (int k = o_far / 64; k * 64 - o_far < SP_W + 16; k++) {
            int vx = k * 64 - o_far;
            sp_fill(vx, py_ - 2, 5, 9, rib);
            sp_fill(vx + 1, py_ + 1, 3, 3, sp_scale(sp_th.accent, 140));
            sp_disc_add(vx + 2, py_ + 2, 6, sp_scale(sp_th.accent, 34));
        }
    }

    /* mid-layer riveted steel ribs, cross-bracing trusses, viewports & beacons */
    int o = (int)(sc * 0.40f);
    for (int k = o / 52 - 1; k * 52 - o < SP_W + 52; k++) {
        int x = k * 52 - o;
        uint32_t h = sp_hash((uint32_t)k * 97u + seed);
        /* diagonal cross-bracing truss between ribs */
        if ((h & 1) == 0) {
            sp_line(x + 8, TOP + 24, x + 51, TOP + 74, far);
            sp_line(x + 51, TOP + 24, x + 8, TOP + 74, far);
            sp_line(x + 8, BOT - 74, x + 51, BOT - 24, far);
            sp_line(x + 51, BOT - 74, x + 8, BOT - 24, far);
        }
        /* recessed armored viewport showing deep cosmos + nebula wisp */
        if ((h & 3) == 0) {
            int vx = x + 30, vy = 160;
            sp_disc(vx, vy, 15, rib);
            sp_circle(vx, vy, 15, rib_hi);
            sp_disc(vx, vy, 12, RGB(2, 4, 10));
            sp_ellipse_add(vx - 2, vy + 1, 9, 4, sp_scale(sp_th.accent, 64));
            sp_px(vx - 5, vy - 5, SP_WHITE);
            sp_px(vx + 5, vy + 3, RGB(190, 214, 255));
            sp_px(vx - 1, vy + 6, SP_MUTED);
            sp_px(vx + 4, vy - 6, RGB(255, 224, 170));
        }
        /* riveted vertical structural steel rib (alternating heavy bulkhead & slim strut) */
        int rw = (h & 4) ? 11 : 7;
        sp_fill(x, TOP, rw, BOT - TOP, rib);
        sp_fill(x, TOP, 1, BOT - TOP, rib_hi);
        sp_fill(x + rw - 1, TOP, 1, BOT - TOP, rib_lo);
        sp_fill(x + 2, TOP, rw - 4, BOT - TOP, far);
        for (int ry = TOP + 16; ry < BOT - 10; ry += 28)
            sp_px(x + 1, ry, rib_hi);
        /* volumetric flickering red emergency beacon */
        if ((h >> 2 & 1) == 0) {
            int wave = (int)(65 + 65 * sp_sin(t * 4.2f + (float)k * 1.7f));
            sp_fill(x + 1, 82, 7, 5, RGB(70, 14, 16));
            sp_disc_add(x + 4, 86, 22, sp_scale(RGB(255, 24, 18), wave / 5));
            sp_disc_add(x + 4, 86, 12, sp_scale(RGB(255, 36, 24), wave / 2));
            sp_fill(x + 2, 84, 5, 2, sp_scale(RGB(255, 90, 64), 110 + wave));
            if (wave > 95)
                sp_px(x + 4, 84, SP_WHITE);
        }
    }

    /* near-background overhead/mid structural girders */
    int o2 = (int)(sc * 0.65f);
    for (int k = o2 / 84 - 1; k * 84 - o2 < SP_W + 16; k++) {
        uint32_t h = sp_hash((uint32_t)k * 131u + seed * 3u);
        int x = k * 84 - o2, y = TOP + 22 + (int)(h % 184u);
        sp_fill(x, y, 48, 4, far);
        sp_fill(x, y, 48, 1, rib_hi);
        sp_fill(x, y + 3, 48, 1, rib_lo);
        sp_fill(x + 22, y - 2, 4, 8, rib);
    }

    /* drifting metallic dust motes */
    for (int i = 0; i < 18; i++) {
        uint32_t h = sp_hash((uint32_t)i * 2246822519u + 13u);
        int x = (int)((h % 260u) + 260u - (uint32_t)((int)(sc * 0.55f + t * (12 + (float)(h & 7) * 3)) % 260)) % 260 - 10;
        int y = TOP + 8 + (int)((h >> 9) % (uint32_t)(BOT - TOP - 16)) + (int)(sp_sin(t * 1.4f + (float)i) * 3);
        sp_px_add(x, y, sp_scale(sp_th.bright, 55 + (int)((h >> 17) & 63)));
    }
}

/* cyber-noir megacity: overcast rain clouds lit by city glow, sweeping sky
 * searchlights, 3-layer stepped skyscrapers, distant flying traffic streams,
 * rooftop antennas & neon holo-signs, atmospheric haze & glistening rain */
static void back_city(float sc, float t)
{
    /* rich multi-stop cyber-noir night sky gradient */
    px_t sky0 = sp_scale(sp_th.bg, 150);
    px_t sky1 = sp_mix(sp_th.bg2, RGB(78, 26, 114), 108);
    px_t sky2 = sp_mix(sp_th.bg2, sp_th.accent, 96);
    sp_vgrad(0, TOP, SP_W, 104, sky0, sky1);
    sp_vgrad(0, TOP + 104, SP_W, BOT - (TOP + 104), sky1, sky2);

    /* soft low overcast rain-cloud banks catching the city's upward underglow */
    px_t cloud_lo = sp_scale(sp_mix(sky1, sp_th.accent, 80), 22);
    px_t cloud_hi = sp_scale(sp_mix(sky1, sp_th.accent, 110), 34);
    for (int i = 0; i < 5; i++) {
        uint32_t h = sp_hash((uint32_t)i * 613u + 19u);
        int cw = 38 + (int)(h % 28u), ch = 6 + (int)((h >> 6) % 4u);
        int span = SP_W + cw * 2;
        int cx_ = span - (int)(((uint32_t)(sc * 0.05f + t * (2.5f + (float)(i & 1) * 1.5f)) + h) % (uint32_t)span) - cw;
        int cy_ = TOP + 14 + (int)((h >> 10) % 40u);
        sp_ellipse_add(cx_, cy_, cw, ch, cloud_lo);
        sp_ellipse_add(cx_ + 6, cy_ + 2, cw * 2 / 3, ch - 2 > 2 ? ch - 2 : 2, cloud_hi);
    }

    /* two gentle sweeping metropolis searchlights behind the skyline */
    for (int s = 0; s < 2; s++) {
        int bx = s ? 186 : 58;
        float ang = -SP_PI * 0.5f + sp_sin(t * (s ? 0.37f : 0.29f) + (float)s * 2.1f) * 0.42f;
        float ca = sp_cos(ang), sa = sp_sin(ang);
        px_t lc = sp_scale(sp_mix(sp_th.accent, SP_WHITE, 70), 22);
        for (int k = -2; k <= 2; k++) {
            int tx = bx + (int)(ca * 210.0f) + k * 4;
            int ty = BOT + (int)(sa * 210.0f);
            sp_line_add(bx + k, BOT, tx, ty, k == 0 ? sp_scale(lc, 175) : lc);
        }
    }

    /* 3 parallax layers of varied megacity towers + distant sky-lane traffic */
    static const float par[3] = { 0.14f, 0.30f, 0.52f };
    static const int tw[3] = { 22, 30, 38 };
    for (int layer = 0; layer < 3; layer++) {
        int w = tw[layer], o = (int)(sc * par[layer]);
        px_t wall = layer == 0 ? sp_mix(sky0, sky1, 138)
                  : layer == 1 ? sp_mix(sp_th.bg, RGB(28, 32, 64), 178)
                               : sp_mix(sp_th.bg, RGB(16, 20, 42), 216);
        px_t shade = sp_scale(wall, 185);
        px_t rim = sp_mix(wall, sp_th.accent, layer == 0 ? 36 : layer == 1 ? 58 : 88);
        for (int k = o / w - 1; k * w - o < SP_W + w; k++) {
            uint32_t h = sp_hash((uint32_t)k * 193u + seed + (uint32_t)layer * 77u);
            int x = k * w - o;
            int hh = (layer == 0 ? 124 : layer == 1 ? 92 : 60) + (int)(h % (layer == 0 ? 78u : 86u));
            int y = BOT - hh;
            int bw = w - 2;
            sp_fill(x, y, bw, hh, wall);
            /* side shadow depth face so background towers feel 3D */
            sp_fill(x + bw - 3, y, 3, hh, shade);
            sp_fill(x, y, bw, 1, rim);
            /* varied cyberpunk roof architecture: stepped penthouse or angled crown */
            int rstyle = (int)(h >> 6 & 3);
            if (rstyle == 1 && bw >= 16) {
                int sw = bw / 2, sx_ = x + (bw - sw) / 2;
                sp_fill(sx_, y - 7, sw, 7, wall);
                sp_fill(sx_, y - 7, sw, 1, rim);
            } else if (rstyle == 2 && bw >= 18) {
                sp_tri(x, y, x + bw - 1, y, x + bw - 1, y - 9, wall);
                sp_line(x, y, x + bw - 1, y - 9, rim);
            }
            /* rooftop spire antenna + blinking red aviation warning light */
            if ((h & 3) == 0 && layer < 2) {
                int ax = x + bw / 2, ah = 10 + (int)(h >> 4 & 15);
                sp_fill(ax, y - ah, 1, ah, rim);
                if (((int)(t * 2.2f + (float)(k & 7)) & 3) == 0) {
                    sp_px(ax, y - ah, RGB(255, 50, 70));
                    sp_disc_add(ax, y - ah, 3, RGB(90, 10, 20));
                }
            }
            /* lit office window bands & clusters on mid & near layers */
            if (layer >= 1) {
                int step_y = layer == 1 ? 10 : 8;
                int step_x = layer == 1 ? 6 : 7;
                for (int wy = y + 5; wy < BOT - 6; wy += step_y) {
                    uint32_t rowh = sp_hash((uint32_t)(k * 53 + wy * 11) + h);
                    if (layer == 2 && (rowh & 7) == 0) {
                        /* continuous dimly lit office floor strip */
                        px_t fc = (rowh & 8) ? RGB(118, 92, 54) : RGB(44, 104, 138);
                        sp_fill(x + 2, wy, bw - 6, 2, fc);
                        continue;
                    }
                    for (int wx = x + 3; wx < x + bw - 5; wx += step_x) {
                        uint32_t q = sp_hash((uint32_t)(k * 31 + wy * 7 + wx - x) + h);
                        if ((q & 7) < (layer == 2 ? 3u : 2u)) {
                            px_t wc = (q & 8) ? RGB(175, 136, 76)
                                    : (q & 16) ? RGB(66, 152, 194)
                                               : RGB(130, 106, 180);
                            sp_fill(wx, wy, 2, 3, layer == 1 ? sp_scale(wc, 165) : wc);
                        }
                    }
                }
            }
            /* glowing vertical neon holo-signs with soft additive halo bloom */
            if (layer == 2 && (h >> 9 & 3) == 0) {
                int cidx = (int)(h >> 12) % 3;
                px_t sg = cidx == 0 ? RGB(255, 52, 168)
                        : cidx == 1 ? RGB(40, 234, 255)
                                    : RGB(255, 186, 48);
                bool on = ((int)(t * 3.5f + (float)(h & 7)) & 15) != 0;
                if (on) {
                    int sx_ = x + bw - 9, sy_ = y + 9, sh = 26 + (int)(h >> 14 & 15);
                    sp_fill_add(sx_ - 3, sy_ - 3, 10, sh + 6, sp_scale(sg, 36));
                    sp_fill_add(sx_ - 1, sy_ - 1, 6, sh + 2, sp_scale(sg, 78));
                    sp_fill(sx_, sy_, 4, sh, sp_scale(sg, 140));
                    for (int gy = sy_ + 2; gy < sy_ + sh - 2; gy += 4)
                        sp_fill(sx_ + 1, gy, 2, 2, sp_mix(sg, SP_WHITE, 120));
                }
            }
        }
        /* tiny distant flying traffic streams gliding between the tower layers! */
        if (layer == 0 || layer == 1) {
            int ntr = layer == 0 ? 6 : 5;
            for (int ti = 0; ti < ntr; ti++) {
                uint32_t th = sp_hash((uint32_t)(ti * 977 + layer * 41 + 7));
                bool right = (ti & 1) == 0;
                float spd = (layer == 0 ? 16.0f : 28.0f) + (float)(th & 15);
                int span = SP_W + 40;
                int dist = (int)fmodf(t * spd + (float)(th % 280u), (float)span);
                int tx = right ? (dist - 20) : (SP_W + 20 - dist);
                int ty = TOP + 56 + (int)((th >> 8) % 138u);
                px_t col = right ? RGB(255, 226, 178) : RGB(255, 68, 86);
                int al = layer == 0 ? 120 : 185;
                sp_px_add(tx, ty, sp_scale(col, al));
                sp_px_add(tx + (right ? -1 : 1), ty, sp_scale(col, al / 2));
                if (layer == 1)
                    sp_px_add(tx + (right ? -2 : 2), ty, sp_scale(col, al / 4));
            }
        }
    }

    /* atmospheric street-level neon mist */
    sp_fill_add(0, BOT - 44, SP_W, 20, sp_scale(sp_th.accent, 14));
    sp_fill_add(0, BOT - 24, SP_W, 24, sp_scale(sp_th.accent, 30));

    /* 2-layer glistening diagonal rain streaks */
    for (int i = 0; i < 52; i++) {
        uint32_t h = sp_hash((uint32_t)i * 2654435761u);
        bool near = (i & 1) != 0;
        int spd_x = near ? 190 : 120;
        int spd_y = near ? 480 : 320;
        int x = (int)((h % 280u) + 280u - (uint32_t)((int)(t * (float)spd_x + sc * (near ? 1.0f : 0.6f)) % 280)) % 280 - 20;
        int y = TOP + (int)(((h >> 9) % 240u + (uint32_t)(t * (float)spd_y)) % 236u);
        px_t rc = near ? RGB(68, 98, 148) : RGB(30, 44, 74);
        sp_line_add(x, y, x - (near ? 4 : 2), y + (near ? 10 : 6), rc);
    }
}

static void draw_world(void)
{
    bool city = theme == T_CITY;
    int32_t c0 = col_of(0);
    int pce = 0, pfl = 0;
    terr(c0 - 1, &pce, &pfl);
    px_t c_glass = RGB(14, 19, 36);
    px_t c_hi = city ? sp_th.bright : sp_mix(c_edge, SP_WHITE, 90);

    for (int32_t c = c0; c <= c0 + NCOL - 1; c++) {
        int ce, fl, x = (int)((float)(c * COLW) - scroll);
        terr(c, &ce, &fl);
        uint32_t h = sp_hash((uint32_t)c * 7919u + seed);
        if (ce > 0) {
            int y1 = TOP + ce;
            if (city) {                         /* elevated maglev highway bridge with rain-mist light cones */
                sp_bevel(x, TOP, COLW, ce, c_wall, 50);
                sp_fill(x, TOP + 2, COLW, 8, c_glass);      /* elevated highway deck lane */
                sp_fill(x, TOP + 10, COLW, 2, c_dark);      /* steel concrete girder */
                sp_line(x + 2, TOP + 12, x + COLW - 2, y1 - 3, c_dark);
                sp_fill(x, y1 - 2, COLW, 2, c_edge);
                sp_fill_add(x, y1, COLW, 2, sp_scale(c_edge, 60));
                /* tiny distant highway car headlights & taillights streaking across the upper bridge */
                int lane_r = (int)fmodf(tm * 72.0f + (float)(c * 5), (float)COLW);
                int lane_l = COLW - 1 - (int)fmodf(tm * 58.0f + (float)(c * 7), (float)COLW);
                if ((c & 1) == 0) {
                    sp_fill_add(x + lane_r - 2, TOP + 4, 3, 1, RGB(255, 236, 180));
                    sp_px_add(x + lane_r + 1, TOP + 4, SP_WHITE);
                } else {
                    sp_fill_add(x + lane_l, TOP + 7, 3, 1, RGB(255, 58, 72));
                }
                if ((c & 1) == 0) {
                    /* soft volumetric rain-mist downward streetlamp cone */
                    sp_fill(x + 6, y1, 4, 2, RGB(255, 242, 196));
                    for (int k = 0; k < 6; k++) {
                        int hw = 2 + k * 2;
                        int a = 32 - k * 4;
                        sp_fill_add(x + 8 - hw, y1 + 2 + k * 2, hw * 2, 2, RGB(a + 8, a + 4, a / 3));
                    }
                }
            } else {                            /* armored ceiling hull bulkhead */
                sp_bevel(x, TOP, COLW, ce, c_wall, 65);
                sp_fill(x, TOP, 1, ce - 2, c_dark);
                sp_fill(x + 1, TOP, 1, ce - 2, sp_mix(c_wall, c_edge, 75));
                sp_fill(x, y1 - 2, COLW, 2, c_edge);
                sp_fill(x, y1 - 1, COLW, 1, c_hi);
                if (ce > 14) {                  /* recessed dark grate & rivets */
                    sp_fill(x + 3, y1 - 10, 10, 5, c_dark);
                    sp_fill(x + 4, y1 - 8, 8, 1, c_wall);
                    sp_px(x + 3, y1 - 4, c_hi);
                    sp_px(x + 12, y1 - 4, c_hi);
                }
                if (ce > 28) {
                    sp_fill(x + 3, TOP + 8, 10, 4, c_dark);
                    if ((h & 7) == 2) {         /* glowing ceiling coolant vent */
                        sp_fill(x + 4, TOP + 9, 8, 2, sp_th.accent);
                        sp_fill_add(x + 2, TOP + 7, 12, 6, sp_scale(sp_th.accent, 65));
                    }
                }
            }
            if (ce > pce) sp_fill(x, TOP + pce, 1, ce - pce, c_hi);
            else if (ce < pce) sp_fill(x - 1, TOP + ce, 1, pce - ce, c_edge);
        }

        int y0 = BOT - fl;
        if (city) {                             /* rain-slicked architectural megacity skyscrapers */
            int32_t blk = c >= 0 ? c / 5 : (c - 4) / 5;
            uint32_t hb = sp_hash((uint32_t)blk * 2654435761u + seed);
            int style = (int)(hb >> 10) % 3;
            px_t bwall = style == 0 ? RGB(10, 14, 28)
                       : style == 1 ? RGB(14, 15, 24)
                                    : RGB(13, 10, 24);
            px_t brib  = sp_mix(bwall, c_dark, 155);
            sp_fill(x, y0, COLW, fl + 2, bwall);
            sp_fill(x, y0 + 2, 1, fl, brib);                        /* crisp column pilaster */
            sp_fill(x + COLW - 1, y0 + 2, 1, fl, RGB(5, 7, 14));    /* recessed seam */
            /* subtle rain-wet vertical reflection sheen on glass facades */
            if (style == 0)
                sp_fill(x + 3, y0 + 3, 2, fl, sp_mix(bwall, c_edge, 22));
            /* crisp rain-slicked neon roof trim + soft upward bounce glow */
            sp_fill(x, y0, COLW, 2, c_edge);
            sp_fill(x, y0, COLW, 1, sp_mix(c_edge, SP_WHITE, 75));
            sp_fill_add(x, y0 - 2, COLW, 2, sp_scale(c_edge, 62));
            /* tiny organic raindrop splashes shimmering on wet rooftops */
            if (((sp_hash((uint32_t)(c * 97 + (int)(tm * 13.0f)))) & 7) == 0) {
                int rx = x + 2 + (int)((h + (uint32_t)(tm * 29.0f)) % 12u);
                sp_px_add(rx, y0 - 1, RGB(150, 210, 255));
                sp_px_add(rx - 1, y0 - 2, RGB(70, 110, 160));
                sp_px_add(rx + 1, y0 - 2, RGB(70, 110, 160));
            }
            /* rooftop HVAC box & occasional subtle rising steam wisp */
            if (fl > 24 && (h & 3) == 1) {
                sp_fill(x + 4, y0 - 3, 7, 3, c_dark);
                sp_fill(x + 5, y0 - 3, 5, 1, sp_mix(c_dark, c_edge, 110));
                if ((h & 12) == 4) {
                    for (int st = 0; st < 2; st++) {
                        float su = fmodf(tm * 0.85f + (float)st * 0.5f + (float)(c & 3) * 0.25f, 1.0f);
                        int sx_ = x + 7 - (int)(su * 8.0f);
                        int sy_ = y0 - 4 - (int)(su * 12.0f);
                        sp_disc_add(sx_, sy_, 1 + (int)(su * 2.0f), sp_scale(sp_th.bright, (int)((1.0f - su) * 28.0f)));
                    }
                }
            }
            /* consistent architectural window facades per building style */
            if (style == 0) {
                /* corporate glass curtain-wall: wide horizontal office floor windows */
                for (int wy = y0 + 6; wy < BOT - 4; wy += 7) {
                    sp_fill(x + 2, wy, COLW - 4, 4, c_glass);
                    uint32_t q = sp_hash(h + (uint32_t)wy * 13u);
                    if ((q & 3) == 0) {
                        px_t wc = (q & 16) ? RGB(236, 198, 120) : RGB(84, 198, 236);
                        sp_fill(x + 2, wy, COLW - 4, 3, sp_scale(wc, 215));
                        sp_fill(x + 2, wy, COLW - 4, 1, sp_mix(wc, SP_WHITE, 85));   /* ceiling strip */
                        sp_fill(x + 7, wy, 1, 3, bwall);                              /* vertical mullion */
                    }
                }
            } else if (style == 1) {
                /* brutalist twin vertical slit windows with concrete ledges */
                for (int wy = y0 + 6; wy < BOT - 4; wy += 9) {
                    sp_fill(x + 1, wy + 5, COLW - 2, 1, brib);
                    uint32_t q = sp_hash(h + (uint32_t)wy * 17u);
                    if ((q & 3) == 0) {
                        px_t wc = (q & 16) ? RGB(248, 186, 98) : RGB(104, 214, 255);
                        sp_fill(x + 3, wy, 4, 5, wc);
                        sp_fill(x + 3, wy + 3, 4, 2, sp_scale(wc, 165));
                    } else {
                        sp_fill(x + 3, wy, 4, 5, c_glass);
                    }
                    if ((q >> 2 & 3) == 0) {
                        px_t wc = (q & 32) ? RGB(230, 152, 92) : RGB(176, 134, 236);
                        sp_fill(x + 10, wy, 4, 5, wc);
                        sp_fill(x + 10, wy + 3, 4, 2, sp_scale(wc, 165));
                    } else {
                        sp_fill(x + 10, wy, 4, 5, c_glass);
                    }
                }
            } else {
                /* warm residential / neon district with cozy lit rooms & soft sill glow */
                for (int wy = y0 + 7; wy < BOT - 4; wy += 8) {
                    uint32_t q = sp_hash(h + (uint32_t)wy * 19u);
                    if ((q & 3) == 0) {
                        px_t wc = (q & 16) ? RGB(255, 198, 102) : RGB(255, 120, 178);
                        sp_fill(x + 3, wy, 4, 4, wc);
                        sp_fill_add(x + 2, wy + 4, 6, 1, sp_scale(wc, 70));           /* sill glow */
                    }
                    if ((q >> 2 & 3) == 0) {
                        px_t wc = (q & 32) ? RGB(255, 172, 84) : RGB(94, 224, 255);
                        sp_fill(x + 10, wy, 4, 4, wc);
                        sp_fill_add(x + 9, wy + 4, 6, 1, sp_scale(wc, 70));
                    }
                }
            }
            if (c % 5 == 4 && fl <= 14) {       /* wet neon alleyway street reflection */
                sp_fill(x + 1, BOT - 6, COLW - 2, 1, RGB(255, 76, 184));
                sp_fill_add(x, BOT - 8, COLW, 5, RGB(70, 14, 48));
                sp_fill_add(x + 3, BOT - 3, COLW - 6, 2, RGB(46, 16, 42));
            }
        } else {                                /* armored floor hull bulkheads */
            sp_bevel(x, y0, COLW, fl + 2, c_wall, 65);
            sp_fill(x, y0 + 2, 1, fl, c_dark);
            sp_fill(x + 1, y0 + 2, 1, fl, sp_mix(c_wall, c_edge, 75));
            sp_fill(x, y0, COLW, 2, c_edge);
            sp_fill(x, y0, COLW, 1, c_hi);
            if ((h & 7) == 3 && fl > 8) {       /* diagonal black-and-amber hazard stripes */
                sp_fill(x, y0 + 2, COLW, 4, RGB(20, 18, 14));
                for (int k = 0; k < 4; k++) {
                    int hx = x + k * 4;
                    sp_fill(hx, y0 + 2, 2, 2, RGB(238, 180, 28));
                    sp_fill(hx + 1, y0 + 4, 2, 2, RGB(208, 148, 20));
                }
            } else if (fl > 12) {
                sp_px(x + 3, y0 + 5, c_hi);
                sp_px(x + 12, y0 + 5, c_hi);
            }
            if (fl > 24) {                      /* recessed grates & glowing coolant vents */
                sp_fill(x + 3, y0 + 12, 10, 6, c_dark);
                if ((h & 7) == 5) {
                    sp_fill(x + 4, y0 + 14, 8, 2, sp_th.accent);
                    sp_fill_add(x + 2, y0 + 11, 12, 8, sp_scale(sp_th.accent, 65));
                } else {
                    sp_fill(x + 4, y0 + 13, 8, 1, c_wall);
                    sp_fill(x + 4, y0 + 16, 8, 1, c_wall);
                }
            }
        }
        if (fl > pfl) sp_fill(x, y0, 1, fl - pfl, c_hi);
        else if (fl < pfl) sp_fill(x - 1, BOT - pfl, 1, pfl - fl, c_edge);
        pce = ce; pfl = fl;
    }
}

static void draw(void)
{
    bool city = theme == T_CITY;
    c_wall = city ? RGB(9, 11, 22) : sp_mix(sp_th.bg2, RGB(88, 96, 110), 115);
    c_edge = city ? sp_th.accent : sp_mix(sp_th.bg2, RGB(188, 198, 212), 160);
    c_dark = city ? RGB(22, 28, 52) : sp_mix(sp_th.bg, sp_th.bg2, 85);
    if (city) back_city(scroll, tm);
    else back_wreck(scroll, tm);
    draw_world();

    for (int i = 0; i < NFOE; i++)
        if (foes[i].on) {
            int sx = (int)(foes[i].wx - scroll);
            if (sx < SP_W + 44)
                draw_foe(&foes[i], sx, city);
        }
    /* luminous rotating scrap crystals */
    for (int i = 0; i < NSCRAP; i++)
        if (scraps[i].on) {
            int x = (int)(scraps[i].wx - scroll), y = (int)scraps[i].y + (int)(2 * sp_sin(tm * 6 + (float)i));
            float a = tm * 4.0f + (float)i * 1.3f;
            float c = sp_cos(a), s = sp_sin(a);
            int16_t d[8] = {
                (int16_t)(x + (int)(c * 5)), (int16_t)(y + (int)(s * 5)),
                (int16_t)(x - (int)(s * 3)), (int16_t)(y + (int)(c * 3)),
                (int16_t)(x - (int)(c * 5)), (int16_t)(y - (int)(s * 5)),
                (int16_t)(x + (int)(s * 3)), (int16_t)(y - (int)(c * 3)),
            };
            sp_disc_add(x, y, 6, RGB(70, 52, 8));
            sp_poly_fill(d, 4, SP_GOLD);
            sp_poly(d, 4, RGB(255, 240, 160));
            sp_px(x, y, SP_WHITE);
        }
    /* elongated glowing energy bolts with bright white cores */
    px_t shot = city ? RGB(60, 224, 255) : RGB(255, 206, 70);
    for (int i = 0; i < NPS; i++)
        if (ps[i].on) {
            int sx = (int)ps[i].x, sy = (int)ps[i].y;
            sp_fill_add(sx - 8, sy - 2, 13, 5, sp_scale(shot, 60));
            sp_fill(sx - 6, sy - 1, 10, 2, shot);
            sp_fill(sx - 1, sy - 1, 5, 2, SP_WHITE);
        }
    /* glowing enemy plasma orbs */
    px_t eb_c = city ? RGB(255, 58, 172) : RGB(255, 64, 42);
    for (int i = 0; i < NEB; i++)
        if (eb[i].on) {
            int ex = (int)eb[i].x, ey = (int)eb[i].y;
            sp_disc_add(ex, ey, 5, sp_scale(eb_c, 65));
            sp_disc(ex, ey, 3, eb_c);
            sp_disc(ex, ey, 1, SP_WHITE);
        }
    if (alive && !(inv > 0 && ((int)(tm * 14) & 1)))
        draw_player((int)px, (int)py, tm, city);
    for (int i = 0; i < NPART; i++)
        if (parts[i].life > 0) {
            float lf = sp_clampf(parts[i].life / 0.55f, 0.0f, 1.0f);
            px_t pc = lf > 0.72f ? sp_mix(parts[i].c, SP_WHITE, 140) : sp_scale(parts[i].c, (int)(lf * 255.0f));
            int sz = lf > 0.55f ? 3 : 2;
            sp_fill_add((int)parts[i].x, (int)parts[i].y, sz, sz, pc);
        }
    /* richer multi-ring pulse shockwave */
    if (pulse_fx > 0) {
        int r = (int)((1 - pulse_fx) * 260);
        sp_circle_add((int)px, (int)py, r + 2, sp_scale(sp_th.accent, 110));
        sp_circle_add((int)px, (int)py, r, SP_WHITE);
        if (r > 5) sp_circle_add((int)px, (int)py, r - 4, sp_th.bright);
        if (r > 11) sp_circle_add((int)px, (int)py, r - 10, sp_scale(sp_th.accent, 150));
    }
    if (hit_flash > 0.02f)
        sp_fill_add(0, TOP, SP_W, BOT - TOP, sp_scale(RGB(255, 40, 30), (int)(hit_flash * 90)));

    sp_fill(0, 0, SP_W, TOP, sp_th.bg);
    sp_hud_row("SCORE", sp_fmt("%ld", (long)pts), "HULL", sp_fmt("%d", hull < 0 ? 0 : hull),
               "SECTOR", sp_fmt("%d", sector));
    /* charge bar & pulse prompt tucked cleanly just inside the upper playfield */
    sp_dim_rect(20, TOP + 2, 66, 6, 110);
    sp_bar(22, TOP + 3, 62, 4, (float)charge / 3, charge >= 3 ? SP_GOLD : sp_th.accent);
    if (charge >= 3 && ((int)(tm * 4) & 1)) {
        int pw = sp_text_w(SP_F_S, "A: PULSE");
        sp_dim_rect(89, TOP + 1, pw + 4, 8, 95);
        sp_text(SP_F_S, 91, TOP + 1, "A: PULSE", SP_GOLD);
    }
    if (boss_on)
        for (int i = 0; i < NFOE; i++)
            if (foes[i].on && foes[i].kind == K_BOSS) {
                sp_dim_rect(154, TOP + 2, 66, 6, 110);
                sp_bar(156, TOP + 3, 62, 4, (float)foes[i].hp / (float)boss_max, SP_RED);
            }
    if (banner_t > 0 && alive) {
        if (boss_on) {
            if ((int)(tm * 6) & 1)
                sp_banner(SP_W / 2, 120, "WARNING", SP_RED);
        } else
            sp_banner(SP_W / 2, 120, sp_fmt("SECTOR %d", sector), sp_th.bright);
    }
}

static int32_t score(void) { return pts; }
static const char *verdict_city(void) { return "SHOT DOWN"; }

/* ---- the cards ---------------------------------------------------------------- */
static void icon_any(int cx, int cy, float t, bool city)
{
    int x0 = cx - 100, y0 = cy - 50;
    foe_t f;
    memset(&f, 0, sizeof f);
    if (city) {
        px_t s0 = sp_scale(sp_th.bg, 150);
        px_t s1 = sp_mix(sp_th.bg2, RGB(78, 26, 114), 100);
        px_t s2 = sp_mix(sp_th.bg2, sp_th.accent, 92);
        sp_vgrad(x0, y0, 200, 56, s0, s1);
        sp_vgrad(x0, y0 + 56, 200, 44, s1, s2);
        /* subtle sweeping searchlight in the misty rain sky */
        float sa = -SP_PI * 0.5f + sp_sin(t * 0.45f) * 0.38f;
        int slx = cx + 36 + (int)(sp_cos(sa) * 86.0f), sly = y0 + 98 + (int)(sp_sin(sa) * 86.0f);
        if (slx >= x0 && slx < x0 + 200 && sly >= y0)
            sp_line_add(cx + 36, y0 + 98, slx, sly, sp_scale(sp_th.accent, 36));
        /* far & near parallax megacity towers with stepped roofs & distant traffic */
        int o_far = (int)(t * 12);
        px_t far_w = sp_mix(s0, s1, 140);
        for (int k = o_far / 22; k * 22 - o_far < 200; k++) {
            uint32_t h = sp_hash((uint32_t)k * 131u + 3u);
            int x = x0 + k * 22 - o_far, hh = 46 + (int)(h % 36u);
            int xa = x < x0 ? x0 : x, xb = x + 20 > x0 + 200 ? x0 + 200 : x + 20;
            if (xb > xa)
                sp_fill(xa, y0 + 100 - hh, xb - xa, hh, far_w);
        }
        /* tiny distant sky-lane traffic dots */
        for (int ti = 0; ti < 5; ti++) {
            uint32_t th = sp_hash((uint32_t)(ti * 977 + 17));
            bool right = (ti & 1) == 0;
            int tx = x0 + 4 + (int)((uint32_t)(right ? (t * 24.0f + (float)(th % 190u))
                                                     : (190.0f - fmodf(t * 20.0f + (float)(th % 190u), 190.0f))) % 190u);
            int ty = y0 + 20 + (int)((th >> 8) % 52u);
            px_t tc = right ? RGB(255, 226, 178) : RGB(255, 68, 86);
            sp_px_add(tx, ty, sp_scale(tc, 170));
            sp_px_add(tx + (right ? -1 : 1), ty, sp_scale(tc, 80));
        }
        int o = (int)(t * 28);
        px_t nw = sp_mix(sp_th.bg, RGB(18, 22, 46), 215);
        px_t nr = sp_mix(nw, sp_th.accent, 95);
        for (int k = o / 26; k * 26 - o < 200; k++) {
            uint32_t h = sp_hash((uint32_t)k * 193u + 5u);
            int x = x0 + k * 26 - o, hh = 30 + (int)(h % 44u);
            int xa = x < x0 ? x0 : x, xb = x + 24 > x0 + 200 ? x0 + 200 : x + 24;
            if (xb <= xa)
                continue;
            sp_fill(xa, y0 + 100 - hh, xb - xa, hh, nw);
            sp_fill(xa, y0 + 100 - hh, xb - xa, 1, nr);
            if ((h & 3) == 0 && x + 12 >= x0 && x + 12 < x0 + 200) {
                sp_fill(x + 12, y0 + 91 - hh, 1, 9, nr);
                if (((int)(t * 2.5f + (float)k) & 3) == 0)
                    sp_px(x + 12, y0 + 91 - hh, RGB(255, 50, 70));
            }
            for (int wy = y0 + 105 - hh; wy < y0 + 96; wy += 7)
                for (int wx = x + 3; wx < x + 20; wx += 6)
                    if (wx >= x0 && wx < x0 + 198 && (sp_hash(h + (uint32_t)(wy * 5 + wx - x)) & 3) == 0)
                        sp_fill(wx, wy, 2, 3, (wx & 1) ? RGB(255, 214, 114) : RGB(84, 214, 255));
            if ((h >> 8 & 1) && x > x0 + 4 && x < x0 + 180) {
                px_t sg = (h >> 9 & 1) ? RGB(255, 56, 168) : RGB(40, 232, 255);
                sp_fill_add(x + 17, y0 + 103 - hh, 7, 22, sp_scale(sg, 50));
                sp_fill(x + 19, y0 + 105 - hh, 3, 18, sg);
            }
        }
        sp_fill_add(x0, y0 + 82, 200, 18, sp_scale(sp_th.accent, 28));
        for (int i = 0; i < 24; i++) {
            uint32_t h = sp_hash((uint32_t)i * 2654435761u);
            int x = x0 + 4 + (int)((h % 190u + 190u - (uint32_t)((int)(t * 105) % 190)) % 190u);
            int y = y0 + (int)(((h >> 9) % 90u + (uint32_t)(t * 280)) % 88u);
            sp_line_add(x, y, x - 2, y + 6, RGB(58, 86, 134));
        }
    } else {
        sp_vgrad(x0, y0, 200, 50, RGB(6, 10, 16), RGB(16, 26, 34));
        sp_vgrad(x0, y0 + 50, 200, 50, RGB(16, 26, 34), RGB(6, 10, 16));
        int o = (int)(t * 24);
        for (int k = o / 44; k * 44 - o < 200; k++) {
            int x = x0 + k * 44 - o;
            if (x >= x0 && x < x0 + 192) {
                sp_fill(x, y0, 7, 100, RGB(24, 34, 44));
                sp_fill(x, y0, 1, 100, RGB(50, 68, 82));
            }
            if (x >= x0 + 16 && x < x0 + 172 && (k & 1) == 0) {
                sp_disc(x + 22, cy, 9, RGB(34, 44, 56));
                sp_disc(x + 22, cy, 7, RGB(2, 4, 10));
                sp_px(x + 20, cy - 2, SP_WHITE);
                sp_px(x + 24, cy + 2, RGB(160, 210, 255));
            }
            if (x >= x0 + 6 && x < x0 + 186 && (k & 1)) {
                int on = (int)(60 + 60 * sp_sin(t * 4 + (float)k));
                sp_disc_add(x + 3, y0 + 28, 10, sp_scale(RGB(255, 30, 20), on / 2));
                sp_fill(x + 2, y0 + 27, 3, 2, sp_scale(RGB(255, 80, 50), 100 + on));
            }
        }
        int o2 = (int)(t * 60);
        for (int k = o2 / 16; k * 16 - o2 < 200; k++) {
            uint32_t h = sp_hash((uint32_t)(k / 4) * 77u + 9u);
            int x = x0 + k * 16 - o2, a = 8 + (int)(h & 3) * 5, b = 8 + (int)(h >> 2 & 3) * 5;
            int xa = x < x0 ? x0 : x, xb = x + 16 > x0 + 200 ? x0 + 200 : x + 16;
            if (xb <= xa)
                continue;
            sp_bevel(xa, y0, xb - xa, a, RGB(58, 66, 78), 60);
            sp_fill(xa, y0 + a - 2, xb - xa, 2, RGB(144, 156, 172));
            sp_bevel(xa, y0 + 100 - b, xb - xa, b, RGB(58, 66, 78), 60);
            sp_fill(xa, y0 + 100 - b, xb - xa, 2, RGB(144, 156, 172));
        }
    }
    /* the ship fires glowing bolts, a line of drones sways in */
    int py_ = cy + (int)(12 * sp_sin(t * 1.3f));
    px_t shot = city ? RGB(60, 224, 255) : RGB(255, 210, 74);
    for (int k = 0; k < 3; k++) {
        int sx = cx - 48 + (int)fmodf(t * 220 + (float)k * 40, 118);
        sp_fill_add(sx - 2, py_ - 2, 12, 4, sp_scale(shot, 65));
        sp_fill(sx, py_ - 1, 9, 2, shot);
        sp_fill(sx + 5, py_ - 1, 3, 2, SP_WHITE);
    }
    draw_player(cx - 62, py_, t, city);
    for (int k = 0; k < 3; k++) {
        f.kind = K_DRONE; f.t = t + (float)k * 0.4f;
        f.y = (float)cy + sp_sin(f.t * 3.2f) * 20;
        draw_foe(&f, cx + 36 + k * 24 - (int)fmodf(t * 14, 24), city);
    }
}
static void icon_city(int cx, int cy, float t) { icon_any(cx, cy, t, true); }

/* for the start picture: the police glider flies by */
static void mascot_city(int x, int y, float t) { draw_player(x, y - 54 + (int)(sp_sin(t * 2.6f) * 5), t, true); }

/* ---- the world ---------------------------------------------------------------- */
static const sp_pal_t pal_city[3] = {   /* a night of rain: blue, magenta, acid green */
    { { 60, 200, 255 },  { 200, 240, 255 }, { 6, 8, 22 },   { 20, 24, 58 } },
    { { 255, 70, 170 },  { 255, 200, 230 }, { 12, 6, 22 },  { 44, 18, 60 } },
    { { 150, 240, 80 },  { 226, 255, 190 }, { 6, 12, 14 },  { 18, 40, 40 } },
};

/* A minor arpeggios over a straight bass: neon signs in the rain */
static const sp_song_t song_city = {
    .bpm = 140, .wave = { SP_WV_PULSE, SP_WV_SAW }, .vol = { 8, 6 },
    .ch = {
        "l8 o4 a >c e< a >c e< a >c | <g b >d< g b >d< g b | f a >c< f a >c< f a | e g+ b e g+ b >e4< |"
        " a >c e< a >c e< a >c | <g b >d< g b >d< g b | f a >c< f a >c< >d c< | b g+ e g+ a2",
        "l8 o3 a a a a a a a a | g g g g g g g g | f f f f f f f f | e e e e e e e e |"
        " a a a a a a a a | g g g g g g g g | f f f f f f f f | e e e e a4 r4",
    },
};

const sp_game_t game_city = {
    .name = "NEON RAIN", .sub = "MEGACITY SKY PATROL",
    .pal = pal_city, .ui = SP_UI_NEON, .song = &song_city,
    .help = { "STICK: FLY   B: FIRE (HOLD)", "A: PULSE WHEN CHARGE IS FULL", "SCRAP FILLS THE CHARGE" },
    .unit = "", .decimals = 0,
    .start = start_city, .update = update, .draw = draw, .score = score,
    .verdict = verdict_city, .icon = icon_city, .mascot = mascot_city,
};
