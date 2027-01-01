/* cavex.c -- ABYSS DIVER: a small submarine in a cave under the sea.
 *
 * The world of SPARKADE WORLDS: water that darkens with the depth, filled
 * rock with algae and glowing plants, a yellow submarine that pushes itself
 * along on air bubbles. The rules are CAVEX's, unchanged: turn the sub left
 * and right, run the propeller against the sinking, do not hit the rock too
 * hard. Dock softly and upright on the AIR stations (they are checkpoints)
 * and on the EXIT dock. Pearls give points and air, chains of jellyfish
 * sting in pulses.
 *
 * The page lets the player pick one of three sectors; here they are flown one
 * after the other as one run, and the score is the sum of what the page would
 * have sent to its board for each of them. The page's CHECKPOINT button may be
 * used without end; here a flight has three ships, in every mode, so that
 * it can be lost as every other game.
 *
 * All physics run in the page's world units (a cell of the map is 68); only
 * the drawing is scaled to the panel.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../sp.h"

#define CELL    68.0f
#define SHIP_R  13.5f
#define ROWS    16
#define COLS    26
#define WORLD_W (COLS * CELL)
#define WORLD_H (ROWS * CELL)
#define SC      0.6f                        /* world -> pixels */
#define VCX     120                         /* where the camera's centre is on the panel */
#define VCY     164
#define UP_ANG  (-SP_PI * 0.5f)

typedef struct {
    float gravity, thrust, rot, burn;
    float max_shield, bump_mult, safe_land, laser_period, mult;
} cfg_t;

static const cfg_t cfgs[3] = {
    { 158, 415, 3.45f, 3.5f, 160, 0.12f, 175, 3.9f, 1.0f },  /* NORMAL: sturdy hull, forgiving bumps & landing */
    { 215, 515, 3.85f, 5.4f, 100, 0.28f, 145, 2.8f, 1.35f }, /* FAST */
    { 285, 625, 4.2f,  7.5f, 1,   2.0f,  118, 2.1f, 1.75f }, /* EXTREME */
};

/* # rock, . open, S start pad, P refuel + checkpoint pad, F exit pad,
 * C energy core, L laser gate */
static const char *const maps[3][ROWS] = {
    {
        "##########################",
        "#........C....#..........#",
        "#.............#....C.....#",
        "#...####......#......F...#",
        "#...####..C......#########",
        "#................#.......#",
        "#........#####...L.......#",
        "#...P....#####...#..C....#",
        "######...#####...#.####..#",
        "#........#.......#.####..#",
        "#...C....#..####.........#",
        "#........#..####.........#",
        "#........#..####...###...#",
        "#........C.........###...#",
        "#..S.........###......C..#",
        "##########################",
    },
    {
        "##########################",
        "#..C........#......C.....#",
        "#...........#............#",
        "#..#####....L...#####....#",
        "#...............#####.C..#",
        "#...........#............#",
        "#....P......#...##.......#",
        "########....#...##....####",
        "#...........#............#",
        "#..C...######.....P...C..#",
        "#......######..######....#",
        "#..##..######..#######..L#",
        "#......C....#..#######...#",
        "#.......#####..#####.....#",
        "#..S....#####.........F..#",
        "##########################",
    },
    {
        "##########################",
        "#.....C......#...........#",
        "#............L.....C.....#",
        "#....................F...#",
        "#............#...#########",
        "#....P..######...........#",
        "#...####...........C.....#",
        "#..L.###.................#",
        "#......###########.......#",
        "#..C...###############.L.#",
        "#......#.............#...#",
        "#####..#.####....C...#...#",
        "#........####...L....#.C.#",
        "#........####........#...#",
        "#..S.....####.........P..#",
        "##########################",
    },
};
static const char *const sector_name[3] = { "01 KELP SHAFT", "02 CORAL MAZE", "03 THE TRENCH" };

#define C_PAD    RGB(79, 255, 226)          /* air stations, checkpoint messages */
#define C_EXIT   RGB(130, 255, 90)          /* open sea base airlock */
#define C_LOCK   RGB(255, 178, 58)          /* locked sea base (divers still missing) */
#define C_CORE   RGB(255, 136, 48)          /* rescue diver orange suit */
#define C_HURT   RGB(255, 120, 70)          /* chips of rock */
#define C_BUB    RGB(170, 236, 255)         /* air bubbles */
#define C_STING  RGB(255, 110, 220)         /* jellyfish awake */

#define N_EDGE  720
#define N_DRAW  420
#define N_PAD   6
#define N_CORE  12
#define N_LASER 6
#define N_SPARK 110
#define N_POP   4

typedef struct { float x1, y1, x2, y2; } edge_t;
typedef struct { float x, y, hw; char kind; bool visited; } pad_t;
typedef struct { float x, y; bool got; } core_t;
typedef struct { float x1, y1, x2, y2, phase; bool active, warn; } laser_t;
typedef struct { float x, y, vx, vy, life, max; px_t col; } spark_t;
typedef struct { float x, y, life; const char *text; px_t col; } pop_t;

enum { PLAYING, DYING, CLEARED };

typedef struct {
    const cfg_t *cfg;
    int mode, sector, state;
    int ships;                              /* left for the whole flight */
    float state_t;
    float global_t, run_time, score;
    int32_t bank;                           /* the sectors already flown */
    float shake, flash, bump_cd, dry_t, snd_t;
    bool thrusting;
    int bonus_time, bonus_fuel, bonus_total, cores_got;

    /* the ship */
    float x, y, vx, vy, angle, fuel, shield;
    pad_t *landed;
    float resp_x, resp_y;
    pad_t *cp;
    float cam_x, cam_y;
    int sh_x, sh_y;

    const char *banner, *banner2;
    char banner2_buf[28];
    px_t banner_col;
    float banner_t;

    int n_edge, n_draw, n_pad, n_core, n_laser;
    pad_t pad[N_PAD];
    core_t core[N_CORE];
    laser_t laser[N_LASER];
    pop_t pop[N_POP];
    spark_t spark[N_SPARK];
    edge_t edge[N_EDGE];                    /* what the ship hits, cell by cell as on the page */
    edge_t dedge[N_DRAW];                   /* the same, straight runs joined: what is drawn */
} game_t;

static game_t *G;
static int32_t final_score;
static const char *final_why;

/* ---- building a sector --------------------------------------------------- */
static bool solid(int r, int c)
{
    if (r < 0 || r >= ROWS || c < 0 || c >= COLS)
        return true;
    return maps[G->sector][r][c] == '#';
}

/* The outline of a rock cell, convex corners that face open space cut off.
 * Returns the number of points (4 .. 8); *open gets the open sides (bit 0 up,
 * 1 down, 2 left, 3 right). */
static int cell_poly(int r, int c, float pts[8][2], int *open)
{
    bool nu = !solid(r - 1, c), nd = !solid(r + 1, c), nl = !solid(r, c - 1), nr = !solid(r, c + 1);
    float x0 = (float)c * CELL, y0 = (float)r * CELL, x1 = x0 + CELL, y1 = y0 + CELL;
    const float chf = CELL * 0.28f;
    int n = 0;
#define PT(X, Y) do { pts[n][0] = (X); pts[n][1] = (Y); n++; } while (0)
    if (nu && nl) { PT(x0, y0 + chf); PT(x0 + chf, y0); } else PT(x0, y0);
    if (nu && nr) { PT(x1 - chf, y0); PT(x1, y0 + chf); } else PT(x1, y0);
    if (nd && nr) { PT(x1, y1 - chf); PT(x1 - chf, y1); } else PT(x1, y1);
    if (nd && nl) { PT(x0 + chf, y1); PT(x0, y1 - chf); } else PT(x0, y1);
#undef PT
    if (open)
        *open = (nu ? 1 : 0) | (nd ? 2 : 0) | (nl ? 4 : 0) | (nr ? 8 : 0);
    return n;
}

static void build_sector(void)
{
    game_t *g = G;
    g->n_edge = g->n_draw = g->n_pad = g->n_core = g->n_laser = 0;
    g->landed = g->cp = NULL;
    float sx = CELL * 3.0f, sy = CELL * 14.0f;

    /* Bitmasks selecting well-spaced rescue divers per sector & mode:
     * NORMAL = 3 divers, FAST = 4 divers, EXTREME = 5 divers */
    static const uint16_t diver_mask[3][3] = {
        { (1u << 1) | (1u << 2) | (1u << 4),
          (1u << 1) | (1u << 2) | (1u << 4) | (1u << 5),
          (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4) | (1u << 5) }, /* Sector 0 */
        { (1u << 1) | (1u << 3) | (1u << 4),
          (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4),
          (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) }, /* Sector 1 */
        { (1u << 0) | (1u << 1) | (1u << 3),
          (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4),
          (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) }, /* Sector 2 */
    };
    uint16_t dmask = diver_mask[g->sector][sp_clampi(g->mode, 0, 2)];
    int c_idx = 0;

    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            char ch = maps[g->sector][r][c];
            float x0 = (float)c * CELL, y0 = (float)r * CELL, x1 = x0 + CELL, y1 = y0 + CELL;
            float cx = x0 + CELL * 0.5f, cy = y0 + CELL * 0.5f;
            if (ch == '#') {
                float pts[8][2];
                int open, n = cell_poly(r, c, pts, &open);
                for (int i = 0; i < n; i++) {
                    float *a = pts[i], *b = pts[(i + 1) % n];
                    float mx = (a[0] + b[0]) * 0.5f, my = (a[1] + b[1]) * 0.5f;
                    bool top = fabsf(my - y0) < 0.5f, bot = fabsf(my - y1) < 0.5f;
                    bool lef = fabsf(mx - x0) < 0.5f, rig = fabsf(mx - x1) < 0.5f;
                    if ((top && !(open & 1)) || (bot && !(open & 2)) || (lef && !(open & 4)) || (rig && !(open & 8)))
                        continue;
                    if (g->n_edge < N_EDGE)
                        g->edge[g->n_edge++] = (edge_t){ a[0], a[1], b[0], b[1] };
                }
            } else if (ch == 'S' || ch == 'P' || ch == 'F') {
                if (g->n_pad < N_PAD) {
                    pad_t *p = &g->pad[g->n_pad++];
                    *p = (pad_t){ cx, y1 - 6.0f, CELL * 0.44f, ch, ch == 'S' };
                    if (ch == 'S') {
                        sx = cx;
                        sy = y1 - 6.0f - SHIP_R - 1.0f;
                        g->landed = p;
                    }
                }
            } else if (ch == 'C') {
                if ((dmask & (1u << c_idx)) && g->n_core < N_CORE)
                    g->core[g->n_core++] = (core_t){ cx, cy, false };
                c_idx++;
            } else if (ch == 'L') {
                /* from rock to rock along the narrower way */
                int u = r, d = r, l = c, ri = c;
                while (u > 0 && !solid(u - 1, c)) u--;
                while (d < ROWS - 1 && !solid(d + 1, c)) d++;
                while (l > 0 && !solid(r, l - 1)) l--;
                while (ri < COLS - 1 && !solid(r, ri + 1)) ri++;
                bool horiz = (ri - l) <= (d - u);
                if (g->n_laser < N_LASER)
                    g->laser[g->n_laser++] = (laser_t){
                        horiz ? (float)l * CELL : cx, horiz ? cy : (float)u * CELL,
                        horiz ? (float)(ri + 1) * CELL : cx, horiz ? cy : (float)(d + 1) * CELL,
                        fmodf((float)r * 0.7f + (float)c * 1.1f, 3.14f), false, false };
            }
        }
    }

    /* for drawing: join the straight pieces of neighbouring cells */
    int n = g->n_edge < N_DRAW ? g->n_edge : N_DRAW;
    edge_t *e = g->dedge;
    memcpy(e, g->edge, sizeof(edge_t) * (size_t)n);
    for (int i = 0; i < n; i++) {
        bool again = true;
        while (again) {
            again = false;
            bool hi = e[i].y1 == e[i].y2, vi = e[i].x1 == e[i].x2;
            if (!hi && !vi)
                break;
            for (int j = 0; j < n; j++) {
                if (j == i || e[j].x1 != e[i].x2 || e[j].y1 != e[i].y2)
                    continue;
                if (hi ? (e[j].y1 != e[j].y2 || (e[j].x2 > e[j].x1) != (e[i].x2 > e[i].x1))
                       : (e[j].x1 != e[j].x2 || (e[j].y2 > e[j].y1) != (e[i].y2 > e[i].y1)))
                    continue;
                e[i].x2 = e[j].x2;
                e[i].y2 = e[j].y2;
                e[j] = e[--n];
                if (i == n) {               /* the piece we were growing was the last one */
                    i = j;
                }
                again = true;
                break;
            }
        }
    }
    g->n_draw = n;

    g->x = sx; g->y = sy;
    g->resp_x = sx; g->resp_y = sy;
}

