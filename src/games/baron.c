/* baron.c -- BARON SKIES: WWI BIPLANE CLOUD DOGFIGHT.
 *
 * A 2-player USB-C Link (and 1P vs CPU) aerobatic WWI biplane dogfight across
 * three warm, painterly vintage aviation panoramas with drifting clouds,
 * hot-air balloons, birds, and a grand canvas-skinned Zeppelin:
 *   0 ALPS   -- Golden afternoon alpine sky, warm peaks, village & cream Zeppelin
 *   1 SUNSET -- Glowing Mediterranean sunset, lighthouse cliffs & bronze Zeppelin
 *   2 NIGHT  -- Warm-lit starry midnight, amber searchlights, cathedral & lit Zeppelin
 */
#include "../sp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define WORLD_W    880.0f
#define WORLD_H    580.0f
#define GROUND_Y   548.0f
#define CEIL_Y     18.0f
#define STALL_SPD  68.0f
#define KILL_GOAL  5
#define MAX_HP     3
#define N_CLOUDS   14
#define MAX_BUL    28
#define MAX_PARTS  96
#define TRAIL_LEN  18
#define N_STARS    72

typedef struct {
    float x, y;
    float vx;
    int16_t rx, ry;
    uint8_t seed;
} cloud_t;

typedef struct {
    float x, y, vx, vy;
    float life;
    uint8_t owner;                      /* 0 = P1, 1 = P2 */
} bullet_t;

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t sz;
    uint8_t add;
} part_t;

typedef struct {
    float x, y;
    uint8_t active;
} trail_t;

typedef struct {
    float x, y, vx, vy;
    float ang;                          /* flight heading radians */
    float spd;                          /* current airspeed */
    int hp;
    int kills;
    float fire_cd;
    float heat;                         /* 0..1 machine gun heat */
    float over_t;                       /* overheat lockout */
    float loop_t;                       /* active Ace Loop burst timer */
    float loop_cd;                      /* Ace Loop cooldown (2.2s) */
    float inv_t;                        /* respawn invulnerability */
    float dead_t;                       /* > 0 while waiting to respawn */
    float flash_t;                      /* hit white flash */
    float smoke_t;
    float last_hit_t;                   /* seconds since hit by rival */
    bool stall;                         /* fatal unrecoverable stall spin! */
    float stall_t;                      /* time elapsed in fatal stall */
    float stall_spin;                   /* +1 or -1 spin direction */
    bool in_cloud;
    trail_t trail[TRAIL_LEN];
    int trail_head;
    float trail_t;
    /* deterministic AI bias */
    float ai_evade_t;
    int ai_turn_bias;
} plane_t;

typedef struct {
    cloud_t clouds[N_CLOUDS];
    bullet_t buls[MAX_BUL];
    part_t parts[MAX_PARTS];
    int16_t star_x[N_STARS];
    int16_t star_y[N_STARS];
    uint8_t star_p[N_STARS];
} sky_t;

/* Arena pointer + compact scalar state (< 1 KB static) */
static sky_t *S;
static plane_t pl[2];
static int mode_cur;
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host(P1), 1 Join(P2) */
static int winner;                      /* 0 none, 1 P1, 2 P2 */
static float anim_t;
static float over_t;
static float zep_x, zep_y;
static float cam_x, cam_y;
static float shake_t;
static float collide_t;

/* ---- wrap-around math ------------------------------------------------------- */
static float wrap_x(float x)
{
    while (x < 0.0f) x += WORLD_W;
    while (x >= WORLD_W) x -= WORLD_W;
    return x;
}

static float wrap_dx(float from, float to)
{
    float d = to - from;
    if (d > WORLD_W * 0.5f) d -= WORLD_W;
    if (d < -WORLD_W * 0.5f) d += WORLD_W;
    return d;
}

static float wrap_ang(float a)
{
    while (a > SP_PI) a -= SP_TAU;
    while (a < -SP_PI) a += SP_TAU;
    return a;
}

/* Convert world position to screen position relative to camera (wrapped in X) */
static bool world_to_screen(float wx, float wy, int *sx, int *sy)
{
    float cx = wrap_x(cam_x + (float)SP_W * 0.5f);
    float dx = wrap_dx(cx, wx);
    float fx = (float)SP_W * 0.5f + dx;
    float fy = wy - cam_y;
    *sx = (int)lroundf(fx);
    *sy = (int)lroundf(fy);
    return fx > -48.0f && fx < (float)SP_W + 48.0f && fy > -48.0f && fy < (float)SP_H + 48.0f;
}

/* ---- particles -------------------------------------------------------------- */
static void spawn_part(float x, float y, float vx, float vy, float life, px_t col, uint8_t sz, uint8_t add)
{
    for (int i = 0; i < MAX_PARTS; i++) {
        if (S->parts[i].life <= 0.0f) {
            S->parts[i] = (part_t){ wrap_x(x), y, vx, vy, life, life, col, sz, add };
            return;
        }
    }
}

static void explode_at(float x, float y, int big)
{
    int n = big ? 26 : 9;
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU;
        float s = (big ? 26.0f : 16.0f) + sp_rndf() * (big ? 90.0f : 42.0f);
        px_t c;
        uint8_t add = 0;
        if (i % 4 == 0)      { c = RGB(255, 246, 206); add = 1; }
        else if (i % 4 == 1) { c = RGB(255, 198, 72);  add = 1; }
        else if (i % 4 == 2) { c = RGB(242, 106, 46);  add = 0; }
        else                 { c = RGB(96, 82, 74);    add = 0; }
        spawn_part(x, y, cosf(a) * s, sinf(a) * s,
                   (big ? 0.48f : 0.22f) + sp_rndf() * (big ? 0.56f : 0.22f),
                   c, (uint8_t)(big ? (2 + (i & 1)) : 1), add);
    }
}

static void trigger_fatal_stall(int idx, plane_t *p)
{
    if (p->stall || p->dead_t > 0.0f) return;
    p->stall = true;
    p->stall_t = 0.0f;
    p->loop_t = 0.0f;
    p->stall_spin = cosf(p->ang) >= 0.0f ? 1.0f : -1.0f;
    /* Keep horizontal drift small and begin irreversible downward plunge */
    p->vx *= 0.45f;
    if (p->vy < 24.0f) p->vy = 24.0f;
    if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
        sp_sweep(780, 175, 260);
}

/* ---- world setup & respawn -------------------------------------------------- */
static void spawn_plane(int idx, bool first)
{
    plane_t *p = &pl[idx];
    int kills = p->kills;
    memset(p, 0, sizeof *p);
    p->kills = kills;
    if (first) {
        p->x = idx == 0 ? 330.0f : 550.0f;
        p->y = 250.0f;
        p->ang = idx == 0 ? 0.0f : SP_PI;
    } else {
        /* Respawn at safe distance & mid-altitude in the grand sky */
        float rx = pl[1 - idx].x;
        p->x = wrap_x(rx + WORLD_W * 0.42f + (sp_rndf() - 0.5f) * 90.0f);
        p->y = 140.0f + sp_rndf() * 180.0f;
        p->ang = (idx == 0) ? 0.0f : SP_PI;
    }
    p->spd = 108.0f;
    p->vx = cosf(p->ang) * p->spd;
    p->vy = sinf(p->ang) * p->spd;
    p->hp = MAX_HP;
    p->inv_t = first ? 0.8f : 1.65f;
    p->ai_turn_bias = 1;
}

static void init_sky(void)
{
    static const float cx0[N_CLOUDS] = {
         54.0f, 146.0f, 242.0f, 336.0f, 434.0f, 528.0f, 624.0f,
        716.0f, 812.0f, 108.0f, 294.0f, 488.0f, 672.0f, 846.0f
    };
    static const float cy0[N_CLOUDS] = {
         96.0f, 224.0f, 118.0f, 338.0f, 162.0f, 392.0f, 108.0f,
        286.0f, 184.0f, 412.0f, 248.0f, 316.0f, 432.0f, 296.0f
    };
    static const int16_t rx0[N_CLOUDS] = { 36, 30, 40, 32, 34, 28, 38, 32, 30, 36, 28, 38, 32, 30 };
    static const int16_t ry0[N_CLOUDS] = { 16, 14, 18, 15, 15, 13, 17, 15, 14, 16, 14, 17, 15, 14 };
    for (int i = 0; i < N_CLOUDS; i++) {
        S->clouds[i].x = cx0[i];
        S->clouds[i].y = cy0[i];
        S->clouds[i].vx = 6.0f + (float)(i % 3) * 3.5f;
        S->clouds[i].rx = rx0[i];
        S->clouds[i].ry = ry0[i];
        S->clouds[i].seed = (uint8_t)(i * 37 + 11);
    }
    for (int i = 0; i < N_STARS; i++) {
        S->star_x[i] = (int16_t)sp_rnd((int)WORLD_W);
        S->star_y[i] = (int16_t)(10 + sp_rnd(420));
        S->star_p[i] = (uint8_t)sp_rnd(256);
    }
    zep_x = WORLD_W * 0.5f;
    zep_y = 264.0f;
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    mode_cur = sp_clampi(mode, 0, 2);
    mp_role = role;
    S = (sky_t *)sp_alloc(sizeof *S);
    if (!S) return;
    init_sky();
    memset(pl, 0, sizeof pl);
    spawn_plane(0, true);
    spawn_plane(1, true);
    winner = 0;
    anim_t = 0.0f;
    over_t = 0.0f;
    shake_t = 0.0f;
    collide_t = 0.0f;

    const plane_t *me = &pl[mp_role == 1 ? 1 : 0];
    cam_x = wrap_x(me->x - (float)SP_W * 0.5f);
    cam_y = sp_clampf(me->y - (float)SP_H * 0.5f, 0.0f, WORLD_H - (float)SP_H);
}

static void start(int mode)
{
    start_mp(mode, -1, 1u);
}

/* ---- collision checks ------------------------------------------------------- */
static bool hit_zeppelin(float x, float y, float pad)
{
    float dx = wrap_dx(zep_x, x);
    float dy = y - zep_y;
    float rx = 36.0f + pad;
    float ry = 12.0f + pad;
    return (dx * dx) / (rx * rx) + (dy * dy) / (ry * ry) <= 1.0f;
}

static bool point_in_cloud(float x, float y)
{
    for (int i = 0; i < N_CLOUDS; i++) {
        float dx = wrap_dx(S->clouds[i].x, x);
        float dy = y - S->clouds[i].y;
        float rx = (float)S->clouds[i].rx * 0.92f;
        float ry = (float)S->clouds[i].ry * 0.92f;
        if ((dx * dx) / (rx * rx) + (dy * dy) / (ry * ry) <= 1.0f)
            return true;
    }
    return false;
}

static void kill_plane(int idx, int killer)
{
    plane_t *p = &pl[idx];
    if (p->dead_t > 0.0f) return;
    p->hp = 0;
    p->dead_t = 1.25f;
    explode_at(p->x, p->y, 1);
    shake_t = 0.28f;
    sp_sfx_hit();

    if (killer >= 0 && killer != idx) {
        pl[killer].kills++;
        if (pl[killer].kills >= KILL_GOAL && winner == 0) {
            winner = killer + 1;
            over_t = 1.75f;
            bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
            if (i_won) sp_sfx_win(); else sp_sfx_bad();
        }
    } else {
        /* Self-crash into ground or Zeppelin: costs a point (or awards recent attacker) */
        if (p->last_hit_t > 0.0f) {
            int atk = 1 - idx;
            pl[atk].kills++;
            if (pl[atk].kills >= KILL_GOAL && winner == 0) {
                winner = atk + 1;
                over_t = 1.75f;
                bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
                if (i_won) sp_sfx_win(); else sp_sfx_bad();
            }
        } else if (p->kills > 0) {
            p->kills--;
        }
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_sfx_bad();
    }
}

