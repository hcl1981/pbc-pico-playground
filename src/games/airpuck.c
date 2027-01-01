/* airpuck.c -- AIR PUCK: TABLETOP AIR HOCKEY & PING-PONG DUEL.
 *
 * Tactile 2-player USB-C Link (and 1P vs CPU) vertical tabletop puck duel where
 * each player ALWAYS plays from the bottom of their own screen:
 *   0 ARCADE -- Classic commercial off-white air-jet hockey table & plastic mallets
 *   1 STEEL  -- Brushed stainless steel rink, riveted rails & plasma energy puck
 *   2 PING   -- Tournament blue ping-pong table, mesh net, paddles & arcing ball
 */
#include "../sp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Perfectly symmetric table coordinates (clear of 42px round screen corners!)
 * Outer frame: x = 18..221 (18+221 = 239), y = 48..258 (48+258 = 306)
 * Inner deck:  x = 26..213 (26+213 = 239), y = 56..250 (56+250 = 306) */
#define OX0         18
#define OY0         48
#define OX1         221
#define OY1         258

#define TX0         26
#define TY0         56
#define TX1         213
#define TY1         250
#define TW          (TX1 - TX0 + 1)     /* 188 */
#define TH          (TY1 - TY0 + 1)     /* 195 */
#define TCX         119.5f
#define TCY         153.0f

/* Recessed goal slot: 84px wide (78..161, symmetric: 78+161 = 239) */
#define GX0         78
#define GX1         161
#define GW          (GX1 - GX0 + 1)     /* 84 */

#define GOAL_LIMIT  7
#define MALLET_R    14.0f
#define MAX_PUCK_V  385.0f
#define MAX_SPARKS  40
#define TRAIL_N     10

typedef struct {
    float x, y, vx, vy;
    float smash_t;                      /* active Power Smash burst (>0) */
    float smash_cd;                     /* cooldown (0.55s) */
    float sm_dx, sm_dy;                 /* locked lunge direction */
    int score;
    float ai_t;
    float ai_off;
} mallet_t;

typedef struct {
    float x, y, vx, vy;
    float tx[TRAIL_N], ty[TRAIL_N];
    int t_head;
    float t_acc;
    float stuck_t;
} puck_t;

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t add;
} spark_t;

typedef struct {
    mallet_t m[2];
    puck_t pk;
    spark_t spk[MAX_SPARKS];
    float goal_pause;                   /* celebration pause before face-off */
    int last_scorer;                    /* 0 = P1, 1 = P2, -1 = initial serve */
    float goal_led_t[2];                /* top/bottom goal LED flash timers */
    float rail_flash_t;                 /* bright rail impact flash */
    float rail_fx, rail_fy;
    float bounce_ring_t;                /* ping-pong ball bounce ripple */
    float bounce_rx, bounce_ry;
} table_t;

/* Compact static state (< 64 bytes; arena holds table_t) */
static table_t *T;
static int mode_cur;
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host(P1), 1 Join(P2) */
static int winner;                      /* 0 none, 1 P1, 2 P2 */
static float anim_t;
static float over_t;
static float shake_t;

static float puck_radius(void)
{
    return mode_cur == 2 ? 6.0f : 8.0f;
}

static float mallet_radius(void)
{
    return mode_cur == 2 ? 13.0f : MALLET_R;
}

/* ---- view transform (always puts the local player at the BOTTOM!) ----------- */
static bool flip_view(void) { return mp_role == 1; }

static float vx_to_scr(float x) { return flip_view() ? ((float)(SP_W - 1) - x) : x; }
static float vy_to_scr(float y) { return flip_view() ? ((float)(TY0 + TY1) - y) : y; }

/* ---- sparks ----------------------------------------------------------------- */
static void spawn_sparks(float x, float y, int n, float spd_lo, float spd_hi, px_t c1, px_t c2, uint8_t add)
{
    int made = 0;
    for (int i = 0; i < MAX_SPARKS && made < n; i++) {
        if (T->spk[i].life <= 0.0f) {
            float a = sp_rndf() * SP_TAU;
            float s = spd_lo + sp_rndf() * (spd_hi - spd_lo);
            float life = 0.16f + sp_rndf() * 0.28f;
            T->spk[i] = (spark_t){
                x, y, cosf(a) * s, sinf(a) * s,
                life, life, (made & 1) ? c2 : c1, add
            };
            made++;
        }
    }
}

/* ---- serve / face-off setup ------------------------------------------------- */
static void reset_faceoff(int serve_to)
{
    T->m[0].x = TCX; T->m[0].y = (float)TY1 - 28.0f;
    T->m[0].vx = 0.0f; T->m[0].vy = 0.0f;
    T->m[0].smash_t = 0.0f;
    T->m[1].x = TCX; T->m[1].y = (float)TY0 + 28.0f;
    T->m[1].vx = 0.0f; T->m[1].vy = 0.0f;
    T->m[1].smash_t = 0.0f;

    T->pk.x = TCX;
    if (serve_to == 0)      T->pk.y = TCY + 26.0f;
    else if (serve_to == 1) T->pk.y = TCY - 26.0f;
    else                    T->pk.y = TCY;

    /* Gentle initial face-off roll so action begins crisply */
    float ang = (sp_rndf() - 0.5f) * 1.1f;
    float dir = (serve_to == 0) ? 1.0f : (serve_to == 1 ? -1.0f : (sp_rnd(2) ? 1.0f : -1.0f));
    T->pk.vx = sp_sin(ang) * 42.0f;
    T->pk.vy = dir * 32.0f;
    T->pk.stuck_t = 0.0f;
    for (int i = 0; i < TRAIL_N; i++) {
        T->pk.tx[i] = T->pk.x;
        T->pk.ty[i] = T->pk.y;
    }
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    mode_cur = sp_clampi(mode, 0, 2);
    mp_role = role;
    T = (table_t *)sp_alloc(sizeof *T);
    if (!T) return;
    T->last_scorer = -1;
    T->goal_pause = 0.45f;
    reset_faceoff(-1);
    winner = 0;
    anim_t = 0.0f;
    over_t = 0.0f;
    shake_t = 0.0f;
}

static void start(int mode)
{
    start_mp(mode, -1, 1u);
}

/* ---- smart, fun deterministic CPU (canonical top-half P2) ------------------- */
static void compute_ai(float dt, float *out_dx, float *out_dy, bool *out_smash)
{
    mallet_t *ai = &T->m[1];
    const puck_t *pk = &T->pk;
    *out_dx = 0.0f;
    *out_dy = 0.0f;
    *out_smash = false;

    ai->ai_t -= dt;
    if (ai->ai_t <= 0.0f) {
        ai->ai_t = 0.55f + sp_rndf() * 0.65f;
        ai->ai_off = (sp_rndf() - 0.5f) * 14.0f;
    }

    float tx = TCX + ai->ai_off * 0.5f;
    float ty = (float)TY0 + 26.0f;

    if (pk->y < TCY + 6.0f) {
        /* Puck in or entering CPU's half: intercept & strike! */
        if (pk->y > ai->y - 4.0f) {
            tx = sp_clampf(pk->x + pk->vx * 0.09f + ai->ai_off * 0.35f, (float)TX0 + 18.0f, (float)TX1 - 18.0f);
            ty = sp_clampf(pk->y - 10.0f, (float)TY0 + 16.0f, TCY - 16.0f);
            float dx = pk->x - ai->x, dy = pk->y - ai->y;
            if (ai->smash_cd <= 0.0f && dy > 6.0f && dy < 38.0f && fabsf(dx) < 20.0f && pk->vy <= 60.0f)
                *out_smash = true;
        } else {
            /* Puck slipped behind CPU -> recover back toward goal crease cleanly */
            tx = sp_clampf(pk->x + (pk->x < TCX ? 18.0f : -18.0f), (float)GX0 + 8.0f, (float)GX1 - 8.0f);
            ty = (float)TY0 + 18.0f;
        }
    } else if (pk->vy < -40.0f) {
        /* Predict incoming shot's X arrival near goal line */
        float t_arr = sp_clampf((pk->y - ((float)TY0 + 28.0f)) / (-pk->vy), 0.0f, 0.75f);
        float px = pk->x + pk->vx * t_arr;
        /* Single wall reflection preview */
        if (px < (float)TX0 + 8.0f) px = 2.0f * ((float)TX0 + 8.0f) - px;
        if (px > (float)TX1 - 8.0f) px = 2.0f * ((float)TX1 - 8.0f) - px;
        tx = sp_clampf(px + ai->ai_off * 0.45f, (float)GX0 - 8.0f, (float)GX1 + 8.0f);
        ty = (float)TY0 + 26.0f;
    }

    float ex = tx - ai->x, ey = ty - ai->y;
    if (fabsf(ex) > 4.0f) *out_dx = ex > 0.0f ? 1.0f : -1.0f;
    if (fabsf(ey) > 4.0f) *out_dy = ey > 0.0f ? 1.0f : -1.0f;
}

/* ---- mallet movement & physics sub-step ------------------------------------- */
static void step_mallet_timers(int idx, float move_x, float move_y, bool smash_btn, float dt)
{
    mallet_t *m = &T->m[idx];
    if (m->smash_cd > 0.0f) m->smash_cd -= dt;
    if (m->smash_t > 0.0f) m->smash_t -= dt;

    if (smash_btn && m->smash_cd <= 0.0f && m->smash_t <= 0.0f) {
        m->smash_t = 0.16f;
        m->smash_cd = 0.55f;
        float lx = move_x, ly = move_y;
        if (lx == 0.0f && ly == 0.0f) {
            /* Default lunge straight toward center line */
            ly = (idx == 0) ? -1.0f : 1.0f;
        }
        float len = sqrtf(lx * lx + ly * ly);
        m->sm_dx = lx / len;
        m->sm_dy = ly / len;
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_sweep(260, 620, 60);
    }
}

static void step_mallet_pos(int idx, float move_x, float move_y, float sdt)
{
    mallet_t *m = &T->m[idx];
    float mr = mallet_radius();
    float tvx, tvy;

    if (m->smash_t > 0.0f) {
        tvx = m->sm_dx * 340.0f;
        tvy = m->sm_dy * 340.0f;
        m->vx = tvx;
        m->vy = tvy;
    } else {
        float len = sqrtf(move_x * move_x + move_y * move_y);
        float max_spd = (idx == 1 && mp_role < 0) ? 160.0f : 184.0f;
        if (len > 0.01f) {
            tvx = (move_x / len) * max_spd;
            tvy = (move_y / len) * max_spd;
        } else {
            tvx = 0.0f;
            tvy = 0.0f;
        }
        float k = sp_clampf(sdt * 22.0f, 0.0f, 1.0f);
        m->vx = sp_lerp(m->vx, tvx, k);
        m->vy = sp_lerp(m->vy, tvy, k);
    }

    float ox = m->x, oy = m->y;
    m->x += m->vx * sdt;
    m->y += m->vy * sdt;

    float min_x = (float)TX0 + mr + 1.0f;
    float max_x = (float)TX1 - mr - 1.0f;
    float min_y = (idx == 0) ? (TCY + mr + 2.0f) : ((float)TY0 + mr + 1.0f);
    float max_y = (idx == 0) ? ((float)TY1 - mr - 1.0f) : (TCY - mr - 2.0f);
    m->x = sp_clampf(m->x, min_x, max_x);
    m->y = sp_clampf(m->y, min_y, max_y);

    /* True realized velocity after table boundary clamp */
    if (sdt > 0.0001f) {
        m->vx = (m->x - ox) / sdt;
        m->vy = (m->y - oy) / sdt;
    }
}

static void collide_goal_post(puck_t *pk, float px, float py, float pr)
{
    float dx = pk->x - px, dy = pk->y - py;
    float min_d = pr + 3.0f;
    float d2 = dx * dx + dy * dy;
    if (d2 < min_d * min_d && d2 > 0.001f) {
        float d = sqrtf(d2);
        float nx = dx / d, ny = dy / d;
        pk->x = px + nx * (min_d + 0.2f);
        pk->y = py + ny * (min_d + 0.2f);
        float vn = pk->vx * nx + pk->vy * ny;
        if (vn < 0.0f) {
            pk->vx -= 1.90f * vn * nx;
            pk->vy -= 1.90f * vn * ny;
            spawn_sparks(px, py, 5, 40.0f, 110.0f, SP_WHITE, SP_GOLD, 1);
            sp_tone(880, 22);
        }
    }
}