static void show_banner(const char *a, const char *b, px_t col, float dur)
{
    G->banner = a;
    G->banner2 = b;
    G->banner_col = col;
    G->banner_t = dur;
}

static void reset_ship(float x, float y, pad_t *pad)
{
    game_t *g = G;
    g->x = x; g->y = y; g->vx = g->vy = 0;
    g->angle = UP_ANG;
    g->fuel = 100;
    g->shield = g->cfg->max_shield;
    if (pad)
        g->landed = pad;
    g->cam_x = x; g->cam_y = y;
    g->dry_t = 0;
    g->thrusting = false;
}

static int divers_saved(const game_t *g)
{
    int n = 0;
    for (int i = 0; i < g->n_core; i++)
        if (g->core[i].got) n++;
    return n;
}

static void start_sector(int s)
{
    game_t *g = G;
    g->sector = s;
    build_sector();
    g->state = PLAYING;
    g->run_time = 0; g->score = 0; g->shake = 0; g->flash = 0; g->bump_cd = 0;
    memset(g->spark, 0, sizeof g->spark);
    memset(g->pop, 0, sizeof g->pop);
    reset_ship(g->x, g->y, NULL);
    snprintf(g->banner2_buf, sizeof g->banner2_buf, "RESCUE ALL %d DIVERS!", g->n_core);
    show_banner(sector_name[s], g->banner2_buf, sp_th.bright, 2.2f);
}

static void start(int mode)
{
    final_score = 0;
    final_why = NULL;
    G = sp_alloc(sizeof(game_t));
    if (!G)
        return;
    G->mode = mode;
    G->cfg = &cfgs[mode];
    G->ships = 3;
    sp_voice(SP_WV_TRI);
    start_sector(0);
}

/* ---- effects ------------------------------------------------------------- */
static void add_spark(float x, float y, float vx, float vy, float life, float max, px_t col)
{
    for (int i = 0; i < N_SPARK; i++) {
        spark_t *p = &G->spark[i];
        if (p->life <= 0) {
            *p = (spark_t){ x, y, vx, vy, life, max, col };
            return;
        }
    }
}

static void emit_sparks(float x, float y, px_t col, int n, float spd)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU;
        float v = (0.3f + sp_rndf() * 0.85f) * spd;
        add_spark(x, y, sp_cos(a) * v, sp_sin(a) * v, 0.25f + sp_rndf() * 0.3f, 0.55f, col);
    }
}

static void add_pop(float x, float y, const char *text, px_t col, float life)
{
    pop_t *best = &G->pop[0];
    for (int i = 0; i < N_POP; i++)
        if (G->pop[i].life < best->life)
            best = &G->pop[i];
    *best = (pop_t){ x, y, life, text, col };
}

/* the sounds of the deep: soft, round, a sonar now and then */
static void snd_core(bool all_done)
{
    sp_tone(988, 40); sp_tone(1319, 40); sp_tone(1760, 75);
    if (all_done) {
        sp_tone(2093, 90);
        sp_tone(2637, 130);
    }
}
static void snd_locked(void) { sp_tone(330, 55); sp_tone(247, 90); }
static void snd_land(bool exit_pad)
{
    static const uint16_t a[5] = { 392, 523, 587, 784, 1047 };
    sp_snd_flush();
    if (exit_pad)
        for (int i = 0; i < 5; i++) sp_tone(a[i], i == 4 ? 140 : 60);
    else {                                  /* the clunk of the dock, a sonar ping */
        sp_sweep(220, 110, 40);
        sp_tone(1319, 50);
        sp_tone(988, 90);
    }
}
static void snd_bump(void) { sp_snd_flush(); sp_sweep(170, 70, 90); }
static void snd_boom(void) { sp_snd_flush(); sp_noise(70); sp_sweep(260, 40, 260); }
static void snd_bubble(void)
{
    unsigned f = 150u + (unsigned)sp_rnd(120);
    sp_sweep(f, f + 170u, 24);
}

/* ---- the end of a flight ------------------------------------------------- */
static void destroy(const char *why)
{
    game_t *g = G;
    emit_sparks(g->x, g->y, SP_WHITE, 22, 260);
    emit_sparks(g->x, g->y, C_BUB, 24, 220);
    g->state = DYING;
    g->state_t = 0;
    g->thrusting = false;
    if (g->shake < 0.4f) g->shake = 0.4f;
    final_why = why;
    snd_boom();
}

static void extract(void)
{
    game_t *g = G;
    g->state = CLEARED;
    g->state_t = 0;
    g->thrusting = false;
    g->cores_got = 0;
    for (int i = 0; i < g->n_core; i++)
        if (g->core[i].got) g->cores_got++;
    int tb = (int)floorf((90.0f - g->run_time) * 40.0f + 0.5f);
    if (tb < 200) tb = 200;
    int fb = (int)floorf(g->fuel * 15.0f + 0.5f);
    g->bonus_time = tb;
    g->bonus_fuel = fb;
    g->bonus_total = (int)floorf((g->score + 1500.0f + (float)tb + (float)fb) * g->cfg->mult + 0.5f);
    g->bank += g->bonus_total;
    g->score = 0;
    snd_land(true);
}

/* ---- one frame of time ---------------------------------------------------- */
static bool update(const sp_in_t *in, float dt)
{
    game_t *g = G;
    if (!g)
        return !(in->pressed & SP_B);
    const cfg_t *c = g->cfg;

    g->global_t += dt;
    if (g->banner_t > 0) g->banner_t -= dt;
    if (g->shake > 0) g->shake = fmaxf(0, g->shake - dt * 2.2f);
    if (g->flash > 0) g->flash = fmaxf(0, g->flash - dt * 2.4f);
    if (g->bump_cd > 0) g->bump_cd -= dt;
    g->sh_x = g->shake > 0 ? (int)((sp_rndf() - 0.5f) * g->shake * 16.0f * SC) : 0;
    g->sh_y = g->shake > 0 ? (int)((sp_rndf() - 0.5f) * g->shake * 16.0f * SC) : 0;

    float damp = powf(0.94f, dt * 60.0f);   /* the page: 0.94 per frame */
    for (int i = 0; i < N_SPARK; i++) {
        spark_t *p = &g->spark[i];
        if (p->life <= 0) continue;
        p->life -= dt;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
    }
    for (int i = 0; i < N_POP; i++)
        if (g->pop[i].life > 0) {
            g->pop[i].life -= dt;
            g->pop[i].y -= 28.0f * dt;
        }

    /* the gates pulse whatever happens to the ship */
    for (int i = 0; i < g->n_laser; i++) {
        laser_t *lz = &g->laser[i];
        float cyc = fmodf(g->global_t + lz->phase, c->laser_period) / c->laser_period;
        lz->active = cyc < 0.48f;
        lz->warn = cyc >= 0.85f;
    }

    if (g->state == DYING) {
        g->state_t += dt;
        if (g->state_t < 1.1f)
            return true;
        if (g->cp && --g->ships > 0) {
            /* the page's CHECKPOINT button: back to the last refuel pad for 250 points.
             * Not without end as there: three ships for a flight, in every mode */
            g->state = PLAYING;
            g->shake = g->flash = g->bump_cd = 0;
            g->score = fmaxf(0, g->score - 250.0f);
            reset_ship(g->resp_x, g->resp_y, g->cp);
            show_banner("BACK AT AIR STATION", g->ships == 1 ? "LAST SUB  -250" : "2 SUBS LEFT  -250", C_PAD, 2.0f);
            final_why = NULL;
            return true;
        }
        final_score = g->bank + (int32_t)floorf(g->score);
        return false;
    }
    if (g->state == CLEARED) {
        g->state_t += dt;
        if (g->state_t > 4.0f || (g->state_t > 0.8f && (in->pressed & SP_B))) {
            if (g->sector >= 2) {
                final_score = g->bank;
                final_why = "ALL DIVERS SAVED!";
                return false;
            }
            start_sector(g->sector + 1);
        }
        return true;
    }

    g->run_time += dt;

    /* turning: free in the air, a slight tilt on a pad */
    int rot = in->dx;
    if (!g->landed) {
        g->angle += (float)rot * c->rot * dt;
        if (g->angle > SP_PI) g->angle -= SP_TAU;
        if (g->angle < -SP_PI) g->angle += SP_TAU;
    } else if (rot) {
        g->angle += (float)rot * c->rot * 0.5f * dt;
        g->angle = sp_clampf(g->angle, UP_ANG - 0.5f, UP_ANG + 0.5f);
    }

    /* the engine */
    bool want = (in->held & (SP_B | SP_UP)) != 0;
    bool thrusting = want && g->fuel > 0;
    g->thrusting = thrusting;
    if (thrusting) {
        g->landed = NULL;
        float ca = sp_cos(g->angle), sa = sp_sin(g->angle);
        g->vx += ca * c->thrust * dt;
        g->vy += sa * c->thrust * dt;
        g->fuel = fmaxf(0, g->fuel - c->burn * dt);
        if (sp_rndf() < 0.85f * dt * 60.0f) {
            float a = g->angle + SP_PI + (sp_rndf() - 0.5f) * 0.5f;
            float v = 120.0f + sp_rndf() * 110.0f;
            add_spark(g->x - ca * 14.0f, g->y - sa * 14.0f, sp_cos(a) * v, sp_sin(a) * v,
                      0.22f, 0.22f, sp_rnd(2) ? C_BUB : SP_WHITE);
        }
        g->snd_t -= dt;
        if (g->snd_t <= 0) {                /* the bubbling of the propeller */
            g->snd_t = 0.085f;
            snd_bubble();
        }
    } else {
        g->snd_t = 0;
    }

    /* gravity and a little drag; or rest on a pad and fill up */
    if (!g->landed) {
        g->vy += c->gravity * dt;
        float drag = powf(0.84f, dt);
        g->vx *= drag; g->vy *= drag;
        g->x += g->vx * dt;
        g->y += g->vy * dt;
    } else if (g->landed->kind == 'P' || g->landed->kind == 'S' || g->landed->kind == 'F') {
        g->fuel = fminf(100.0f, g->fuel + 38.0f * dt);
        g->shield = fminf(c->max_shield, g->shield + 28.0f * dt);
    }

    /* 1. touching down on a pad: upright and gentle */
    for (int i = 0; i < g->n_pad; i++) {
        pad_t *pad = &g->pad[i];
        if (fabsf(g->x - pad->x) <= pad->hw - 2.0f && g->y + SHIP_R >= pad->y && g->y < pad->y + 8.0f && g->vy >= 0) {
            float ad = g->angle - UP_ANG;
            while (ad > SP_PI) ad -= SP_TAU;
            while (ad < -SP_PI) ad += SP_TAU;
            float spd = sqrtf(g->vx * g->vx + g->vy * g->vy);
            if (fabsf(ad) < 0.48f && spd <= c->safe_land) {
                g->y = pad->y - SHIP_R;
                g->vx = g->vy = 0;
                g->angle = UP_ANG;
                if (g->landed != pad) {
                    g->landed = pad;
                    if (pad->kind == 'F') {
                        int rem = g->n_core - divers_saved(g);
                        if (rem <= 0) {
                            extract();
                            return true;
                        }
                        /* Airlock stays sealed until all divers are rescued — still refills air/hull! */
                        snprintf(g->banner2_buf, sizeof g->banner2_buf, "RESCUE %d MORE!", rem);
                        show_banner("AIRLOCK SEALED", g->banner2_buf, C_LOCK, 1.8f);
                        add_pop(pad->x, pad->y - 62.0f, "NEED ALL DIVERS", C_LOCK, 1.2f);
                        snd_locked();
                    }
                    if (pad->kind == 'P') {
                        g->resp_x = pad->x; g->resp_y = pad->y - SHIP_R - 1.0f;
                        g->cp = pad;
                        if (!pad->visited) {
                            pad->visited = true;
                            g->score += 500.0f;
                            add_pop(pad->x, pad->y - 62.0f, "CHECKPOINT +500", C_PAD, 1.2f);
                            show_banner("FILLING AIR", "CHECKPOINT SAVED", C_PAD, 1.4f);
                            snd_land(false);
                        } else {
                            show_banner("FILLING AIR", NULL, C_PAD, 0.9f);
                        }
                    }
                }
            }
        }
    }

    /* 2. the rock: a circle against the cells' edges */
    for (int i = 0; i < g->n_edge; i++) {
        const edge_t *e = &g->edge[i];
        float dx = e->x2 - e->x1, dy = e->y2 - e->y1;
        float len2 = dx * dx + dy * dy;
        float t = ((g->x - e->x1) * dx + (g->y - e->y1) * dy) / len2;
        t = sp_clampf(t, 0, 1);
        float cx = e->x1 + dx * t, cy = e->y1 + dy * t;
        float nx = g->x - cx, ny = g->y - cy;
        float d2 = nx * nx + ny * ny;
        if (d2 >= SHIP_R * SHIP_R)
            continue;
        float d = sqrtf(d2);
        if (d <= 0.0001f)
            continue;
        float ux = nx / d, uy = ny / d;
        g->x = cx + ux * SHIP_R;
        g->y = cy + uy * SHIP_R;
        float vn = g->vx * ux + g->vy * uy;
        if (vn < 0) {
            float impact = -vn;
            g->vx -= 1.48f * vn * ux;
            g->vy -= 1.48f * vn * uy;
            g->vx *= 0.85f; g->vy *= 0.85f;
            float min_imp = g->mode == 0 ? 56.0f : 42.0f;
            if (impact > min_imp && g->bump_cd <= 0) {
                g->bump_cd = g->mode == 0 ? 0.30f : 0.22f;
                g->shield -= impact * c->bump_mult;
                g->shake = fminf(0.45f, impact * 0.003f);
                emit_sparks(cx, cy, C_HURT, 10, 180);
                if (g->shield <= 0) {
                    destroy("HULL CRUSHED");
                    return true;
                }
                snd_bump();
            }
        }
    }

    /* 3. stranded divers to rescue */
    for (int i = 0; i < g->n_core; i++) {
        core_t *co = &g->core[i];
        if (co->got) continue;
        float dx = g->x - co->x, dy = g->y - co->y;
        float d2 = dx * dx + dy * dy;
        /* Diver eagerly swims slightly toward nearby rescue sub */
        if (d2 < 54.0f * 54.0f && d2 > 4.0f) {
            float d = sqrtf(d2);
            co->x += (dx / d) * 34.0f * dt;
            co->y += (dy / d) * 34.0f * dt;
        }
        if (d2 < (16.0f + SHIP_R) * (16.0f + SHIP_R)) {
            co->got = true;
            g->score += 400.0f;
            g->fuel = fminf(100.0f, g->fuel + 22.0f);
            int saved = divers_saved(g);
            bool done = (saved >= g->n_core);
            emit_sparks(co->x, co->y, C_BUB, 12, 180);
            emit_sparks(co->x, co->y, done ? C_EXIT : C_CORE, 10, 210);
            if (done) {
                add_pop(co->x, co->y - 16.0f, "ALL SAVED!", C_EXIT, 1.2f);
                show_banner("ALL DIVERS ABOARD!", "DOCK AT SEA BASE!", C_EXIT, 2.3f);
            } else {
                add_pop(co->x, co->y - 14.0f, "SAVED! +400", C_CORE, 1.0f);
            }
            snd_core(done);
        }
    }

    /* 4. laser gates */
    for (int i = 0; i < g->n_laser; i++) {
        const laser_t *lz = &g->laser[i];
        if (!lz->active || g->bump_cd > 0) continue;
        float dx = lz->x2 - lz->x1, dy = lz->y2 - lz->y1, len2 = dx * dx + dy * dy;
        float t = sp_clampf(((g->x - lz->x1) * dx + (g->y - lz->y1) * dy) / len2, 0, 1);
        float cx = lz->x1 + dx * t, cy = lz->y1 + dy * t;
        float ex = g->x - cx, ey = g->y - cy;
        if (ex * ex + ey * ey < (SHIP_R + 3.0f) * (SHIP_R + 3.0f)) {
            g->bump_cd = 0.45f;
            g->shield -= (g->mode == 0) ? 26.0f : 45.0f;
            g->shake = 0.4f; g->flash = 0.3f;
            emit_sparks(cx, cy, SP_RED, 16, 220);
            if (g->shield <= 0) {
                destroy("HULL CRUSHED");
                return true;
            }
            snd_bump();
        }
    }

    /* Not on the page (there the player presses R): a ship that lies
     * somewhere with an empty tank is lost. */
    if (g->fuel <= 0 && !g->landed) {
        if (g->dry_t == 0)
            show_banner("NO AIR!", NULL, SP_RED, 2.0f);
        g->dry_t += dt;
        if (g->dry_t > 5.0f) {
            destroy("OUT OF AIR");
            return true;
        }
    } else {
        g->dry_t = 0;
    }

    /* the camera follows, looking a little ahead */
    float k = fminf(1.0f, dt * 6.5f);
    g->cam_x += (g->x + g->vx * 0.28f - g->cam_x) * k;
    g->cam_y += (g->y + g->vy * 0.24f - g->cam_y) * k;
    return true;
}