/* ---- smart deterministic CPU Ace pilot (drives P2 when mp_role == -1) ------- */
static void compute_ai(plane_t *ai, const plane_t *tgt, sp_in_t *out, float dt)
{
    memset(out, 0, sizeof *out);
    if (ai->dead_t > 0.0f) return;

    ai->ai_evade_t -= dt;
    if (ai->ai_evade_t <= 0.0f) {
        ai->ai_evade_t = 2.0f + sp_rndf() * 2.0f;
        ai->ai_turn_bias = sp_rnd(2) ? 1 : -1;
    }

    float want = ai->ang;
    bool danger = false;

    /* 1. Avoid ground, ceiling & low-speed climb stalls */
    if (ai->y > GROUND_Y - 58.0f) {
        want = -SP_PI * 0.36f;
        if (cosf(ai->ang) < 0.0f) want = -SP_PI * 0.64f;
        danger = true;
    } else if (ai->y < CEIL_Y + 58.0f || ai->spd < STALL_SPD + 18.0f) {
        want = SP_PI * 0.28f;
        if (cosf(ai->ang) < 0.0f) want = SP_PI * 0.72f;
        danger = true;
    }

    /* 2. Avoid Zeppelin hull */
    float zdx = wrap_dx(ai->x, zep_x);
    float zdy = zep_y - ai->y;
    if (!danger && fabsf(zdx) < 62.0f && fabsf(zdy) < 34.0f) {
        want = zdy > 0.0f ? -SP_PI * 0.35f : SP_PI * 0.35f;
        if (cosf(ai->ang) < 0.0f) want = zdy > 0.0f ? -SP_PI * 0.65f : SP_PI * 0.65f;
        danger = true;
    }

    /* 3. Hunt & lead target (unless target is dead); veer away at very close range to avoid mid-air crash */
    float dx = wrap_dx(ai->x, tgt->x);
    float dy = tgt->y - ai->y;
    float dist = sqrtf(dx * dx + dy * dy);
    if (!danger && tgt->dead_t <= 0.0f && dist < 36.0f) {
        want = atan2f(-dy, -dx);
        danger = true;
    } else if (!danger && tgt->dead_t <= 0.0f) {
        float lead = sp_clampf(dist / 260.0f, 0.05f, 0.55f);
        float lx = wrap_dx(ai->x, wrap_x(tgt->x + tgt->vx * lead));
        float ly = (tgt->y + tgt->vy * lead) - ai->y;
        /* If rival is hidden in cloud, drift slightly off-center */
        if (tgt->in_cloud) {
            lx += (float)ai->ai_turn_bias * 28.0f;
            ly -= 16.0f;
        }
        want = atan2f(ly, lx);
    }

    float diff = wrap_ang(want - ai->ang);
    if (diff < -0.10f) { out->dx = -1; out->held |= SP_LEFT; }
    else if (diff > 0.10f) { out->dx = 1; out->held |= SP_RIGHT; }

    /* Fire bursts when aligned and in range */
    if (!danger && tgt->dead_t <= 0.0f && !tgt->in_cloud &&
        dist < 168.0f && fabsf(diff) < 0.28f && ai->heat < 0.72f) {
        /* Avoid shooting straight into Zeppelin */
        float mx = wrap_x(ai->x + dx * 0.5f);
        float my = ai->y + dy * 0.5f;
        if (!hit_zeppelin(mx, my, 4.0f)) {
            out->held |= SP_B;
            out->pressed |= SP_B;
        }
    }

    /* Defensive Ace Loop if rival is closely tailing us */
    if (ai->loop_cd <= 0.0f && tgt->dead_t <= 0.0f && dist < 96.0f) {
        float behind = (-dx) * cosf(ai->ang) + (-dy) * sinf(ai->ang);
        if (behind > 35.0f || (danger && ai->y > GROUND_Y - 40.0f)) {
            out->held |= SP_A;
            out->pressed |= SP_A;
        }
    }
}

/* ---- simulation update ------------------------------------------------------ */
static void step_plane(int idx, plane_t *p, const sp_in_t *inp, float dt)
{
    if (p->dead_t > 0.0f) {
        p->dead_t -= dt;
        if (p->dead_t <= 0.0f && winner == 0)
            spawn_plane(idx, false);
        return;
    }

    if (p->inv_t > 0.0f) p->inv_t -= dt;
    if (p->flash_t > 0.0f) p->flash_t -= dt;
    if (p->fire_cd > 0.0f) p->fire_cd -= dt;
    if (p->loop_cd > 0.0f) p->loop_cd -= dt;
    if (p->loop_t > 0.0f) p->loop_t -= dt;
    if (p->last_hit_t > 0.0f) p->last_hit_t -= dt;
    if (p->over_t > 0.0f) {
        p->over_t -= dt;
        p->heat = sp_clampf(p->heat - 0.55f * dt, 0.0f, 1.0f);
    } else {
        p->heat = sp_clampf(p->heat - 0.42f * dt, 0.0f, 1.0f);
    }

    /* Unrecoverable fatal stall spin: ALL pilot controls are permanently locked out
     * until the plane crashes into the ground / sea / Zeppelin! */
    if (p->stall) {
        p->stall_t += dt;
        p->ang = wrap_ang(p->ang + p->stall_spin * 8.2f * dt);
        p->vx *= expf(-1.2f * dt);
        p->vy += 195.0f * dt;
        if (p->vy > 215.0f) p->vy = 215.0f;
        p->x = wrap_x(p->x + p->vx * dt);
        p->y += p->vy * dt;
        p->in_cloud = point_in_cloud(p->x, p->y);

        p->smoke_t -= dt;
        if (p->smoke_t <= 0.0f) {
            p->smoke_t = 0.036f;
            int r = sp_rnd(4);
            px_t sc = (r == 0) ? RGB(246, 132, 48) : (r == 1 ? RGB(72, 62, 58) : RGB(118, 106, 98));
            spawn_part(p->x, p->y, (sp_rndf() - 0.5f) * 26.0f, -22.0f + (sp_rndf() - 0.5f) * 14.0f,
                       0.52f, sc, (uint8_t)(2 + (r == 2)), r == 0 ? 1 : 0);
        }
        if (p->y >= GROUND_Y - 5.0f || p->stall_t > 3.6f ||
            (p->inv_t <= 0.0f && hit_zeppelin(p->x, p->y, 4.0f))) {
            kill_plane(idx, -1);
        }
        return;
    }

    /* Ace Loop / Speed Burst (A) */
    if ((inp->pressed & SP_A) && p->loop_cd <= 0.0f && p->loop_t <= 0.0f) {
        p->loop_t = 0.46f;
        p->loop_cd = 2.20f;
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_sweep(280, 740, 110);
    }

    /* Pitch / Turn steering:
     * L/R rotates directly CCW/CW; U/D alone pitches smoothly up or down! */
    float turn_dir = (float)inp->dx;
    if (turn_dir == 0.0f) {
        if (inp->held & SP_LEFT) turn_dir = -1.0f;
        else if (inp->held & SP_RIGHT) turn_dir = 1.0f;
        else if (inp->dy != 0) {
            float want = inp->dy < 0 ? -SP_PI * 0.5f : SP_PI * 0.5f;
            float d = wrap_ang(want - p->ang);
            if (fabsf(d) > 0.12f) turn_dir = d > 0.0f ? 1.0f : -1.0f;
        }
    }

    float turn_rate = (p->loop_t > 0.0f) ? 5.15f : 3.35f;
    p->ang = wrap_ang(p->ang + turn_dir * turn_rate * dt);

    /* Authentic climb/dive gravity airspeed: steep prolonged climbs bleed speed
     * until crossing STALL_SPD triggers an unrecoverable stall crash! */
    float s_ang = sinf(p->ang);
    float target_spd = 112.0f + s_ang * 48.0f;
    if (p->loop_t > 0.0f) target_spd += 44.0f;
    float rate = (s_ang < -0.55f && p->loop_t <= 0.0f) ? 2.4f : 3.6f;
    p->spd = sp_lerp(p->spd, target_spd, sp_clampf(dt * rate, 0.0f, 1.0f));
    p->vx = cosf(p->ang) * p->spd;
    p->vy = sinf(p->ang) * p->spd;

    p->x = wrap_x(p->x + p->vx * dt);
    p->y += p->vy * dt;

    /* Flying out the top of the screen OR bleeding airspeed below STALL_SPD ->
     * unrecoverable fatal stall & crash! */
    if (p->y <= 2.0f) {
        kill_plane(idx, -1);
        return;
    }
    if (p->y <= CEIL_Y || (p->spd < STALL_SPD && s_ang < -0.45f && p->loop_t <= 0.0f)) {
        trigger_fatal_stall(idx, p);
        return;
    }

    p->in_cloud = point_in_cloud(p->x, p->y);

    /* Contrail ribbon points */
    p->trail_t -= dt;
    if (p->trail_t <= 0.0f) {
        p->trail_t = 0.032f;
        p->trail_head = (p->trail_head + 1) % TRAIL_LEN;
        p->trail[p->trail_head] = (trail_t){
            wrap_x(p->x - cosf(p->ang) * 9.0f),
            p->y - sinf(p->ang) * 9.0f,
            1
        };
    }

    /* Warm creamy exhaust puffs, Ace Loop smoke & low-HP dark smoke */
    p->smoke_t -= dt;
    if (p->loop_t > 0.0f && p->smoke_t <= 0.0f) {
        p->smoke_t = 0.026f;
        spawn_part(p->x - cosf(p->ang) * 10.0f, p->y - sinf(p->ang) * 10.0f,
                   -p->vx * 0.14f + (sp_rndf() - 0.5f) * 14.0f,
                   -p->vy * 0.14f + (sp_rndf() - 0.5f) * 14.0f,
                   0.42f, RGB(255, 246, 224), 2, 0);
    } else if (p->hp == 1 && p->smoke_t <= 0.0f) {
        p->smoke_t = 0.048f;
        int r = sp_rnd(5);
        if (r == 0) {
            spawn_part(p->x - cosf(p->ang) * 4.0f, p->y - sinf(p->ang) * 4.0f,
                       -p->vx * 0.25f + (sp_rndf() - 0.5f) * 34.0f,
                       -p->vy * 0.25f + (sp_rndf() - 0.5f) * 34.0f,
                       0.24f, sp_rnd(2) ? SP_ORANGE : SP_GOLD, 1, 1);
        } else {
            px_t sc = (r & 1) ? RGB(58, 52, 50) : RGB(104, 92, 84);
            spawn_part(p->x - cosf(p->ang) * 9.0f, p->y - sinf(p->ang) * 9.0f,
                       (sp_rndf() - 0.5f) * 14.0f, -18.0f + (sp_rndf() - 0.5f) * 10.0f,
                       0.58f, sc, (uint8_t)(2 + (r == 1)), 0);
        }
    } else if (p->smoke_t <= 0.0f) {
        /* Gentle warm exhaust puff every ~0.11s */
        p->smoke_t = 0.11f;
        px_t ec = mode_cur == 2 ? RGB(154, 152, 168) : RGB(252, 240, 212);
        spawn_part(p->x - cosf(p->ang) * 11.0f, p->y - sinf(p->ang) * 11.0f,
                   -p->vx * 0.08f, -4.0f, 0.26f, ec, 1, 0);
    }

    /* Rapid-fire twin machine guns (B) */
    if ((inp->held & SP_B) && p->fire_cd <= 0.0f && p->over_t <= 0.0f) {
        p->fire_cd = 0.135f;
        p->heat += 0.13f;
        if (p->heat >= 1.0f) {
            p->heat = 1.0f;
            p->over_t = 0.65f;
        }
        float fx = cosf(p->ang), fy = sinf(p->ang);
        float bx = wrap_x(p->x + fx * 12.0f);
        float by = p->y + fy * 12.0f;
        for (int i = 0; i < MAX_BUL; i++) {
            if (S->buls[i].life <= 0.0f) {
                S->buls[i] = (bullet_t){
                    bx, by,
                    fx * 285.0f + p->vx * 0.25f,
                    fy * 285.0f + p->vy * 0.25f,
                    0.95f, (uint8_t)idx
                };
                break;
            }
        }
        /* Muzzle flash & tiny shell puff */
        spawn_part(bx, by, p->vx * 0.4f, p->vy * 0.4f, 0.07f, SP_GOLD, 2, 1);
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_tone(idx == 0 ? 780 : 660, 18);
    }

    /* Ground & Zeppelin collision */
    if (p->y >= GROUND_Y - 5.0f) {
        kill_plane(idx, -1);
    } else if (p->inv_t <= 0.0f && hit_zeppelin(p->x, p->y, 4.0f)) {
        kill_plane(idx, -1);
    }
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!S) return false;
    anim_t += dt;
    if (shake_t > 0.0f) shake_t -= dt;
    if (collide_t > 0.0f) collide_t -= dt;

    /* Drift clouds & Zeppelin */
    for (int i = 0; i < N_CLOUDS; i++)
        S->clouds[i].x = wrap_x(S->clouds[i].x + S->clouds[i].vx * dt);
    zep_x = wrap_x(zep_x + 14.0f * dt);
    zep_y = 264.0f + sp_sin(anim_t * 0.34f) * 26.0f;

    /* Update particles */
    for (int i = 0; i < MAX_PARTS; i++) {
        part_t *pt = &S->parts[i];
        if (pt->life > 0.0f) {
            pt->life -= dt;
            pt->x = wrap_x(pt->x + pt->vx * dt);
            pt->y += pt->vy * dt;
            pt->vx *= expf(-2.0f * dt);
            pt->vy *= expf(-2.0f * dt);
        }
    }

    if (winner == 0) {
        sp_in_t ai_in;
        const sp_in_t *in2 = p2;
        if (mp_role < 0) {
            compute_ai(&pl[1], &pl[0], &ai_in, dt);
            in2 = &ai_in;
        }
        step_plane(0, &pl[0], p1, dt);
        step_plane(1, &pl[1], in2, dt);

        /* Mid-air biplane-to-biplane collision: mutual crash! */
        if (pl[0].dead_t <= 0.0f && pl[1].dead_t <= 0.0f &&
            pl[0].inv_t <= 0.0f && pl[1].inv_t <= 0.0f) {
            float cdx = wrap_dx(pl[0].x, pl[1].x);
            float cdy = pl[1].y - pl[0].y;
            if (cdx * cdx + cdy * cdy <= 16.0f * 16.0f) {
                float mx = wrap_x(pl[0].x + cdx * 0.5f);
                float my = pl[0].y + cdy * 0.5f;
                for (int k = 0; k < 2; k++) {
                    pl[k].hp = 0;
                    pl[k].dead_t = 1.25f;
                    pl[k].stall = false;
                    pl[k].loop_t = 0.0f;
                    explode_at(pl[k].x, pl[k].y, 0);
                }
                explode_at(mx, my, 1);
                shake_t = 0.36f;
                collide_t = 1.20f;
                sp_sfx_hit();
                sp_sfx_bad();
            }
        }

        /* Update bullets & hit checks */
        for (int i = 0; i < MAX_BUL; i++) {
            bullet_t *b = &S->buls[i];
            if (b->life <= 0.0f) continue;
            b->life -= dt;
            b->x = wrap_x(b->x + b->vx * dt);
            b->y += b->vy * dt;
            if (b->y >= GROUND_Y || b->y < 4.0f) {
                b->life = 0.0f;
                continue;
            }
            /* Zeppelin solid cover blocks shots */
            if (hit_zeppelin(b->x, b->y, 1.0f)) {
                explode_at(b->x, b->y, 0);
                b->life = 0.0f;
                continue;
            }
            /* Hit rival biplane */
            int tgt_i = 1 - b->owner;
            plane_t *t = &pl[tgt_i];
            if (t->dead_t <= 0.0f && t->inv_t <= 0.0f) {
                float dx = wrap_dx(t->x, b->x);
                float dy = b->y - t->y;
                float hit_r = t->loop_t > 0.0f ? 8.5f : 12.0f;
                if (dx * dx + dy * dy <= hit_r * hit_r) {
                    b->life = 0.0f;
                    t->hp--;
                    t->flash_t = 0.14f;
                    t->last_hit_t = 4.0f;
                    explode_at(b->x, b->y, 0);
                    shake_t = 0.12f;
                    if (t->hp <= 0) {
                        kill_plane(tgt_i, b->owner);
                    } else {
                        sp_sfx_zap();
                    }
                }
            }
        }
    } else {
        over_t -= dt;
        if (over_t <= 0.0f)
            return false;
    }

    /* Smooth personal camera tracking with forward flight look-ahead */
    const plane_t *me = &pl[mp_role == 1 ? 1 : 0];
    float lx = wrap_x(me->x + cosf(me->ang) * 32.0f - (float)SP_W * 0.5f);
    float ly = sp_clampf(me->y + sinf(me->ang) * 20.0f - (float)SP_H * 0.5f, 0.0f, WORLD_H - (float)SP_H);
    float sm = sp_clampf(dt * 6.5f, 0.0f, 1.0f);
    cam_x = wrap_x(cam_x + wrap_dx(cam_x, lx) * sm);
    cam_y = sp_lerp(cam_y, ly, sm);
    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    sp_in_t empty;
    memset(&empty, 0, sizeof empty);
    return update_mp(in, &empty, dt);
}