static void score_goal(int scorer)
{
    T->m[scorer].score++;
    T->last_scorer = scorer;
    T->goal_pause = 1.08f;
    T->goal_led_t[1 - scorer] = 1.15f;
    shake_t = 0.26f;

    float gy = (scorer == 0) ? (float)TY0 + 4.0f : (float)TY1 - 4.0f;
    px_t c1 = scorer == 0 ? RGB(64, 184, 255) : RGB(255, 86, 104);
    spawn_sparks(sp_clampf(T->pk.x, (float)GX0 + 8.0f, (float)GX1 - 8.0f), gy,
                 22, 48.0f, 165.0f, c1, SP_GOLD, 1);

    if (T->m[scorer].score >= GOAL_LIMIT && winner == 0) {
        winner = scorer + 1;
        over_t = 1.75f;
        bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
        if (i_won) sp_sfx_win(); else sp_sfx_bad();
    } else {
        bool my_goal = (mp_role < 0) ? (scorer == 0) : (scorer == mp_role);
        if (my_goal) sp_sfx_pick(); else sp_sfx_bad();
    }
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!T) return false;
    anim_t += dt;
    if (shake_t > 0.0f) shake_t -= dt;
    if (T->rail_flash_t > 0.0f) T->rail_flash_t -= dt;
    if (T->bounce_ring_t > 0.0f) T->bounce_ring_t -= dt;
    for (int i = 0; i < 2; i++)
        if (T->goal_led_t[i] > 0.0f) T->goal_led_t[i] -= dt;

    /* Sparks */
    for (int i = 0; i < MAX_SPARKS; i++) {
        spark_t *s = &T->spk[i];
        if (s->life > 0.0f) {
            s->life -= dt;
            s->x += s->vx * dt;
            s->y += s->vy * dt;
            s->vx *= expf(-4.5f * dt);
            s->vy *= expf(-4.5f * dt);
        }
    }

    if (winner != 0) {
        over_t -= dt;
        return over_t > 0.0f;
    }

    /* Resolve canonical movement inputs for P1 (bottom) and P2 (top, flipped for 2P) */
    float m1x = (float)p1->dx, m1y = (float)p1->dy;
    if (m1x == 0.0f) {
        if (p1->held & SP_LEFT) m1x = -1.0f;
        else if (p1->held & SP_RIGHT) m1x = 1.0f;
    }
    if (m1y == 0.0f) {
        if (p1->held & SP_UP) m1y = -1.0f;
        else if (p1->held & SP_DOWN) m1y = 1.0f;
    }
    bool sm1 = (p1->pressed & (SP_B | SP_A)) != 0;

    float m2x = 0.0f, m2y = 0.0f;
    bool sm2 = false;
    if (mp_role < 0) {
        compute_ai(dt, &m2x, &m2y, &sm2);
    } else {
        /* P2 sees their own mallet at the bottom of their screen -> invert stick axes! */
        float rx = (float)p2->dx, ry = (float)p2->dy;
        if (rx == 0.0f) {
            if (p2->held & SP_LEFT) rx = -1.0f;
            else if (p2->held & SP_RIGHT) rx = 1.0f;
        }
        if (ry == 0.0f) {
            if (p2->held & SP_UP) ry = -1.0f;
            else if (p2->held & SP_DOWN) ry = 1.0f;
        }
        m2x = -rx;
        m2y = -ry;
        sm2 = (p2->pressed & (SP_B | SP_A)) != 0;
    }

    /* Brief face-off pause after a goal */
    if (T->goal_pause > 0.0f) {
        T->goal_pause -= dt;
        if (T->goal_pause <= 0.0f)
            reset_faceoff(T->last_scorer == 0 ? 1 : (T->last_scorer == 1 ? 0 : -1));
        return true;
    }

    step_mallet_timers(0, m1x, m1y, sm1, dt);
    step_mallet_timers(1, m2x, m2y, sm2, dt);

    /* 4 physics sub-steps per frame for rock-solid elastic collisions */
    const int SUB = 4;
    float sdt = dt / (float)SUB;
    float pr = puck_radius();
    float mr = mallet_radius();
    puck_t *pk = &T->pk;

    for (int sub = 0; sub < SUB; sub++) {
        step_mallet_pos(0, m1x, m1y, sdt);
        step_mallet_pos(1, m2x, m2y, sdt);

        float prev_y = pk->y;
        pk->x += pk->vx * sdt;
        pk->y += pk->vy * sdt;

        /* Air-cushion gentle glide friction */
        float fric = expf((mode_cur == 2 ? -0.10f : -0.18f) * sdt);
        pk->vx *= fric;
        pk->vy *= fric;

        /* Ping-pong table bounce ripple near y = TCY +/- 56 */
        if (mode_cur == 2) {
            float b_top = TCY - 56.0f, b_bot = TCY + 56.0f;
            if ((prev_y < b_bot && pk->y >= b_bot) || (prev_y > b_top && pk->y <= b_top)) {
                T->bounce_ring_t = 0.22f;
                T->bounce_rx = pk->x;
                T->bounce_ry = pk->y;
                sp_tone(920, 12);
            }
        }

        /* Elastic circle-circle mallet-puck collisions */
        for (int i = 0; i < 2; i++) {
            mallet_t *m = &T->m[i];
            float dx = pk->x - m->x;
            float dy = pk->y - m->y;
            float min_d = mr + pr;
            float d2 = dx * dx + dy * dy;
            if (d2 < min_d * min_d) {
                float d = sqrtf(d2);
                float nx, ny;
                if (d < 0.01f) { nx = 0.0f; ny = (i == 0) ? -1.0f : 1.0f; }
                else           { nx = dx / d; ny = dy / d; }
                pk->x = m->x + nx * (min_d + 0.35f);
                pk->y = m->y + ny * (min_d + 0.35f);

                float rvx = pk->vx - m->vx;
                float rvy = pk->vy - m->vy;
                float rvn = rvx * nx + rvy * ny;
                bool smashed = m->smash_t > 0.0f;
                if (rvn < 0.0f) {
                    float rest = smashed ? 1.06f : 0.88f;
                    pk->vx -= (1.0f + rest) * rvn * nx;
                    pk->vy -= (1.0f + rest) * rvn * ny;
                    /* Add tangential wrist spin/cut angle */
                    float tx = -ny, ty = nx;
                    float mt = m->vx * tx + m->vy * ty;
                    pk->vx += tx * mt * 0.22f;
                    pk->vy += ty * mt * 0.22f;
                }
                /* Ensure crisp feel on active strikes & smashes */
                float pspd = sqrtf(pk->vx * pk->vx + pk->vy * pk->vy);
                float mspd = sqrtf(m->vx * m->vx + m->vy * m->vy);
                float floor_spd = smashed ? 275.0f : (mspd > 45.0f ? 155.0f : 0.0f);
                if (pspd < floor_spd && pspd > 0.1f) {
                    pk->vx *= floor_spd / pspd;
                    pk->vy *= floor_spd / pspd;
                }
                if (smashed) {
                    shake_t = 0.14f;
                    spawn_sparks(m->x + nx * mr, m->y + ny * mr, 10, 65.0f, 160.0f,
                                 SP_WHITE, mode_cur == 1 ? SP_CYAN : SP_GOLD, 1);
                    sp_sweep(mode_cur == 2 ? 780 : 480, mode_cur == 2 ? 420 : 210, 48);
                } else if (-rvn > 40.0f) {
                    spawn_sparks(m->x + nx * mr, m->y + ny * mr, 4, 30.0f, 85.0f,
                                 SP_WHITE, SP_GOLD, 1);
                    sp_tone(mode_cur == 2 ? 680 : 390, 22);
                }
            }
        }

        /* Side rail bounces */
        if (pk->x < (float)TX0 + pr) {
            pk->x = (float)TX0 + pr;
            if (pk->vx < 0.0f) {
                pk->vx = -pk->vx * 0.93f;
                T->rail_flash_t = 0.16f; T->rail_fx = (float)TX0; T->rail_fy = pk->y;
                if (fabsf(pk->vx) > 95.0f) {
                    spawn_sparks((float)TX0 + 2.0f, pk->y, 4, 24.0f, 76.0f,
                                 SP_WHITE, mode_cur == 1 ? SP_CYAN : SP_GOLD, 1);
                    sp_tone(mode_cur == 2 ? 560 : 300, 16);
                }
            }
        } else if (pk->x > (float)TX1 - pr) {
            pk->x = (float)TX1 - pr;
            if (pk->vx > 0.0f) {
                pk->vx = -pk->vx * 0.93f;
                T->rail_flash_t = 0.16f; T->rail_fx = (float)TX1; T->rail_fy = pk->y;
                if (fabsf(pk->vx) > 95.0f) {
                    spawn_sparks((float)TX1 - 2.0f, pk->y, 4, 24.0f, 76.0f,
                                 SP_WHITE, mode_cur == 1 ? SP_CYAN : SP_GOLD, 1);
                    sp_tone(mode_cur == 2 ? 560 : 300, 16);
                }
            }
        }

        /* Goal posts (4 rounded corners of the recessed goal mouths) */
        collide_goal_post(pk, (float)GX0, (float)TY0, pr);
        collide_goal_post(pk, (float)GX1, (float)TY0, pr);
        collide_goal_post(pk, (float)GX0, (float)TY1, pr);
        collide_goal_post(pk, (float)GX1, (float)TY1, pr);

        /* Top & bottom end rails vs goal scoring */
        bool in_goal_x = (pk->x > (float)GX0 + 2.0f && pk->x < (float)GX1 - 2.0f);
        if (!in_goal_x) {
            if (pk->y < (float)TY0 + pr) {
                pk->y = (float)TY0 + pr;
                if (pk->vy < 0.0f) {
                    pk->vy = -pk->vy * 0.93f;
                    T->rail_flash_t = 0.16f; T->rail_fx = pk->x; T->rail_fy = (float)TY0;
                    if (fabsf(pk->vy) > 95.0f) sp_tone(mode_cur == 2 ? 560 : 300, 16);
                }
            } else if (pk->y > (float)TY1 - pr) {
                pk->y = (float)TY1 - pr;
                if (pk->vy > 0.0f) {
                    pk->vy = -pk->vy * 0.93f;
                    T->rail_flash_t = 0.16f; T->rail_fx = pk->x; T->rail_fy = (float)TY1;
                    if (fabsf(pk->vy) > 95.0f) sp_tone(mode_cur == 2 ? 560 : 300, 16);
                }
            }
        } else {
            if (pk->y < (float)TY0 - 3.0f) {
                score_goal(0);          /* P1 scored into TOP goal! */
                return true;
            }
            if (pk->y > (float)TY1 + 3.0f) {
                score_goal(1);          /* P2 scored into BOTTOM goal! */
                return true;
            }
        }

        /* Speed clamp */
        float spd = sqrtf(pk->vx * pk->vx + pk->vy * pk->vy);
        if (spd > MAX_PUCK_V) {
            pk->vx *= MAX_PUCK_V / spd;
            pk->vy *= MAX_PUCK_V / spd;
        }
    }

    /* Anti-stuck corner / dead-puck nudge */
    float pspd = sqrtf(pk->vx * pk->vx + pk->vy * pk->vy);
    bool near_corner = (pk->x < (float)TX0 + 18.0f || pk->x > (float)TX1 - 18.0f) &&
                       (pk->y < (float)TY0 + 18.0f || pk->y > (float)TY1 - 18.0f);
    if (pspd < 18.0f && near_corner) {
        pk->stuck_t += dt;
        if (pk->stuck_t > 0.30f) {
            pk->vx += (TCX - pk->x) * 1.45f;
            pk->vy += (TCY - pk->y) * 1.45f;
            pk->stuck_t = 0.0f;
        }
    } else {
        pk->stuck_t = 0.0f;
    }

    /* Record puck motion streak */
    pk->t_acc -= dt;
    if (pk->t_acc <= 0.0f) {
        pk->t_acc = 0.016f;
        pk->t_head = (pk->t_head + 1) % TRAIL_N;
        pk->tx[pk->t_head] = pk->x;
        pk->ty[pk->t_head] = pk->y;
    }

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    sp_in_t empty;
    memset(&empty, 0, sizeof empty);
    return update_mp(in, &empty, dt);
}