/* ---- drawing -------------------------------------------------------------- */
/* The look of the three moods: a sunlit reef, the twilight zone, the trench
 * at midnight. */
typedef struct {
    px_t water[3];              /* top, mid, deep abyss */
    px_t far_rock;              /* distant parallax cavern silhouettes */
    px_t rock, strata, rock_hi, speck;   /* layered rock strata & pebbles */
    px_t floor[2];              /* algae/moss ledge rim & under-shade */
    px_t rim[2];                /* ceiling/wall highlight & crevice shade */
    px_t ray;                   /* volumetric light shafts (added) */
    px_t plankton;              /* drifting bioluminescent motes */
    px_t fish;                  /* silhouettes of fish far behind */
    px_t grass[2], bulb, coral; /* swaying kelp, glowing anemones, coral */
} world_t;
static const world_t WORLD[3] = {
    {   /* reef */
        { RGB(18, 118, 148), RGB(8, 56, 94), RGB(2, 18, 44) },
        RGB(6, 40, 68),
        RGB(34, 48, 66), RGB(22, 32, 48), RGB(56, 76, 96), RGB(68, 88, 104),
        { RGB(114, 224, 152), RGB(40, 108, 86) }, { RGB(96, 134, 152), RGB(44, 62, 82) },
        RGB(14, 32, 30), RGB(80, 220, 210), RGB(8, 62, 94),
        { RGB(44, 180, 112), RGB(130, 240, 158) }, RGB(110, 255, 236), RGB(255, 118, 142),
    },
    {   /* twilight */
        { RGB(14, 58, 132), RGB(6, 26, 78), RGB(2, 6, 32) },
        RGB(6, 18, 58),
        RGB(28, 32, 68), RGB(18, 20, 48), RGB(50, 56, 104), RGB(62, 70, 122),
        { RGB(110, 184, 255), RGB(42, 72, 146) }, { RGB(84, 104, 174), RGB(38, 46, 98) },
        RGB(9, 16, 36), RGB(110, 200, 255), RGB(8, 28, 76),
        { RGB(44, 126, 224), RGB(120, 214, 255) }, RGB(130, 255, 224), RGB(214, 124, 255),
    },
    {   /* trench */
        { RGB(34, 14, 74), RGB(14, 6, 40), RGB(3, 2, 16) },
        RGB(18, 8, 44),
        RGB(42, 26, 64), RGB(26, 14, 44), RGB(68, 46, 98), RGB(84, 58, 114),
        { RGB(230, 104, 198), RGB(98, 34, 112) }, { RGB(124, 82, 164), RGB(58, 36, 90) },
        RGB(6, 4, 16), RGB(190, 130, 255), RGB(20, 8, 44),
        { RGB(166, 68, 204), RGB(255, 142, 234) }, RGB(150, 255, 136), RGB(255, 144, 68),
    },
};

static float ox, oy;                        /* world (0, 0) on the panel */
static inline int WX(float x) { return (int)floorf(x * SC + ox + 0.5f); }
static inline int WY(float y) { return (int)floorf(y * SC + oy + 0.5f); }

static int wrapi(float v, int m)
{
    int i = (int)floorf(v) % m;
    return i < 0 ? i + m : i;
}

/* depth-tinted water colour at world-projected screen y */
static px_t water_at(const world_t *w, int y)
{
    int t = sp_clampi((int)(((float)y - oy) * (256.0f / (WORLD_H * SC))), 0, 256);
    if (t < 128)
        return sp_mix(w->water[0], w->water[1], t * 2);
    return sp_mix(w->water[1], w->water[2], (t - 128) * 2);
}

/* distant rocky cavern ridges & craggy formations for parallax depth */
static void draw_far_caverns(const world_t *w, float camx, float camy)
{
    int px = (int)(camx * SC * 0.25f);
    int py = (int)(camy * SC * 0.18f);
    px_t c1 = sp_mix(w->far_rock, w->water[2], 60);
    px_t c2 = sp_mix(w->far_rock, w->water[1], 110);
    /* organic stepped/craggy cavern ridges along top & bottom */
    for (int k = 0; k < 7; k++) {
        uint32_t h = sp_hash((uint32_t)k * 313u + 19u);
        int x = wrapi((float)(k * 56 + (int)(h % 20u)) - (float)px, 392) - 70;
        int rw = 34 + (int)((h >> 6) % 28u);
        int bot_h = 34 + (int)((h >> 12) % 38u) + (py / 12);
        int top_h = 24 + (int)((h >> 18) % 28u) - (py / 12);
        if (bot_h > 12) {
            int by = SP_H - bot_h;
            int16_t p[10] = {
                (int16_t)(x - 10), (int16_t)SP_H,
                (int16_t)(x - 4),  (int16_t)(by + 14),
                (int16_t)(x + rw / 3), (int16_t)by,
                (int16_t)(x + rw * 2 / 3), (int16_t)(by + 8),
                (int16_t)(x + rw + 10), (int16_t)SP_H,
            };
            sp_poly_fill(p, 5, (k & 1) ? c1 : c2);
        }
        if (top_h > 10) {
            int16_t q[10] = {
                (int16_t)(x - 8), 0,
                (int16_t)(x + rw + 8), 0,
                (int16_t)(x + rw * 3 / 4), (int16_t)(top_h - 6),
                (int16_t)(x + rw / 2), (int16_t)top_h,
                (int16_t)(x + rw / 5), (int16_t)(top_h - 8),
            };
            sp_poly_fill(q, 5, (k & 1) ? c2 : c1);
        }
    }
}

/* the water, darker with the depth; parallax cavern silhouettes, volumetric
 * caustic shafts, bioluminescent plankton motes, fish far away */