/* ---- drawing: Studio-Ghibli painterly skies, villages, zeppelin & biplanes -- */
static void draw_alpine_village(int gy, float camx, float t)
{
    /* Lush valley floor with winding sparkling azure river */
    sp_vgrad(0, gy, SP_W, SP_H - gy, RGB(72, 148, 76), RGB(38, 94, 52));
    sp_fill(0, gy, SP_W, 2, RGB(118, 192, 102));

    /* Winding alpine river ribbon shimmering across the valley */
    if (gy + 6 < SP_H) {
        for (int x = 0; x < SP_W; x += 4) {
            float wx = camx + (float)x;
            int ry = gy + 9 + (int)lroundf(sp_sin(wx * 0.028f) * 3.5f);
            sp_fill(x, ry, 5, 5, RGB(58, 152, 224));
            sp_fill(x, ry + 1, 5, 2, RGB(104, 194, 246));
            if (((int)wx / 12 + (int)(t * 3.0f)) % 4 == 0)
                sp_fill(x + 1, ry + 1, 2, 1, RGB(230, 248, 255));
        }
    }

    /* World-anchored miniature alpine village landmarks repeating cleanly across WORLD_W (880px) */
    static const struct { float x; uint8_t kind; } props[] = {
        {  28.0f, 3 }, {  54.0f, 0 }, {  76.0f, 1 }, { 102.0f, 0 }, { 134.0f, 3 },
        { 168.0f, 2 }, { 202.0f, 0 }, { 232.0f, 3 }, { 268.0f, 0 }, { 296.0f, 0 },
        { 326.0f, 3 }, { 360.0f, 1 }, { 394.0f, 0 }, { 426.0f, 2 }, { 456.0f, 3 },
        { 488.0f, 0 }, { 520.0f, 1 }, { 550.0f, 0 }, { 582.0f, 3 }, { 616.0f, 2 },
        { 648.0f, 0 }, { 680.0f, 3 }, { 714.0f, 0 }, { 746.0f, 0 }, { 778.0f, 3 },
        { 812.0f, 1 }, { 846.0f, 2 },
    };
    const int nprops = (int)(sizeof(props) / sizeof(props[0]));
    float cx = wrap_x(camx + (float)SP_W * 0.5f);

    for (int i = 0; i < nprops; i++) {
        float dx = wrap_dx(cx, props[i].x);
        int sx = (int)lroundf((float)SP_W * 0.5f + dx);
        if (sx < -22 || sx > SP_W + 22) continue;

        if (props[i].kind == 0) {
            /* Timber-framed alpine cottage with terracotta red tiled roof & chimney smoke */
            sp_fill(sx - 6, gy - 8, 12, 9, RGB(244, 234, 212));
            sp_fill(sx - 6, gy - 8, 2, 9, RGB(212, 198, 174));
            /* Timber beams & tiny windows */
            sp_line(sx - 6, gy - 4, sx + 5, gy - 4, RGB(120, 78, 48));
            sp_line(sx, gy - 8, sx, gy, RGB(120, 78, 48));
            sp_fill(sx - 4, gy - 6, 2, 2, RGB(78, 108, 138));
            sp_fill(sx + 2, gy - 6, 2, 2, RGB(255, 224, 132));
            /* Steep terracotta tiled roof */
            sp_tri(sx - 8, gy - 7, sx + 8, gy - 7, sx, gy - 15, RGB(196, 62, 48));
            sp_tri(sx - 7, gy - 8, sx + 1, gy - 8, sx, gy - 15, RGB(224, 86, 64));
            /* Chimney & drifting smoke puff */
            sp_fill(sx + 3, gy - 15, 2, 4, RGB(134, 82, 68));
            int sm = (int)lroundf(sp_sin(t * 2.5f + (float)i) * 2.0f);
            sp_disc(sx + 4 + sm, gy - 18, 2, RGB(236, 242, 248));
        } else if (props[i].kind == 1) {
            /* Charming white alpine church with red/slate steeple & golden cross */
            sp_fill(sx - 8, gy - 8, 13, 9, RGB(246, 244, 238));
            sp_tri(sx - 9, gy - 8, sx + 6, gy - 8, sx - 2, gy - 14, RGB(184, 58, 48));
            /* Tall white bell tower */
            sp_fill(sx + 2, gy - 19, 6, 20, RGB(250, 248, 244));
            sp_fill(sx + 6, gy - 19, 2, 20, RGB(204, 210, 220));
            sp_fill(sx + 4, gy - 16, 2, 3, RGB(58, 66, 82));
            /* Pointed spire + gold cross */
            sp_tri(sx + 1, gy - 19, sx + 9, gy - 19, sx + 5, gy - 30, RGB(178, 54, 48));
            sp_line(sx + 5, gy - 33, sx + 5, gy - 30, SP_GOLD);
            sp_line(sx + 4, gy - 32, sx + 6, gy - 32, SP_GOLD);
        } else if (props[i].kind == 2) {
            /* Rustic wooden windmill with smoothly rotating 4-blade sails! */
            sp_tri(sx - 5, gy + 1, sx + 5, gy + 1, sx, gy - 18, RGB(166, 114, 68));
            sp_tri(sx - 4, gy + 1, sx + 1, gy + 1, sx, gy - 18, RGB(206, 154, 98));
            sp_disc(sx, gy - 16, 3, RGB(128, 72, 46));
            int hx = sx, hy = gy - 15;
            float a0 = t * 1.45f + (float)i;
            for (int b = 0; b < 4; b++) {
                float a = a0 + (float)b * (SP_PI * 0.5f);
                int ex = hx + (int)lroundf(cosf(a) * 10.0f);
                int ey = hy + (int)lroundf(sinf(a) * 10.0f);
                sp_line(hx, hy, ex, ey, RGB(94, 58, 34));
                /* Tiny cream canvas sail patch */
                int mx = hx + (int)lroundf(cosf(a) * 6.0f - sinf(a) * 2.0f);
                int my = hy + (int)lroundf(sinf(a) * 6.0f + cosf(a) * 2.0f);
                sp_line(mx, my, ex, ey, RGB(248, 240, 218));
            }
            sp_disc(hx, hy, 1, RGB(64, 40, 24));
        } else {
            /* Miniature alpine pine cluster */
            for (int p = -1; p <= 1; p++) {
                int px = sx + p * 6;
                int ph = 11 + (p == 0 ? 4 : 0);
                sp_fill(px - 1, gy - 3, 2, 4, RGB(92, 58, 34));
                sp_tri(px - 4, gy - 2, px + 4, gy - 2, px, gy - ph, RGB(34, 92, 54));
                sp_tri(px - 3, gy - 5, px + 3, gy - 5, px, gy - ph - 2, RGB(52, 126, 68));
            }
        }
    }
}

static void draw_sunset_coast(int gy, float camx, int sunx, float t)
{
    /* Silhouetted Mediterranean coastal cliffs + lighthouse + sweeping beam (0.60x parallax) */
    int px_nr = (int)(camx * 0.60f);
    int base2 = px_nr / 110, off2 = px_nr % 110;
    for (int i = -1; i <= 3; i++) {
        int ti = base2 + i;
        int px = i * 110 - off2;
        int ch = 26 + ((ti * 19 + 7) & 15);
        /* Terraced sea cliff silhouette */
        sp_tri(px - 6, gy + 2, px + 22, gy - ch, px + 58, gy + 2, RGB(52, 22, 44));
        sp_tri(px + 14, gy - ch, px + 40, gy - ch + 5, px + 58, gy + 2, RGB(74, 30, 50));
        /* Tiny Mediterranean umbrella-pine silhouettes atop cliff */
        sp_fill(px + 14, gy - ch - 3, 2, 6, RGB(36, 16, 32));
        sp_ellipse(px + 15, gy - ch - 4, 6, 2, RGB(36, 16, 32));

        /* Coastal lighthouse on every second headland! */
        if ((ti & 1) == 0) {
            int lx = px + 28, ly = gy - ch + 2;
            /* Sweeping soft additive lighthouse beam */
            float sweep = sp_sin(t * 0.95f + (float)ti);
            float ang = (sweep >= 0.0f ? -0.18f : (SP_PI + 0.18f)) + sweep * 0.24f;
            float bx = (float)lx, by = (float)(ly - 17);
            float blen = 96.0f * (0.45f + 0.55f * fabsf(sweep));
            for (int r = -6; r <= 6; r += 2) {
                float a = ang + (float)r * 0.015f;
                sp_line_add(lx, ly - 17,
                            (int)lroundf(bx + cosf(a) * blen),
                            (int)lroundf(by + sinf(a) * blen),
                            RGB(26, 20, 10));
            }
            /* Red & white striped lighthouse tower */
            sp_fill(lx - 3, ly - 16, 6, 17, RGB(246, 232, 212));
            sp_fill(lx - 3, ly - 12, 6, 3, RGB(204, 48, 52));
            sp_fill(lx - 3, ly - 6,  6, 3, RGB(204, 48, 52));
            /* Lantern room + glowing beacon + dome */
            sp_fill(lx - 4, ly - 17, 8, 2, RGB(64, 28, 42));
            sp_fill(lx - 2, ly - 20, 4, 3, RGB(255, 240, 160));
            sp_disc_add(lx, ly - 19, 6, RGB(96, 64, 22));
            sp_tri(lx - 3, ly - 20, lx + 3, ly - 20, lx, ly - 24, RGB(182, 42, 48));
        }
    }

    /* Undulating Mediterranean twilight sea */
    if (gy < SP_H) {
        sp_vgrad(0, gy, SP_W, SP_H - gy, RGB(46, 48, 86), RGB(22, 28, 58));
        /* Horizon golden sheen & shoreline ripples */
        sp_fill(0, gy, SP_W, 1, RGB(244, 152, 86));
        /* Shimmering golden sun reflection trail across waves */
        for (int y = gy + 2; y < SP_H; y += 3) {
            int dy = y - gy;
            int w = 54 - dy * 2 / 3;
            if (w < 8) w = 8;
            int drift = (int)lroundf(sp_sin(t * 3.2f + (float)dy * 0.45f) * 4.0f);
            px_t rc = dy < 12 ? RGB(255, 216, 126) : RGB(244, 148, 76);
            sp_fill(sunx - w / 2 + drift, y, w, 1, rc);
            if ((dy & 3) == 2 && w > 16)
                sp_fill(sunx - w / 4 - drift, y + 1, w / 2, 1, RGB(255, 236, 164));
        }
        /* Tiny bobbing Mediterranean sailboats across 880px sea */
        float cx = wrap_x(camx + (float)SP_W * 0.5f);
        static const float boat_x[6] = { 82.0f, 228.0f, 366.0f, 512.0f, 658.0f, 796.0f };
        for (int b = 0; b < 6; b++) {
            float dx = wrap_dx(cx, boat_x[b] + fmodf(t * 4.0f, WORLD_W));
            int bx = (int)lroundf((float)SP_W * 0.5f + dx);
            if (bx < -12 || bx > SP_W + 12) continue;
            int by = gy + 5 + (b & 1) * 5 + (int)lroundf(sp_sin(t * 2.6f + (float)b * 2.0f) * 1.0f);
            sp_line(bx - 5, by, bx + 5, by, RGB(34, 18, 30));
            sp_line(bx - 4, by + 1, bx + 4, by + 1, RGB(24, 12, 24));
            sp_tri(bx, by - 1, bx, by - 10, bx + 5, by - 1, RGB(252, 226, 184));
            sp_tri(bx - 1, by - 1, bx - 1, by - 8, bx - 4, by - 1, RGB(244, 174, 124));
        }
    }
}