/* ---- table & equipment rendering -------------------------------------------- */
static void draw_venue_floor(int mode)
{
    if (mode == 0) {
        /* Dark arcade clubroom carpet with subtle diamond weave & retro flecks */
        sp_vgrad(0, 0, SP_W, SP_H, RGB(22, 26, 44), RGB(13, 15, 26));
        px_t weave = RGB(36, 42, 68);
        px_t fleck_a = RGB(56, 118, 154);
        px_t fleck_b = RGB(144, 54, 88);
        px_t fleck_c = RGB(154, 118, 48);
        for (int y = 0; y < SP_H; y += 2) {
            bool in_ty = (y > OY0 + 6 && y < OY1 - 6);
            px_t *row = sp_fb + y * SP_W;
            int ph = y & 15;
            for (int x = 0; x < SP_W; x += 2) {
                if (in_ty && x > OX0 + 6 && x < OX1 - 6) {
                    x = OX1 - 6;
                    continue;
                }
                int dx = (x & 15);
                if (dx == ph || dx == ((16 - ph) & 15))
                    row[x] = weave;
                else if (((x * 13 + y * 29) & 63) == 7)
                    row[x] = ((x + y) & 4) ? fleck_a : (((x ^ y) & 8) ? fleck_b : fleck_c);
            }
        }
    } else if (mode == 1) {
        /* Industrial gunmetal steel workshop floor tiles with diamond-plate tread */
        sp_vgrad(0, 0, SP_W, SP_H, RGB(18, 23, 32), RGB(11, 14, 22));
        px_t seam_d = RGB(8, 10, 16);
        px_t seam_h = RGB(30, 38, 50);
        px_t tread  = RGB(26, 33, 44);
        for (int y = 0; y < SP_H; y += 40) {
            sp_fill(0, y, SP_W, 1, seam_d);
            sp_fill(0, y + 1, SP_W, 1, seam_h);
        }
        for (int x = 0; x < SP_W; x += 40) {
            sp_fill(x, 0, 1, SP_H, seam_d);
            sp_fill(x + 1, 0, 1, SP_H, seam_h);
        }
        /* Subtle diamond tread dashes around table margins */
        for (int y = 8; y < SP_H - 4; y += 10) {
            bool in_ty = (y > OY0 + 4 && y < OY1 - 4);
            for (int x = 6; x < SP_W - 6; x += 12) {
                if (in_ty && x > OX0 + 4 && x < OX1 - 4) {
                    x = OX1 - 4;
                    continue;
                }
                if (((x + y) / 10) & 1) {
                    sp_px(x, y, tread);
                    sp_px(x + 1, y + 1, tread);
                } else {
                    sp_px(x + 1, y, tread);
                    sp_px(x, y + 1, tread);
                }
            }
        }
    } else {
        /* Warm hardwood clubroom gymnasium planks with grain & staggered joints */
        static const px_t planks[3] = {
            RGB(122, 78, 44), RGB(110, 68, 38), RGB(132, 86, 48)
        };
        px_t seam   = RGB(62, 36, 18);
        px_t grn_hi = RGB(144, 96, 56);
        px_t grn_lo = RGB(94, 56, 30);
        const int ph = 20;
        for (int row = 0, y = 0; y < SP_H; y += ph, row++) {
            int h = (y + ph > SP_H) ? (SP_H - y) : ph;
            sp_fill(0, y, SP_W, h, planks[row % 3]);
            sp_fill(0, y, SP_W, 1, seam);
            if (h > 2)  sp_fill(0, y + 1, SP_W, 1, grn_hi);
            if (h > 7)  sp_fill(0, y + 6, SP_W, 1, grn_lo);
            if (h > 13) sp_fill(0, y + 12, SP_W, 1, grn_hi);
            if (h > 17) sp_fill(0, y + 16, SP_W, 1, grn_lo);
            /* Staggered vertical plank joints */
            int jx = (row * 73 + 28) % 132;
            for (int x = jx; x < SP_W; x += 132) {
                sp_fill(x, y, 1, h, seam);
                if (x + 1 < SP_W) sp_fill(x + 1, y + 1, 1, h - 1, grn_hi);
            }
        }
    }
}

static void draw_goal_trough(int ox, int oy, bool is_top, float flash_t,
                             px_t led_col, px_t led_off, px_t trim_hi, px_t trim_lo)
{
    int gx = GX0 + ox;
    int gy = is_top ? (OY0 + oy + 1) : (TY1 + oy);
    int gh = is_top ? (TY0 - OY0) : (OY1 - TY1);

    /* Deeply recessed dark goal cavity with subtle interior floor grill */
    sp_fill(gx, gy, GW, gh, RGB(8, 10, 16));
    for (int x = gx + 6; x < gx + GW - 4; x += 8)
        sp_fill(x, gy + 1, 1, gh - 2, RGB(15, 18, 26));
    /* Shaded angled inner goal-post side walls */
    sp_fill(gx, gy, 2, gh, RGB(24, 28, 38));
    sp_fill(gx + GW - 2, gy, 2, gh, RGB(24, 28, 38));
    sp_fill(gx - 2, gy, 2, gh, trim_lo);
    sp_fill(gx + GW, gy, 2, gh, trim_hi);

    /* Illuminated LED goal-bar strip nestled inside the back of the trough */
    bool strobe = flash_t > 0.0f && (((int)(anim_t * 24.0f)) & 1);
    int bar_y = is_top ? (gy + 1) : (gy + gh - 3);
    if (flash_t > 0.0f) {
        int glow = strobe ? 220 : 120;
        sp_fill_add(gx + 2, gy, GW - 4, gh, sp_scale(led_col, glow));
        /* Spill light briefly onto the nearby playing deck on score! */
        int spill_y = is_top ? (TY0 + oy) : (TY1 + oy - 5);
        sp_fill_add(gx + 4, spill_y, GW - 8, 6, sp_scale(led_col, strobe ? 115 : 60));
        sp_fill(gx + 3, bar_y, GW - 6, 2, strobe ? SP_WHITE : led_col);
    } else {
        sp_fill(gx + 3, bar_y, GW - 6, 2, sp_mix(led_off, led_col, 145));
        sp_fill_add(gx + 5, bar_y, GW - 10, 2, sp_scale(led_col, 70));
    }

    /* Metallic goal lip border */
    if (is_top) {
        sp_fill(gx - 2, gy - 1, GW + 4, 1, trim_hi);
    } else {
        sp_fill(gx - 2, gy + gh, GW + 4, 1, trim_lo);
    }

    /* Flanking recessed goal indicator dome LEDs */
    int y_led = is_top ? (OY0 + oy + 4) : (OY1 + oy - 4);
    static const int lx[4] = { GX0 - 13, GX0 - 6, GX1 + 6, GX1 + 13 };
    for (int i = 0; i < 4; i++) {
        int px = lx[i] + ox;
        sp_disc(px, y_led, 3, RGB(20, 24, 32));
        if (strobe) sp_disc_add(px, y_led, 5, sp_scale(led_col, 175));
        sp_disc(px, y_led, 2, strobe ? SP_WHITE : (flash_t > 0.0f ? led_col : led_off));
        if (flash_t > 0.0f) sp_px(px - 1, y_led - 1, SP_WHITE);
    }
}

static void draw_table_frame_3d(int ox, int oy,
                                px_t rail_top, px_t rail_body, px_t rail_bot,
                                px_t rim_hi, px_t rim_lo,
                                px_t wall_dark, px_t wall_lit)
{
    int ow = OX1 - OX0 + 1, oh = OY1 - OY0 + 1;

    /* Grounded multi-step cast drop shadow beneath the entire table */
    sp_dim_rect(OX0 + ox + 4, OY0 + oy + 5, ow + 2, oh + 1, 168);
    sp_dim_rect(OX0 + ox + 2, OY0 + oy + 3, ow + 1, oh + 1, 128);
    sp_dim_rect(OX0 + ox - 1, OY0 + oy - 1, ow + 2, oh + 2, 204);

    /* Visible 3D bottom & right cabinet apron lip */
    sp_fill(OX0 + ox + 3, OY1 + oy + 1, ow - 6, 2, rim_lo);
    sp_fill(OX1 + ox + 1, OY0 + oy + 4, 2, oh - 6, rim_lo);

    /* Brushed metallic outer rails with top-to-bottom 3D lighting */
    sp_fill(OX0 + ox + 4, OY0 + oy + 1, ow - 8, TY0 - OY0 - 1, rail_top);
    sp_fill(OX0 + ox + 4, TY1 + oy + 1, ow - 8, OY1 - TY1 - 1, rail_bot);
    sp_fill(OX0 + ox + 1, OY0 + oy + 4, TX0 - OX0 - 1, oh - 8, rail_body);
    sp_fill(TX1 + ox + 1, OY0 + oy + 4, OX1 - TX1 - 1, oh - 8, rail_bot);

    /* Specular brushed reflection bands running along the rail crowns */
    sp_fill(OX0 + ox + 6, OY0 + oy + 2, ow - 12, 2, rim_hi);
    sp_fill(OX0 + ox + 2, OY0 + oy + 6, 2, oh - 12, rim_hi);
    sp_fill(TX1 + ox + 3, OY0 + oy + 6, 2, oh - 12, rail_body);
    sp_fill(OX0 + ox + 6, TY1 + oy + 3, ow - 12, 2, rail_body);

    /* Outer chamfer outline */
    sp_rrect_frame(OX0 + ox, OY0 + oy, ow, oh, 6, rim_lo);
    sp_rrect_frame(OX0 + ox + 1, OY0 + oy + 1, ow - 2, oh - 2, 5, rim_hi);

    /* Visible 3px shaded inner wall bevel descending onto the deck */
    sp_fill(TX0 + ox - 3, TY0 + oy - 3, TW + 6, 3, wall_dark);
    sp_fill(TX0 + ox - 3, TY0 + oy - 3, 3, TH + 6, wall_dark);
    sp_fill(TX0 + ox - 2, TY1 + oy + 1, TW + 4, 2, wall_lit);
    sp_fill(TX1 + ox + 1, TY0 + oy - 2, 2, TH + 4, wall_lit);
    sp_frame(TX0 + ox - 1, TY0 + oy - 1, TW + 2, TH + 2, rim_lo);
}

static void draw_corner_bumpers(int ox, int oy, px_t body, px_t hi, px_t lo, px_t screw)
{
    const int bx[2] = { OX0 + ox, OX1 + ox - 15 };
    const int by[2] = { OY0 + oy, OY1 + oy - 15 };
    for (int yi = 0; yi < 2; yi++) {
        for (int xi = 0; xi < 2; xi++) {
            int x = bx[xi], y = by[yi];
            sp_rrect(x, y, 16, 16, 5, body);
            sp_rrect_frame(x, y, 16, 16, 5, lo);
            /* Curved top-left specular shoulder highlight */
            sp_fill(x + 3, y + 1, 9, 1, hi);
            sp_fill(x + 1, y + 3, 1, 9, hi);
            sp_px(x + 2, y + 2, hi);
            /* Recessed metallic hex screw head */
            int sx = x + (xi == 0 ? 6 : 9);
            int sy = y + (yi == 0 ? 6 : 9);
            sp_disc(sx, sy, 3, lo);
            sp_disc(sx, sy, 2, screw);
            sp_px(sx - 1, sy - 1, SP_WHITE);
            sp_px(sx + 1, sy + 1, lo);
        }
    }
}

static void draw_crease_arc(int cx, int ty0, int ty1, int rx, int ry, px_t col, bool add)
{
    int px = cx + rx, py = 0;
    for (int deg = 10; deg <= 180; deg += 10) {
        float a = (float)deg * (SP_PI / 180.0f);
        int nx = cx + (int)lroundf(sp_cos(a) * (float)rx);
        int ny = (int)lroundf(sp_sin(a) * (float)ry);
        if (add) {
            sp_line_add(px, ty0 + py, nx, ty0 + ny, col);
            sp_line_add(px, ty1 - py, nx, ty1 - ny, col);
        } else {
            sp_line(px, ty0 + py, nx, ty0 + ny, col);
            sp_line(px, ty1 - py, nx, ty1 - ny, col);
        }
        px = nx; py = ny;
    }
}