static void background(const world_t *w)
{
    game_t *g = G;
    /* silky two-band vertical ocean gradient via sp_vgrad */
    px_t c_top = water_at(w, 0);
    px_t c_mid = water_at(w, SP_H / 2);
    px_t c_bot = water_at(w, SP_H - 1);
    sp_vgrad(0, 0, SP_W, SP_H / 2, c_top, c_mid);
    sp_vgrad(0, SP_H / 2, SP_W, SP_H - SP_H / 2, c_mid, c_bot);

    /* distant parallax cavern rock silhouettes */
    draw_far_caverns(w, g->cam_x, g->cam_y);

    /* diagonal shimmering volumetric sunlight / caustic shafts near upper depths */
    if (w->ray) {
        float depth_fade = sp_clampf(1.25f - g->cam_y / (WORLD_H * 0.85f), 0.15f, 1.0f);
        for (int k = 0; k < 4; k++) {
            float shim = 0.72f + 0.28f * sp_sin(g->global_t * (1.1f + (float)k * 0.35f) + (float)k * 2.1f);
            int bx = wrapi((float)(k * 96 + 24) - g->cam_x * SC * 0.34f, 384) - 110;
            int wd = 10 + (k & 1) * 8 + k * 2;
            int max_y = 210 + (k & 1) * 40;
            for (int y = 44; y < max_y; y += 3) {
                int fade = (int)((float)(256 - (y - 44) * 256 / (max_y - 44)) * shim * depth_fade);
                if (fade <= 8) continue;
                int rx = bx + (y - 44) * 2 / 5;
                sp_fill_add(rx, y, wd, 3, sp_scale(w->ray, fade));
                /* brighter inner caustic core */
                if (wd >= 14)
                    sp_fill_add(rx + wd / 4, y, wd / 2, 3, sp_scale(w->ray, fade * 3 / 4));
            }
        }
    }

    /* distant fish silhouettes */
    for (int i = 0; i < 5; i++) {
        uint32_t h = sp_hash((uint32_t)i * 41u + 40u);
        int dir = (i & 1) ? 1 : -1;
        int x = wrapi((float)(h % 340u) + (float)dir * g->global_t * (8.0f + (float)i * 3.5f) - g->cam_x * SC * 0.55f, 340) - 50;
        int y = wrapi((float)((h >> 9) % 380u) - g->cam_y * SC * 0.55f, 380) - 50 + (int)(sp_sin(g->global_t * 1.4f + (float)i) * 3.0f);
        sp_ellipse(x, y, 4, 2, w->fish);
        sp_tri(x - dir * 3, y, x - dir * 8, y - 3, x - dir * 8, y + 3, w->fish);
    }

    /* drifting glowing bioluminescent plankton motes */
    for (int i = 0; i < 34; i++) {
        uint32_t h = sp_hash((uint32_t)i * 97u + 900u);
        int x = wrapi((float)(h % 256u) - g->cam_x * SC * 0.48f + sp_sin(g->global_t * 0.8f + (float)i) * 4.0f, 256);
        int y = wrapi((float)((h >> 8) % 300u) - g->cam_y * SC * 0.48f - g->global_t * (3.5f + (float)(i & 3) * 1.4f), 300);
        int tw = (int)(90.0f + 130.0f * (0.5f + 0.5f * sp_sin(g->global_t * 2.2f + (float)i * 1.7f)));
        px_t mc = (i % 5 == 0) ? w->bulb : w->plankton;
        sp_px_add(x, y, sp_scale(mc, tw));
        if ((i & 7) == 0) {
            sp_px_add(x - 1, y, sp_scale(mc, tw / 3));
            sp_px_add(x + 1, y, sp_scale(mc, tw / 3));
            sp_px_add(x, y - 1, sp_scale(mc, tw / 3));
            sp_px_add(x, y + 1, sp_scale(mc, tw / 3));
        }
    }
}

/* an edge of the rock: three pixels deep with bright rim highlight and shadowed crevice */
static void edge_line(const edge_t *e, px_t c0, px_t c1, px_t c2)
{
    int x0 = WX(e->x1), y0 = WY(e->y1), x1 = WX(e->x2), y1 = WY(e->y2);
    if (x0 == x1) {                         /* long runs: keep to the panel */
        if ((y0 < -4 && y1 < -4) || (y0 > SP_H + 4 && y1 > SP_H + 4)) return;
        y0 = sp_clampi(y0, -4, SP_H + 4); y1 = sp_clampi(y1, -4, SP_H + 4);
    } else if (y0 == y1) {
        if ((x0 < -4 && x1 < -4) || (x0 > SP_W + 4 && x1 > SP_W + 4)) return;
        x0 = sp_clampi(x0, -4, SP_W + 4); x1 = sp_clampi(x1, -4, SP_W + 4);
    }
    /* the corners of a cell run clockwise: the rock is to the right of the way */
    int nx = e->y2 > e->y1 ? -1 : e->y2 < e->y1 ? 1 : 0, ny = e->x2 > e->x1 ? 1 : e->x2 < e->x1 ? -1 : 0;
    sp_line(x0 + nx * 2, y0 + ny * 2, x1 + nx * 2, y1 + ny * 2, c2);
    sp_line(x0 + nx, y0 + ny, x1 + nx, y1 + ny, c1);
    sp_line(x0, y0, x1, y1, c0);
}

/* what grows on a floor: swaying bioluminescent kelp fronds, glowing anemones, corals */
static void floor_plants(const world_t *w, const edge_t *e)
{
    game_t *g = G;
    int ya = WY(e->y1);
    if (ya < 44 || ya > SP_H + 14)
        return;
    int r = (int)(e->y1 / CELL) - 1;        /* the open cell above */
    for (float gx = ceilf(e->x1 / 16.0f) * 16.0f + 4.0f; gx < e->x2 - 4.0f; gx += 16.0f) {
        int x = WX(gx);
        if (x < -10 || x > SP_W + 10)
            continue;
        uint32_t h = sp_hash((uint32_t)gx * 31u + (uint32_t)e->y1 * 7u + (uint32_t)g->sector);
        if ((h & 7u) > 4u)
            continue;
        int c = (int)(gx / CELL);
        if (r >= 0 && r < ROWS && c >= 0 && c < COLS) {
            char ch = maps[g->sector][r][c];
            if (ch == 'S' || ch == 'P' || ch == 'F')
                continue;                   /* a station stands here */
        }
        float ph = g->global_t * 1.8f + gx * 0.055f;
        switch ((h >> 3) & 3u) {
        case 0: case 1: {                   /* tall segmented swaying kelp fronds */
            for (int b = 0; b < 3; b++) {
                int hg = 6 + (int)((h >> (6 + b * 3)) % 9u);
                int bx = x + b * 3 - 3;
                int sw1 = (int)(sp_sin(ph + (float)b * 0.9f) * (float)hg * 0.16f);
                int sw2 = (int)(sp_sin(ph + (float)b * 0.9f + 0.7f) * (float)hg * 0.34f);
                int ym = ya - hg / 2, yt = ya - hg;
                sp_line(bx, ya - 1, bx + sw1, ym, w->grass[0]);
                sp_line(bx + sw1, ym, bx + sw2, yt, w->grass[b & 1]);
                if (hg >= 10)
                    sp_px_add(bx + sw2, yt, sp_scale(w->bulb, 120));
            }
            break;
        }
        case 2: {                           /* glowing sea anemone / bulb cluster */
            int sway = (int)(sp_sin(ph) * 1.8f);
            int glow = 45 + (int)(35.0f * sp_sin(ph * 1.7f));
            sp_line(x - 2, ya - 1, x - 3 + sway / 2, ya - 6, w->grass[0]);
            sp_line(x + 2, ya - 1, x + 3 + sway / 2, ya - 5, w->grass[0]);
            sp_line(x, ya - 1, x + sway, ya - 9, w->grass[1]);
            sp_ellipse_add(x + sway, ya - 9, 5, 5, sp_scale(w->bulb, glow));
            sp_disc(x + sway, ya - 9, 2, w->bulb);
            sp_px(x + sway - 1, ya - 10, SP_WHITE);
            sp_px(x - 3 + sway / 2, ya - 6, w->bulb);
            sp_px(x + 3 + sway / 2, ya - 5, w->bulb);
            break;
        }
        default: {                          /* branched coral fan with glowing tips */
            px_t cd = sp_scale(w->coral, 165);
            sp_fill(x - 1, ya - 4, 3, 4, cd);
            sp_line(x, ya - 4, x - 4, ya - 9, w->coral);
            sp_line(x, ya - 4, x, ya - 10, w->coral);
            sp_line(x + 1, ya - 4, x + 4, ya - 8, w->coral);
            sp_line(x - 2, ya - 6, x - 5, ya - 6, cd);
            sp_line(x + 2, ya - 5, x + 5, ya - 6, cd);
            sp_px_add(x - 4, ya - 9, RGB(120, 120, 120));
            sp_px_add(x, ya - 10, RGB(120, 120, 120));
            sp_px_add(x + 4, ya - 8, RGB(120, 120, 120));
            break;
        }
        }
    }
}

/* shaded rocky stalactites under a ceiling */
static void ceiling_teeth(const world_t *w, const edge_t *e)
{
    int ya = WY(e->y1);
    if (ya < 44 || ya > SP_H)
        return;
    for (float gx = ceilf(e->x2 / 20.0f) * 20.0f + 5.0f; gx < e->x1 - 4.0f; gx += 20.0f) {
        int x = WX(gx);
        if (x < -5 || x > SP_W + 5)
            continue;
        uint32_t h = sp_hash((uint32_t)gx * 13u + (uint32_t)e->y1 * 5u + (uint32_t)G->sector);
        if ((h & 3u) == 3u)
            continue;
        int len = 3 + (int)((h >> 4) % 6u);
        int hw = 2 + (len > 6 ? 1 : 0);
        sp_tri(x - hw, ya, x + hw, ya, x, ya + len, w->strata);
        sp_line(x - hw, ya, x, ya + len, w->rim[0]);
    }
}

/* one bioluminescent jellyfish of a chain; `lit` 0 asleep, 1 waking, 2 stinging */
static void jelly(int x, int y, int lit, float ph)
{
    static const int8_t HW[5] = { 2, 4, 5, 5, 4 };
    px_t body = lit == 2 ? C_STING : lit == 1 ? RGB(196, 124, 214) : RGB(70, 58, 122);
    px_t top  = lit == 2 ? RGB(255, 224, 248) : lit == 1 ? RGB(228, 178, 240) : RGB(108, 92, 166);
    px_t tent = lit == 2 ? RGB(255, 160, 236) : lit == 1 ? RGB(170, 108, 196) : RGB(60, 52, 104);
    int pulse = (int)(sp_sin(ph * 1.4f) * 1.0f);
    if (lit == 2) {
        sp_ellipse_add(x, y, 10, 9, RGB(46, 12, 42));
        sp_ellipse_add(x, y - 1, 6, 5, RGB(70, 22, 64));
    } else if (lit == 1) {
        sp_ellipse_add(x, y, 7, 6, RGB(28, 14, 38));
    }
    /* translucent bell with bright rim & glowing nucleus */
    for (int i = 0; i < 5; i++) {
        int hw = HW[i] + (i >= 3 ? pulse : 0);
        if (hw < 1) hw = 1;
        sp_fill(x - hw, y - 4 + i, 2 * hw + 1, 1, i < 2 ? top : body);
    }
    sp_px(x - 2, y - 3, SP_WHITE);
    sp_fill(x - 1, y - 2, 3, 2, lit == 2 ? SP_WHITE : top);
    /* trailing wavy translucent tentacles */
    int len = lit == 2 ? 9 : 6;
    for (int k = -2; k <= 2; k++) {
        int tx = x + k * 2;
        int sw1 = (int)(sp_sin(ph + (float)k * 1.1f) * 1.8f);
        int sw2 = (int)(sp_sin(ph + (float)k * 1.1f + 1.4f) * 2.4f);
        int tlen = (k & 1) ? len - 2 : len;
        sp_line(tx, y + 1, tx + sw1, y + 1 + tlen / 2, tent);
        sp_line_add(tx + sw1, y + 1 + tlen / 2, tx + sw2, y + 1 + tlen, sp_scale(tent, 160));
    }
}

/* the electric bio-arc between two jellyfish */
static void sting(int x0, int y0, int x1, int y1, uint32_t seed)
{
    int mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
    uint32_t h = sp_hash(seed);
    if (abs(x1 - x0) < abs(y1 - y0)) mx += (int)(h % 7u) - 3;
    else                             my += (int)(h % 7u) - 3;
    sp_line_add(x0, y0, mx, my, RGB(140, 40, 120));
    sp_line_add(mx, my, x1, y1, RGB(140, 40, 120));
    sp_line(x0, y0, mx, my, RGB(255, 240, 210));
    sp_line(mx, my, x1, y1, RGB(255, 240, 210));
}

/* Expressive miniature stranded scuba diver in high-vis orange/white suit,
 * kicking flippers, waving arm, yellow O2 tank, cyan visor & SOS helmet strobe. */