static void draw_night_city(int gy, float camx, float t)
{
    /* Distant silhouetted historic roofline / cathedral spire with glowing amber windows */
    int px_nr = (int)(camx * 0.58f);
    int base = px_nr / 88, off = px_nr % 88;
    const px_t sil = RGB(14, 18, 34);
    const px_t sil_hi = RGB(24, 32, 56);
    for (int i = -1; i <= 4; i++) {
        int ti = base + i;
        int x = i * 88 - off;
        /* Stepped gabled townhouses */
        sp_fill(x,      gy - 16, 22, 18, sil);
        sp_tri(x - 1,   gy - 16, x + 23, gy - 16, x + 11, gy - 26, sil);
        sp_fill(x + 20, gy - 22, 18, 24, sil_hi);
        sp_tri(x + 19,  gy - 22, x + 39, gy - 22, x + 29, gy - 30, sil);
        sp_fill(x + 36, gy - 14, 24, 16, sil);
        sp_fill(x + 58, gy - 19, 28, 21, sil);
        sp_tri(x + 57,  gy - 19, x + 87, gy - 19, x + 72, gy - 27, sil);

        /* Historic cathedral spire on every 2nd block */
        if ((ti & 1) == 0) {
            int cx = x + 46;
            sp_fill(cx - 5, gy - 30, 10, 32, sil);
            sp_tri(cx - 6, gy - 30, cx + 6, gy - 30, cx, gy - 48, sil);
            sp_fill(cx - 1, gy - 26, 2, 4, RGB(255, 204, 86)); /* glowing rose window */
        }

        /* Warm glowing amber town windows */
        for (int w = 0; w < 5; w++) {
            uint32_t h = sp_hash((uint32_t)(ti * 31 + w * 17));
            if ((h & 3u) == 0u) continue;
            int wx = x + 5 + w * 16 + (int)(h & 3u);
            int wy = gy - 7 - (int)((h >> 3) & 7u);
            px_t wc = (h & 4u) ? RGB(255, 204, 88) : RGB(244, 158, 62);
            sp_fill(wx, wy, 2, 3, wc);
        }
    }

    /* Dark ground + glowing airfield runway beacon lights */
    if (gy < SP_H) {
        sp_vgrad(0, gy, SP_W, SP_H - gy, RGB(10, 16, 28), RGB(6, 9, 18));
        for (int i = 0; i < 8; i++) {
            int lx = (i * 56 - (int)camx + 880) % SP_W;
            int ly = gy + 5 + (i & 3) * 4;
            bool blink = (((int)(t * 3.0f) + i) & 3) == 0;
            px_t lc = (i & 1) ? RGB(255, 198, 86) : (blink ? RGB(255, 96, 86) : RGB(196, 134, 62));
            sp_fill(lx, ly, 2, 2, lc);
            if (blink) sp_disc_add(lx, ly, 4, RGB(42, 24, 10));
        }
    }
}

/* Warm, painterly background helpers: distant hot-air balloons, bird flocks & cloud sea */
static void draw_hot_air_balloon(int bx, int by, int style, int m, float t)
{
    if (bx < -16 || bx > SP_W + 16 || by < -20 || by > SP_H + 16) return;
    px_t c1, c2, rim, basket;
    if (m == 0) {
        c1     = style == 0 ? RGB(224, 72, 62)  : RGB(58, 168, 162);
        c2     = style == 0 ? RGB(252, 224, 134): RGB(252, 236, 194);
        rim    = RGB(255, 246, 214);
        basket = RGB(144, 92, 48);
    } else {
        c1     = style == 0 ? RGB(204, 62, 64)  : RGB(154, 68, 98);
        c2     = RGB(255, 206, 128);
        rim    = RGB(255, 236, 174);
        basket = RGB(96, 46, 44);
    }
    int bob = (int)lroundf(sp_sin(t * 1.1f + (float)style * 2.1f) * 2.5f);
    by += bob;
    /* Balloon envelope with vertical gore stripes & sunlit top-left rim */
    sp_disc(bx, by, 9, c1);
    sp_ellipse(bx, by, 5, 9, c2);
    sp_ellipse(bx, by, 2, 9, c1);
    sp_tri(bx - 6, by + 6, bx + 6, by + 6, bx, by + 13, c1);
    sp_tri(bx - 3, by + 6, bx + 3, by + 6, bx, by + 13, c2);
    sp_line(bx - 5, by - 6, bx - 2, by - 8, rim);
    /* Burner glow & tiny wicker basket */
    if (((int)(t * 2.0f) + style) % 3 == 0)
        sp_disc_add(bx, by + 12, 3, RGB(96, 56, 14));
    sp_line(bx - 2, by + 12, bx - 2, by + 16, basket);
    sp_line(bx + 2, by + 12, bx + 2, by + 16, basket);
    sp_fill(bx - 3, by + 16, 7, 4, basket);
    sp_fill(bx - 2, by + 16, 5, 1, RGB(194, 140, 82));
}

static void draw_bird_flock(int fx, int fy, px_t col, float t, int seed)
{
    for (int b = 0; b < 4; b++) {
        int bx = fx + b * 9 + (b & 1) * 2;
        int by = fy + (b % 2 == 0 ? 0 : 4) - (b / 2) * 3;
        if (bx < -8 || bx > SP_W + 8 || by < 20 || by > SP_H - 12) continue;
        int flap = (int)lroundf(sp_sin(t * 7.5f + (float)(b * 2 + seed)) * 2.2f);
        sp_line(bx - 3, by + flap, bx, by, col);
        sp_line(bx, by, bx + 3, by + flap, col);
    }
}

static void draw_horizon_cloud_sea(int gy, float camx, px_t top_c, px_t mid_c, px_t hi_c)
{
    /* Soft continuous distant cloud bank above the valley/peaks so the sky feels lush & warm */
    int px_c = (int)(camx * 0.18f);
    int base = px_c / 44, off = px_c % 44;
    for (int i = -1; i <= 7; i++) {
        int ti = base + i;
        int cx = i * 44 - off + 22;
        int cy = gy - 44 - (int)((ti * 17 + 5) & 15);
        int rx = 28 + (int)((ti * 11) & 7);
        int ry = 13 + (int)((ti * 7) & 5);
        sp_ellipse(cx, cy + 5, rx + 4, ry, mid_c);
        sp_ellipse(cx, cy, rx, ry - 1, top_c);
        sp_ellipse(cx - 5, cy - ry / 2, rx / 2, ry / 2, hi_c);
    }
}