static void draw_spotlight_deck(int rx, int ry, int rw, int rh,
                                int cx, int cy, px_t center_c, px_t edge_c)
{
    px_t ramp[17];
    for (int i = 0; i <= 16; i++)
        ramp[i] = sp_mix(center_c, edge_c, i * 16);

    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = (rx + rw) > SP_W ? SP_W : (rx + rw);
    int y1 = (ry + rh) > SP_H ? SP_H : (ry + rh);
    for (int y = y0; y < y1; y++) {
        int dy = y - cy;
        int dy2 = dy * dy;
        px_t *row = sp_fb + y * SP_W;
        int d_row = (y & 1) ? 480 : 0;
        for (int x = x0; x < x1; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy2 + (((x & 1) ? 240 : 0) ^ d_row);
            int idx = d2 >> 10;
            if (idx > 16) idx = 16;
            row[x] = ramp[idx];
        }
    }
}

static void draw_table_arcade(int ox, int oy)
{
    draw_venue_floor(0);

    /* True 3D brushed-aluminum outer table frame + shaded inner wall lip */
    draw_table_frame_3d(ox, oy,
                        RGB(178, 190, 204), RGB(154, 166, 182), RGB(116, 128, 144),
                        RGB(232, 240, 248), RGB(56, 64, 76),
                        RGB(78, 88, 102), RGB(204, 214, 226));

    /* Sculpted rubber corner bumpers with specular highlights & hex screws */
    draw_corner_bumpers(ox, oy, RGB(34, 38, 48), RGB(92, 102, 118),
                        RGB(18, 22, 30), RGB(184, 194, 208));

    /* Creamy glossy melamine laminate deck with velvety overhead arcade spotlight pool */
    int cx = 120 + ox, cy = 153 + oy;
    draw_spotlight_deck(TX0 + ox, TY0 + oy, TW, TH, cx, cy,
                        RGB(252, 253, 250), RGB(218, 225, 230));

    /* Subtle translucent blue crease floor tint inside top & bottom goal arcs */
    for (int dy = 1; dy <= 26; dy++) {
        float u = (float)dy / 27.0f;
        int hw = (int)lroundf(sqrtf(1.0f - u * u) * 30.0f);
        if (hw > 1) {
            sp_fill(cx - hw, TY0 + oy + dy, hw * 2, 1, RGB(218, 232, 248));
            sp_fill(cx - hw, TY1 + oy - dy, hw * 2, 1, RGB(218, 232, 248));
        }
    }

    /* Soft 3px cast shadow from inner rail lip onto top & left deck edges */
    sp_dim_rect(TX0 + ox, TY0 + oy, TW, 1, 208);
    sp_dim_rect(TX0 + ox, TY0 + oy + 1, TW, 1, 226);
    sp_dim_rect(TX0 + ox, TY0 + oy + 2, TW, 1, 240);
    sp_dim_rect(TX0 + ox, TY0 + oy, 1, TH, 208);
    sp_dim_rect(TX0 + ox + 1, TY0 + oy, 1, TH, 226);
    sp_dim_rect(TX0 + ox + 2, TY0 + oy, 1, TH, 240);
    /* Crisp subtle light bounce on bottom & right deck inner seam */
    sp_fill(TX0 + ox + 2, TY1 + oy, TW - 2, 1, RGB(246, 248, 250));
    sp_fill(TX1 + ox, TY0 + oy + 2, 1, TH - 2, RGB(246, 248, 250));

    /* Fine regular grid of crisp air-jet pinholes */
    px_t hole = RGB(186, 198, 210);
    for (int y = TY0 + 9; y <= TY1 - 9; y += 10) {
        int sy = y + oy;
        if (sy < 0 || sy >= SP_H) continue;
        px_t *row = &sp_fb[sy * SP_W];
        for (int x = TX0 + 9; x <= TX1 - 9; x += 10) {
            int sx = x + ox;
            if (sx >= 0 && sx < SP_W) row[sx] = hole;
        }
    }

    /* Vibrant commercial Dynamo-style red & blue rink graphics */
    px_t red = RGB(220, 38, 52);
    px_t red_lt = RGB(244, 118, 128);
    px_t blu = RGB(38, 112, 216);
    px_t blu_lt = RGB(138, 184, 238);

    /* Bold center line with crisp pinstripe */
    sp_fill(TX0 + ox + 1, cy - 1, TW - 2, 3, red);
    sp_fill(TX0 + ox + 1, cy, TW - 2, 1, red_lt);

    /* Stylized multi-ring center emblem */
    sp_circle(cx, cy, 26, red);
    sp_circle(cx, cy, 25, red);
    sp_circle(cx, cy, 21, blu_lt);
    sp_circle(cx, cy, 20, blu);
    sp_circle(cx, cy, 19, blu_lt);
    sp_circle(cx, cy, 12, red);
    /* Crisp crosshair ticks inside emblem */
    sp_fill(cx - 18, cy, 5, 1, red);
    sp_fill(cx + 14, cy, 5, 1, red);
    sp_fill(cx, cy - 18, 1, 5, red);
    sp_fill(cx, cy + 14, 1, 5, red);
    sp_disc(cx, cy, 4, red);
    sp_disc(cx, cy, 2, RGB(252, 252, 250));

    /* Bold double-line Cobalt Blue goal creases */
    draw_crease_arc(cx, TY0 + oy, TY1 + oy, 32, 28, blu, false);
    draw_crease_arc(cx, TY0 + oy, TY1 + oy, 31, 27, blu, false);
    draw_crease_arc(cx, TY0 + oy, TY1 + oy, 29, 25, blu_lt, false);

    /* Four corner face-off decals with hockey hash ticks */
    for (int sy = -1; sy <= 1; sy += 2) {
        for (int sx = -1; sx <= 1; sx += 2) {
            int fx = cx + sx * 50, fy = cy + sy * 50;
            sp_circle(fx, fy, 9, red_lt);
            sp_circle(fx, fy, 8, red);
            sp_fill(fx - 12, fy - 2, 3, 1, red);
            sp_fill(fx - 12, fy + 2, 3, 1, red);
            sp_fill(fx + 10, fy - 2, 3, 1, red);
            sp_fill(fx + 10, fy + 2, 3, 1, red);
            sp_disc(fx, fy, 2, red);
        }
    }

    /* Deeply recessed illuminated goal troughs & LED strips */
    int top_goal_i = flip_view() ? 0 : 1;
    int bot_goal_i = 1 - top_goal_i;
    draw_goal_trough(ox, oy, true,  T->goal_led_t[top_goal_i],
                     RGB(255, 62, 76), RGB(76, 30, 38), RGB(212, 222, 234), RGB(68, 76, 90));
    draw_goal_trough(ox, oy, false, T->goal_led_t[bot_goal_i],
                     RGB(52, 208, 255), RGB(28, 56, 76), RGB(212, 222, 234), RGB(68, 76, 90));
}

static void draw_table_steel(int ox, int oy)
{
    draw_venue_floor(1);

    /* Riveted brushed chrome/steel 3D frame */
    draw_table_frame_3d(ox, oy,
                        RGB(118, 130, 148), RGB(92, 104, 122), RGB(64, 74, 88),
                        RGB(184, 198, 214), RGB(28, 34, 44),
                        RGB(36, 44, 56), RGB(126, 140, 158));

    /* Sculpted steel corner gusset plates with chrome bolts */
    draw_corner_bumpers(ox, oy, RGB(52, 60, 74), RGB(136, 150, 168),
                        RGB(24, 30, 40), RGB(196, 208, 224));

    /* Prominent chrome rivets along left & right steel rails */
    for (int ry = OY0 + 24; ry <= OY1 - 24; ry += 20) {
        for (int side = 0; side < 2; side++) {
            int rx = (side == 0 ? OX0 + 4 : OX1 - 4) + ox;
            sp_disc(rx, ry + oy, 2, RGB(34, 40, 50));
            sp_disc(rx, ry + oy, 1, RGB(154, 168, 186));
            sp_px(rx - 1, ry + oy - 1, SP_WHITE);
        }
    }

    /* Brushed stainless gunmetal deck with diagonal specular sheen band! */
    int x0 = TX0 + ox, x1 = TX1 + ox;
    if (x0 < 0) x0 = 0;
    if (x1 >= SP_W) x1 = SP_W - 1;
    for (int y = TY0; y <= TY1; y++) {
        int sy = y + oy;
        if (sy < 0 || sy >= SP_H) continue;
        int grain = (((y * 23) & 3) - 1) * 2 + (int)(sp_sin((float)y * 0.08f) * 4.0f);
        int base = 52 + grain;
        px_t *row = sp_fb + sy * SP_W;
        /* Diagonal specular sheen band runs along (x*2 + y*3) ~ const */
        int band_c = 660 - (y - TY0) * 2;
        for (int x = x0; x <= x1; x++) {
            int d = (x - TX0) * 3 - band_c;
            if (d < 0) d = -d;
            int sheen = (d < 130) ? ((130 - d) * 26) / 130 : 0;
            int v = base + sheen;
            row[x] = RGB(v, v + 8, v + 18);
        }
    }

    /* Soft 3px cast shadow from inner rail lip */
    sp_dim_rect(TX0 + ox, TY0 + oy, TW, 1, 178);
    sp_dim_rect(TX0 + ox, TY0 + oy + 1, TW, 2, 212);
    sp_dim_rect(TX0 + ox, TY0 + oy, 1, TH, 178);
    sp_dim_rect(TX0 + ox + 1, TY0 + oy, 2, TH, 212);

    /* Precision micro air-jets with tiny metallic catchlight lip */
    px_t hole = RGB(24, 30, 40);
    px_t hlip = RGB(76, 88, 104);
    for (int y = TY0 + 9; y <= TY1 - 9; y += 10) {
        int sy = y + oy;
        if (sy < 0 || sy >= SP_H - 1) continue;
        px_t *row = &sp_fb[sy * SP_W];
        px_t *row2 = &sp_fb[(sy + 1) * SP_W];
        for (int x = TX0 + 9; x <= TX1 - 9; x += 10) {
            int sx = x + ox;
            if (sx >= 0 && sx < SP_W - 1) {
                row[sx] = hole;
                row2[sx + 1] = hlip;
            }
        }
    }

    /* Glowing recessed cyan & amber LED rink markings */
    int cx = 120 + ox, cy = 153 + oy;
    sp_fill_add(TX0 + ox + 2, cy - 2, TW - 4, 5, RGB(14, 56, 82));
    sp_line(TX0 + ox + 2, cy, TX1 + ox - 2, cy, RGB(114, 232, 255));
    sp_circle_add(cx, cy, 26, RGB(16, 68, 98));
    sp_circle_add(cx, cy, 24, RGB(28, 108, 148));
    sp_circle(cx, cy, 23, RGB(118, 236, 255));
    sp_circle_add(cx, cy, 13, RGB(20, 78, 108));
    sp_disc_add(cx, cy, 6, RGB(34, 118, 156));
    sp_disc(cx, cy, 3, RGB(176, 246, 255));
    sp_px(cx, cy, SP_WHITE);

    /* Amber-gold illuminated goal creases */
    draw_crease_arc(cx, TY0 + oy, TY1 + oy, 33, 29, RGB(110, 68, 16), true);
    draw_crease_arc(cx, TY0 + oy, TY1 + oy, 32, 28, RGB(255, 192, 56), true);
    draw_crease_arc(cx, TY0 + oy, TY1 + oy, 30, 26, RGB(92, 56, 14), true);

    /* Corner LED calibration reticles */
    for (int sy = -1; sy <= 1; sy += 2) {
        for (int sx = -1; sx <= 1; sx += 2) {
            int fx = cx + sx * 50, fy = cy + sy * 50;
            sp_circle_add(fx, fy, 7, RGB(24, 92, 122));
            sp_disc_add(fx, fy, 3, RGB(32, 112, 144));
            sp_px(fx, fy, RGB(166, 244, 255));
        }
    }

    /* Recessed illuminated steel goal troughs */
    int top_goal_i = flip_view() ? 0 : 1;
    int bot_goal_i = 1 - top_goal_i;
    draw_goal_trough(ox, oy, true,  T->goal_led_t[top_goal_i],
                     RGB(255, 188, 52), RGB(68, 50, 20), RGB(162, 176, 194), RGB(34, 42, 54));
    draw_goal_trough(ox, oy, false, T->goal_led_t[bot_goal_i],
                     RGB(68, 228, 255), RGB(22, 56, 72), RGB(162, 176, 194), RGB(34, 42, 54));
}