static void draw_diver(int x, int y, float t, int idx)
{
    float ph = t * 4.2f + (float)idx * 1.9f;
    int bob = (int)lroundf(sp_sin(ph * 0.7f) * 2.0f);
    int cy = y + bob;
    int wave = (int)lroundf(sp_sin(ph * 2.6f) * 2.4f);
    int kick = (int)lroundf(sp_sin(ph * 2.2f) * 2.0f);

    /* Rhythmic SOS beacon glow around helmet */
    float sos = sp_sin(t * 7.0f + (float)idx * 1.3f);
    int gl = 75 + (int)(110.0f * (0.5f + 0.5f * sos));
    sp_ellipse_add(x, cy - 6, 10, 9, sp_scale(RGB(96, 48, 12), gl));
    sp_ellipse_add(x, cy - 6, 5, 5, sp_scale(RGB(140, 120, 44), gl));

    /* Rising tiny air bubbles from regulator */
    for (int b = 0; b < 2; b++) {
        float bf = fmodf(t * 1.15f + (float)idx * 0.37f + (float)b * 0.5f, 1.0f);
        int bx = x + 2 + (int)lroundf(sp_sin(bf * 6.0f + (float)idx) * 2.0f);
        int by = cy - 9 - (int)(bf * 14.0f);
        if (bf < 0.85f) {
            sp_circle(bx, by, b == 0 ? 1 : 0, C_BUB);
            sp_px(bx, by, SP_WHITE);
        }
    }

    const px_t ink    = RGB(28, 22, 26);
    const px_t suit   = RGB(255, 118, 34);
    const px_t suit_d = RGB(182, 62, 16);
    const px_t suit_h = RGB(255, 196, 118);
    const px_t fin    = RGB(30, 50, 92);
    const px_t tank   = RGB(238, 204, 62);
    const px_t tank_d = RGB(154, 120, 26);

    /* Yellow twin scuba oxygen cylinder on back (left side) */
    sp_fill(x - 6, cy - 3, 3, 7, tank_d);
    sp_fill(x - 5, cy - 3, 2, 6, tank);
    sp_px(x - 5, cy - 4, RGB(196, 208, 222));

    /* Animated kicking legs + flippers */
    sp_line(x - 2, cy + 4, x - 4, cy + 8 + kick, suit_d);
    sp_line(x + 1, cy + 4, x + 2, cy + 8 - kick, suit);
    sp_fill(x - 6, cy + 8 + kick, 4, 2, fin);
    sp_fill(x + 1, cy + 8 - kick, 4, 2, fin);

    /* High-visibility orange wetsuit torso with reflective white chest band */
    sp_fill(x - 3, cy - 3, 7, 8, ink);
    sp_fill(x - 2, cy - 2, 5, 6, suit_d);
    sp_fill(x - 2, cy - 2, 4, 5, suit);
    sp_fill(x - 2, cy,     5, 1, RGB(246, 248, 252)); /* reflective safety stripe */
    sp_px(x - 1, cy - 2, suit_h);

    /* Left resting arm & right frantically waving arm! */
    sp_line(x - 2, cy - 1, x - 5, cy + 2, suit_d);
    sp_line(x + 2, cy - 1, x + 6, cy - 5 + wave, suit);
    sp_line(x + 2, cy,     x + 6, cy - 4 + wave, suit_d);
    sp_px(x + 6, cy - 5 + wave, RGB(246, 248, 252)); /* white glove */

    /* Rounded deep-sea diving helmet + glowing cyan visor + SOS headlamp */
    sp_disc(x, cy - 6, 4, ink);
    sp_disc(x, cy - 6, 3, RGB(224, 232, 240));
    sp_px(x - 1, cy - 8, SP_WHITE);
    sp_fill(x, cy - 7, 3, 2, RGB(84, 218, 248));
    sp_px(x + 1, cy - 7, SP_WHITE);
    /* Flashing SOS lamp atop helmet */
    if (sos > 0.15f) {
        sp_px(x, cy - 10, SP_GOLD);
        sp_px(x, cy - 11, SP_WHITE);
        sp_px_add(x - 1, cy - 10, SP_GOLD);
        sp_px_add(x + 1, cy - 10, SP_GOLD);
    }
}

/* Pressurized deep-sea underwater research station habitat behind the F dock */
static void draw_sea_base(int xa, int xb, int y, bool unlocked, int pulse, float t)
{
    int xm = (xa + xb) / 2;
    int pw = xb - xa + 1;
    px_t st_col = unlocked ? C_EXIT : C_LOCK;

    /* Heavy support pylons anchoring habitat into rock ledge */
    sp_fill(xa + 1, y - 16, 4, 22, RGB(58, 74, 92));
    sp_fill(xa + 2, y - 16, 1, 21, RGB(112, 134, 156));
    sp_fill(xb - 4, y - 16, 4, 22, RGB(58, 74, 92));
    sp_fill(xb - 3, y - 16, 1, 21, RGB(112, 134, 156));

    /* Pressurized titanium habitat dome rising behind docking bay */
    int dome_r = pw / 2 + 2;
    if (dome_r < 18) dome_r = 18;
    int dome_y = y - 18;
    /* Subtle ambient glow behind habitat */
    sp_ellipse_add(xm, dome_y - 4, dome_r + 8, 18, sp_scale(unlocked ? RGB(28, 84, 54) : RGB(68, 44, 16), 120 + pulse / 3));

    /* Outer dark titanium hull + shaded metallic dome shell */
    sp_ellipse(xm, dome_y, dome_r + 1, 14, RGB(34, 46, 62));
    sp_ellipse(xm, dome_y, dome_r, 13, RGB(74, 92, 114));
    sp_ellipse(xm, dome_y - 2, dome_r - 2, 10, RGB(114, 136, 162));
    sp_ellipse(xm - 3, dome_y - 5, dome_r - 6, 5, RGB(164, 186, 210));
    /* Lower pressurized collar & bolted flange band */
    sp_fill(xm - dome_r, dome_y + 1, dome_r * 2 + 1, 16, RGB(54, 68, 86));
    sp_fill(xm - dome_r + 2, dome_y + 2, dome_r * 2 - 3, 14, RGB(78, 96, 118));
    sp_fill(xm - dome_r, dome_y + 1, dome_r * 2 + 1, 2, RGB(144, 166, 190));
    /* Vertical steel reinforcement ribs */
    sp_fill(xm - 9, dome_y - 11, 2, 27, RGB(52, 66, 84));
    sp_fill(xm + 8, dome_y - 11, 2, 27, RGB(52, 66, 84));

    /* Sonar & radio mast atop habitat dome with pulsing status beacon */
    sp_fill(xm - 1, dome_y - 25, 2, 13, RGB(132, 152, 174));
    sp_fill(xm - 6, dome_y - 20, 12, 1, RGB(154, 176, 198));
    px_t top_lamp = sp_mix(sp_scale(st_col, 130), SP_WHITE, pulse * 3 / 4);
    sp_ellipse_add(xm, dome_y - 26, 7, 6, sp_scale(st_col, pulse / 2));
    sp_disc(xm, dome_y - 26, 2, top_lamp);
    sp_px(xm, dome_y - 26, SP_WHITE);

    /* Three warm illuminated habitat portholes in brass bezels */
    px_t win_glow = unlocked ? RGB(255, 236, 148) : RGB(214, 166, 88);
    px_t win_hi   = unlocked ? SP_WHITE           : RGB(255, 224, 142);
    for (int k = -1; k <= 1; k++) {
        int wx = xm + k * 12;
        int wy = dome_y - 3 + (k == 0 ? -2 : 0);
        sp_ellipse_add(wx, wy, 5, 5, sp_scale(win_glow, unlocked ? 90 : 45));
        sp_disc(wx, wy, 4, RGB(146, 114, 52));
        sp_disc(wx, wy, 3, win_glow);
        sp_px(wx - 1, wy - 1, win_hi);
    }

    /* Central docking airlock hatch right behind the landing deck */
    int hy = y - 8;
    sp_rrect(xm - 7, hy - 5, 14, 11, 3, RGB(34, 44, 58));
    if (unlocked) {
        /* Open glowing green-cyan welcome airlock chamber */
        sp_rrect(xm - 5, hy - 3, 10, 8, 2, RGB(36, 146, 108));
        sp_rrect(xm - 3, hy - 2, 6, 6, 1, C_EXIT);
        sp_fill_add(xm - 4, hy - 2, 8, 6, sp_scale(C_EXIT, pulse / 2));
    } else {
        /* Sealed amber lock hatch with hazard bars */
        sp_rrect(xm - 5, hy - 3, 10, 8, 2, RGB(78, 52, 28));
        sp_fill(xm - 4, hy - 1, 8, 2, C_LOCK);
        sp_fill(xm - 4, hy + 2, 8, 1, C_LOCK);
    }

    /* Gentle rising exhaust air bubbles from habitat side vent */
    for (int b = 0; b < 2; b++) {
        float bf = fmodf(t * 0.85f + (float)b * 0.5f, 1.0f);
        int bx = xa + 4 - (int)(bf * 3.0f);
        int by = dome_y - 4 - (int)(bf * 18.0f);
        sp_circle(bx, by, 1, C_BUB);
    }
}