static void draw_sky_bg(int m, int cy)
{
    int gy = (int)lroundf(GROUND_Y) - cy;
    int sunx = 186 - (int)(cam_x * 0.08f) % 40;

    if (m == 0) {
        /* ALPS: warm late-summer Mediterranean-alpine sky (cobalt -> warm turquoise -> golden cream!) */
        sp_vgrad(0, 0, SP_W, 82, RGB(42, 114, 196), RGB(98, 174, 224));
        sp_vgrad(0, 82, SP_W, 92, RGB(98, 174, 224), RGB(194, 222, 222));
        sp_vgrad(0, 174, SP_W, SP_H - 174, RGB(194, 222, 222), RGB(250, 226, 176));

        /* Warm golden afternoon sun + diagonal sunlit god-rays! */
        int suny = 76 - cy / 7;
        for (int r = 0; r < 4; r++) {
            float a = 2.02f + (float)r * 0.24f;
            for (int w = -5; w <= 5; w += 2) {
                float aa = a + (float)w * 0.011f;
                int ex = sunx + (int)lroundf(cosf(aa) * 240.0f);
                int ey = suny + (int)lroundf(sinf(aa) * 240.0f);
                sp_line_add(sunx, suny, ex, ey, RGB(11, 10, 5));
            }
        }
        sp_disc_add(sunx, suny, 40, RGB(42, 34, 14));
        sp_disc_add(sunx, suny, 24, RGB(68, 56, 22));
        sp_disc(sunx, suny, 13, RGB(255, 244, 190));
        sp_disc(sunx - 2, suny - 2, 8, RGB(255, 254, 236));

        /* Warm sunlit high-altitude cirrus wisps */
        for (int i = 0; i < 4; i++) {
            int cx = (int)fmodf((float)(i * 78) + anim_t * 2.5f - cam_x * 0.12f + 480.0f, 290.0f) - 30;
            int cy_ = 46 + (i & 1) * 16 + i * 4 - cy / 4;
            sp_line_add(cx, cy_, cx + 30, cy_ - 2, RGB(44, 40, 28));
            sp_line_add(cx + 6, cy_ + 2, cx + 40, cy_ + 1, RGB(32, 28, 20));
        }

        /* Distant warm cloud-sea bank along the horizon (gentle vertical parallax so visible mid-sky too!) */
        int hor_y = (int)lroundf(GROUND_Y * 0.58f) - (cy * 4) / 10 + 115;
        if (hor_y > gy) hor_y = gy;
        draw_horizon_cloud_sea(hor_y, cam_x, RGB(252, 242, 220), RGB(224, 208, 196), RGB(255, 252, 236));

        /* Distant colorful hot-air balloons & flapping bird flocks (alive golden sky!) */
        for (int b = 0; b < 2; b++) {
            int bx = (int)fmodf((float)(b * 185 + 64) + anim_t * 2.8f - cam_x * 0.22f + 1280.0f, 300.0f) - 30;
            int by = (b == 0 ? 154 : 116) - cy / 3;
            draw_hot_air_balloon(bx, by, b, 0, anim_t);
        }
        int f1x = (int)fmodf(anim_t * 11.0f - cam_x * 0.24f + 1280.0f, 300.0f) - 30;
        draw_bird_flock(f1x, 128 - cy / 3, RGB(84, 72, 68), anim_t, 1);

        /* Higher, warmer sunlit alpine peaks (gentle vertical parallax keeps them grand even mid-altitude!) */
        int m_gy = gy;
        if (m_gy > SP_H + 54) m_gy = SP_H + 54;
        int px_far = (int)(cam_x * 0.28f);
        int base1 = px_far / 86, off1 = px_far % 86;
        for (int i = -1; i <= 4; i++) {
            int ti = base1 + i;
            int px = i * 86 - off1;
            int ph = 104 + ((ti * 29 + 13) & 39);
            int apex = px + 44;
            sp_tri(px - 8, m_gy, apex, m_gy, apex, m_gy - ph, RGB(196, 174, 156));
            sp_tri(apex, m_gy, px + 96, m_gy, apex, m_gy - ph, RGB(122, 134, 166));
            sp_tri(apex - 22, m_gy - ph + 32, apex, m_gy - ph + 26, apex, m_gy - ph, RGB(255, 248, 230));
            sp_tri(apex, m_gy - ph + 26, apex + 20, m_gy - ph + 34, apex, m_gy - ph, RGB(214, 212, 228));
            sp_tri(px - 4, m_gy, apex - 12, m_gy, apex - 22, m_gy - ph / 2, RGB(132, 164, 96));
        }

        /* Lush sunlit emerald & golden-olive rolling foothills (0.55x parallax) */
        int px_nr = (int)(cam_x * 0.55f);
        int base2 = px_nr / 76, off2 = px_nr % 76;
        for (int i = -1; i <= 4; i++) {
            int ti = base2 + i;
            int px = i * 76 - off2 + 38;
            int hr = 34 + ((ti * 19 + 7) & 15);
            sp_ellipse(px, gy + 5, 54, hr, RGB(128, 178, 86));
            sp_ellipse(px + 5, gy + 9, 52, hr - 3, RGB(78, 138, 72));
        }

        if (gy < SP_H) draw_alpine_village(gy, cam_x, anim_t);
    } else if (m == 1) {
        /* SUNSET: rich Adriatic Porco-Rosso twilight (plum -> crimson-coral -> honey gold!) */
        sp_vgrad(0, 0, SP_W, 72, RGB(58, 24, 76), RGB(144, 46, 82));
        sp_vgrad(0, 72, SP_W, 76, RGB(144, 46, 82), RGB(224, 92, 74));
        sp_vgrad(0, 148, SP_W, SP_H - 148, RGB(224, 92, 74), RGB(255, 210, 114));

        /* Glowing setting sun + warm amber sunbeams */
        sunx = 124 - (int)(cam_x * 0.06f) % 30;
        int suny = sp_clampi(gy - 32, 128, 238);
        for (int r = 0; r < 4; r++) {
            float a = -2.45f + (float)r * 0.58f;
            for (int w = -4; w <= 4; w += 2) {
                float aa = a + (float)w * 0.012f;
                sp_line_add(sunx, suny,
                            sunx + (int)lroundf(cosf(aa) * 210.0f),
                            suny + (int)lroundf(sinf(aa) * 210.0f),
                            RGB(14, 9, 4));
            }
        }
        sp_disc_add(sunx, suny, 48, RGB(58, 28, 8));
        sp_disc_add(sunx, suny, 28, RGB(88, 44, 14));
        sp_disc(sunx, suny, 18, RGB(255, 224, 128));
        sp_disc(sunx, suny - 2, 12, RGB(255, 248, 204));

        /* Rose-gold cirrus streaks */
        for (int i = 0; i < 4; i++) {
            int cx = (int)fmodf((float)(i * 84) + anim_t * 2.2f - cam_x * 0.10f + 480.0f, 290.0f) - 30;
            int cy_ = 52 + (i & 1) * 18 + i * 5 - cy / 4;
            sp_line_add(cx, cy_, cx + 32, cy_ - 1, RGB(54, 24, 16));
            sp_line_add(cx + 8, cy_ + 2, cx + 40, cy_ + 1, RGB(38, 16, 12));
        }

        /* Warm glowing twilight cloud-sea + distant hot-air balloon & silhouetted seagulls */
        draw_horizon_cloud_sea(gy + 8, cam_x, RGB(252, 178, 114), RGB(172, 76, 86), RGB(255, 228, 154));
        int bx = (int)fmodf(96.0f + anim_t * 2.4f - cam_x * 0.20f + 640.0f, 300.0f) - 30;
        draw_hot_air_balloon(bx, 118 - cy / 2, 0, 1, anim_t);
        int f2x = (int)fmodf(anim_t * 10.0f - cam_x * 0.22f + 640.0f, 300.0f) - 30;
        draw_bird_flock(f2x, 134 - cy / 2, RGB(64, 26, 44), anim_t, 3);

        /* Higher warm silhouetted Adriatic coastal headlands with golden rimlight */
        int px_far = (int)(cam_x * 0.30f);
        int base1 = px_far / 92, off1 = px_far % 92;
        for (int i = -1; i <= 4; i++) {
            int ti = base1 + i;
            int px = i * 92 - off1;
            int ph = 54 + ((ti * 23 + 9) & 27);
            sp_tri(px, gy, px + 42, gy - ph, px + 96, gy, RGB(104, 42, 66));
            sp_line(px + 18, gy - ph / 2, px + 42, gy - ph, RGB(255, 176, 98));
        }

        draw_sunset_coast(gy, cam_x, sunx, anim_t);
    } else {
        /* NIGHT: rich warm-indigo midnight, golden harvest moon, warm amber searchlights & town */
        sp_vgrad(0, 0, SP_W, 124, RGB(10, 12, 32), RGB(24, 30, 66));
        sp_vgrad(0, 124, SP_W, SP_H - 124, RGB(24, 30, 66), RGB(48, 44, 82));

        /* Warm & silver twinkling stars */
        for (int i = 0; i < N_STARS; i++) {
            int sx = (int)fmodf((float)S->star_x[i] - cam_x * 0.25f + WORLD_W * 2.0f, (float)SP_W);
            int sy = S->star_y[i] - cy / 2;
            if (sy < 0 || sy > gy - 12) continue;
            int tw = (int)(140.0f + 110.0f * sp_sin(anim_t * 3.0f + (float)S->star_p[i] * 0.1f));
            px_t base_s = (i % 3 == 0) ? RGB(255, 224, 158) : RGB(224, 232, 255);
            sp_px(sx, sy, sp_scale(base_s, tw));
            if ((i & 7) == 0 && tw > 210) {
                sp_px(sx - 1, sy, sp_scale(base_s, 120));
                sp_px(sx + 1, sy, sp_scale(base_s, 120));
            }
        }

        /* Warm golden-cream cratered full moon with amber halo */
        int mx = 178 - (int)(cam_x * 0.08f) % 36;
        int my = 78 - cy / 7;
        sp_disc_add(mx, my, 36, RGB(26, 22, 16));
        sp_disc_add(mx, my, 22, RGB(42, 36, 22));
        sp_disc(mx, my, 13, RGB(255, 238, 192));
        sp_disc(mx - 1, my - 1, 11, RGB(255, 248, 222));
        sp_disc(mx - 4, my - 2, 3, RGB(214, 196, 154));
        sp_disc(mx + 4, my + 3, 2, RGB(214, 196, 154));
        sp_disc(mx + 2, my - 5, 2, RGB(224, 206, 166));

        /* Soft warm-indigo horizon cloud bank glowing faintly from the city lights */
        draw_horizon_cloud_sea(gy + 10, cam_x, RGB(58, 54, 88), RGB(34, 34, 62), RGB(84, 76, 108));

        /* Occasional warm amber flak bursts in the night sky */
        for (int f = 0; f < 3; f++) {
            float cycle = fmodf(anim_t * 0.85f + (float)f * 2.37f, 4.0f);
            if (cycle < 0.30f) {
                uint32_t seed_f = (uint32_t)((int)(anim_t * 0.85f + (float)f * 2.37f) * 37 + f * 91);
                int fx = 28 + (int)(sp_hash(seed_f) % 184u);
                int fy = 58 + (int)(sp_hash(seed_f + 13u) % 86u) - cy / 3;
                int fade = (int)((1.0f - cycle / 0.30f) * 255.0f);
                sp_disc_add(fx, fy, 5, sp_scale(RGB(148, 76, 20), fade));
                sp_line_add(fx - 5, fy, fx + 5, fy, sp_scale(SP_GOLD, fade));
                sp_line_add(fx, fy - 5, fx, fy + 5, sp_scale(SP_GOLD, fade));
            }
        }

        /* Twin warm golden-amber sweeping searchlight cones from the town */
        for (int k = 0; k < 2; k++) {
            float bx = k == 0 ? 58.0f : 184.0f;
            float by = (float)gy;
            float ang = -SP_PI * 0.5f + sp_sin(anim_t * (k == 0 ? 0.52f : -0.41f) + (float)k * 1.4f) * 0.58f;
            for (int r = -12; r <= 12; r++) {
                float a = ang + (float)r * 0.0054f;
                int ex = (int)lroundf(bx + cosf(a) * 255.0f);
                int ey = (int)lroundf(by + sinf(a) * 255.0f);
                int br = 15 - (abs(r) * 9 / 12);
                sp_line_add((int)bx, (int)by, ex, ey, RGB(br + 4, br + 2, br / 2));
            }
        }

        /* Warm city glow along the horizon behind the silhouettes */
        sp_vgrad(0, gy - 26, SP_W, 26, RGB(46, 40, 74), RGB(84, 56, 52));

        /* Silhouetted rolling hills behind the town */
        int px_far = (int)(cam_x * 0.30f);
        int base1 = px_far / 86, off1 = px_far % 86;
        for (int i = -1; i <= 4; i++) {
            int ti = base1 + i;
            int px = i * 86 - off1;
            int ph = 46 + ((ti * 29 + 13) & 23);
            sp_tri(px, gy, px + 44, gy - ph, px + 92, gy, RGB(24, 26, 48));
        }

        draw_night_city(gy, cam_x, anim_t);
    }
}

static void draw_zeppelin_at(int sx, int sy, int m, float t)
{
    /* Vintage canvas-skinned Zeppelin: warm ivory/cream linen in ALPS, golden bronze in SUNSET,
     * midnight velvet + glowing amber cabins in NIGHT — plus fluttering tail pennants! */
    px_t hull, hi, spec, shade, rib, fin, fin_dk, band, gond, gond_hi, win;
    if (m == 0) {
        hull = RGB(238, 224, 192); hi = RGB(252, 244, 220); spec = RGB(255, 252, 240);
        shade = RGB(154, 132, 102); rib = RGB(192, 172, 138);
        fin = RGB(196, 48, 48); fin_dk = RGB(126, 26, 30); band = RGB(242, 188, 62);
        gond = RGB(108, 62, 38); gond_hi = RGB(164, 104, 62); win = RGB(255, 228, 136);
    } else if (m == 1) {
        hull = RGB(224, 152, 96); hi = RGB(254, 206, 138); spec = RGB(255, 238, 188);
        shade = RGB(114, 52, 54); rib = RGB(166, 94, 66);
        fin = RGB(168, 42, 52); fin_dk = RGB(102, 22, 32); band = RGB(254, 204, 92);
        gond = RGB(68, 32, 38); gond_hi = RGB(124, 64, 58); win = RGB(255, 224, 118);
    } else {
        hull = RGB(74, 78, 108); hi = RGB(144, 146, 176); spec = RGB(224, 214, 186);
        shade = RGB(30, 32, 52); rib = RGB(52, 56, 82);
        fin = RGB(108, 44, 56); fin_dk = RGB(58, 24, 38); band = RGB(228, 182, 82);
        gond = RGB(32, 28, 44); gond_hi = RGB(76, 66, 88); win = RGB(255, 214, 92);
    }

    /* Small fluttering crimson & gold tail pennants streaming from top & bottom fins! */
    int pw = (int)lroundf(sp_sin(t * 14.0f) * 2.2f);
    sp_line(sx - 44, sy - 15, sx - 52, sy - 15 + pw, fin);
    sp_line(sx - 44, sy - 14, sx - 50, sy - 14 + pw, band);
    sp_line(sx - 44, sy + 15, sx - 51, sy + 15 - pw, band);

    /* Cruciform tail stabilizer fins with rudder ribs */
    sp_tri(sx - 35, sy - 3, sx - 44, sy - 15, sx - 20, sy - 9, fin);
    sp_line(sx - 38, sy - 12, sx - 33, sy - 4, fin_dk);
    sp_line(sx - 44, sy - 15, sx - 20, sy - 9, fin_dk);

    sp_tri(sx - 35, sy + 3, sx - 44, sy + 15, sx - 20, sy + 9, fin_dk);
    sp_line(sx - 38, sy + 12, sx - 33, sy + 4, shade);

    /* Cylindrical multi-band vintage canvas dirigible envelope */
    sp_ellipse(sx, sy + 1, 38, 14, shade);
    sp_ellipse(sx, sy, 36, 12, hull);
    sp_ellipse(sx + 1, sy - 3, 31, 6, hi);
    sp_ellipse(sx + 3, sy - 6, 22, 2, spec);

    /* Decorative bordeaux & gold livery bands + brass mooring nose cone */
    sp_fill(sx + 14, sy - 10, 5, 20, fin);
    sp_fill(sx + 16, sy - 10, 1, 20, band);
    sp_fill(sx - 18, sy - 9, 2, 18, band);
    sp_disc(sx + 35, sy, 2, band);
    sp_line(sx + 37, sy, sx + 40, sy, spec);

    /* Curved longitudinal & vertical canvas framework ribs */
    sp_line(sx - 30, sy - 5, sx + 30, sy - 5, sp_mix(hi, rib, 120));
    sp_line(sx - 33, sy,     sx + 33, sy,     rib);
    sp_line(sx - 28, sy + 6, sx + 28, sy + 6, shade);
    for (int rx = -20; rx <= 20; rx += 10) {
        int rh = (rx == 0) ? 11 : (abs(rx) == 10 ? 10 : 8);
        sp_line(sx + rx, sy - rh, sx + rx, sy + rh, sp_mix(hull, rib, 140));
    }

    /* Central horizontal tail fin */
    sp_fill(sx - 42, sy - 1, 16, 2, fin_dk);
    sp_fill(sx - 41, sy - 1, 14, 1, band);

    /* Mahogany & brass passenger gondola with rigging struts & warm glowing cabin windows */
    sp_line(sx - 9, sy + 11, sx - 12, sy + 14, shade);
    sp_line(sx + 11, sy + 11, sx + 14, sy + 14, shade);
    sp_rrect(sx - 12, sy + 12, 26, 7, 2, shade);
    sp_rrect(sx - 11, sy + 12, 24, 6, 2, gond);
    sp_line(sx - 10, sy + 12, sx + 11, sy + 12, gond_hi);
    /* Angled observation bow + warm glowing cabin windows */
    sp_tri(sx + 11, sy + 13, sx + 11, sy + 17, sx + 15, sy + 15, win);
    for (int wx = -8; wx <= 6; wx += 4) {
        sp_fill(sx + wx, sy + 14, 2, 2, win);
        sp_px_add(sx + wx, sy + 14, m == 2 ? RGB(64, 46, 14) : RGB(36, 26, 8));
    }

    /* Spinning twin brass side propellers */
    int pr1 = 2 + (int)(fabsf(sp_sin(t * 32.0f)) * 3.0f);
    int pr2 = 2 + (int)(fabsf(sp_cos(t * 32.0f)) * 3.0f);
    sp_line(sx - 13, sy + 15 - pr1, sx - 13, sy + 15 + pr1, RGB(248, 224, 154));
    sp_fill(sx - 4, sy + 9, 5, 2, gond);
    sp_line(sx - 5, sy + 10 - pr2, sx - 5, sy + 10 + pr2, RGB(248, 224, 154));
}