static void draw_table_ping(int ox, int oy)
{
    draw_venue_floor(2);

    /* Visible 3D tournament table outer apron & matte dark-navy rim */
    draw_table_frame_3d(ox, oy,
                        RGB(36, 48, 70), RGB(28, 38, 58), RGB(18, 26, 42),
                        RGB(86, 108, 142), RGB(12, 18, 28),
                        RGB(14, 22, 36), RGB(58, 78, 110));

    /* Matte tournament-blue table surface with velvety overhead court spotlight */
    int cx = 120 + ox, cy = 153 + oy;
    draw_spotlight_deck(TX0 + ox, TY0 + oy, TW, TH, cx, cy,
                        RGB(38, 116, 204), RGB(16, 68, 138));

    /* Subtle inner bevel shadow from tabletop rim */
    sp_dim_rect(TX0 + ox, TY0 + oy, TW, 2, 210);
    sp_dim_rect(TX0 + ox, TY0 + oy, 2, TH, 210);

    /* Crisp white tournament court boundary lines & center service line */
    px_t wht = RGB(244, 248, 254);
    px_t wht_soft = RGB(196, 216, 238);
    sp_frame(TX0 + ox + 1, TY0 + oy + 1, TW - 2, TH - 2, wht);
    sp_frame(TX0 + ox + 2, TY0 + oy + 2, TW - 4, TH - 4, wht_soft);
    sp_fill(cx, TY0 + oy + 2, 1, TH - 4, RGB(232, 240, 250));

    /* Integrated end goal troughs with warm gold score LEDs */
    int top_goal_i = flip_view() ? 0 : 1;
    int bot_goal_i = 1 - top_goal_i;
    draw_goal_trough(ox, oy, true,  T->goal_led_t[top_goal_i],
                     SP_GOLD, RGB(46, 54, 72), RGB(96, 122, 158), RGB(16, 24, 38));
    draw_goal_trough(ox, oy, false, T->goal_led_t[bot_goal_i],
                     SP_GOLD, RGB(46, 54, 72), RGB(96, 122, 158), RGB(16, 24, 38));

    /* Realistic taut white mesh net across center (y = 153) with cast shadow & clamps! */
    int ny = 153 + oy;
    /* Soft graduated net cast shadow across the blue court surface */
    sp_dim_rect(TX0 + ox + 1, ny + 2, TW - 2, 2, 156);
    sp_dim_rect(TX0 + ox + 1, ny + 4, TW - 2, 2, 188);
    sp_dim_rect(TX0 + ox + 1, ny + 6, TW - 2, 2, 218);

    /* Fine taut woven mesh lattice (vertical threads every 4px + 2 horizontal cords) */
    px_t mesh_v = RGB(182, 204, 228);
    px_t mesh_h = RGB(144, 174, 206);
    for (int x = TX0 + ox + 2; x <= TX1 + ox - 2; x += 4)
        sp_fill(x, ny - 4, 1, 7, mesh_v);
    sp_fill(TX0 + ox + 1, ny - 1, TW - 2, 1, mesh_h);
    sp_fill(TX0 + ox + 1, ny + 1, TW - 2, 1, mesh_h);

    /* Crisp white top cotton tape band with shaded underside */
    sp_fill(TX0 + ox - 2, ny - 5, TW + 4, 2, SP_WHITE);
    sp_fill(TX0 + ox - 2, ny - 3, TW + 4, 1, RGB(184, 196, 210));

    /* Heavy brushed-steel net clamps bolted to left & right rails */
    for (int side = 0; side < 2; side++) {
        int px = (side == 0 ? OX0 - 1 : OX1 - 8) + ox;
        sp_fill(px + 1, ny - 5, 10, 12, RGB(14, 20, 30));   /* clamp shadow */
        sp_fill(px, ny - 7, 10, 12, RGB(68, 78, 92));
        sp_fill(px + 1, ny - 6, 8, 3, RGB(146, 158, 176));  /* metallic top highlight */
        sp_frame(px, ny - 7, 10, 12, RGB(186, 198, 214));
        /* Tension post & thumbscrew */
        int post_x = (side == 0 ? px + 7 : px + 1);
        sp_fill(post_x, ny - 8, 2, 10, RGB(214, 222, 232));
        sp_disc(px + (side == 0 ? 3 : 6), ny + 1, 2, RGB(34, 40, 50));
        sp_px(px + (side == 0 ? 2 : 5), ny, SP_WHITE);
    }
}

static void draw_ping_paddle(int sx, int sy, int team, bool is_bottom,
                             float smash_t, float vx_scr)
{
    /* Authentic tournament ITTF paddle: sculpted oval rubber blade + wood edge + flared handle */
    px_t rub_main = team == 0 ? RGB(214, 38, 52)  : RGB(34, 40, 54);
    px_t rub_hi   = team == 0 ? RGB(248, 96, 108) : RGB(78, 90, 114);
    px_t rub_lo   = team == 0 ? RGB(144, 18, 30)  : RGB(18, 22, 32);
    px_t wood_hi  = RGB(236, 194, 134);
    px_t wood_mid = RGB(186, 132, 74);
    px_t wood_lo  = RGB(122, 78, 38);
    px_t stripe   = team == 0 ? RGB(232, 68, 76)  : RGB(72, 146, 232);

    int hdir = is_bottom ? 1 : -1;
    /* Subtle natural wrist angle + dynamic swing on Power Smash */
    float lean = (is_bottom ? 0.24f : -0.24f) + sp_clampf(vx_scr * 0.0012f, -0.22f, 0.22f);
    if (smash_t > 0.0f) {
        float sw = smash_t / 0.16f;
        lean += (is_bottom ? -0.42f : 0.42f) * sw;
    }
    float ca = sp_cos(lean), sa = sp_sin(lean);
    /* Handle axis pointing away from center net */
    float hx = sa * (float)hdir;
    float hy = ca * (float)hdir;
    float nx = -hy, ny = hx;

    /* Grounded cast shadow under handle & blade (naturally blends over court or rail) */
    sp_shadow_ellipse(sx + 3, sy + 4, 12, 13, 152);
    sp_shadow_ellipse(sx + (int)lroundf(hx * 13.0f) + 3,
                      sy + (int)lroundf(hy * 13.0f) + 4, 4, 4, 158);
    sp_shadow_ellipse(sx + (int)lroundf(hx * 19.0f) + 3,
                      sy + (int)lroundf(hy * 19.0f) + 4, 5, 4, 165);

    /* Flared laminated wooden handle (wider flare at butt end) */
    {
        float x0 = (float)sx + hx * 8.5f,  y0 = (float)sy + hy * 8.5f;
        float x1 = (float)sx + hx * 22.0f, y1 = (float)sy + hy * 22.0f;
        int16_t hbase[8] = {
            (int16_t)lroundf(x0 - nx * 3.0f), (int16_t)lroundf(y0 - ny * 3.0f),
            (int16_t)lroundf(x0 + nx * 3.0f), (int16_t)lroundf(y0 + ny * 3.0f),
            (int16_t)lroundf(x1 + nx * 4.6f), (int16_t)lroundf(y1 + ny * 4.6f),
            (int16_t)lroundf(x1 - nx * 4.6f), (int16_t)lroundf(y1 - ny * 4.6f),
        };
        sp_poly_fill(hbase, 4, wood_lo);
        int16_t hmid[8] = {
            (int16_t)lroundf(x0 - nx * 2.4f), (int16_t)lroundf(y0 - ny * 2.4f),
            (int16_t)lroundf(x0 + nx * 1.6f), (int16_t)lroundf(y0 + ny * 1.6f),
            (int16_t)lroundf(x1 + nx * 2.6f), (int16_t)lroundf(y1 + ny * 2.6f),
            (int16_t)lroundf(x1 - nx * 3.8f), (int16_t)lroundf(y1 - ny * 3.8f),
        };
        sp_poly_fill(hmid, 4, wood_mid);
        /* Bright wood highlight & colored racing grip stripe down handle */
        sp_line((int)lroundf(x0 - nx * 1.6f), (int)lroundf(y0 - ny * 1.6f),
                (int)lroundf(x1 - nx * 2.2f), (int)lroundf(y1 - ny * 2.2f), wood_hi);
        sp_line((int)lroundf(x0 + nx * 0.2f), (int)lroundf(y0 + ny * 0.2f),
                (int)lroundf(x1 + nx * 0.3f), (int)lroundf(y1 + ny * 0.3f), stripe);
        sp_line((int)lroundf(x1 - nx * 4.4f), (int)lroundf(y1 - ny * 4.4f),
                (int)lroundf(x1 + nx * 4.4f), (int)lroundf(y1 + ny * 4.4f), wood_lo);
    }

    /* Sculpted oval rubber blade with 2-ply wood rim & crisp rubber sheen */
    sp_ellipse(sx, sy + hdir, 12, 13, wood_lo);            /* visible 3D wooden edge thickness */
    sp_ellipse(sx, sy, 12, 13, wood_hi);                   /* light ply edge trim */
    sp_ellipse(sx, sy, 11, 12, rub_lo);                    /* outer shaded rubber rim */
    sp_ellipse(sx, sy - 1, 10, 11, rub_main);              /* main matte tournament rubber */
    sp_ellipse(sx - 2, sy - 3, 6, 5, rub_hi);              /* soft curved specular rubber sheen */
    sp_ellipse(sx - 3, sy - 4, 3, 2, sp_mix(rub_hi, SP_WHITE, 120));

    /* Natural wood throat collar where rubber meets flared handle */
    int tx = sx + (int)lroundf(hx * 9.0f);
    int ty = sy + (int)lroundf(hy * 9.0f);
    sp_line(tx - (int)lroundf(nx * 5.0f), ty - (int)lroundf(ny * 5.0f),
            tx + (int)lroundf(nx * 5.0f), ty + (int)lroundf(ny * 5.0f), wood_hi);
    sp_line(tx - (int)lroundf(nx * 4.5f), ty - (int)lroundf(ny * 4.5f) + hdir,
            tx + (int)lroundf(nx * 4.5f), ty + (int)lroundf(ny * 4.5f) + hdir, RGB(246, 242, 232));
}

static void draw_mallet(int sx, int sy, int team, bool is_bottom,
                        float smash_t, float vx_scr)
{
    int mr = (int)mallet_radius();
    if (smash_t > 0.0f) {
        px_t sc = mode_cur == 1 ? SP_CYAN : (team == 0 ? RGB(86, 186, 255) : RGB(255, 110, 120));
        sp_circle_add(sx, sy, mr + 3, sc);
        sp_circle_add(sx, sy, mr + 5, sp_scale(sc, 145));
        sp_circle_add(sx, sy, mr + 7, sp_scale(sc, 75));
    }

    if (mode_cur == 0) {
        /* Sculpted 3D Commercial Arcade Plastic Hand Mallet */
        px_t dark = team == 0 ? RGB(14, 44, 118)  : RGB(108, 12, 24);
        px_t rim  = team == 0 ? RGB(34, 108, 236) : RGB(224, 38, 56);
        px_t hi   = team == 0 ? RGB(124, 192, 255): RGB(255, 134, 146);
        px_t dish = team == 0 ? RGB(18, 62, 158)  : RGB(146, 18, 34);
        px_t dlit = team == 0 ? RGB(48, 124, 242) : RGB(236, 62, 78);
        px_t knob = team == 0 ? RGB(54, 138, 252) : RGB(242, 58, 76);

        sp_shadow_ellipse(sx + 3, sy + 4, mr, mr - 1, 148);
        sp_disc(sx, sy, mr, dark);                         /* beveled dark outer wall */
        sp_disc(sx, sy, mr - 1, rim);                      /* glossy outer striker ring */
        /* Top-left bright specular arc on striker shoulder */
        sp_circle(sx - 1, sy - 1, mr - 3, hi);
        sp_disc(sx, sy, mr - 4, rim);
        /* Recessed inner bowl with directional concave shading */
        sp_disc(sx, sy, mr - 5, dark);
        sp_disc(sx + 1, sy + 1, mr - 6, dish);
        sp_disc(sx + 2, sy + 2, mr - 8, dlit);             /* light catching lower-right bowl */
        /* Raised 3D central finger-grip knob + cast shadow inside bowl */
        sp_disc(sx + 1, sy + 2, 5, RGB(12, 18, 32));
        sp_disc(sx, sy, 5, dark);
        sp_disc(sx, sy, 4, knob);
        sp_disc(sx - 1, sy - 1, 2, hi);
        sp_px(sx - 2, sy - 2, SP_WHITE);
    } else if (mode_cur == 1) {
        /* Machined Titanium & Glowing LED Striker */
        px_t led = team == 0 ? RGB(68, 228, 255) : RGB(255, 182, 48);
        sp_shadow_ellipse(sx + 3, sy + 4, mr, mr - 1, 148);
        sp_disc(sx, sy, mr, RGB(24, 30, 40));              /* chamfered dark titanium shell */
        sp_disc(sx, sy, mr - 1, RGB(66, 76, 92));          /* brushed titanium body */
        sp_circle(sx - 1, sy - 1, mr - 2, RGB(154, 168, 188));
        sp_disc(sx, sy, mr - 3, RGB(46, 54, 68));
        /* Recessed glowing LED energy ring */
        sp_circle_add(sx, sy, mr - 3, sp_scale(led, 175));
        sp_circle(sx, sy, mr - 4, led);
        sp_circle_add(sx, sy, mr - 5, sp_scale(led, 125));
        /* Machined recessed center hub + specular cap */
        sp_disc(sx, sy, mr - 6, RGB(28, 34, 46));
        sp_disc(sx + 1, sy + 1, 5, RGB(16, 20, 28));
        sp_disc(sx, sy, 5, RGB(108, 120, 138));
        sp_disc(sx - 1, sy - 1, 3, RGB(194, 208, 224));
        sp_px(sx - 2, sy - 2, SP_WHITE);
    } else {
        draw_ping_paddle(sx, sy, team, is_bottom, smash_t, vx_scr);
    }
}