static void draw_world(const world_t *w)
{
    game_t *g = G;
    const float cs = CELL * SC;

    int c0 = sp_clampi((int)floorf(-ox / cs), 0, COLS - 1);
    int c1 = sp_clampi((int)floorf(((float)SP_W - ox) / cs), 0, COLS - 1);
    int r0 = sp_clampi((int)floorf(-oy / cs), 0, ROWS - 1);
    int r1 = sp_clampi((int)floorf(((float)SP_H - oy) / cs), 0, ROWS - 1);

    /* beyond the cave there is nothing but deep bedrock */
    int ex0 = WX(0), ex1 = WX(WORLD_W), ey0 = WY(0), ey1 = WY(WORLD_H);
    if (ex0 > 0) sp_fill(0, 0, ex0, SP_H, w->strata);
    if (ex1 < SP_W) sp_fill(ex1, 0, SP_W - ex1, SP_H, w->strata);
    if (ey0 > 0) sp_fill(0, 0, SP_W, ey0, w->strata);
    if (ey1 < SP_H) sp_fill(0, ey1, SP_W, SP_H - ey1, w->strata);

    /* layered underwater rock strata with crevices & embedded boulders */
    for (int r = r0; r <= r1; r++) {
        int ya = WY((float)r * CELL), yb = WY((float)(r + 1) * CELL);
        for (int c = c0; c <= c1; c++) {
            if (maps[g->sector][r][c] != '#')
                continue;
            float pts[8][2];
            int n = cell_poly(r, c, pts, NULL);
            int xa = WX((float)c * CELL), xb = WX((float)(c + 1) * CELL);
            int in = 0;
            if (n == 4) {
                sp_fill(xa, ya, xb - xa, yb - ya, w->rock);
            } else {
                int16_t xy[16];
                for (int i = 0; i < n; i++) {
                    xy[i * 2] = (int16_t)WX(pts[i][0]);
                    xy[i * 2 + 1] = (int16_t)WY(pts[i][1]);
                }
                sp_poly_fill(xy, n, w->rock);
                in = 11;
            }
            uint32_t h = sp_hash((uint32_t)(r * 64 + c + g->sector * 4096));
            int bw = xb - xa - 2 * in;
            if (bw > 4) {
                int s1 = ya + 9 + (int)(h & 3u);
                int s2 = ya + 23 + (int)((h >> 2) & 3u);
                int s3 = ya + 34 + (int)((h >> 4) & 3u);
                /* shaded rock strata bands */
                sp_fill(xa + in, s1, bw, 3, w->strata);
                sp_fill(xa + in, s1 + 3, bw, 1, w->rock_hi);
                sp_fill(xa + in, s2, bw, 2, w->strata);
                sp_fill(xa + in, s3, bw, 2, w->strata);
                /* subtle diagonal crevice line */
                if ((h >> 6) & 1u) {
                    int cx0 = xa + in + 2 + (int)((h >> 7) % (uint32_t)(bw > 8 ? bw - 6 : 2));
                    sp_line(cx0, ya + 6, cx0 + 5, ya + 17, w->strata);
                    sp_line(cx0 + 1, ya + 6, cx0 + 6, ya + 17, w->rock_hi);
                }
            }
            /* shaded pebbles / embedded boulders */
            int px1 = xa + 11 + (int)((h >> 8) % 15u), py1 = ya + 6 + (int)((h >> 12) % 5u);
            sp_fill(px1, py1, 5, 3, w->strata);
            sp_fill(px1, py1, 4, 2, w->speck);
            int px2 = xa + 12 + (int)((h >> 16) % 14u), py2 = ya + 20 + (int)((h >> 20) % 6u);
            sp_fill(px2, py2, 4, 3, w->strata);
            sp_fill(px2, py2, 3, 2, w->rock_hi);
        }
    }

    /* its edges, and what grows on them */
    float vx0 = -ox / SC - 6.0f, vx1 = ((float)SP_W - ox) / SC + 6.0f;
    float vy0 = -oy / SC - 6.0f, vy1 = ((float)SP_H - oy) / SC + 6.0f;
    for (int i = 0; i < g->n_draw; i++) {
        const edge_t *e = &g->dedge[i];
        if ((e->x1 < vx0 && e->x2 < vx0) || (e->x1 > vx1 && e->x2 > vx1) ||
            (e->y1 < vy0 - 20.0f && e->y2 < vy0 - 20.0f) || (e->y1 > vy1 + 20.0f && e->y2 > vy1 + 20.0f))
            continue;
        bool flat = e->y1 == e->y2;
        if (flat && e->x2 > e->x1) {
            edge_line(e, w->floor[0], w->floor[1], w->strata);
            floor_plants(w, e);
        } else {
            if (flat)
                ceiling_teeth(w, e);
            edge_line(e, w->rim[0], w->rim[1], w->strata);
        }
    }

    /* chains of bioluminescent jellyfish */
    for (int i = 0; i < g->n_laser; i++) {
        const laser_t *lz = &g->laser[i];
        if ((lz->x1 < vx0 && lz->x2 < vx0) || (lz->x1 > vx1 && lz->x2 > vx1) ||
            (lz->y1 < vy0 && lz->y2 < vy0) || (lz->y1 > vy1 && lz->y2 > vy1))
            continue;
        int x0 = WX(lz->x1), y0 = WY(lz->y1), x1 = WX(lz->x2), y1 = WY(lz->y2);
        int len = (x1 - x0) + (y1 - y0);
        int n = len / 15;
        if (n < 2) n = 2;
        int lit = lz->active ? 2 : lz->warn && ((int)(g->global_t * 10.0f) & 1) ? 1 : 0;
        uint32_t seed = (uint32_t)(g->global_t * 20.0f) * 16u + (uint32_t)i * 4096u;
        int px = x0, py = y0;
        for (int k = 0; k < n; k++) {
            int jx = x0 + (x1 - x0) * (2 * k + 1) / (2 * n), jy = y0 + (y1 - y0) * (2 * k + 1) / (2 * n);
            float ph = g->global_t * 3.0f + (float)(k * 2 + i);
            if (x0 == x1) jx += (int)(sp_sin(ph * 0.5f) * 1.8f); else jy += (int)(sp_sin(ph * 0.5f) * 1.8f);
            if (jx < -12 || jx > SP_W + 12 || jy < -12 || jy > SP_H + 12) { px = jx; py = jy; continue; }
            if (lit == 2)
                sting(px, py, jx, jy, seed + (uint32_t)k);
            jelly(jx, jy, lit, ph);
            px = jx; py = jy;
        }
        if (lit == 2)
            sting(px, py, x1, y1, seed + 99u);
        px_t col = lz->active ? C_STING : RGB(110, 90, 160);
        sp_disc(x0, y0, 3, RGB(44, 48, 72));
        sp_disc(x0, y0, 2, col);
        sp_disc(x1, y1, 3, RGB(44, 48, 72));
        sp_disc(x1, y1, 2, col);
    }

    /* the docking stations & underwater habitat base */
    int pulse = (int)(256.0f * (0.6f + 0.4f * sp_sin(g->global_t * 6.0f)));
    bool base_open = (divers_saved(g) >= g->n_core);
    for (int i = 0; i < g->n_pad; i++) {
        const pad_t *p = &g->pad[i];
        if (p->x < vx0 - 48.0f || p->x > vx1 + 48.0f || p->y < vy0 - 16.0f || p->y > vy1 + 60.0f)
            continue;
        px_t col = p->kind == 'F' ? (base_open ? C_EXIT : C_LOCK) : p->kind == 'P' ? C_PAD : sp_th.bright;
        int xa = WX(p->x - p->hw), xb = WX(p->x + p->hw), y = WY(p->y), xm = (xa + xb) / 2;
        int pw = xb - xa + 1;
        /* Underwater research station dome rises behind the F docking pad */
        if (p->kind == 'F')
            draw_sea_base(xa, xb, y, base_open, pulse, g->global_t);
        /* soft tiered glowing docking guide column above pad */
        sp_fill_add(xa + 5, y - 16, pw - 10, 5, sp_scale(col, 8 + pulse / 32));
        sp_fill_add(xa + 4, y - 11, pw - 8, 5, sp_scale(col, 14 + pulse / 20));
        sp_fill_add(xa + 3, y - 6, pw - 6, 5, sp_scale(col, 24 + pulse / 14));
        /* rising animated chevron guide */
        int gy_off = (int)(fmodf(g->global_t * 14.0f, 12.0f));
        int cy_g = y - 5 - gy_off;
        sp_line_add(xm - 5, cy_g - 2, xm, cy_g, sp_scale(col, 140));
        sp_line_add(xm + 5, cy_g - 2, xm, cy_g, sp_scale(col, 140));
        /* steel stanchions & cross-braces */
        sp_fill(xa + 2, y + 3, 3, 5, RGB(54, 68, 86));
        sp_fill(xb - 4, y + 3, 3, 5, RGB(54, 68, 86));
        sp_fill(xm - 1, y + 3, 3, 5, RGB(66, 82, 100));
        sp_line(xa + 4, y + 3, xm - 1, y + 7, RGB(44, 56, 72));
        sp_line(xb - 4, y + 3, xm + 1, y + 7, RGB(44, 56, 72));
        /* beveled steel deck with hazard striping */
        sp_bevel(xa, y, pw, 4, RGB(104, 124, 142), 70);
        sp_fill(xa, y - 1, pw, 2, col);
        for (int x = xa + 3; x < xb - 3; x += 6)
            sp_fill(x, y + 1, 3, 2, RGB(28, 36, 52));
        /* twin beacon masts with glowing hazard lamps */
        sp_fill(xa, y - 9, 2, 8, RGB(130, 148, 168));
        sp_fill(xb - 1, y - 9, 2, 8, RGB(130, 148, 168));
        px_t lamp = sp_mix(sp_scale(col, 120), SP_WHITE, pulse * 3 / 4);
        sp_ellipse_add(xa, y - 10, 6, 5, sp_scale(col, pulse / 3));
        sp_ellipse_add(xb, y - 10, 6, 5, sp_scale(col, pulse / 3));
        sp_disc(xa, y - 10, 2, lamp);
        sp_disc(xb, y - 10, 2, lamp);
        if (p->kind == 'P') {               /* twin pressurized air cylinders */
            sp_bevel(xa + 3, y - 8, 4, 7, RGB(206, 228, 238), 60);
            sp_fill(xa + 4, y - 9, 2, 1, RGB(190, 150, 70));
            sp_fill(xa + 3, y - 5, 4, 1, C_PAD);
            sp_bevel(xb - 6, y - 8, 4, 7, RGB(206, 228, 238), 60);
            sp_fill(xb - 5, y - 9, 2, 1, RGB(190, 150, 70));
            sp_fill(xb - 6, y - 5, 4, 1, C_PAD);
        }
        int lbl_y = p->kind == 'F' ? (y - 54) : (y - 32);
        if (lbl_y >= 56)                    /* not under the bars at the top */
            sp_text_c(SP_F_S, xm + 1, lbl_y,
                      p->kind == 'F' ? (base_open ? "SEA BASE" : "LOCKED") :
                      p->kind == 'P' ? "AIR" : "START", col);
    }

    /* stranded deep-sea divers waving for rescue */
    for (int i = 0; i < g->n_core; i++) {
        const core_t *co = &g->core[i];
        if (co->got || co->x < vx0 - 20.0f || co->x > vx1 + 20.0f || co->y < vy0 - 20.0f || co->y > vy1 + 20.0f)
            continue;
        draw_diver(WX(co->x), WY(co->y), g->global_t, i);
    }
}

/* a triangle of light, added to what is there */
static void tri_add(int x0, int y0, int x1, int y1, int x2, int y2, px_t c)
{
    int t;
#define SWAP(a, b) do { t = a; a = b; b = t; } while (0)
    if (y1 < y0) { SWAP(x0, x1); SWAP(y0, y1); }
    if (y2 < y0) { SWAP(x0, x2); SWAP(y0, y2); }
    if (y2 < y1) { SWAP(x1, x2); SWAP(y1, y2); }
    if (y2 == y0)
        return;
    int ya = y0 < 0 ? 0 : y0, yb = y2 >= SP_H ? SP_H - 1 : y2;
    for (int y = ya; y <= yb; y++) {
        int xa = x0 + (x2 - x0) * (y - y0) / (y2 - y0);
        int xb = y < y1 ? x0 + (x1 - x0) * (y - y0) / (y1 - y0)
               : y2 == y1 ? x1 : x1 + (x2 - x1) * (y - y1) / (y2 - y1);
        if (xa > xb) SWAP(xa, xb);
        sp_fill_add(xa, y, xb - xa + 1, 1, c);
    }
#undef SWAP
}

/* Sleek shaded deep-sea bathyscaphe: nose along `ang`, around (px, py), `sc`
 * pixels per world unit. Metallic gold-bronze hull with specular sheen, glowing
 * glass observation dome, conning tower & periscope, spinning bronze propeller,
 * and subtle additive searchlight cone. Uses no sp_th (safe for mascot). */