static void draw_cloud_layer(int m, bool fg)
{
    /* Warm sunlit cumulus palettes: golden-cream tops & warm peach/lavender undersides! */
    px_t hi, top, mid, bot;
    if (m == 0) {
        hi = RGB(255, 252, 236); top = RGB(255, 244, 222); mid = RGB(242, 222, 206); bot = RGB(188, 170, 186);
    } else if (m == 1) {
        hi = RGB(255, 236, 180); top = RGB(255, 198, 138); mid = RGB(224, 126, 114); bot = RGB(126, 56, 82);
    } else {
        hi = RGB(196, 186, 178); top = RGB(128, 124, 152); mid = RGB(74, 74, 108); bot = RGB(40, 42, 70);
    }

    for (int i = 0; i < N_CLOUDS; i++) {
        int sx, sy;
        if (!world_to_screen(S->clouds[i].x, S->clouds[i].y, &sx, &sy)) continue;
        int rx = S->clouds[i].rx, ry = S->clouds[i].ry;
        int skew = (int)(S->clouds[i].seed & 3) - 1;
        if (!fg) {
            sp_ellipse(sx, sy + 4, rx, ry - 3, bot);
            sp_ellipse(sx - rx / 2, sy + 3, rx / 2 + 2, ry - 4, bot);
            sp_ellipse(sx + rx / 2, sy + 3, rx / 2 + 2, ry - 4, bot);

            sp_ellipse(sx, sy + 1, rx - 2, ry - 3, mid);
            sp_ellipse(sx - rx / 2 + 1, sy + 1, rx / 2, ry - 4, mid);
            sp_ellipse(sx + rx / 2 - 1, sy + 1, rx / 2, ry - 4, mid);

            sp_ellipse(sx - rx / 3 + skew, sy - 3, rx / 2, ry - 3, top);
            sp_ellipse(sx + rx / 4 + skew, sy - 2, rx / 2, ry - 4, top);
            sp_ellipse(sx + skew,          sy - 5, rx / 2 - 3, ry - 4, top);

            sp_ellipse(sx - rx / 3 + skew, sy - 6, rx / 3, ry / 3, hi);
            sp_ellipse(sx + rx / 5 + skew, sy - 5, rx / 4, ry / 3, hi);
        } else {
            sp_ellipse(sx, sy + 3, rx / 2 + 4, ry / 3 + 1, mid);
            sp_ellipse(sx - rx / 6 + skew, sy - 1, rx / 2 + 1, ry / 2, top);
            sp_ellipse(sx + rx / 5 + skew, sy,     rx / 2 - 2, ry / 2 - 1, top);
            sp_ellipse(sx - rx / 6 + skew, sy - 4, rx / 3,     ry / 3, hi);
        }
    }
}

/* Rich warm vintage WWI biplane: crimson-ivory & royal-cream liveries, wing ribs, brass nose & silk scarf */
static void draw_biplane_at(int sx, int sy, float ang, int who, bool flash, bool firing, float t)
{
    float fx = cosf(ang), fy = sinf(ang);
    float nx = -fy, ny = fx;

    /* Flip vertical wing offset so plane always looks right-side-up when flying left! */
    float up = (fx >= 0.0f) ? -1.0f : 1.0f;
    float ux = nx * up, uy = ny * up;

    px_t body   = flash ? SP_WHITE : (who == 0 ? RGB(214, 42, 46)  : RGB(42, 108, 206));
    px_t hi     = flash ? SP_WHITE : (who == 0 ? RGB(252, 118, 96) : RGB(114, 178, 244));
    px_t dark   = flash ? SP_WHITE : (who == 0 ? RGB(122, 18, 24)  : RGB(20, 52, 118));
    px_t stripe = flash ? SP_WHITE : (who == 0 ? RGB(252, 242, 214): RGB(254, 224, 134));
    px_t cowl   = flash ? SP_WHITE : (who == 0 ? RGB(236, 192, 86) : RGB(224, 196, 116));
    px_t wood   = RGB(196, 138, 66);

    /* Fluttering 2-segment warm cream silk aviator scarf streaming from cockpit! */
    float sc_w1 = sp_sin(t * 22.0f + (float)who * 2.4f) * 2.4f;
    float sc_w2 = sp_sin(t * 22.0f + (float)who * 2.4f - 1.3f) * 3.4f;
    int sc0x = sx + (int)lroundf(-fx * 3.0f + ux * 3.5f);
    int sc0y = sy + (int)lroundf(-fy * 3.0f + uy * 3.5f);
    int sc1x = sx + (int)lroundf(-fx * 9.5f + ux * (4.2f + sc_w1));
    int sc1y = sy + (int)lroundf(-fy * 9.5f + uy * (4.2f + sc_w1));
    int sc2x = sx + (int)lroundf(-fx * 15.0f + ux * (4.5f + sc_w2));
    int sc2y = sy + (int)lroundf(-fy * 15.0f + uy * (4.5f + sc_w2));
    sp_line(sc0x, sc0y, sc1x, sc1y, RGB(255, 248, 228));
    sp_line(sc1x, sc1y, sc2x, sc2y, RGB(242, 226, 194));

    /* Undercarriage strut & dark spoked landing wheel */
    int whx = sx + (int)lroundf(fx * 5.0f - ux * 6.5f);
    int why = sy + (int)lroundf(fy * 5.0f - uy * 6.5f);
    sp_line(sx + (int)lroundf(fx * 5.5f - ux * 2.0f), sy + (int)lroundf(fy * 5.5f - uy * 2.0f), whx, why, wood);
    sp_line(sx + (int)lroundf(fx * 2.0f - ux * 2.0f), sy + (int)lroundf(fy * 2.0f - uy * 2.0f), whx, why, wood);
    sp_disc(whx, why, 2, RGB(42, 34, 34));
    sp_px(whx, why, RGB(214, 186, 128));

    /* Painted tail fin & cream rudder stripe */
    sp_tri(sx + (int)lroundf(-fx * 8.5f), sy + (int)lroundf(-fy * 8.5f),
           sx + (int)lroundf(-fx * 14.5f), sy + (int)lroundf(-fy * 14.5f),
           sx + (int)lroundf(-fx * 13.5f + ux * 8.0f), sy + (int)lroundf(-fy * 13.5f + uy * 8.0f),
           body);
    sp_line(sx + (int)lroundf(-fx * 13.8f + ux * 1.0f), sy + (int)lroundf(-fy * 13.8f + uy * 1.0f),
            sx + (int)lroundf(-fx * 13.2f + ux * 7.2f), sy + (int)lroundf(-fy * 13.2f + uy * 7.2f),
            stripe);

    /* Tapered shaded fuselage */
    int16_t fuse_dk[8] = {
        (int16_t)(sx + (int)lroundf(fx * 12.5f + ux * 3.4f)), (int16_t)(sy + (int)lroundf(fy * 12.5f + uy * 3.4f)),
        (int16_t)(sx + (int)lroundf(fx * 12.5f - ux * 3.6f)), (int16_t)(sy + (int)lroundf(fy * 12.5f - uy * 3.6f)),
        (int16_t)(sx + (int)lroundf(-fx * 14.0f - ux * 1.6f)), (int16_t)(sy + (int)lroundf(-fy * 14.0f - uy * 1.6f)),
        (int16_t)(sx + (int)lroundf(-fx * 14.0f + ux * 1.6f)), (int16_t)(sy + (int)lroundf(-fy * 14.0f + uy * 1.6f)),
    };
    sp_poly_fill(fuse_dk, 4, dark);

    int16_t fuse[8] = {
        (int16_t)(sx + (int)lroundf(fx * 12.5f + ux * 3.2f)), (int16_t)(sy + (int)lroundf(fy * 12.5f + uy * 3.2f)),
        (int16_t)(sx + (int)lroundf(fx * 12.5f - ux * 1.8f)), (int16_t)(sy + (int)lroundf(fy * 12.5f - uy * 1.8f)),
        (int16_t)(sx + (int)lroundf(-fx * 13.5f - ux * 0.6f)), (int16_t)(sy + (int)lroundf(-fy * 13.5f - uy * 0.6f)),
        (int16_t)(sx + (int)lroundf(-fx * 13.5f + ux * 1.5f)), (int16_t)(sy + (int)lroundf(-fy * 13.5f + uy * 1.5f)),
    };
    sp_poly_fill(fuse, 4, body);

    /* Painted fuselage livery band & warm sunlit dorsal sheen */
    sp_line(sx + (int)lroundf(-fx * 7.5f + ux * 2.0f), sy + (int)lroundf(-fy * 7.5f + uy * 2.0f),
            sx + (int)lroundf(-fx * 7.5f - ux * 2.0f), sy + (int)lroundf(-fy * 7.5f - uy * 2.0f), stripe);
    sp_line(sx + (int)lroundf(fx * 9.0f + ux * 2.8f), sy + (int)lroundf(fy * 9.0f + uy * 2.8f),
            sx + (int)lroundf(-fx * 10.0f + ux * 1.5f), sy + (int)lroundf(-fy * 10.0f + uy * 1.5f), hi);

    /* Aviator leather helmet & gleaming goggles in open cockpit */
    int plx = sx + (int)lroundf(-fx * 2.5f + ux * 3.8f);
    int ply = sy + (int)lroundf(-fy * 2.5f + uy * 3.8f);
    sp_disc(plx, ply, 2, RGB(84, 52, 34));
    sp_px(plx + (int)lroundf(fx * 1.5f), ply + (int)lroundf(fy * 1.5f), RGB(255, 224, 144));

    /* Twin wooden interplane wing struts + cross-bracing wire */
    for (int st = 0; st < 2; st++) {
        float sf = st == 0 ? 0.0f : 4.5f;
        sp_line(sx + (int)lroundf(fx * (sf + 1.0f) + ux * 6.8f), sy + (int)lroundf(fy * (sf + 1.0f) + uy * 6.8f),
                sx + (int)lroundf(fx * sf - ux * 2.2f),          sy + (int)lroundf(fy * sf - uy * 2.2f), wood);
    }

    /* Sculpted Lower & Upper biplane wings with visible vintage ivory wing ribs */
    for (int w = 0; w < 2; w++) {
        float woff = (w == 0) ? 6.8f : -2.2f;
        float wfwd = (w == 0) ? 2.8f : 0.8f;
        float wlen = (w == 0) ? 6.4f : 5.6f;
        int wx0 = sx + (int)lroundf(fx * (wfwd - wlen) + ux * woff);
        int wy0 = sy + (int)lroundf(fy * (wfwd - wlen) + uy * woff);
        int wx1 = sx + (int)lroundf(fx * (wfwd + wlen) + ux * woff);
        int wy1 = sy + (int)lroundf(fy * (wfwd + wlen) + uy * woff);
        int ox = (int)lroundf(ux), oy = (int)lroundf(uy);
        sp_line(wx0 - ox, wy0 - oy, wx1 - ox, wy1 - oy, dark);
        sp_line(wx0,      wy0,      wx1,      wy1,      w == 0 ? body : sp_mix(body, dark, 72));
        sp_line(wx0 + ox, wy0 + oy, wx1 + ox, wy1 + oy, w == 0 ? stripe : hi);
    }

    /* Gleaming brass engine cowling at nose */
    int nosx = sx + (int)lroundf(fx * 11.8f);
    int nosy = sy + (int)lroundf(fy * 11.8f);
    sp_disc(nosx, nosy, 3, dark);
    sp_disc(nosx, nosy, 2, cowl);
    sp_px(nosx + (int)lroundf(ux), nosy + (int)lroundf(uy), RGB(255, 250, 224));

    /* Spinning wooden propeller blur */
    int pcx = sx + (int)lroundf(fx * 15.0f);
    int pcy = sy + (int)lroundf(fy * 15.0f);
    sp_line_add(pcx - (int)lroundf(nx * 7.5f), pcy - (int)lroundf(ny * 7.5f),
                pcx + (int)lroundf(nx * 7.5f), pcy + (int)lroundf(ny * 7.5f), RGB(76, 68, 52));
    float pr = 4.5f + fabsf(sp_sin(t * 46.0f)) * 3.5f;
    sp_line(pcx - (int)lroundf(nx * pr), pcy - (int)lroundf(ny * pr),
            pcx + (int)lroundf(nx * pr), pcy + (int)lroundf(ny * pr), RGB(246, 224, 174));
    sp_disc(pcx, pcy, 1, cowl);

    /* Warm golden muzzle-flash star when firing */
    if (firing) {
        int mfx = sx + (int)lroundf(fx * 17.5f + ux * 1.5f);
        int mfy = sy + (int)lroundf(fy * 17.5f + uy * 1.5f);
        sp_disc_add(mfx, mfy, 5, RGB(140, 78, 18));
        sp_line_add(mfx - 5, mfy, mfx + 5, mfy, SP_GOLD);
        sp_line_add(mfx, mfy - 5, mfx, mfy + 5, SP_GOLD);
        sp_disc(mfx, mfy, 1, RGB(255, 252, 228));
    }
}