static void draw_puck(int ox, int oy)
{
    const puck_t *pk = &T->pk;
    float px = vx_to_scr(pk->x) + (float)ox;
    float py = vy_to_scr(pk->y) + (float)oy;
    int sx = (int)lroundf(px), sy = (int)lroundf(py);

    /* Crisp directional motion streak */
    float spd = sqrtf(pk->vx * pk->vx + pk->vy * pk->vy);
    if (spd > 95.0f) {
        for (int i = 0; i < TRAIL_N - 1; i++) {
            int i0 = (pk->t_head - i + TRAIL_N) % TRAIL_N;
            int i1 = (pk->t_head - i - 1 + TRAIL_N) % TRAIL_N;
            int x0 = (int)lroundf(vx_to_scr(pk->tx[i0])) + ox;
            int y0 = (int)lroundf(vy_to_scr(pk->ty[i0])) + oy;
            int x1 = (int)lroundf(vx_to_scr(pk->tx[i1])) + ox;
            int y1 = (int)lroundf(vy_to_scr(pk->ty[i1])) + oy;
            int fade = (TRAIL_N - 1 - i) * 22;
            px_t tc = mode_cur == 1 ? sp_scale(RGB(82, 232, 255), fade)
                    : (mode_cur == 2 ? sp_scale(RGB(220, 238, 255), fade)
                                     : sp_scale(RGB(255, 194, 48), fade));
            sp_line_add(x0, y0, x1, y1, tc);
            if (i < 4) sp_line_add(x0 + 1, y0, x1 + 1, y1, sp_scale(tc, 140));
        }
    }

    if (mode_cur == 0) {
        /* Heavy Ridged Commercial Arcade Puck with Specular Arc */
        sp_shadow_ellipse(sx + 2, sy + 3, 8, 7, 148);
        sp_disc(sx, sy, 8, RGB(154, 96, 8));               /* dark beveled rim */
        sp_disc(sx, sy, 7, RGB(255, 206, 32));             /* heavy gold-yellow puck */
        sp_circle(sx, sy, 5, RGB(214, 38, 52));            /* raised crimson grip ridge */
        sp_disc(sx, sy, 4, RGB(246, 186, 20));             /* recessed center face */
        sp_disc(sx, sy, 2, RGB(224, 44, 58));              /* center emblem pip */
        /* Crisp curved top-left plastic specular arc */
        sp_px(sx - 5, sy - 2, RGB(255, 246, 188));
        sp_px(sx - 4, sy - 4, SP_WHITE);
        sp_px(sx - 2, sy - 5, SP_WHITE);
        sp_px(sx - 1, sy - 5, RGB(255, 246, 188));
    } else if (mode_cur == 1) {
        /* Plasma-Ring Puck with Crisp Additive Glow */
        sp_disc_add(sx, sy, 13, RGB(14, 54, 82));
        sp_disc_add(sx, sy, 9,  RGB(28, 108, 146));
        sp_disc(sx, sy, 8, RGB(24, 42, 58));               /* machined outer bumper */
        sp_circle(sx, sy, 7, RGB(78, 224, 255));
        sp_disc(sx, sy, 6, RGB(46, 184, 236));
        sp_disc(sx, sy, 4, RGB(156, 246, 255));
        sp_disc(sx, sy, 2, SP_WHITE);
    } else {
        /* Glossy White Celluloid Ping-Pong Ball with Parabolic Height-Offset Drop Shadow */
        float d_net = fabsf(pk->y - TCY);
        float z;
        if (d_net < 56.0f) {
            float u = d_net / 56.0f;
            z = (1.0f - u * u) * 15.0f;
        } else {
            float u = sp_clampf((d_net - 56.0f) / 42.0f, 0.0f, 1.0f);
            z = sp_sin(u * SP_PI * 0.65f) * 8.0f;
        }
        int shx = sx + (int)lroundf(z * 0.50f) + 2;
        int shy = sy + (int)lroundf(z * 0.60f) + 2;
        int sh_t = 142 + (int)(z * 3.0f);
        sp_shadow_ellipse(shx, shy, 5, 4, sh_t > 200 ? 200 : sh_t);

        /* Lift ball slightly along screen when high over net */
        int by = sy - (int)lroundf(z * 0.38f);
        int br = z > 8.5f ? 6 : 5;
        sp_disc(sx, by, br, RGB(192, 200, 214));           /* subtle spherical underside shade */
        sp_disc(sx, by, br - 1, RGB(246, 246, 242));       /* crisp celluloid shell */
        sp_disc(sx - 1, by - 1, br - 2, RGB(254, 254, 252));
        sp_px(sx - 2, by - 2, SP_WHITE);
    }
}

/* ---- main draw -------------------------------------------------------------- */
static void draw(void)
{
    if (!T) {
        sp_clear(SP_BLACK);
        sp_text_c(SP_F_M, SP_W / 2, SP_H / 2, "OUT OF RAM", SP_RED);
        return;
    }

    int ox = 0, oy = 0;
    if (shake_t > 0.0f) {
        float amp = shake_t * 10.0f;
        ox = (int)lroundf(sp_sin(anim_t * 78.0f) * amp);
        oy = (int)lroundf(sp_cos(anim_t * 92.0f) * amp);
    }

    if (mode_cur == 0)      draw_table_arcade(ox, oy);
    else if (mode_cur == 1) draw_table_steel(ox, oy);
    else                    draw_table_ping(ox, oy);

    /* Bright rail impact flash */
    if (T->rail_flash_t > 0.0f) {
        int rx = (int)lroundf(vx_to_scr(T->rail_fx)) + ox;
        int ry = (int)lroundf(vy_to_scr(T->rail_fy)) + oy;
        px_t fc = mode_cur == 1 ? RGB(86, 232, 255) : RGB(255, 226, 128);
        sp_disc_add(rx, ry, 10, sp_scale(fc, (int)(T->rail_flash_t * 1100.0f)));
    }

    /* Ping-pong table bounce ripple (crisp twin white expanding rings) */
    if (mode_cur == 2 && T->bounce_ring_t > 0.0f) {
        int bx = (int)lroundf(vx_to_scr(T->bounce_rx)) + ox;
        int by = (int)lroundf(vy_to_scr(T->bounce_ry)) + oy;
        float k = T->bounce_ring_t / 0.22f;
        int r = 3 + (int)((1.0f - k) * 11.0f);
        sp_circle_add(bx, by, r, sp_scale(SP_WHITE, (int)(k * 180.0f)));
        if (r > 5) sp_circle_add(bx, by, r - 3, sp_scale(RGB(184, 220, 255), (int)(k * 130.0f)));
    }

    /* Draw mallets (top first, then bottom) */
    int bot_i = flip_view() ? 1 : 0;
    int top_i = 1 - bot_i;
    float vx_sign = flip_view() ? -1.0f : 1.0f;
    draw_mallet((int)lroundf(vx_to_scr(T->m[top_i].x)) + ox,
                (int)lroundf(vy_to_scr(T->m[top_i].y)) + oy,
                top_i, false, T->m[top_i].smash_t, T->m[top_i].vx * vx_sign);
    draw_mallet((int)lroundf(vx_to_scr(T->m[bot_i].x)) + ox,
                (int)lroundf(vy_to_scr(T->m[bot_i].y)) + oy,
                bot_i, true, T->m[bot_i].smash_t, T->m[bot_i].vx * vx_sign);

    /* Draw puck (hidden briefly while inside goal trough during celebration) */
    if (T->goal_pause <= 0.0f || T->last_scorer < 0)
        draw_puck(ox, oy);

    /* Sparks & goal confetti */
    for (int i = 0; i < MAX_SPARKS; i++) {
        const spark_t *s = &T->spk[i];
        if (s->life <= 0.0f) continue;
        int sx = (int)lroundf(vx_to_scr(s->x)) + ox;
        int sy = (int)lroundf(vy_to_scr(s->y)) + oy;
        float k = s->life / s->max_life;
        if (s->add) {
            sp_disc_add(sx, sy, 2, sp_scale(s->col, (int)(k * 255.0f)));
            sp_px(sx, sy, SP_WHITE);
        } else {
            sp_fill(sx - 1, sy - 1, 2, 2, s->col);
        }
    }

    /* Top HUD row (separate snprintf buffers!) */
    char s_you[12], s_riv[12];
    snprintf(s_you, sizeof s_you, "%d", T->m[bot_i].score);
    snprintf(s_riv, sizeof s_riv, "%d", T->m[top_i].score);
    sp_hud_row(mp_role >= 0 ? (mp_role == 0 ? "P1*" : "P2*") : "YOU", s_you,
               mp_role >= 0 ? (mp_role == 0 ? "P2"  : "P1")  : "CPU", s_riv,
               "GOAL", "7");

    /* Compact Smash Dash charge bar below bottom rail (strictly inside safe span) */
    float sm_rdy = 1.0f - sp_clampf(T->m[bot_i].smash_cd / 0.55f, 0.0f, 1.0f);
    const int sx0 = 60, sy0 = 263, sw = 120, sh = 10;
    sp_fill(sx0, sy0, sw, sh, sp_th.bg);
    sp_frame(sx0, sy0, sw, sh, sp_th.dim);
    sp_text(SP_F_S, sx0 + 5, sy0 + 1, "SMASH", sm_rdy >= 0.99f ? sp_th.bright : SP_MUTED);
    sp_bar(sx0 + 46, sy0 + 3, 68, 4, sm_rdy,
           T->m[bot_i].smash_t > 0.0f ? SP_WHITE : (sm_rdy >= 0.99f ? SP_GOLD : sp_th.accent));

    /* Goal & Victory banners */
    if (winner != 0) {
        bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
        const char *msg = i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
        sp_banner(SP_W / 2, 138, msg, i_won ? SP_GOLD : SP_RED);
    } else if (T->goal_pause > 0.15f && T->last_scorer >= 0) {
        bool my_goal = (T->last_scorer == bot_i);
        sp_banner(SP_W / 2, 138, my_goal ? "GOAL!" : "SCORED ON!", my_goal ? SP_GOLD : SP_RED);
    }
}

/* ---- score & verdict -------------------------------------------------------- */
static int32_t score(void)
{
    if (!T) return 0;
    int my_i = (mp_role == 1) ? 1 : 0;
    bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
    return (int32_t)(T->m[my_i].score * 150 + (i_won ? 500 : 0));
}

static const char *verdict(void)
{
    if (mp_role >= 0) {
        bool i_won = (winner == mp_role + 1);
        return i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
    }
    return winner == 1 ? "TABLE CHAMP!" : "OUTSCORED!";
}