static void draw_sub(float px, float py, float ang, float sc, bool thrusting, bool beam, float anim_t)
{
    float c = sp_cos(ang) * sc, s = sp_sin(ang) * sc;
#define RX(X, Y) ((int)floorf(px + (X) * c - (Y) * s + 0.5f))
#define RY(X, Y) ((int)floorf(py + (X) * s + (Y) * c + 0.5f))

    if (beam) {                             /* soft graduated additive searchlight cone */
        tri_add(RX(13, 0), RY(13, 0), RX(108, -34), RY(108, -34), RX(108, 34), RY(108, 34), RGB(4, 9, 10));
        tri_add(RX(13, 0), RY(13, 0), RX(86, -24), RY(86, -24), RX(86, 24), RY(86, 24), RGB(5, 10, 10));
        tri_add(RX(14, 0), RY(14, 0), RX(66, -15), RY(66, -15), RX(66, 15), RY(66, 15), RGB(7, 12, 11));
        tri_add(RX(14, 0), RY(14, 0), RX(46, -8), RY(46, -8), RX(46, 8), RY(46, 8), RGB(9, 14, 11));
        sp_ellipse_add(RX(17, 0), RY(17, 0), (int)(5.0f * sc + 1), (int)(5.0f * sc + 1), RGB(20, 30, 24));
    }

    const px_t c_hi     = RGB(255, 240, 146);   /* specular gold sheen */
    const px_t c_gold   = RGB(248, 194, 48);    /* main bathyscaphe hull */
    const px_t c_bronze = RGB(182, 114, 28);    /* shaded lower bronze */
    const px_t c_dark   = RGB(86, 48, 14);      /* deep bronze hull rim */
    const px_t c_fin    = RGB(224, 92, 42);     /* diving plane accent */
    const px_t c_fin_dk = RGB(130, 46, 20);
    const px_t c_brass  = RGB(214, 164, 64);

    /* diving planes / rear stabilizers */
    sp_tri(RX(-4, -7), RY(-4, -7), RX(-15, -13), RY(-15, -13), RX(-12, -4), RY(-12, -4), c_fin);
    sp_line(RX(-4, -7), RY(-4, -7), RX(-15, -13), RY(-15, -13), c_hi);
    sp_tri(RX(-4, 7), RY(-4, 7), RX(-15, 13), RY(-15, 13), RX(-12, 4), RY(-12, 4), c_fin_dk);
    sp_line(RX(-15, 13), RY(-15, 13), RX(-12, 4), RY(-12, 4), c_dark);

    /* compact dorsal conning tower + periscope (on -Y side) */
    int16_t twr[8] = {
        (int16_t)RX(-4, -7), (int16_t)RY(-4, -7),
        (int16_t)RX(4, -7),  (int16_t)RY(4, -7),
        (int16_t)RX(2, -12), (int16_t)RY(2, -12),
        (int16_t)RX(-3, -12),(int16_t)RY(-3, -12),
    };
    sp_poly_fill(twr, 4, c_bronze);
    sp_line(RX(3, -8), RY(3, -8), RX(2, -12), RY(2, -12), c_hi);
    sp_poly(twr, 4, c_dark);
    /* periscope mast & optical head */
    sp_line(RX(0, -12), RY(0, -12), RX(0, -16), RY(0, -16), c_brass);
    sp_line(RX(0, -16), RY(0, -16), RX(3, -16), RY(3, -16), c_hi);

    /* rear brass propeller shroud & spinning bronze blades */
    int16_t nozzle[8] = {
        (int16_t)RX(-11, -5), (int16_t)RY(-11, -5),
        (int16_t)RX(-15, -4), (int16_t)RY(-15, -4),
        (int16_t)RX(-15, 4),  (int16_t)RY(-15, 4),
        (int16_t)RX(-11, 5),  (int16_t)RY(-11, 5),
    };
    sp_poly_fill(nozzle, 4, RGB(78, 86, 98));
    sp_poly(nozzle, 4, c_dark);
    float blade_w = thrusting ? (3.2f + 3.4f * fabsf(sp_sin(anim_t * 36.0f))) : 4.2f;
    sp_line(RX(-16, -blade_w), RY(-16, -blade_w), RX(-16, blade_w), RY(-16, blade_w), c_brass);
    sp_line(RX(-17, -blade_w * 0.7f), RY(-17, -blade_w * 0.7f), RX(-17, blade_w * 0.7f), RY(-17, blade_w * 0.7f), c_hi);
    if (thrusting) {
        for (int k = 0; k < 2; k++) {
            float bx = -20.0f - sp_rndf() * 11.0f, by = (sp_rndf() - 0.5f) * 9.0f;
            sp_circle(RX(bx, by), RY(bx, by), 1 + sp_rnd(2), C_BUB);
        }
    }

    /* main bathyscaphe hull: teardrop / sleek pressure-vessel profile */
    static const float hull[10][2] = {
        { 16.5f, 0 }, { 13.0f, -5.8f }, { 5.0f, -8.8f }, { -5.0f, -8.2f }, { -11.5f, -4.8f },
        { -11.5f, 4.8f }, { -5.0f, 8.2f }, { 5.0f, 8.8f }, { 13.0f, 5.8f }, { 16.5f, 0 },
    };
    int16_t xy[20];
    for (int i = 0; i < 9; i++) {
        xy[i * 2] = (int16_t)RX(hull[i][0], hull[i][1]);
        xy[i * 2 + 1] = (int16_t)RY(hull[i][0], hull[i][1]);
    }
    sp_poly_fill(xy, 9, c_gold);

    /* lower shaded bronze underbelly */
    int16_t belly[12] = {
        (int16_t)RX(15.0f, 1.5f), (int16_t)RY(15.0f, 1.5f),
        (int16_t)RX(12.5f, 5.5f), (int16_t)RY(12.5f, 5.5f),
        (int16_t)RX(5.0f, 8.4f),  (int16_t)RY(5.0f, 8.4f),
        (int16_t)RX(-5.0f, 7.8f), (int16_t)RY(-5.0f, 7.8f),
        (int16_t)RX(-11.0f, 4.4f),(int16_t)RY(-11.0f, 4.4f),
        (int16_t)RX(-10.5f, 1.8f),(int16_t)RY(-10.5f, 1.8f),
    };
    sp_poly_fill(belly, 6, c_bronze);

    /* top specular highlight ridge */
    sp_line(RX(11.0f, -4.5f), RY(11.0f, -4.5f), RX(4.0f, -6.8f), RY(4.0f, -6.8f), c_hi);
    sp_line(RX(4.0f, -6.8f), RY(4.0f, -6.8f), RX(-5.0f, -6.2f), RY(-5.0f, -6.2f), c_hi);

    /* hull dark outline + riveted bronze collar band */
    sp_poly(xy, 9, c_dark);
    sp_line(RX(-3.5f, -8.0f), RY(-3.5f, -8.0f), RX(-3.5f, 8.0f), RY(-3.5f, 8.0f), c_fin);
    sp_line(RX(-5.5f, -7.8f), RY(-5.5f, -7.8f), RX(-5.5f, 7.8f), RY(-5.5f, 7.8f), c_fin_dk);

    /* glowing glass observation dome with brass bezel & specular glint */
    int wx = RX(6.5f, -0.5f), wy = RY(6.5f, -0.5f);
    int wr = (int)(4.6f * sc + 0.5f);
    if (wr < 2) wr = 2;
    sp_disc(wx, wy, wr + 1, c_dark);
    sp_disc(wx, wy, wr, RGB(58, 178, 224));
    sp_disc(wx - (int)(0.5f * sc), wy - (int)(0.5f * sc), wr - 1 > 1 ? wr - 1 : 1, RGB(156, 240, 255));
    sp_px(wx - 1, wy - 1, SP_WHITE);
    if (wr >= 4)
        sp_px(wx - 2, wy - 1, SP_WHITE);

    /* secondary small side porthole */
    if (sc >= 0.75f) {
        int px2 = RX(-1.0f, -1.0f), py2 = RY(-1.0f, -1.0f);
        sp_disc(px2, py2, 2, c_dark);
        sp_px(px2, py2, RGB(150, 236, 255));
    }

    /* forward headlamp lens */
    int lx = RX(15.5f, 0), ly = RY(15.5f, 0);
    sp_disc(lx, ly, 1, RGB(255, 255, 224));
#undef RX
#undef RY
}

static void draw_minimap(void)
{
    game_t *g = G;
    enum { MC = 3, MW = COLS * MC, MH = ROWS * MC, MX = SP_W - SP_SAFE_X - MW - 2, MY = SP_H - SP_SAFE_Y - MH - 2 };
    const float ms = (float)MC / CELL;
    sp_dim_rect(MX - 2, MY - 2, MW + 4, MH + 4, 64);
    sp_rrect_frame(MX - 3, MY - 3, MW + 6, MH + 6, 3, sp_th.accent);
    sp_rrect_frame(MX - 2, MY - 2, MW + 4, MH + 4, 2, sp_th.dim);
    px_t rock = sp_scale(sp_th.accent, 66);
    for (int r = 0; r < ROWS; r++) {
        const char *row = maps[g->sector][r];
        for (int c = 0; c < COLS; c++) {
            if (row[c] != '#') continue;
            int c2 = c;
            while (c2 + 1 < COLS && row[c2 + 1] == '#') c2++;
            sp_fill_add(MX + c * MC, MY + r * MC, (c2 - c + 1) * MC, MC, rock);
            c = c2;
        }
    }
    bool base_open = (divers_saved(g) >= g->n_core);
    bool sos_blink = ((int)(g->global_t * 5.0f) & 1) != 0;
    for (int i = 0; i < g->n_core; i++) {
        if (!g->core[i].got) {
            int dx = MX + (int)(g->core[i].x * ms);
            int dy = MY + (int)(g->core[i].y * ms);
            sp_fill(dx - 1, dy - 1, 2, 2, C_CORE);
            if (sos_blink) sp_px(dx, dy, SP_WHITE);
        }
    }
    for (int i = 0; i < g->n_pad; i++) {
        const pad_t *p = &g->pad[i];
        int x = MX + (int)(p->x * ms), y = MY + (int)(p->y * ms);
        if (p->kind == 'F') {
            px_t fc = base_open ? C_EXIT : C_LOCK;
            if (base_open) {
                float ping = g->global_t * 1.15f;
                ping -= floorf(ping);
                sp_circle_add(x, y - 1, 2 + (int)(ping * 7.0f), sp_scale(fc, (int)((1.0f - ping) * 240.0f)));
            }
            sp_fill(x - 2, y - 2, 5, 3, fc);
            sp_px(x, y - 2, SP_WHITE);
        } else {
            sp_fill(x - 1, y, 3, 1, p->kind == 'P' ? C_PAD : sp_th.bright);
        }
    }
    if (g->state != DYING && ((int)(g->global_t * 6.0f) & 3)) {
        int x = MX + (int)(g->x * ms), y = MY + (int)(g->y * ms);
        sp_disc_add(x, y, 3, RGB(50, 40, 10));
        sp_fill(x - 1, y - 1, 3, 3, RGB(255, 214, 60));
        sp_px(x, y, SP_WHITE);
    }
}