static void draw_offscreen_indicator(int my_i, int rv_i)
{
    const plane_t *me = &pl[my_i];
    const plane_t *rv = &pl[rv_i];
    if (rv->dead_t > 0.0f || rv->in_cloud) return;

    int rx, ry;
    if (world_to_screen(rv->x, rv->y, &rx, &ry)) {
        if (rx >= 14 && rx <= SP_W - 14 && ry >= 44 && ry <= SP_H - 36)
            return;                     /* already clearly visible on screen */
    }

    float dx = wrap_dx(me->x, rv->x);
    float dy = rv->y - me->y;
    float dist = sqrtf(dx * dx + dy * dy);
    if (dist < 1.0f) return;

    float ux = dx / dist, uy = dy / dist;
    /* Place chevron on a safe inner ellipse well clear of 42px round corners */
    int ix = SP_W / 2 + (int)lroundf(ux * 92.0f);
    int iy = 144 + (int)lroundf(uy * 90.0f);
    ix = sp_clampi(ix, 26, SP_W - 26);
    iy = sp_clampi(iy, 50, SP_H - 42);

    px_t col = rv_i == 0 ? RGB(255, 74, 88) : RGB(86, 168, 255);
    float ang = atan2f(uy, ux);
    float ca = cosf(ang), sa = sinf(ang);
    int tx = ix + (int)lroundf(ca * 7.0f), ty = iy + (int)lroundf(sa * 7.0f);
    int lx = ix + (int)lroundf(-ca * 4.0f - sa * 5.0f), ly = iy + (int)lroundf(-sa * 4.0f + ca * 5.0f);
    int rxp = ix + (int)lroundf(-ca * 4.0f + sa * 5.0f), ryp = iy + (int)lroundf(-sa * 4.0f - ca * 5.0f);
    sp_tri(tx, ty, lx, ly, rxp, ryp, SP_WHITE);
    sp_tri(tx - (int)lroundf(ca), ty - (int)lroundf(sa), lx, ly, rxp, ryp, col);
}

static void draw(void)
{
    if (!S) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, SP_H / 2, "OUT OF MEMORY", SP_RED);
        return;
    }

    int shx = 0, shy = 0;
    if (shake_t > 0.0f) {
        shx = (int)(sp_sin(anim_t * 68.0f) * 3.0f);
        shy = (int)(sp_cos(anim_t * 59.0f) * 3.0f);
    }
    int cy = sp_clampi((int)lroundf(cam_y) + shy, 0, (int)WORLD_H - SP_H);
    float old_cam_x = cam_x;
    cam_x = wrap_x(cam_x + (float)shx);

    draw_sky_bg(mode_cur, cy);

    /* Background cloud layer */
    draw_cloud_layer(mode_cur, false);

    /* Drifting Zeppelin */
    {
        int zx, zy;
        if (world_to_screen(zep_x, zep_y, &zx, &zy))
            draw_zeppelin_at(zx, zy, mode_cur, anim_t);
    }

    /* Warm creamy wingtip contrail puffs */
    for (int i = 0; i < 2; i++) {
        const plane_t *p = &pl[i];
        if (p->dead_t > 0.0f) continue;
        px_t tc = i == 0 ? RGB(255, 244, 214) : RGB(255, 232, 174);
        for (int k = 1; k < TRAIL_LEN - 1; k++) {
            int i0 = (p->trail_head - k + TRAIL_LEN) % TRAIL_LEN;
            int i1 = (p->trail_head - k - 1 + TRAIL_LEN) % TRAIL_LEN;
            if (!p->trail[i0].active || !p->trail[i1].active) continue;
            if (fabsf(wrap_dx(p->trail[i0].x, p->trail[i1].x)) > 26.0f) continue;
            int x0, y0, x1, y1;
            if (world_to_screen(p->trail[i0].x, p->trail[i0].y, &x0, &y0) &&
                world_to_screen(p->trail[i1].x, p->trail[i1].y, &x1, &y1)) {
                int fade = 195 - k * 11;
                if (fade > 26)
                    sp_line_add(x0, y0, x1, y1, sp_scale(tc, fade));
            }
        }
    }

    /* Biplanes */
    for (int i = 0; i < 2; i++) {
        const plane_t *p = &pl[i];
        if (p->dead_t > 0.0f) continue;
        if (p->inv_t > 0.0f && ((int)(anim_t * 16.0f) & 1)) continue;
        int px, py;
        if (world_to_screen(p->x, p->y, &px, &py))
            draw_biplane_at(px, py, p->ang, i, p->flash_t > 0.0f, p->fire_cd > 0.085f, anim_t);
    }

    /* Foreground misty cloud puffs (gives stealth occlusion when inside a cloud!) */
    draw_cloud_layer(mode_cur, true);

    /* Bright glowing tracer bullets */
    for (int i = 0; i < MAX_BUL; i++) {
        const bullet_t *b = &S->buls[i];
        if (b->life <= 0.0f) continue;
        int x0, y0, x1, y1;
        if (world_to_screen(b->x, b->y, &x0, &y0)) {
            world_to_screen(wrap_x(b->x - b->vx * 0.032f), b->y - b->vy * 0.032f, &x1, &y1);
            px_t col = b->owner == 0 ? SP_GOLD : RGB(144, 224, 255);
            sp_line_add(x1, y1, x0, y0, sp_scale(col, 140));
            sp_line(x1, y1, x0, y0, col);
            sp_disc_add(x0, y0, 2, sp_scale(col, 110));
            sp_disc(x0, y0, 1, SP_WHITE);
        }
    }

    /* Particles (explosions, smoke, muzzle flashes) */
    for (int i = 0; i < MAX_PARTS; i++) {
        const part_t *pt = &S->parts[i];
        if (pt->life <= 0.0f) continue;
        int px, py;
        if (world_to_screen(pt->x, pt->y, &px, &py)) {
            if (pt->add) sp_disc_add(px, py, pt->sz, pt->col);
            else         sp_disc(px, py, pt->sz, pt->col);
        }
    }

    cam_x = old_cam_x;

    int my_i = (mp_role == 1) ? 1 : 0;
    int rv_i = 1 - my_i;
    draw_offscreen_indicator(my_i, rv_i);

    /* Top HUD (safe from 42px round corners; use separate buffers, not triple sp_fmt!) */
    char p1_s[16], p2_s[16];
    snprintf(p1_s, sizeof p1_s, "%d", pl[0].kills);
    snprintf(p2_s, sizeof p2_s, "%d", pl[1].kills);
    sp_hud_row("P1", p1_s, "P2", p2_s, "GOAL", "5");

    /* Bottom-center compact cockpit status strip (x = 43..197, y = 248..264, 100% corner-safe!) */
    const int sx0 = 43, sy0 = 248, sw = 154, sh = 16;
    sp_rrect(sx0, sy0, sw, sh, 5, sp_scale(sp_th.bg, 215));
    sp_rrect_frame(sx0, sy0, sw, sh, 5, sp_th.dim);

    /* HP pips */
    for (int h = 0; h < MAX_HP; h++) {
        px_t hc = (h < pl[my_i].hp) ? (my_i == 0 ? RGB(244, 64, 78) : RGB(68, 158, 255)) : RGB(44, 52, 68);
        sp_disc(sx0 + 11 + h * 11, sy0 + 8, 3, hc);
        if (h < pl[my_i].hp) sp_px(sx0 + 10 + h * 11, sy0 + 7, SP_WHITE);
    }

    /* Gun heat bar */
    sp_text(SP_F_S, sx0 + 44, sy0 + 3, "GUN", pl[my_i].over_t > 0.0f ? SP_RED : SP_MUTED);
    sp_bar(sx0 + 70, sy0 + 5, 28, 6, pl[my_i].heat, pl[my_i].over_t > 0.0f ? SP_RED : SP_ORANGE);

    /* Ace Loop ready/cooldown bar */
    float loop_rdy = 1.0f - sp_clampf(pl[my_i].loop_cd / 2.20f, 0.0f, 1.0f);
    sp_text(SP_F_S, sx0 + 103, sy0 + 3, "LP", loop_rdy >= 0.99f ? SP_GOLD : SP_MUTED);
    sp_bar(sx0 + 120, sy0 + 5, 30, 6, loop_rdy, loop_rdy >= 0.99f ? SP_GOLD : sp_th.accent);

    /* Stall / Stealth / Victory banners */
    if (winner != 0) {
        bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
        const char *msg = i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
        sp_banner(SP_W / 2, 114, msg, i_won ? SP_GOLD : SP_RED);
    } else if (collide_t > 0.0f) {
        sp_banner(SP_W / 2, 54, "MID-AIR CRASH!", ((int)(anim_t * 10.0f) & 1) ? SP_RED : SP_GOLD);
    } else if (pl[my_i].stall && pl[my_i].dead_t <= 0.0f) {
        sp_banner(SP_W / 2, 54, "STALL! MAYDAY!", ((int)(anim_t * 10.0f) & 1) ? SP_RED : SP_GOLD);
    } else if (pl[my_i].in_cloud && pl[my_i].dead_t <= 0.0f) {
        sp_text_c(SP_F_S, SP_W / 2, 46, "CLOUD COVER", RGB(255, 246, 224));
    }
}

/* ---- score & verdict -------------------------------------------------------- */
static int32_t score(void)
{
    int my_i = (mp_role == 1) ? 1 : 0;
    bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
    return (int32_t)(pl[my_i].kills * 200 + (i_won ? 500 : 0) + pl[my_i].hp * 50);
}

static const char *verdict(void)
{
    if (mp_role >= 0) {
        bool i_won = (winner == mp_role + 1);
        return i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
    }
    return winner == 1 ? "ACE OF THE SKIES!" : "SHOT DOWN!";
}

/* ---- palettes, launcher icon, boot mascot & MML music ----------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 244, 184, 76 },  { 255, 242, 206 }, { 16, 26, 44 }, { 32, 48, 72 } },    /* ALPS: warm golden sky */
    { { 255, 138, 62 },  { 255, 228, 178 }, { 34, 14, 24 }, { 62, 24, 34 } },    /* SUNSET: Adriatic dusk */
    { { 236, 186, 86 },  { 255, 238, 194 }, { 10, 12, 26 }, { 22, 26, 48 } },    /* NIGHT: warm amber moon */
};