/* ---- palettes, launcher icon, boot mascot & 16-bar arcade synth music ------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { {  44, 152, 255 }, { 226, 244, 255 }, { 12, 18, 30 }, { 24, 34, 54 } }, /* ARCADE */
    { {  64, 224, 255 }, { 224, 250, 255 }, { 10, 14, 22 }, { 22, 30, 44 } }, /* STEEL */
    { { 255, 196,  54 }, { 255, 244, 210 }, { 16, 28, 48 }, { 28, 48, 78 } }, /* PING */
};

/* Mode-aware launcher card icon strictly clipped inside [cx-99..cx+99, cy-49..cy+49] */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;

    const int x0 = cx - 99, y0 = cy - 49, w = 198, h = 98;
    const int tx = x0 + 8, ty = y0 + 7, tw = w - 16, th = h - 14;
    const int dx = tx + 6, dy = ty + 6, dw = tw - 12, dh = th - 12;

    /* Rich venue floor surround + grounded table drop shadow */
    if (m == 0) {
        sp_vgrad(x0, y0, w, h, RGB(20, 23, 38), RGB(12, 14, 24));
        for (int py = y0 + 2; py < y0 + h - 1; py += 6)
            for (int px = x0 + 2; px < x0 + w - 1; px += 8)
                if (px < tx || px > tx + tw || py < ty || py > ty + th)
                    sp_px(px, py, ((px + py) & 8) ? RGB(42, 86, 114) : RGB(104, 42, 64));
        sp_dim_rect(tx + 3, ty + 4, tw, th, 145);

        /* 3D brushed aluminum outer rails + corner bumpers */
        sp_rrect(tx, ty, tw, th, 6, RGB(154, 166, 182));
        sp_rrect_frame(tx, ty, tw, th, 6, RGB(58, 66, 78));
        sp_rrect_frame(tx + 1, ty + 1, tw - 2, th - 2, 5, RGB(228, 236, 244));
        sp_fill(dx - 2, dy - 2, dw + 4, dh + 4, RGB(78, 88, 102));
        /* 4 rubber corner bumpers */
        for (int cyi = 0; cyi < 2; cyi++) {
            for (int cxi = 0; cxi < 2; cxi++) {
                int bx = cxi == 0 ? tx : (tx + tw - 11);
                int by = cyi == 0 ? ty : (ty + th - 11);
                sp_rrect(bx, by, 11, 11, 3, RGB(34, 38, 48));
                sp_px(bx + 4, by + 4, RGB(188, 198, 210));
            }
        }
        /* Creamy spotlight deck */
        sp_fill(dx, dy, dw, dh, RGB(228, 234, 236));
        sp_ellipse(cx, cy, 68, 30, RGB(242, 245, 242));
        sp_ellipse(cx, cy, 38, 18, RGB(252, 253, 250));
        sp_dim_rect(dx, dy, dw, 2, 216);
        sp_dim_rect(dx, dy, 2, dh, 216);
        for (int py = dy + 7; py <= dy + dh - 7; py += 10)
            for (int px = dx + 9; px <= dx + dw - 9; px += 12)
                sp_px(px, py, RGB(188, 200, 212));

        /* Dynamo multi-ring center emblem & blue goal creases */
        px_t red = RGB(220, 38, 52), blu = RGB(38, 112, 216);
        sp_fill(cx - 1, dy, 2, dh, red);
        sp_circle(cx, cy, 17, red);
        sp_circle(cx, cy, 16, red);
        sp_circle(cx, cy, 13, blu);
        sp_disc(cx, cy, 3, red);
        sp_px(cx, cy, SP_WHITE);
        /* Recessed illuminated left & right goals */
        sp_fill(tx + 1, cy - 18, 5, 36, RGB(10, 12, 18));
        sp_fill(tx + 2, cy - 16, 1, 32, RGB(52, 208, 255));
        sp_fill(tx + tw - 6, cy - 18, 5, 36, RGB(10, 12, 18));
        sp_fill(tx + tw - 3, cy - 16, 1, 32, RGB(255, 62, 76));
        for (int d = -90; d <= 90; d += 8) {
            float a = (float)d * (SP_PI / 180.0f);
            int ex = (int)lroundf(sp_cos(a) * 18.0f);
            int ey = (int)lroundf(sp_sin(a) * 20.0f);
            sp_px(dx + ex, cy + ey, blu);
            sp_px(dx + dw - 1 - ex, cy + ey, blu);
        }
    } else if (m == 1) {
        sp_vgrad(x0, y0, w, h, RGB(18, 23, 32), RGB(11, 14, 22));
        for (int py = y0 + 18; py < y0 + h; py += 24) sp_fill(x0, py, w, 1, RGB(8, 10, 16));
        for (int px = x0 + 24; px < x0 + w; px += 32) sp_fill(px, y0, 1, h, RGB(8, 10, 16));
        sp_dim_rect(tx + 3, ty + 4, tw, th, 145);

        /* Riveted brushed steel frame */
        sp_rrect(tx, ty, tw, th, 6, RGB(88, 100, 118));
        sp_rrect_frame(tx, ty, tw, th, 6, RGB(28, 34, 44));
        sp_rrect_frame(tx + 1, ty + 1, tw - 2, th - 2, 5, RGB(174, 188, 206));
        sp_fill(dx - 2, dy - 2, dw + 4, dh + 4, RGB(34, 42, 54));
        /* Brushed gunmetal deck with diagonal specular sheen */
        for (int py = dy; py < dy + dh; py++) {
            px_t *row = sp_fb + py * SP_W;
            int bc = 120 - (py - dy) * 2;
            for (int px = dx; px < dx + dw; px++) {
                int dd = (px - dx) - bc;
                if (dd < 0) dd = -dd;
                int sh = dd < 34 ? ((34 - dd) * 24) / 34 : 0;
                int v = 50 + sh + (((py * 19) & 3) - 1);
                row[px] = RGB(v, v + 8, v + 18);
            }
        }
        sp_dim_rect(dx, dy, dw, 2, 188);
        sp_dim_rect(dx, dy, 2, dh, 188);
        /* Glowing cyan center & recessed LED goals */
        sp_fill_add(cx - 1, dy, 3, dh, RGB(18, 72, 102));
        sp_line(cx, dy, cx, dy + dh - 1, RGB(114, 232, 255));
        sp_circle_add(cx, cy, 17, RGB(22, 92, 128));
        sp_circle(cx, cy, 16, RGB(114, 232, 255));
        sp_fill(tx + 1, cy - 18, 5, 36, RGB(8, 10, 16));
        sp_fill(tx + tw - 6, cy - 18, 5, 36, RGB(8, 10, 16));
        sp_fill(tx + 3, cy - 16, 2, 32, RGB(68, 228, 255));
        sp_fill(tx + tw - 5, cy - 16, 2, 32, RGB(255, 188, 52));
    } else {
        /* Warm hardwood clubroom planks around matte blue tournament ping-pong table */
        for (int py = y0, row = 0; py < y0 + h; py += 14, row++) {
            int ph = (py + 14 > y0 + h) ? (y0 + h - py) : 14;
            sp_fill(x0, py, w, ph, (row & 1) ? RGB(110, 68, 38) : RGB(126, 82, 46));
            sp_fill(x0, py, w, 1, RGB(62, 36, 18));
            if (ph > 5) sp_fill(x0, py + 5, w, 1, RGB(140, 92, 54));
        }
        sp_dim_rect(tx + 3, ty + 4, tw, th, 142);

        sp_rrect(tx, ty, tw, th, 5, RGB(26, 36, 56));
        sp_rrect_frame(tx, ty, tw, th, 5, RGB(78, 98, 132));
        sp_fill(dx, dy, dw, dh, RGB(20, 76, 150));
        sp_ellipse(cx, cy, 68, 30, RGB(28, 96, 178));
        sp_ellipse(cx, cy, 38, 18, RGB(36, 110, 196));
        sp_frame(dx + 1, dy + 1, dw - 2, dh - 2, RGB(244, 248, 254));
        sp_line(dx + 2, cy, dx + dw - 3, cy, RGB(226, 236, 248));

        /* Realistic vertical white mesh net with cast shadow & metal clamps */
        sp_dim_rect(cx + 2, dy + 1, 5, dh - 2, 168);
        for (int py = dy + 2; py <= dy + dh - 2; py += 4)
            sp_line(cx - 2, py, cx + 2, py, RGB(182, 204, 228));
        sp_fill(cx - 1, dy - 1, 2, dh + 2, SP_WHITE);
        sp_fill(cx - 4, ty, 8, 7, RGB(78, 88, 102));
        sp_frame(cx - 4, ty, 8, 7, RGB(184, 196, 212));
        sp_fill(cx - 4, ty + th - 7, 8, 7, RGB(78, 88, 102));
        sp_frame(cx - 4, ty + th - 7, 8, 7, RGB(184, 196, 212));
    }

    /* Crisp constant-speed straight-line rally with real rail bounces & mallet strikes!
     * Mallets sit around cx +- 54 (R=11), puck R=6 -> exact contact at x = cx +- 37.
     * Four seamless rally legs (each 0.25 of cycle):
     *   Leg 0: Left (cx-37, cy-12) -> Top rail (cx+0, cy-29) -> Right (cx+37, cy+10)
     *   Leg 1: Right (cx+37, cy+10) -> Straight shot -> Left (cx-37, cy+14)
     *   Leg 2: Left (cx-37, cy+14) -> Bot rail (cx-2, cy+29) -> Right (cx+37, cy-14)
     *   Leg 3: Right (cx+37, cy-14) -> Straight shot -> Left (cx-37, cy-12) */
    const float u = fmodf(t * 0.42f, 1.0f);
    const int leg = (int)(u * 4.0f) & 3;
    const float s = (u * 4.0f) - (float)leg; /* 0..1 linear progress inside leg */

    const float hit_x = (m == 2) ? 41.0f : 37.0f;
    const float rail_y = 28.0f;
    float px = (float)cx, py = (float)cy;
    float pvx = 0.0f, pvy = 0.0f;
    float spark_x = 0.0f, spark_y = 0.0f, spark_a = 0.0f;

    /* Helper targets for left (yL) & right (yR) mallet strikes */
    float yL_cur, yL_nxt, yR_cur, yR_nxt;
    float m1_punch = 0.0f, m2_punch = 0.0f;

    if (leg == 0) {
        /* Left strike -> top rail bank-shot (or direct cross-court rally in PING) -> right receive */
        if (m == 2) {
            px = (float)cx + sp_lerp(-hit_x, hit_x, s);
            py = (float)cy + sp_lerp(-12.0f, 10.0f, s);
            pvx = hit_x * 2.0f; pvy = 22.0f;
        } else if (s < 0.48f) {
            float k = s / 0.48f;
            px = (float)cx + sp_lerp(-hit_x, 0.0f, k);
            py = (float)cy + sp_lerp(-12.0f, -rail_y, k);
            pvx = hit_x; pvy = -16.0f;
        } else {
            float k = (s - 0.48f) / 0.52f;
            px = (float)cx + sp_lerp(0.0f, hit_x, k);
            py = (float)cy + sp_lerp(-rail_y, 10.0f, k);
            pvx = hit_x; pvy = 38.0f;
        }
        yL_cur = -12.0f; yL_nxt = 14.0f;
        yR_cur = -14.0f; yR_nxt = 10.0f;
        if (s < 0.16f) { m1_punch = 1.0f - s / 0.16f; spark_x = (float)cx - hit_x - 3.0f; spark_y = (float)cy - 12.0f; spark_a = m1_punch; }
        else if (m != 2 && s > 0.44f && s < 0.60f) { spark_x = (float)cx; spark_y = (float)cy - rail_y - 3.0f; spark_a = 1.0f - fabsf(s - 0.50f) / 0.10f; }
    } else if (leg == 1) {
        /* Right straight strike -> left receive */
        px = (float)cx + sp_lerp(hit_x, -hit_x, s);
        py = (float)cy + sp_lerp(10.0f, 14.0f, s);
        pvx = -hit_x * 2.0f; pvy = 4.0f;
        yL_cur = -12.0f; yL_nxt = 14.0f;
        yR_cur = 10.0f;  yR_nxt = -14.0f;
        if (s < 0.16f) { m2_punch = 1.0f - s / 0.16f; spark_x = (float)cx + hit_x + 3.0f; spark_y = (float)cy + 10.0f; spark_a = m2_punch; }
    } else if (leg == 2) {
        /* Left strike -> bottom rail bank-shot (or direct cross-court rally in PING) -> right receive */
        if (m == 2) {
            px = (float)cx + sp_lerp(-hit_x, hit_x, s);
            py = (float)cy + sp_lerp(14.0f, -14.0f, s);
            pvx = hit_x * 2.0f; pvy = -28.0f;
        } else if (s < 0.48f) {
            float k = s / 0.48f;
            px = (float)cx + sp_lerp(-hit_x, -2.0f, k);
            py = (float)cy + sp_lerp(14.0f, rail_y, k);
            pvx = hit_x; pvy = 14.0f;
        } else {
            float k = (s - 0.48f) / 0.52f;
            px = (float)cx + sp_lerp(-2.0f, hit_x, k);
            py = (float)cy + sp_lerp(rail_y, -14.0f, k);
            pvx = hit_x; pvy = -42.0f;
        }
        yL_cur = 14.0f; yL_nxt = -12.0f;
        yR_cur = 10.0f; yR_nxt = -14.0f;
        if (s < 0.16f) { m1_punch = 1.0f - s / 0.16f; spark_x = (float)cx - hit_x - 3.0f; spark_y = (float)cy + 14.0f; spark_a = m1_punch; }
        else if (m != 2 && s > 0.44f && s < 0.60f) { spark_x = (float)cx - 2.0f; spark_y = (float)cy + rail_y + 3.0f; spark_a = 1.0f - fabsf(s - 0.50f) / 0.10f; }
    } else {
        /* Right straight strike -> left receive */
        px = (float)cx + sp_lerp(hit_x, -hit_x, s);
        py = (float)cy + sp_lerp(-14.0f, -12.0f, s);
        pvx = -hit_x * 2.0f; pvy = 2.0f;
        yL_cur = 14.0f;  yL_nxt = -12.0f;
        yR_cur = -14.0f; yR_nxt = 10.0f;
        if (s < 0.16f) { m2_punch = 1.0f - s / 0.16f; spark_x = (float)cx + hit_x + 3.0f; spark_y = (float)cy - 14.0f; spark_a = m2_punch; }
    }

    /* Smooth mallet tracking: each mallet glides to meet the puck right before contact */
    float sm_s = s * s * (3.0f - 2.0f * s);
    float m1yf = (leg == 1 || leg == 3) ? sp_lerp(yL_cur, yL_nxt, sm_s) : yL_cur;
    float m2yf = (leg == 0 || leg == 2) ? sp_lerp(yR_cur, yR_nxt, sm_s) : yR_cur;
    int m1y = cy + (int)lroundf(m1yf);
    int m2y = cy + (int)lroundf(m2yf);
    int m1x = cx - 54 + (int)lroundf(m1_punch * 4.0f);
    int m2x = cx + 54 - (int)lroundf(m2_punch * 4.0f);

    /* Short velocity-aligned motion trail behind puck */
    float plen = sqrtf(pvx * pvx + pvy * pvy);
    float tdx = plen > 0.1f ? (-pvx / plen) : 0.0f;
    float tdy = plen > 0.1f ? (-pvy / plen) : 0.0f;
    if (m != 2) {
        px_t trc = (m == 0) ? RGB(255, 226, 130) : RGB(68, 228, 255);
        for (int k = 1; k <= 3; k++) {
            int txp = sp_clampi((int)lroundf(px + tdx * (float)(k * 4)), dx + 4, dx + dw - 5);
            int typ = sp_clampi((int)lroundf(py + tdy * (float)(k * 4)), dy + 4, dy + dh - 5);
            sp_disc_add(txp, typ, 4 - k, sp_scale(trc, 95 - k * 24));
        }
    }

    if (m == 0) {
        /* Sculpted 3D Cobalt & Crimson mallets + ridged yellow puck */
        sp_shadow_ellipse(m1x + 2, m1y + 3, 11, 10, 150);
        sp_disc(m1x, m1y, 11, RGB(14, 44, 118));
        sp_disc(m1x, m1y, 10, RGB(34, 108, 236));
        sp_disc(m1x, m1y, 6, RGB(18, 62, 158));
        sp_disc(m1x + 1, m1y + 1, 4, RGB(12, 22, 42));
        sp_disc(m1x, m1y, 4, RGB(68, 152, 255));
        sp_px(m1x - 1, m1y - 1, SP_WHITE);

        sp_shadow_ellipse(m2x + 2, m2y + 3, 11, 10, 150);
        sp_disc(m2x, m2y, 11, RGB(108, 12, 24));
        sp_disc(m2x, m2y, 10, RGB(224, 38, 56));
        sp_disc(m2x, m2y, 6, RGB(146, 18, 34));
        sp_disc(m2x + 1, m2y + 1, 4, RGB(42, 12, 18));
        sp_disc(m2x, m2y, 4, RGB(252, 92, 108));
        sp_px(m2x - 1, m2y - 1, SP_WHITE);

        int ix = (int)lroundf(px), iy = (int)lroundf(py);
        sp_shadow_ellipse(ix + 2, iy + 2, 6, 6, 150);
        sp_disc(ix, iy, 6, RGB(154, 96, 8));
        sp_disc(ix, iy, 5, RGB(255, 206, 32));
        sp_circle(ix, iy, 3, RGB(214, 38, 52));
        sp_px(ix - 2, iy - 2, SP_WHITE);
    } else if (m == 1) {
        /* Titanium LED strikers + plasma-ring puck */
        sp_shadow_ellipse(m1x + 2, m1y + 3, 11, 10, 150);
        sp_disc(m1x, m1y, 11, RGB(58, 68, 82));
        sp_circle_add(m1x, m1y, 9, RGB(42, 156, 188));
        sp_circle(m1x, m1y, 8, RGB(68, 228, 255));
        sp_disc(m1x, m1y, 4, RGB(184, 198, 214));
        sp_px(m1x - 1, m1y - 1, SP_WHITE);

        sp_shadow_ellipse(m2x + 2, m2y + 3, 11, 10, 150);
        sp_disc(m2x, m2y, 11, RGB(58, 68, 82));
        sp_circle_add(m2x, m2y, 9, RGB(172, 116, 26));
        sp_circle(m2x, m2y, 8, RGB(255, 182, 48));
        sp_disc(m2x, m2y, 4, RGB(184, 198, 214));
        sp_px(m2x - 1, m2y - 1, SP_WHITE);

        int ix = (int)lroundf(px), iy = (int)lroundf(py);
        sp_disc_add(ix, iy, 10, RGB(18, 72, 102));
        sp_disc(ix, iy, 6, RGB(46, 184, 236));
        sp_disc(ix, iy, 4, RGB(156, 246, 255));
        sp_disc(ix, iy, 2, SP_WHITE);
    } else {
        /* Real Oval Red & Charcoal-Black Ping-Pong Paddles with Flared Handles */
        /* Left Red Paddle */
        sp_shadow_ellipse(m1x + 2, m1y + 3, 10, 9, 150);
        sp_fill(m1x - 17, m1y - 2, 10, 5, RGB(186, 132, 74));
        sp_fill(m1x - 17, m1y - 2, 10, 2, RGB(236, 194, 134));
        sp_ellipse(m1x, m1y, 10, 9, RGB(236, 194, 134));
        sp_ellipse(m1x, m1y, 9, 8, RGB(214, 38, 52));
        sp_ellipse(m1x - 2, m1y - 2, 4, 3, RGB(248, 96, 108));
        /* Right Charcoal-Black Paddle */
        sp_shadow_ellipse(m2x + 2, m2y + 3, 10, 9, 150);
        sp_fill(m2x + 7, m2y - 2, 10, 5, RGB(186, 132, 74));
        sp_fill(m2x + 7, m2y - 2, 10, 2, RGB(236, 194, 134));
        sp_ellipse(m2x, m2y, 10, 9, RGB(236, 194, 134));
        sp_ellipse(m2x, m2y, 9, 8, RGB(34, 40, 54));
        sp_ellipse(m2x - 2, m2y - 2, 4, 3, RGB(78, 90, 114));

        /* Glossy white celluloid ball arcing cleanly over the center net */
        float arc = sp_sin(s * SP_PI);
        int z = (int)lroundf(arc * 10.0f);
        int ix = (int)lroundf(px), iy = (int)lroundf(py);
        sp_shadow_ellipse(ix + 2 + z / 2, iy + 3 + z / 2, 4, 3, 155);
        sp_disc(ix, iy - z / 2, 4, RGB(196, 204, 218));
        sp_disc(ix, iy - z / 2, 3, RGB(252, 252, 248));
        sp_px(ix - 1, iy - z / 2 - 1, SP_WHITE);
    }

    /* Crisp impact spark glint right at mallet strikes & rail rebounds */
    if (spark_a > 0.12f) {
        int sx = sp_clampi((int)lroundf(spark_x), dx + 3, dx + dw - 4);
        int sy = sp_clampi((int)lroundf(spark_y), dy + 3, dy + dh - 4);
        int sr = 2 + (int)lroundf(spark_a * 3.0f);
        px_t sc = (m == 1) ? RGB(114, 232, 255) : SP_GOLD;
        sp_line(sx - sr, sy, sx + sr, sy, sc);
        sp_line(sx, sy - sr, sx, sy + sr, sc);
        sp_px(sx, sy, SP_WHITE);
    }
}