static void draw(void)
{
    game_t *g = G;
    if (!g) {
        sp_backdrop(0);
        sp_banner(SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    const world_t *w = &WORLD[g->mode];
    ox = (float)(VCX + g->sh_x) - g->cam_x * SC;
    oy = (float)(VCY + g->sh_y) - g->cam_y * SC;

    background(w);
    draw_world(w);
    if (g->state != DYING)
        draw_sub(g->x * SC + ox, g->y * SC + oy, g->angle, SC, g->thrusting, true, g->global_t);

    /* air bubbles; chips of rock where the hull scraped */
    for (int i = 0; i < N_SPARK; i++) {
        const spark_t *p = &g->spark[i];
        if (p->life <= 0) continue;
        int a = (int)(256.0f * p->life / p->max);
        if (a > 256) a = 256;
        int x = WX(p->x), y = WY(p->y);
        if (p->col == C_HURT || p->col == SP_RED)
            sp_fill(x, y, 2, 2, sp_mix(RGB(60, 40, 40), p->col, a));
        else if (a > 140) {
            int br = 2 - (i & 1);
            sp_circle(x, y, br, sp_mix(p->col, SP_WHITE, 70));
            sp_px(x - 1, y - 1, SP_WHITE);
        } else {
            sp_px_add(x, y, sp_scale(p->col, a + 80));
        }
    }
    for (int i = 0; i < N_POP; i++) {
        const pop_t *p = &g->pop[i];
        if (p->life <= 0) continue;
        int a = (int)(p->life * 1.4f * 256.0f);
        if (a > 256) a = 256;
        sp_text_c(SP_F_S, sp_clampi(WX(p->x), 50, SP_W - 50), WY(p->y) - 8, p->text, sp_scale(p->col, a));
    }
    if (g->flash > 0)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(SP_RED, (int)(g->flash * 256.0f)));

    draw_minimap();

    /* the top: score, rescued divers, cave; air and hull under it */
    sp_dim_rect(0, 0, SP_W, 54, 105);
    sp_fill(0, 54, SP_W, 1, sp_scale(sp_th.accent, 80));
    char sc[16], dv[16], se[16];
    int32_t pts = g->bank + (int32_t)floorf(g->score);
    int saved = divers_saved(g);
    snprintf(sc, sizeof sc, "%ld", (long)pts);
    snprintf(dv, sizeof dv, "%d/%d", saved, g->n_core);
    snprintf(se, sizeof se, "%d/3", g->sector + 1);
    sp_hud_row("SCORE", sc, "DIVERS", dv, "CAVE", se);
    sp_text(SP_F_S, 20, 41, "AIR", SP_TEXT);
    sp_bar(42, 43, 70, 5, g->fuel / 100.0f, g->fuel < 20.0f && ((int)(g->global_t * 6.0f) & 1) ? SP_RED : C_BUB);
    sp_text(SP_F_S, 122, 41, "HULL", SP_TEXT);
    sp_bar(150, 43, 70, 5, g->shield / g->cfg->max_shield, RGB(255, 206, 50));

    if (g->state == CLEARED) {
        int x = 34, y = 84;
        sp_panel(x, y, 172, 104, C_EXIT);
        sp_text_c(SP_F_M, SP_W / 2, y + 5, g->sector >= 2 ? "ALL DIVERS SAVED!" : "BASE REACHED!", C_EXIT);
        const char *lab[4] = { "BASE", "TIME", "AIR", "DIVERS" };
        char val[4][16];
        snprintf(val[0], 16, "+1500");
        snprintf(val[1], 16, "+%d", g->bonus_time);
        snprintf(val[2], 16, "+%d", g->bonus_fuel);
        snprintf(val[3], 16, "%d/%d", g->cores_got, g->n_core);
        for (int i = 0; i < 4; i++) {
            sp_text(SP_F_S, x + 22, y + 25 + i * 12, lab[i], SP_MUTED);
            sp_text_r(SP_F_S, x + 150, y + 25 + i * 12, val[i], SP_TEXT);
        }
        char tot[24];
        snprintf(tot, sizeof tot, "CAVE %ld", (long)g->bonus_total);
        sp_text_c(SP_F_M, SP_W / 2, y + 78, tot, SP_GOLD);
    } else if (g->banner_t > 0 && g->banner) {
        sp_banner(SP_W / 2, 60, g->banner, g->banner_col);
        if (g->banner2)
            sp_banner(SP_W / 2, 84, g->banner2, g->banner_col);
    }
}

static int32_t score(void)
{
    if (!G)
        return final_score;
    return G->bank + (int32_t)floorf(G->score);
}

static const char *verdict(void) { return final_why ? final_why : "HULL CRUSHED"; }

static const sp_pal_t pal[3] = {            /* reef, twilight, trench */
    /* accent            bright             bg              bg2 */
    { { 60, 220, 200 },  { 206, 255, 242 }, { 2, 22, 38 },  { 6, 46, 66 } },
    { { 96, 156, 255 },  { 206, 228, 255 }, { 3, 10, 38 },  { 10, 28, 76 } },
    { { 214, 110, 240 }, { 240, 214, 255 }, { 7, 3, 24 },   { 26, 13, 56 } },
};

/* which of the three moods the frame has set: the card has no mode of its own */
static const world_t *mood(void)
{
    for (int m = 0; m < 3; m++)
        if (sp_th.accent == RGB(pal[m].accent[0], pal[m].accent[1], pal[m].accent[2]))
            return &WORLD[m];
    return &WORLD[0];
}

/* the card: the bathyscaphe gliding through an abyssal cave with volumetric rays,
 * layered rocky strata, bioluminescent kelp, docking pad, pearl, and jellyfish */
static void icon(int cx, int cy, float t)
{
    const world_t *w = mood();
    int x0 = cx - 100, y0 = cy - 50;
    sp_vgrad(x0, y0, 200, 50, w->water[0], w->water[1]);
    sp_vgrad(x0, cy, 200, 50, w->water[1], w->water[2]);
    /* distant cavern silhouettes */
    sp_tri(cx - 80, y0, cx - 26, y0, cx - 54, cy - 8, w->far_rock);
    sp_tri(cx + 12, y0, cx + 68, y0, cx + 42, cy - 12, w->far_rock);
    sp_tri(cx - 24, cy + 50, cx + 36, cy + 50, cx + 6, cy + 8, w->far_rock);
    /* shimmering volumetric sunlight shafts */
    if (w->ray) {
        for (int k = 0; k < 2; k++) {
            int shim = (int)(180.0f + 70.0f * sp_sin(t * 1.4f + (float)k * 2.0f));
            for (int y = 0; y < 96; y += 3) {
                int fade = (256 - y * 2) * shim >> 8;
                if (fade > 8)
                    sp_fill_add(x0 + 26 + k * 84 + y / 3, y0 + y, 14 + k * 6, 3, sp_scale(w->ray, fade));
            }
        }
    }
    /* drifting plankton motes */
    for (int i = 0; i < 14; i++) {
        uint32_t h = sp_hash((uint32_t)i * 73u + 11u);
        int mx = x0 + 6 + (int)(h % 188u);
        int my = y0 + 8 + (int)(((h >> 8) + (uint32_t)(t * 8.0f)) % 82u);
        sp_px_add(mx, my, sp_scale(w->plankton, 150));
    }
    /* ceiling & floor rock strata */
    static const int16_t top[10] = { -100, -50, 100, -50, 100, -37, 20, -37, -100, -31 };
    static const int16_t bot[12] = { -100, 30, -40, 30, -30, 39, 60, 39, 100, 27, 100, 50 };
    int16_t p[12];
    for (int i = 0; i < 5; i++) { p[i * 2] = (int16_t)(cx + top[i * 2]); p[i * 2 + 1] = (int16_t)(cy + top[i * 2 + 1]); }
    sp_poly_fill(p, 5, w->rock);
    sp_fill(x0 + 4, cy - 44, 192, 2, w->strata);
    sp_line(cx + 100, cy - 37, cx + 20, cy - 37, w->rim[0]);
    sp_line(cx + 20, cy - 37, cx - 100, cy - 31, w->rim[0]);
    sp_tri(cx + 46, cy - 37, cx + 52, cy - 37, cx + 49, cy - 27, w->strata);
    sp_line(cx + 46, cy - 37, cx + 49, cy - 27, w->rim[0]);
    sp_tri(cx - 50, cy - 33, cx - 44, cy - 34, cx - 47, cy - 25, w->strata);
    sp_line(cx - 50, cy - 33, cx - 47, cy - 25, w->rim[0]);

    sp_fill(x0, cy + 39, 200, 11, w->rock);
    for (int i = 0; i < 4; i++) {
        int16_t q[8] = { (int16_t)(cx + bot[i * 2]), (int16_t)(cy + bot[i * 2 + 1]), (int16_t)(cx + bot[i * 2 + 2]), (int16_t)(cy + bot[i * 2 + 3]),
                         (int16_t)(cx + bot[i * 2 + 2]), (int16_t)(cy + 50), (int16_t)(cx + bot[i * 2]), (int16_t)(cy + 50) };
        sp_poly_fill(q, 4, w->rock);
        sp_line(q[0], q[1] + 2, q[2], q[3] + 2, w->strata);
        sp_line(q[0], q[1] + 1, q[2], q[3] + 1, w->floor[1]);
        sp_line(q[0], q[1], q[2], q[3], w->floor[0]);
    }
    sp_fill(cx - 26, cy + 44, 72, 2, w->strata);
    sp_fill(cx - 88, cy + 37, 42, 2, w->strata);
    /* swaying kelp & glowing anemone */
    for (int k = 0; k < 4; k++) {
        int x = cx - 20 + k * 22, hg = 9 + (k * 5) % 7;
        for (int b = 0; b < 3; b++) {
            int sway = (int)(sp_sin(t * 1.8f + (float)(k + b)) * 2.8f);
            sp_line(x + b * 2, cy + 38, x + b * 2 + sway, cy + 38 - hg - b, w->grass[b & 1]);
        }
    }
    sp_line(cx + 8, cy + 38, cx + 9, cy + 28, w->grass[1]);
    sp_ellipse_add(cx + 9, cy + 27, 6, 5, sp_scale(w->bulb, 60 + (int)(30.0f * sp_sin(t * 3.0f))));
    sp_disc(cx + 9, cy + 27, 2, w->bulb);
    sp_px(cx + 8, cy + 26, SP_WHITE);
    /* Illuminated underwater research base on the left rocky ledge */
    int pulse = (int)(256.0f * (0.6f + 0.4f * sp_sin(t * 6.0f)));
    draw_sea_base(cx - 88, cx - 50, cy + 26, true, pulse, t);
    sp_fill_add(cx - 84, cy + 12, 30, 13, sp_scale(C_EXIT, 18 + pulse / 18));
    sp_bevel(cx - 88, cy + 26, 39, 4, RGB(104, 124, 142), 70);
    sp_fill(cx - 88, cy + 25, 39, 2, C_EXIT);
    sp_fill(cx - 88, cy + 17, 2, 8, RGB(130, 148, 168));
    sp_fill(cx - 51, cy + 17, 2, 8, RGB(130, 148, 168));
    px_t lamp = sp_mix(sp_scale(C_EXIT, 120), SP_WHITE, pulse * 3 / 4);
    sp_ellipse_add(cx - 87, cy + 16, 5, 4, sp_scale(C_EXIT, pulse / 3));
    sp_ellipse_add(cx - 50, cy + 16, 5, 4, sp_scale(C_EXIT, pulse / 3));
    sp_disc(cx - 87, cy + 16, 2, lamp);
    sp_disc(cx - 50, cy + 16, 2, lamp);
    /* jellyfish barrier */
    float cyc = t / 2.4f;
    cyc -= floorf(cyc);
    for (int k = 0; k < 4; k++) {
        int jy = cy - 24 + k * 15, jx = cx + 78 + (int)(sp_sin(t * 1.5f + (float)k) * 1.6f);
        if (cyc < 0.48f && k)
            sting(cx + 78, jy - 15, jx, jy, (uint32_t)(t * 20.0f) + (uint32_t)k);
        jelly(jx, jy, cyc < 0.48f ? 2 : 0, t * 3.0f + (float)k);
    }
    /* stranded waving rescue diver calling the submarine */
    draw_diver(cx + 40, cy - 4, t, 2);
    /* the bathyscaphe gliding toward the stranded diver with rising bubbles */
    float bob = sp_sin(t * 2.2f);
    float sx = (float)cx - 10.0f + sp_sin(t * 0.9f) * 8.0f, sy = (float)cy + bob * 5.0f;
    bool up = sp_cos(t * 2.2f) < 0.35f;
    float ang = UP_ANG + 0.95f + sp_sin(t * 0.9f) * 0.18f;
    if (up)
        for (int k = 0; k < 4; k++) {
            float f = fmodf(t * 1.8f + (float)k * 0.25f, 1.0f);
            int bx = (int)(sx - sp_cos(ang) * (16.0f + f * 24.0f)) + (k & 1) * 3 - 1;
            int by = (int)(sy - sp_sin(ang) * (16.0f + f * 24.0f) - f * 6.0f);
            sp_circle(bx, by, 1 + (k & 1), C_BUB);
            sp_px(bx - 1, by - 1, SP_WHITE);
        }
    draw_sub(sx, sy, ang, 1.0f, up, false, t);
}

/* Slow and deep: a tune in D minor over a bass that rocks like a swell,
 * with a sonar ping at the end of each half. */
static const sp_song_t song = {
    .bpm = 76, .wave = { SP_WV_TRI, SP_WV_TRI }, .vol = { 10, 8 },
    .ch = {
        "o4 d2 a2 | g4 f4 e2 | f2 >c2< | a2 r4 >a8< r8 |"
        " d2 a2 | b-4 a4 g2 | e4 f4 g4 e4 | d2. r8 >d8<",
        "l8 o3 d a >d< a d a >d< a | c g >c< g c g >c< g | f >c f c< f >c f c< | d a >d< a d a >d< a |"
        " d a >d< a d a >d< a | g >d g d< g >d g d< | a >e a e< a >e a e< | d a >d< a d2",
    },
};

#ifdef SP_HOST
/* for the test's own player */
void cavex_test_get(float *s);
const char *const *cavex_test_map(void);
int cavex_test_laser(int i, float *l);
int cavex_test_core(int i, float *c);
int cavex_test_pad(int i, float *p);
void cavex_test_get(float *s)
{
    game_t *g = G;
    s[0] = g->x; s[1] = g->y; s[2] = g->vx; s[3] = g->vy; s[4] = g->angle; s[5] = g->fuel; s[6] = g->shield;
    s[7] = g->landed ? (float)g->landed->kind : 0; s[8] = (float)g->state; s[9] = (float)g->sector;
    s[10] = g->global_t; s[11] = g->cfg->gravity; s[12] = g->cfg->thrust; s[13] = g->cfg->rot;
    s[14] = g->cfg->laser_period; s[15] = g->cfg->max_shield; s[16] = g->cfg->safe_land; s[17] = g->run_time;
}
const char *const *cavex_test_map(void) { return maps[G->sector]; }
int cavex_test_laser(int i, float *l)
{
    if (i >= G->n_laser) return 0;
    const laser_t *z = &G->laser[i];
    l[0] = z->x1; l[1] = z->y1; l[2] = z->x2; l[3] = z->y2; l[4] = z->phase;
    return 1;
}
int cavex_test_core(int i, float *c)
{
    if (i >= G->n_core) return 0;
    c[0] = G->core[i].x; c[1] = G->core[i].y; c[2] = G->core[i].got;
    return 1;
}
int cavex_test_pad(int i, float *p)
{
    if (i >= G->n_pad) return 0;
    p[0] = (float)G->pad[i].kind; p[1] = G->pad[i].x; p[2] = G->pad[i].y; p[3] = G->pad[i].visited;
    return 1;
}
#endif

/* for the start picture: the bathyscaphe glides right with rising bubbles */
static void mascot(int x, int y, float t)
{
    float sy = (float)(y - 36) + sp_sin(t * 2.4f) * 4.5f;
    for (int k = 0; k < 3; k++) {
        float f = fmodf(t * 1.9f + (float)k * 0.33f, 1.0f);
        int bx = x - 18 - (int)(f * 16.0f);
        int by = (int)(sy - f * 10.0f) + (k & 1) * 3 - 1;
        sp_circle(bx, by, 1 + (k == 0 ? 1 : 0), C_BUB);
        sp_px(bx - 1, by - 1, SP_WHITE);
    }
    draw_sub((float)x, sy, 0.0f, 1.0f, true, false, t);
}

const sp_game_t game_cavex = {
    .name = "ABYSS DIVER", .sub = "DEEP SEA DIVER RESCUE",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "LEFT/RIGHT: TURN   B/UP: THRUST", "RESCUE ALL DIVERS IN EACH CAVE", "DOCK AT SEA BASE TO DELIVER" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