/* Launcher card icon strictly clipped inside [cx-99..cx+99, cy-49..cy+49] */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;

    const int x0 = cx - 99, y0 = cy - 49, w = 198, h = 98;
    const int x1 = x0 + w - 1, by = y0 + h - 1;

    if (m == 0) {
        /* ALPS: warm golden afternoon sky, sunbeams, hot-air balloon, ochre-gold peaks & village */
        sp_vgrad(x0, y0, w, 40, RGB(42, 114, 196), RGB(104, 178, 224));
        sp_vgrad(x0, y0 + 40, w, h - 40, RGB(104, 178, 224), RGB(248, 224, 174));
        /* Diagonal warm sunbeams from top-left sun */
        for (int r = 0; r < 3; r++) {
            int ex = x0 + 62 + r * 36;
            sp_line_add(x0 + 24, y0 + 16, ex, by - 14, RGB(14, 12, 6));
            sp_line_add(x0 + 26, y0 + 16, ex + 4, by - 14, RGB(10, 9, 4));
        }
        sp_disc_add(x0 + 24, y0 + 16, 17, RGB(50, 42, 16));
        sp_disc(x0 + 24, y0 + 16, 8, RGB(255, 244, 190));

        /* Distant warm cloud bank & striped hot-air balloon */
        int gy = by - 12;
        sp_ellipse(x0 + 46, gy - 26, 28, 9, RGB(252, 242, 218));
        sp_ellipse(x0 + 148, gy - 28, 30, 10, RGB(252, 242, 218));
        draw_hot_air_balloon(x0 + 174, y0 + 26, 0, 0, t);

        /* Warm sunlit alpine peaks strictly inside [x0..x1, y0..by] */
        sp_tri(x0, gy, x0 + 40, gy, x0 + 40, gy - 36, RGB(196, 174, 156));
        sp_tri(x0 + 40, gy, x0 + 82, gy, x0 + 40, gy - 36, RGB(122, 134, 166));
        sp_tri(x0 + 30, gy - 22, x0 + 40, gy - 24, x0 + 40, gy - 36, RGB(255, 248, 230));

        sp_tri(x0 + 58, gy, x0 + 106, gy, x0 + 106, gy - 42, RGB(196, 174, 156));
        sp_tri(x0 + 106, gy, x0 + 156, gy, x0 + 106, gy - 42, RGB(122, 134, 166));
        sp_tri(x0 + 94, gy - 26, x0 + 106, gy - 28, x0 + 106, gy - 42, RGB(255, 248, 230));
        sp_tri(x0 + 106, gy - 28, x0 + 116, gy - 24, x0 + 106, gy - 42, RGB(214, 212, 228));

        sp_tri(x0 + 132, gy, x0 + 168, gy, x0 + 168, gy - 32, RGB(196, 174, 156));
        sp_tri(x0 + 168, gy, x1, gy, x0 + 168, gy - 32, RGB(122, 134, 166));
        sp_tri(x0 + 159, gy - 20, x0 + 168, gy - 22, x0 + 168, gy - 32, RGB(255, 248, 230));

        /* Sunlit alpine valley meadow + miniature cottages, church steeple & spinning windmill */
        sp_vgrad(x0, gy, w, by - gy + 1, RGB(108, 168, 82), RGB(56, 112, 56));
        sp_fill(x0, gy + 5, w, 3, RGB(82, 172, 222));
        int c1x = x0 + 28, c2x = x0 + 148;
        sp_fill(c1x - 5, gy - 6, 10, 7, RGB(248, 236, 210));
        sp_tri(c1x - 6, gy - 6, c1x + 6, gy - 6, c1x, gy - 12, RGB(204, 64, 50));
        sp_fill(c2x - 5, gy - 6, 10, 7, RGB(248, 236, 210));
        sp_tri(c2x - 6, gy - 6, c2x + 6, gy - 6, c2x, gy - 12, RGB(204, 64, 50));
        int chx = x0 + 46;
        sp_fill(chx - 2, gy - 14, 5, 15, RGB(250, 244, 232));
        sp_tri(chx - 3, gy - 14, chx + 3, gy - 14, chx, gy - 22, RGB(184, 54, 48));
        int wmx = x0 + 172, wmy = gy - 12;
        sp_tri(wmx - 4, gy + 1, wmx + 4, gy + 1, wmx, gy - 14, RGB(178, 126, 76));
        for (int b = 0; b < 4; b++) {
            float a = t * 1.5f + (float)b * (SP_PI * 0.5f);
            sp_line(wmx, wmy, wmx + (int)lroundf(cosf(a) * 8.0f), wmy + (int)lroundf(sinf(a) * 8.0f), RGB(248, 240, 218));
        }
    } else if (m == 1) {
        /* SUNSET: rich Adriatic dusk, sea cliff lighthouse, hot-air balloon & sailboat */
        sp_vgrad(x0, y0, w, 40, RGB(58, 24, 76), RGB(204, 72, 78));
        sp_vgrad(x0, y0 + 40, w, h - 40, RGB(204, 72, 78), RGB(255, 206, 110));
        int gy = by - 14;
        sp_disc_add(cx, gy - 8, 26, RGB(70, 34, 10));
        sp_disc(cx, gy - 8, 13, RGB(255, 226, 132));
        sp_disc(cx, gy - 9, 8, RGB(255, 248, 204));
        draw_hot_air_balloon(x0 + 26, y0 + 24, 0, 1, t);
        sp_tri(x0, gy, x0 + 44, gy - 24, x0 + 90, gy, RGB(104, 42, 66));
        sp_tri(x0 + 114, gy, x0 + 162, gy - 26, x1, gy, RGB(68, 26, 48));
        int lx = x0 + 166, ly = gy - 22;
        float sw = sp_sin(t * 1.1f);
        int bx_end = sp_clampi(lx - 42 + (int)(sw * 18.0f), x0 + 6, x1 - 6);
        int by_end = sp_clampi(ly - 22 + (int)(sw * 8.0f), y0 + 4, gy - 4);
        for (int r = -3; r <= 3; r += 2)
            sp_line_add(lx, ly - 10, bx_end, by_end + r, RGB(28, 20, 10));
        sp_fill(lx - 2, ly - 10, 5, 12, RGB(246, 232, 212));
        sp_fill(lx - 2, ly - 7,  5, 2, RGB(204, 48, 52));
        sp_fill(lx - 2, ly - 3,  5, 2, RGB(204, 48, 52));
        sp_fill(lx - 1, ly - 12, 3, 2, SP_GOLD);
        sp_vgrad(x0, gy, w, by - gy + 1, RGB(46, 48, 86), RGB(22, 28, 58));
        for (int y = gy + 2; y <= by - 1; y += 3) {
            int rw = 36 - (y - gy) * 2;
            if (rw > 6) sp_fill(cx - rw / 2, y, rw, 1, RGB(255, 206, 114));
        }
        int sbx = x0 + 54;
        sp_line(sbx - 4, gy + 5, sbx + 4, gy + 5, RGB(34, 18, 30));
        sp_tri(sbx, gy + 4, sbx, gy - 4, sbx + 4, gy + 4, RGB(252, 226, 184));
    } else {
        /* NIGHT: warm golden harvest moon, amber searchlight, cathedral & glowing town */
        sp_vgrad(x0, y0, w, h, RGB(10, 12, 32), RGB(54, 44, 78));
        for (int i = 0; i < 18; i++) {
            int sx = x0 + 6 + (int)((sp_hash((uint32_t)i * 19u) % 186u));
            int sy = y0 + 4 + (int)((sp_hash((uint32_t)i * 37u) % 52u));
            sp_px(sx, sy, (i % 3 == 0) ? RGB(255, 224, 158) : RGB(224, 232, 255));
        }
        sp_disc_add(x0 + 28, y0 + 18, 17, RGB(34, 28, 18));
        sp_disc(x0 + 28, y0 + 18, 9, RGB(255, 238, 192));
        sp_disc(x0 + 25, y0 + 17, 2, RGB(214, 196, 154));
        sp_disc(x0 + 31, y0 + 20, 2, RGB(214, 196, 154));
        /* Warm golden searchlight beam clipped strictly to icon bounds */
        int lx = cx - 56, ly = by;
        int tx = lx + (int)lroundf(sp_sin(t * 1.1f) * 32.0f);
        for (int d = -6; d <= 6; d += 2)
            sp_line_add(lx, ly, sp_clampi(tx + d, x0 + 4, x1 - 4), y0 + 3, RGB(20, 16, 8));
        int gy = by - 10;
        sp_fill(x0, gy, w, by - gy + 1, RGB(14, 14, 28));
        sp_fill(x0 + 10, gy - 12, 26, 14, RGB(18, 18, 34));
        sp_tri(x0 + 9, gy - 12, x0 + 37, gy - 12, x0 + 23, gy - 20, RGB(18, 18, 34));
        sp_fill(x0 + 132, gy - 16, 34, 18, RGB(18, 18, 34));
        sp_tri(x0 + 144, gy - 16, x0 + 154, gy - 16, x0 + 149, gy - 34, RGB(18, 18, 34));
        for (int wx = 0; wx < 5; wx++) {
            sp_fill(x0 + 16 + wx * 4, gy - 8 + (wx & 1) * 3, 2, 2, RGB(255, 206, 86));
            sp_fill(x0 + 136 + wx * 6, gy - 10 + (wx & 1) * 4, 2, 2, RGB(255, 196, 78));
        }
    }

    /* Grand vintage canvas Zeppelin cruising cleanly high in upper-center sky */
    int zx = cx + (int)lroundf(sp_sin(t * 0.52f) * 14.0f);
    int zy = cy - 26 + (int)lroundf(sp_cos(t * 0.85f) * 2.0f);
    draw_zeppelin_at(zx, zy, m, t);

    /* Warm sunlit cumulus cloud tucked cleanly in left-mid sky */
    px_t chi  = m == 0 ? RGB(255, 252, 236) : (m == 1 ? RGB(255, 232, 178) : RGB(188, 178, 172));
    px_t ctop = m == 0 ? RGB(255, 242, 218) : (m == 1 ? RGB(255, 194, 138) : RGB(122, 118, 146));
    px_t cbot = m == 0 ? RGB(194, 176, 188) : (m == 1 ? RGB(134, 60, 86)   : RGB(54, 54, 86));
    int clx = cx - 58 + (int)lroundf(sp_sin(t * 0.38f) * 6.0f);
    int cly = cy + 6;
    sp_ellipse(clx, cly + 3, 21, 7, cbot);
    sp_ellipse(clx - 7, cly - 1, 12, 6, ctop);
    sp_ellipse(clx + 6, cly, 13, 5, ctop);
    sp_ellipse(clx - 7, cly - 3, 8, 3, chi);

    /* Wide shared dogfight pursuit loop cleanly BELOW the Zeppelin & ABOVE the valley!
     * P1 (Crimson) chases P2 (Prussian Blue) along a smooth banked ellipse, firing tracers! */
    float a1 = t * 1.45f;
    float a2 = a1 + 0.62f;
    const float rx = 56.0f, ry = 13.0f, oy_loop = (float)(cy + 8);
    float p1x = (float)cx + cosf(a1) * rx;
    float p1y = oy_loop   + sinf(a1) * ry;
    float ang1 = atan2f(cosf(a1) * ry, -sinf(a1) * rx);

    float p2x = (float)cx + cosf(a2) * rx;
    float p2y = oy_loop   + sinf(a2) * ry;
    float ang2 = atan2f(cosf(a2) * ry, -sinf(a2) * rx);

    /* Soft contrail dots behind both biplanes */
    for (int k = 1; k <= 3; k++) {
        float ca1 = a1 - (float)k * 0.14f;
        float ca2 = a2 - (float)k * 0.14f;
        sp_disc(sp_clampi((int)lroundf((float)cx + cosf(ca1) * rx), x0 + 4, x1 - 4),
                sp_clampi((int)lroundf(oy_loop   + sinf(ca1) * ry), y0 + 4, by - 4),
                2 - k / 3, chi);
        sp_disc(sp_clampi((int)lroundf((float)cx + cosf(ca2) * rx), x0 + 4, x1 - 4),
                sp_clampi((int)lroundf(oy_loop   + sinf(ca2) * ry), y0 + 4, by - 4),
                2 - k / 3, chi);
    }

    /* Crisp tracer streak flying ahead of P1 toward P2 along the pursuit tangent */
    float burst = fmodf(t * 2.2f, 1.0f);
    if (burst < 0.68f) {
        float td = 14.0f + burst * 28.0f;
        float f1x = cosf(ang1), f1y = sinf(ang1);
        int tx0 = sp_clampi((int)lroundf(p1x + f1x * td), x0 + 3, x1 - 3);
        int ty0 = sp_clampi((int)lroundf(p1y + f1y * td), y0 + 3, by - 3);
        int tx1 = sp_clampi((int)lroundf(p1x + f1x * (td + 10.0f)), x0 + 3, x1 - 3);
        int ty1 = sp_clampi((int)lroundf(p1y + f1y * (td + 10.0f)), y0 + 3, by - 3);
        sp_line(tx0, ty0, tx1, ty1, SP_GOLD);
        sp_disc(tx1, ty1, 1, SP_WHITE);
    }

    draw_biplane_at(sp_clampi((int)lroundf(p2x), x0 + 18, x1 - 18),
                    sp_clampi((int)lroundf(p2y), y0 + 14, by - 14), ang2, 1, false, false, t);
    draw_biplane_at(sp_clampi((int)lroundf(p1x), x0 + 18, x1 - 18),
                    sp_clampi((int)lroundf(p1y), y0 + 14, by - 14), ang1, 0, false, (burst < 0.16f), t);
}

/* Boot parade mascot: Crimson Red Baron biplane flying right (fixed RGB only!) */
static void mascot(int x, int y, float t)
{
    int cy = y - 24 + (int)lroundf(sp_sin(t * 4.0f) * 3.5f);

    /* Puffing white contrail dots behind tail */
    for (int k = 1; k <= 3; k++) {
        int px = x - 16 - k * 6;
        int py = cy + (int)lroundf(sp_sin(t * 6.0f - (float)k) * 2.0f);
        sp_disc(px, py, 3 - k / 2, RGB(236, 242, 250));
    }

    draw_biplane_at(x, cy, 0.0f, 0, false, false, t);
}

/* Heroic WWI sky-march fanfare: 16 bars, exact 64.00 quarter notes per voice */
static const sp_song_t song = {
    .bpm = 136, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 9 },
    .ch = {
        /* Voice 0: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o5 g4 e g >c4< g4 | a >c< b a g4 r4 | f4 d f a4 f4 | e g f e d4 r4 |"
        " g4 e g >c4 d4 | e4 c4 <a4 r4 | >d4 c< b a g a b | >c4< g4 >c4 r4 |"
        " o5 e4 e f g4 e4 | f4 f g a4 f4 | d4 d e f4 a4 | g f e d g4 r4 |"
        " >c4< g4 e4 g4 | a4 f4 d4 f4 | g4 e c d4 g4 | c4 r4 c4 r4",
        /* Voice 1: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o3 c r g r e r g r | f r >c< r c r g r | d r a r f r a r | c r g r g r d r |"
        " c r g r e r g r | a r >e< r f r >c< r | d r a r g r >d< r | c r g r c r g r |"
        " c r g r c r g r | f r >c< r f r >c< r | d r a r d r a r | g r >d< r g f e d |"
        " c r g r c r g r | f r >c< r d r a r | g r >d< r g r <g> r | c r g r c4 r4",
    },
};

const sp_game_t game_baron = {
    .name = "BARON SKIES", .sub = "BIPLANE CLOUD DOGFIGHT",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: PITCH & TURN 360", "B: MACHINE GUN   A: ACE LOOP", "FIRST TO 5 KILLS WINS SKIES" },
    .unit = " PTS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "ALPS", "SUNSET", "NIGHT" },
    .start_mp = start_mp, .update_mp = update_mp,
};