/* Boot parade mascot: tactile arcade red mallet striking neon-yellow puck (fixed RGB!) */
static void mascot(int x, int y, float t)
{
    int cy = y - 16;
    int kick = (int)lroundf(sp_sin(t * 7.5f) * 3.0f);

    /* Red arcade mallet gliding right */
    sp_shadow_ellipse(x - 5, cy + 5, 11, 5, 150);
    sp_disc(x - 6, cy, 10, RGB(108, 12, 24));
    sp_disc(x - 6, cy, 9, RGB(224, 38, 56));
    sp_circle(x - 6, cy, 8, RGB(255, 124, 136));
    sp_disc(x - 6, cy, 5, RGB(146, 18, 34));
    sp_disc(x - 6, cy, 4, RGB(246, 68, 84));
    sp_px(x - 7, cy - 1, SP_WHITE);

    /* Neon-yellow ridged puck launching ahead with sparks */
    int px = x + 12 + (kick > 0 ? kick : 0);
    sp_shadow_ellipse(px + 1, cy + 5, 6, 3, 150);
    sp_disc(px, cy + 1, 6, RGB(154, 96, 8));
    sp_disc(px, cy + 1, 5, RGB(255, 206, 32));
    sp_circle(px, cy + 1, 3, RGB(224, 44, 58));
    sp_px(px - 2, cy - 1, SP_WHITE);
    if (kick > 1) {
        sp_line(x + 4, cy - 6, x + 7, cy - 9, RGB(255, 236, 132));
        sp_line(x + 5, cy + 6, x + 8, cy + 9, RGB(255, 236, 132));
    }
}

/* 16-bar upbeat arcade tabletop rhythm: exact 64.00 quarter notes per voice */
static const sp_song_t song = {
    .bpm = 144, .wave = { SP_WV_PULSE, SP_WV_SQUARE }, .vol = { 9, 8 },
    .ch = {
        /* Voice 0: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o5 c e g >c< a g e r | d f a >d< b a g r |"
        " e g b >e< d c <b a | g4 b4 >c4 r4 |"
        " o5 c r e g a g e c | d r f a b a g f |"
        " e r g b >c< b a g | g4 d4 g4 r4 |"
        " o5 a4 g f e4 g4 | f4 e d c4 e4 | d4 f4 a4 g f | e4 g4 >c4 r4 |"
        " o5 >c< a g e d f a g | e g >c< b a g f e | d f a >d< <b >d g b | >c4 r4 c4 r4",
        /* Voice 1: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o3 c r g r e r g r | d r a r f r a r |"
        " e r b r g r b r | g r >d< r c r g r |"
        " c r g r c r g r | d r a r d r a r |"
        " e r b r e r b r | g r >d< r g r d r |"
        " f r >c< r c r g r | d r a r c r g r | d r a r f r a r | c r g r e r g r |"
        " f r >c< r d r a r | c r g r a r >e< r | d r a r g r >d< r | c r g r c4 r4",
    },
};

const sp_game_t game_airpuck = {
    .name = "AIR PUCK", .sub = "TABLETOP PUCK DUEL",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "STICK: MOVE MALLET IN HALF", "B: POWER SMASH DASH", "FIRST TO 7 GOALS WINS" },
    .unit = " PTS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "ARCADE", "STEEL", "PING" },
    .start_mp = start_mp, .update_mp = update_mp,
};
