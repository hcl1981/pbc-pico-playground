/* rally.c -- DESK RALLY: MICRO WORKBENCH RACER.
 *
 * A 2-player USB-C Link (and 1P vs CPU) Micro-Machines top-down tabletop racer
 * across three handcrafted miniature worlds:
 *   0 DESK   -- Warm oak drafting desk, graph-paper track, pencils & erasers
 *   1 BENCH  -- Dark walnut clockmaker's workbench, slate track, brass gears & oil slicks
 *   2 BISTRO -- Parisian red-and-cream gingham cafe, slate tray track & espresso saucers
 */
#include "../sp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define WORLD_W   640.0f
#define WORLD_H   520.0f
#define N_PTS     72                    /* smooth closed spline segments */
#define N_CP      8                     /* sequential lap checkpoints */
#define ROAD_HW   44.0f                 /* half-width of road (88px wide) */
#define TOTAL_LAPS 3
#define MAX_PROPS 26
#define MAX_SKIDS 96
#define MAX_PARTS 64
#define MAX_OILS  4

enum {
    PROP_PENCIL,
    PROP_ERASER,
    PROP_RULER,
    PROP_CLIP,
    PROP_COFFEE,
    PROP_GEAR,
    PROP_BOLT,
    PROP_SAUCER,
    PROP_SUGAR,
    PROP_CANDY,
};

typedef struct {
    float x, y;                         /* centerline point */
    float tx, ty;                       /* unit tangent */
    float nx, ny;                       /* unit outward normal (right of tangent) */
    float lx, ly, rx, ry;               /* road edge vertices */
    float clx, cly, crx, cry;           /* curb outer vertices */
    float curv;                         /* signed curvature */
    int8_t curb;                        /* -1 left, +1 right, 2 both, 0 none */
    uint8_t boost;                      /* 1 if boost strip here */
} tpt_t;

typedef struct {
    float x, y, ang, sz;
    uint8_t kind;
    uint8_t var;
} prop_t;

typedef struct {
    float x, y, r;
} oil_t;

typedef struct {
    float x, y, vx, vy;
    float ang;                          /* heading angle in radians */
    float steer_vis;                    /* smoothed visual wheel turn */
    float boost;                        /* 0..1 turbo gauge */
    float boost_t;                      /* remaining turbo burst seconds */
    float spin_t;                       /* oil slick wobble timer */
    float bump_cd;                      /* obstacle impact SFX cooldown */
    float dust_t;
    float skid_t;
    int seg;                            /* nearest spline segment */
    int lap;                            /* 0..TOTAL_LAPS */
    int next_cp;                        /* 0..N_CP-1 */
    int cp_hit;                         /* count of checkpoints passed this lap */
    float prog;                         /* continuous race progress for 1ST/2ND */
    bool off_road;
    bool finished;
    float finish_t;
    /* AI state (deterministic) */
    float ai_lane;
    float ai_lane_t;
} car_t;

typedef struct {
    int16_t x0, y0, x1, y1;
    uint8_t life;                       /* 0 = dead, 1..255 */
    uint8_t oil;
} skid_t;

typedef struct {
    float x, y, vx, vy, life, max_life;
    px_t col;
    uint8_t sz;
} part_t;

typedef struct {
    tpt_t pts[N_PTS];
    prop_t props[MAX_PROPS];
    oil_t oils[MAX_OILS];
    skid_t skids[MAX_SKIDS];
    part_t parts[MAX_PARTS];
    int n_props;
    int n_oils;
    int skid_head;
} world_t;

/* Arena pointer + small scalar state (< 1 KB static) */
static world_t *W;
static car_t cars[2];
static int mode_cur;
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host(P1), 1 Join(P2) */
static int winner;                      /* 0 none, 1 P1, 2 P2 */
static float race_t;                    /* active driving time */
static float count_t;                   /* pre-race countdown (1.8s -> 0) */
static float over_t;                    /* post-finish celebration timer */
static float anim_t;                    /* global animation clock */
static float cam_x, cam_y;
static float shake_t;
static int last_beep;
static int boosts_used[2];

/* ---- Course control points (640 x 520 world, non-intersecting closed loops) - */
typedef struct { float x, y; } vec2_t;

/* Course 0: DESK -- classic tabletop GP with fast top straight & sweeping S-chicane */
static const vec2_t ctrl_desk[10] = {
    { 210.0f,  96.0f }, { 430.0f,  96.0f }, { 548.0f, 148.0f },
    { 542.0f, 290.0f }, { 456.0f, 412.0f }, { 328.0f, 342.0f },
    { 216.0f, 424.0f }, {  96.0f, 376.0f }, {  88.0f, 214.0f },
    { 118.0f, 118.0f },
};

/* Course 1: BENCH -- clockmaker's technical kidney circuit around central gear */
static const vec2_t ctrl_bench[10] = {
    { 200.0f,  94.0f }, { 446.0f,  98.0f }, { 552.0f, 184.0f },
    { 498.0f, 314.0f }, { 536.0f, 420.0f }, { 386.0f, 434.0f },
    { 286.0f, 336.0f }, { 154.0f, 418.0f }, {  86.0f, 298.0f },
    { 102.0f, 152.0f },
};

/* Course 2: BISTRO -- flowing cafe clover loop around espresso saucers */
static const vec2_t ctrl_bistro[10] = {
    { 218.0f,  96.0f }, { 438.0f, 102.0f }, { 544.0f, 178.0f },
    { 462.0f, 272.0f }, { 544.0f, 384.0f }, { 422.0f, 438.0f },
    { 246.0f, 428.0f }, { 102.0f, 392.0f }, { 142.0f, 258.0f },
    {  96.0f, 148.0f },
};

/* ---- helpers ---------------------------------------------------------------- */
static float wrap_ang(float a)
{
    while (a > SP_PI) a -= SP_TAU;
    while (a < -SP_PI) a += SP_TAU;
    return a;
}

static vec2_t catmull(vec2_t p0, vec2_t p1, vec2_t p2, vec2_t p3, float t)
{
    float t2 = t * t, t3 = t2 * t;
    vec2_t o;
    o.x = 0.5f * ((2.0f * p1.x) +
                  (-p0.x + p2.x) * t +
                  (2.0f * p0.x - 5.0f * p1.x + 4.0f * p2.x - p3.x) * t2 +
                  (-p0.x + 3.0f * p1.x - 3.0f * p2.x + p3.x) * t3);
    o.y = 0.5f * ((2.0f * p1.y) +
                  (-p0.y + p2.y) * t +
                  (2.0f * p0.y - 5.0f * p1.y + 4.0f * p2.y - p3.y) * t2 +
                  (-p0.y + 3.0f * p1.y - 3.0f * p2.y + p3.y) * t3);
    return o;
}

static float point_track_dist(float x, float y, int *best_seg)
{
    float best_d2 = 1e9f;
    int bi = 0;
    for (int i = 0; i < N_PTS; i++) {
        int j = (i + 1) % N_PTS;
        float ax = W->pts[i].x, ay = W->pts[i].y;
        float dx = W->pts[j].x - ax, dy = W->pts[j].y - ay;
        float len2 = dx * dx + dy * dy;
        float u = len2 > 1e-4f ? ((x - ax) * dx + (y - ay) * dy) / len2 : 0.0f;
        u = sp_clampf(u, 0.0f, 1.0f);
        float px = ax + dx * u - x;
        float py = ay + dy * u - y;
        float d2 = px * px + py * py;
        if (d2 < best_d2) {
            best_d2 = d2;
            bi = i;
        }
    }
    if (best_seg) *best_seg = bi;
    return sqrtf(best_d2);
}

static bool prop_is_solid(uint8_t kind)
{
    return kind != PROP_COFFEE && kind != PROP_CLIP;
}

static void add_prop(float x, float y, float ang, float sz, uint8_t kind, uint8_t var)
{
    if (W->n_props >= MAX_PROPS) return;
    /* Keep normal tabletop props outside the road surface */
    float d = point_track_dist(x, y, NULL);
    if (d < ROAD_HW + sz * 0.55f + 6.0f && kind != PROP_COFFEE && kind != PROP_CLIP)
        return;
    prop_t *p = &W->props[W->n_props++];
    p->x = x; p->y = y; p->ang = ang; p->sz = sz;
    p->kind = kind; p->var = var;
}

/* Place a solid chicane prop right on the outer edge/shoulder of a segment
 * (leaves > 60px of clear road width so racers drift around it!) */
static void add_edge_prop(int seg, float lat_off, float ang_off, float sz, uint8_t kind, uint8_t var)
{
    if (W->n_props >= MAX_PROPS) return;
    const tpt_t *tp = &W->pts[seg % N_PTS];
    prop_t *p = &W->props[W->n_props++];
    p->x = tp->x + tp->nx * lat_off;
    p->y = tp->y + tp->ny * lat_off;
    p->ang = atan2f(tp->ty, tp->tx) + ang_off;
    p->sz = sz;
    p->kind = kind;
    p->var = var;
}

static void build_course(int m)
{
    const vec2_t *ctrl = m == 0 ? ctrl_desk : (m == 1 ? ctrl_bench : ctrl_bistro);
    const int nc = 10;

    /* Sample closed Catmull-Rom spline uniformly in parameter */
    for (int i = 0; i < N_PTS; i++) {
        float u = (float)i * (float)nc / (float)N_PTS;
        int k = (int)floorf(u) % nc;
        float f = u - floorf(u);
        vec2_t p = catmull(ctrl[(k + nc - 1) % nc], ctrl[k],
                           ctrl[(k + 1) % nc], ctrl[(k + 2) % nc], f);
        W->pts[i].x = p.x;
        W->pts[i].y = p.y;
    }

    /* Tangents, normals, edges, curvature, curbs & boost strips */
    for (int i = 0; i < N_PTS; i++) {
        int prev = (i + N_PTS - 1) % N_PTS;
        int next = (i + 1) % N_PTS;
        float tx = W->pts[next].x - W->pts[prev].x;
        float ty = W->pts[next].y - W->pts[prev].y;
        float tl = sqrtf(tx * tx + ty * ty);
        if (tl < 0.001f) tl = 1.0f;
        tx /= tl; ty /= tl;
        float nx = -ty, ny = tx;
        W->pts[i].tx = tx; W->pts[i].ty = ty;
        W->pts[i].nx = nx; W->pts[i].ny = ny;
        W->pts[i].lx = W->pts[i].x - nx * ROAD_HW;
        W->pts[i].ly = W->pts[i].y - ny * ROAD_HW;
        W->pts[i].rx = W->pts[i].x + nx * ROAD_HW;
        W->pts[i].ry = W->pts[i].y + ny * ROAD_HW;
        W->pts[i].clx = W->pts[i].x - nx * (ROAD_HW + 6.0f);
        W->pts[i].cly = W->pts[i].y - ny * (ROAD_HW + 6.0f);
        W->pts[i].crx = W->pts[i].x + nx * (ROAD_HW + 6.0f);
        W->pts[i].cry = W->pts[i].y + ny * (ROAD_HW + 6.0f);
    }

    for (int i = 0; i < N_PTS; i++) {
        int prev = (i + N_PTS - 1) % N_PTS;
        int next = (i + 1) % N_PTS;
        float a0 = atan2f(W->pts[i].ty, W->pts[i].tx);
        float a1 = atan2f(W->pts[next].ty, W->pts[next].tx);
        float da = wrap_ang(a1 - a0);
        W->pts[i].curv = da;
        if (fabsf(da) > 0.075f)
            W->pts[i].curb = da > 0.0f ? 1 : -1;
        else if (fabsf(wrap_ang(a0 - atan2f(W->pts[prev].ty, W->pts[prev].tx))) > 0.075f)
            W->pts[i].curb = 2;
        else
            W->pts[i].curb = 0;
        W->pts[i].boost = 0;
    }

    /* Place 2-3 boost pads on straights */
    if (m == 0) {
        W->pts[5].boost = 1;
        W->pts[24].boost = 1;
        W->pts[56].boost = 1;
    } else if (m == 1) {
        W->pts[4].boost = 1;
        W->pts[36].boost = 1;
        W->pts[62].boost = 1;
    } else {
        W->pts[5].boost = 1;
        W->pts[44].boost = 1;
        W->pts[64].boost = 1;
    }

    /* Place oil slicks (BENCH mode has 3 slicks off-apex!) */
    W->n_oils = 0;
    if (m == 1) {
        static const int oil_segs[3] = { 16, 46, 58 };
        static const float oil_off[3] = { 18.0f, -19.0f, 16.0f };
        for (int k = 0; k < 3; k++) {
            const tpt_t *p = &W->pts[oil_segs[k]];
            W->oils[W->n_oils++] = (oil_t){
                p->x + p->nx * oil_off[k],
                p->y + p->ny * oil_off[k],
                15.0f
            };
        }
    }

    /* Handcrafted miniature tabletop props per course (all physical objects are solid!) */
    W->n_props = 0;
    if (m == 0) {
        /* DESK: pencils, pink/blue erasers, wooden ruler, paperclips, coffee ring + shoulder chicanes */
        add_prop(312.0f, 224.0f, -0.18f, 44.0f, PROP_PENCIL, 0);
        add_prop(592.0f, 412.0f,  1.22f, 42.0f, PROP_PENCIL, 1);
        add_prop( 44.0f,  68.0f,  0.42f, 40.0f, PROP_PENCIL, 0);
        add_prop(320.0f,  28.0f,  0.00f, 64.0f, PROP_RULER,  0);
        add_prop(228.0f, 246.0f,  0.34f, 18.0f, PROP_ERASER, 0);
        add_prop(422.0f, 258.0f, -0.52f, 18.0f, PROP_ERASER, 1);
        add_prop(326.0f, 468.0f,  0.14f, 18.0f, PROP_ERASER, 0);
        add_prop(192.0f, 194.0f,  0.80f, 12.0f, PROP_CLIP,   0);
        add_prop(444.0f, 196.0f, -0.60f, 12.0f, PROP_CLIP,   1);
        add_prop(596.0f, 224.0f,  0.30f, 12.0f, PROP_CLIP,   0);
        add_prop( 42.0f, 462.0f,  0.90f, 12.0f, PROP_CLIP,   1);
        add_prop(356.0f, 212.0f,  0.00f, 26.0f, PROP_COFFEE, 0);
        add_prop(578.0f,  66.0f,  0.00f, 22.0f, PROP_COFFEE, 1);
        /* Track-edge solid chicanes: angled erasers & guard pencil */
        add_edge_prop(11,  35.0f,  0.22f, 17.0f, PROP_ERASER, 0);
        add_edge_prop(34, -36.0f, -0.18f, 17.0f, PROP_ERASER, 1);
        add_edge_prop(51,  48.0f,  0.04f, 38.0f, PROP_PENCIL, 1);
    } else if (m == 1) {
        /* BENCH: brass gears (spinning!), hex bolts, steel ruler + bolt chicanes */
        add_prop(324.0f, 218.0f,  0.00f, 28.0f, PROP_GEAR, 0);
        add_prop(264.0f, 244.0f,  0.40f, 18.0f, PROP_GEAR, 1);
        add_prop(394.0f, 232.0f,  0.20f, 19.0f, PROP_GEAR, 2);
        add_prop( 52.0f,  68.0f,  0.10f, 20.0f, PROP_GEAR, 1);
        add_prop(588.0f,  84.0f,  0.30f, 22.0f, PROP_GEAR, 0);
        add_prop(592.0f, 344.0f,  0.00f, 18.0f, PROP_GEAR, 2);
        add_prop(218.0f, 216.0f,  0.40f, 11.0f, PROP_BOLT, 0);
        add_prop(428.0f, 344.0f,  0.90f, 11.0f, PROP_BOLT, 1);
        add_prop( 46.0f, 456.0f,  0.20f, 12.0f, PROP_BOLT, 0);
        add_prop(310.0f, 474.0f,  0.70f, 11.0f, PROP_BOLT, 1);
        add_prop(322.0f,  28.0f,  0.00f, 64.0f, PROP_RULER, 1);
        add_prop(178.0f, 268.0f,  0.50f, 10.0f, PROP_BOLT, 0);
        /* Solid track-shoulder bolts & small gear */
        add_edge_prop(10, -34.0f,  0.30f, 10.0f, PROP_BOLT, 0);
        add_edge_prop(30,  34.0f,  0.80f, 10.0f, PROP_BOLT, 1);
        add_edge_prop(52, -36.0f,  0.10f, 11.0f, PROP_BOLT, 0);
    } else {
        /* BISTRO: porcelain espresso saucers, sugar cubes, peppermint candies + shoulder cubes */
        add_prop(316.0f, 238.0f,  0.45f, 26.0f, PROP_SAUCER, 0);
        add_prop(384.0f, 344.0f, -0.70f, 22.0f, PROP_SAUCER, 1);
        add_prop( 54.0f,  64.0f,  0.80f, 22.0f, PROP_SAUCER, 0);
        add_prop(588.0f,  74.0f, -1.10f, 24.0f, PROP_SAUCER, 1);
        add_prop(244.0f, 242.0f,  0.25f, 11.0f, PROP_SUGAR,  0);
        add_prop(258.0f, 258.0f, -0.30f, 11.0f, PROP_SUGAR,  1);
        add_prop(372.0f, 210.0f,  0.50f, 11.0f, PROP_SUGAR,  0);
        add_prop(590.0f, 272.0f,  0.15f, 11.0f, PROP_SUGAR,  1);
        add_prop( 46.0f, 268.0f, -0.40f, 11.0f, PROP_SUGAR,  0);
        add_prop(324.0f, 478.0f,  0.30f, 11.0f, PROP_SUGAR,  1);
        add_prop(216.0f, 186.0f,  0.00f, 10.0f, PROP_CANDY,  0);
        add_prop(422.0f, 200.0f,  0.60f, 10.0f, PROP_CANDY,  1);
        add_prop(464.0f, 356.0f,  0.30f, 10.0f, PROP_CANDY,  0);
        add_prop(196.0f, 342.0f,  0.90f, 10.0f, PROP_CANDY,  1);
        /* Solid sugar-cube & peppermint chicanes on road shoulder */
        add_edge_prop(12,  35.0f,  0.35f, 11.0f, PROP_SUGAR, 0);
        add_edge_prop(36, -35.0f, -0.25f, 10.0f, PROP_CANDY, 1);
        add_edge_prop(56,  35.0f,  0.50f, 11.0f, PROP_SUGAR, 1);
    }
}

/* ---- particles & skids ------------------------------------------------------ */
static void spawn_part(float x, float y, float vx, float vy, float life, px_t col, uint8_t sz)
{
    for (int i = 0; i < MAX_PARTS; i++) {
        if (W->parts[i].life <= 0.0f) {
            W->parts[i] = (part_t){ x, y, vx, vy, life, life, col, sz };
            return;
        }
    }
}

static void add_skid(float x0, float y0, float x1, float y1, uint8_t oil)
{
    skid_t *s = &W->skids[W->skid_head];
    W->skid_head = (W->skid_head + 1) % MAX_SKIDS;
    s->x0 = (int16_t)lroundf(x0);
    s->y0 = (int16_t)lroundf(y0);
    s->x1 = (int16_t)lroundf(x1);
    s->y1 = (int16_t)lroundf(y1);
    s->life = 220;
    s->oil = oil;
}

/* ---- start / lifecycle ------------------------------------------------------ */
static void reset_cars(void)
{
    const tpt_t *p0 = &W->pts[N_PTS - 2];
    float ang = atan2f(p0->ty, p0->tx);
    for (int i = 0; i < 2; i++) {
        car_t *c = &cars[i];
        memset(c, 0, sizeof *c);
        float side = (i == 0) ? -14.0f : 14.0f;
        float back = (i == 0) ? 0.0f : -10.0f;
        c->x = p0->x + p0->nx * side + p0->tx * back;
        c->y = p0->y + p0->ny * side + p0->ty * back;
        c->ang = ang;
        c->boost = 0.45f;
        c->seg = N_PTS - 2;
        c->lap = 0;
        c->next_cp = 1;
        c->cp_hit = 0;
        c->ai_lane = 8.0f;
        c->ai_lane_t = 1.5f;
        boosts_used[i] = 0;
    }
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    mode_cur = sp_clampi(mode, 0, 2);
    mp_role = role;
    W = (world_t *)sp_alloc(sizeof *W);
    if (!W) return;
    build_course(mode_cur);
    reset_cars();
    winner = 0;
    race_t = 0.0f;
    count_t = 1.85f;
    over_t = 0.0f;
    anim_t = 0.0f;
    shake_t = 0.0f;
    last_beep = 4;

    const car_t *me = &cars[mp_role == 1 ? 1 : 0];
    cam_x = sp_clampf(me->x - (float)SP_W * 0.5f, 0.0f, WORLD_W - (float)SP_W);
    cam_y = sp_clampf(me->y - (float)SP_H * 0.5f, 0.0f, WORLD_H - (float)SP_H);
}

static void start(int mode)
{
    start_mp(mode, -1, 1u);
}

/* ---- smart deterministic CPU driver (drives P2 when mp_role == -1) ---------- */
static void compute_ai_input(car_t *ai, const car_t *opp, sp_in_t *out, float dt)
{
    memset(out, 0, sizeof *out);
    ai->ai_lane_t -= dt;
    if (ai->ai_lane_t <= 0.0f) {
        ai->ai_lane_t = 1.4f + sp_rndf() * 1.6f;
        ai->ai_lane = (sp_rndf() - 0.5f) * 24.0f;
    }

    /* Aim 4 spline segments ahead */
    int look = (ai->seg + 4) % N_PTS;
    const tpt_t *tp = &W->pts[look];
    float lane = ai->ai_lane;

    /* Dodge solid shoulder props & oil slicks */
    for (int k = 0; k < W->n_oils; k++) {
        float ox = W->oils[k].x - tp->x;
        float oy = W->oils[k].y - tp->y;
        if (ox * ox + oy * oy < 44.0f * 44.0f) {
            float side = ox * tp->nx + oy * tp->ny;
            lane = side > 0.0f ? -20.0f : 20.0f;
        }
    }
    for (int k = 0; k < W->n_props; k++) {
        const prop_t *p = &W->props[k];
        if (!prop_is_solid(p->kind)) continue;
        float ox = p->x - tp->x;
        float oy = p->y - tp->y;
        if (ox * ox + oy * oy < 46.0f * 46.0f) {
            float side = ox * tp->nx + oy * tp->ny;
            lane = side > 0.0f ? -18.0f : 18.0f;
        }
    }
    /* Slight lateral dodge if right behind rival */
    float rdx = opp->x - ai->x, rdy = opp->y - ai->y;
    if (rdx * rdx + rdy * rdy < 46.0f * 46.0f) {
        float oside = (opp->x - tp->x) * tp->nx + (opp->y - tp->y) * tp->ny;
        lane = oside > 0.0f ? -18.0f : 18.0f;
    }

    float tx = tp->x + tp->nx * lane;
    float ty = tp->y + tp->ny * lane;
    float want = atan2f(ty - ai->y, tx - ai->x);
    float diff = wrap_ang(want - ai->ang);

    if (diff < -0.10f) { out->dx = -1; out->held |= SP_LEFT; }
    else if (diff > 0.10f) { out->dx = 1; out->held |= SP_RIGHT; }

    /* Gas on except very sharp hairpin at high speed */
    float spd = sqrtf(ai->vx * ai->vx + ai->vy * ai->vy);
    if (!(fabsf(diff) > 0.85f && spd > 130.0f))
        out->held |= SP_B;

    /* Use turbo boost on straights */
    if (ai->boost > 0.65f && fabsf(diff) < 0.24f && ai->boost_t <= 0.0f && !ai->off_road) {
        out->held |= SP_A;
        out->pressed |= SP_A;
    }
}

/* Solid tabletop prop collision: exact OBB for pencils, erasers, rulers, sugar
 * cubes; circle collision for gears, bolts, espresso saucers & candies. */
static void resolve_prop_collisions(int idx, car_t *c, float dt)
{
    if (c->bump_cd > 0.0f) c->bump_cd -= dt;
    const float car_r = 7.5f;

    for (int iter = 0; iter < 2; iter++) {
        for (int i = 0; i < W->n_props; i++) {
            const prop_t *p = &W->props[i];
            if (!prop_is_solid(p->kind)) continue;

            float pen = 0.0f, nx = 0.0f, ny = 0.0f;
            bool is_obb = (p->kind == PROP_PENCIL || p->kind == PROP_ERASER ||
                           p->kind == PROP_RULER  || p->kind == PROP_SUGAR);

            if (is_obb) {
                float hl, hw, cx_off = 0.0f;
                if (p->kind == PROP_PENCIL) {
                    hl = p->sz * 0.56f; hw = 4.8f;
                } else if (p->kind == PROP_ERASER) {
                    hl = p->sz * 0.72f; hw = p->sz * 0.44f;
                } else if (p->kind == PROP_RULER) {
                    hl = p->sz; hw = 8.5f;
                } else { /* PROP_SUGAR */
                    hl = p->sz * 0.52f; hw = p->sz * 0.52f;
                }
                float ca = cosf(p->ang), sa = sinf(p->ang);
                float dx = c->x - (p->x + ca * cx_off);
                float dy = c->y - (p->y + sa * cx_off);
                /* Transform car center into prop local frame */
                float lx =  dx * ca + dy * sa;
                float ly = -dx * sa + dy * ca;
                float qx = sp_clampf(lx, -hl, hl);
                float qy = sp_clampf(ly, -hw, hw);
                float ex = lx - qx;
                float ey = ly - qy;
                float d2 = ex * ex + ey * ey;
                if (d2 >= car_r * car_r) continue;
                float lnx, lny;
                if (d2 > 1e-4f) {
                    float d = sqrtf(d2);
                    lnx = ex / d;
                    lny = ey / d;
                    pen = car_r - d;
                } else {
                    /* Inside box: push out along nearest face */
                    float ox = hl - fabsf(lx);
                    float oy = hw - fabsf(ly);
                    if (ox < oy) {
                        lnx = lx >= 0.0f ? 1.0f : -1.0f;
                        lny = 0.0f;
                        pen = ox + car_r;
                    } else {
                        lnx = 0.0f;
                        lny = ly >= 0.0f ? 1.0f : -1.0f;
                        pen = oy + car_r;
                    }
                }
                /* Back to world normal */
                nx = lnx * ca - lny * sa;
                ny = lnx * sa + lny * ca;
            } else {
                float pr = (p->kind == PROP_GEAR) ? (p->sz + 3.0f) : p->sz;
                float min_d = pr + car_r;
                float dx = c->x - p->x;
                float dy = c->y - p->y;
                float d2 = dx * dx + dy * dy;
                if (d2 >= min_d * min_d) continue;
                float d = d2 > 1e-4f ? sqrtf(d2) : 0.01f;
                nx = dx / d;
                ny = dy / d;
                pen = min_d - d;
            }

            /* Push car cleanly out of solid obstacle */
            c->x += nx * (pen + 0.3f);
            c->y += ny * (pen + 0.3f);

            float vn = c->vx * nx + c->vy * ny;
            if (vn < 0.0f) {
                /* Erasers have playful rubbery bounce; wood/metal/porcelain are crisper */
                float bounce = (p->kind == PROP_ERASER) ? 0.68f : 0.38f;
                c->vx -= (1.0f + bounce) * vn * nx;
                c->vy -= (1.0f + bounce) * vn * ny;
                /* Slight tangential friction on scrape */
                float tx = -ny, ty = nx;
                float vt = c->vx * tx + c->vy * ty;
                c->vx -= vt * 0.12f * tx;
                c->vy -= vt * 0.12f * ty;
                /* Spinning brass gears give a playful tangential kick! */
                if (p->kind == PROP_GEAR) {
                    float dir = (p->var == 1) ? -1.0f : 1.0f;
                    c->vx += tx * dir * 32.0f;
                    c->vy += ty * dir * 32.0f;
                }
                if (fabsf(vn) > 28.0f && c->bump_cd <= 0.0f) {
                    c->bump_cd = 0.16f;
                    bool is_me = (mp_role < 0) ? (idx == 0) : (idx == mp_role);
                    if (is_me) {
                        shake_t = 0.12f;
                        if (p->kind == PROP_ERASER)      sp_sweep(190, 310, 65);
                        else if (p->kind == PROP_SAUCER) sp_tone(920, 40);
                        else                             sp_sfx_hit();
                    }
                    px_t sc = (p->kind == PROP_ERASER) ? RGB(244, 152, 168)
                            : (p->kind == PROP_GEAR || p->kind == PROP_BOLT) ? SP_GOLD
                            : (p->kind == PROP_SAUCER) ? RGB(178, 122, 68) : SP_WHITE;
                    for (int k = 0; k < 4; k++) {
                        float a = atan2f(ny, nx) + (sp_rndf() - 0.5f) * 1.6f;
                        float sp = 35.0f + sp_rndf() * 55.0f;
                        spawn_part(c->x - nx * 5.0f, c->y - ny * 5.0f,
                                   cosf(a) * sp, sinf(a) * sp, 0.22f, sc, 1);
                    }
                }
            }
        }
    }
}

/* ---- physics update --------------------------------------------------------- */
static void step_car(int idx, car_t *c, const sp_in_t *inp, float dt)
{
    bool gas = (inp->held & (SP_B | SP_UP)) != 0;
    bool brake = (inp->held & SP_DOWN) != 0 && !gas;
    int steer = inp->dx;
    if (steer == 0) {
        if (inp->held & SP_LEFT) steer = -1;
        else if (inp->held & SP_RIGHT) steer = 1;
    }

    c->steer_vis = sp_lerp(c->steer_vis, (float)steer, sp_clampf(dt * 12.0f, 0.0f, 1.0f));

    /* Find closest track segment */
    float dist = point_track_dist(c->x, c->y, &c->seg);
    c->off_road = dist > ROAD_HW + 2.0f;

    /* Boost trigger */
    if ((inp->held & SP_A) && c->boost_t <= 0.0f && c->boost >= 0.20f) {
        c->boost_t = 0.65f;
        c->boost = sp_clampf(c->boost - 0.35f, 0.0f, 1.0f);
        boosts_used[idx]++;
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_sweep(240, 620, 90);
    }
    if (c->boost_t > 0.0f) {
        c->boost_t -= dt;
        if (c->boost_t < 0.0f) c->boost_t = 0.0f;
    }

    /* Check boost strips on track */
    if (!c->off_road && W->pts[c->seg].boost && c->boost_t < 0.25f) {
        c->boost_t = 0.55f;
        c->boost = sp_clampf(c->boost + 0.32f, 0.0f, 1.0f);
        if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
            sp_sfx_pick();
    }

    /* Check oil slicks */
    bool in_oil = false;
    for (int k = 0; k < W->n_oils; k++) {
        float ox = c->x - W->oils[k].x;
        float oy = c->y - W->oils[k].y;
        if (ox * ox + oy * oy < (W->oils[k].r + 5.0f) * (W->oils[k].r + 5.0f)) {
            in_oil = true;
            if (c->spin_t <= 0.0f) {
                c->spin_t = 0.48f;
                if (mp_role < 0 ? (idx == 0) : (idx == mp_role))
                    sp_sweep(420, 140, 110);
            }
        }
    }
    if (c->spin_t > 0.0f) {
        c->spin_t -= dt;
        c->ang = wrap_ang(c->ang + 5.5f * dt);
    }

    /* Forward/right unit vectors */
    float fx = cosf(c->ang), fy = sinf(c->ang);
    float rx = -fy, ry = fx;
    float fwd_spd = c->vx * fx + c->vy * fy;
    float lat_spd = c->vx * rx + c->vy * ry;

    /* Steering: crisp arcade feel, works even at low speed */
    float speed_factor = sp_clampf(fabsf(fwd_spd) / 65.0f, 0.32f, 1.05f);
    float turn_rate = (c->boost_t > 0.0f ? 3.35f : 3.05f) * speed_factor;
    if (c->spin_t <= 0.0f)
        c->ang = wrap_ang(c->ang + (float)steer * turn_rate * dt);

    fx = cosf(c->ang); fy = sinf(c->ang);
    rx = -fy; ry = fx;
    fwd_spd = c->vx * fx + c->vy * fy;
    lat_spd = c->vx * rx + c->vy * ry;

    /* Acceleration & top speed */
    float max_spd = 178.0f;
    if (c->off_road) max_spd = 112.0f;
    if (c->boost_t > 0.0f) max_spd = c->off_road ? 156.0f : 238.0f;
    if (c->spin_t > 0.0f) max_spd *= 0.62f;
    /* Slight gentle handicap for CPU so races are competitive & fun */
    if (mp_role < 0 && idx == 1) max_spd *= 0.94f;

    float accel = c->boost_t > 0.0f ? 340.0f : 210.0f;
    if (gas) {
        fwd_spd += accel * dt;
        if (fwd_spd > max_spd) fwd_spd = sp_lerp(fwd_spd, max_spd, sp_clampf(dt * 6.0f, 0.0f, 1.0f));
    } else if (brake) {
        fwd_spd -= 220.0f * dt;
        if (fwd_spd < -55.0f) fwd_spd = -55.0f;
    } else {
        fwd_spd *= expf(-2.6f * dt);
    }

    /* Lateral drift grip */
    float grip = in_oil ? 2.2f : (c->off_road ? 4.8f : 7.0f);
    if (fabsf(lat_spd) > 22.0f && !c->off_road) {
        /* Drifting charges turbo boost! */
        c->boost = sp_clampf(c->boost + 0.14f * dt, 0.0f, 1.0f);
    }
    lat_spd *= expf(-grip * dt);

    c->vx = fx * fwd_spd + rx * lat_spd;
    c->vy = fy * fwd_spd + ry * lat_spd;

    float px = c->x, py = c->y;
    c->x += c->vx * dt;
    c->y += c->vy * dt;

    /* Solid tabletop obstacles (pencils, erasers, rulers, gears, bolts, cups, sugar, candy) */
    resolve_prop_collisions(idx, c, dt);

    /* Soft tabletop edges */
    const float margin = 22.0f;
    if (c->x < margin) { c->x = margin; c->vx = fabsf(c->vx) * 0.4f; }
    if (c->x > WORLD_W - margin) { c->x = WORLD_W - margin; c->vx = -fabsf(c->vx) * 0.4f; }
    if (c->y < margin) { c->y = margin; c->vy = fabsf(c->vy) * 0.4f; }
    if (c->y > WORLD_H - margin) { c->y = WORLD_H - margin; c->vy = -fabsf(c->vy) * 0.4f; }

    /* Skid marks on drift or oil slick */
    c->skid_t -= dt;
    if ((fabsf(lat_spd) > 20.0f || in_oil) && c->skid_t <= 0.0f) {
        c->skid_t = 0.035f;
        float bx0 = px - fx * 6.0f, by0 = py - fy * 6.0f;
        float bx1 = c->x - fx * 6.0f, by1 = c->y - fy * 6.0f;
        add_skid(bx0 - rx * 4.0f, by0 - ry * 4.0f, bx1 - rx * 4.0f, by1 - ry * 4.0f, in_oil ? 1 : 0);
        add_skid(bx0 + rx * 4.0f, by0 + ry * 4.0f, bx1 + rx * 4.0f, by1 + ry * 4.0f, in_oil ? 1 : 0);
    }

    /* Dust / turbo flame particles */
    c->dust_t -= dt;
    if (c->boost_t > 0.0f && c->dust_t <= 0.0f) {
        c->dust_t = 0.03f;
        px_t fc = (sp_rnd(2) == 0) ? SP_GOLD : SP_ORANGE;
        spawn_part(c->x - fx * 9.0f + (sp_rndf() - 0.5f) * 4.0f,
                   c->y - fy * 9.0f + (sp_rndf() - 0.5f) * 4.0f,
                   -fx * 40.0f + (sp_rndf() - 0.5f) * 20.0f,
                   -fy * 40.0f + (sp_rndf() - 0.5f) * 20.0f,
                   0.22f, fc, 2);
    } else if ((c->off_road || fabsf(lat_spd) > 28.0f) && fabsf(fwd_spd) > 35.0f && c->dust_t <= 0.0f) {
        c->dust_t = 0.055f;
        px_t dc = c->off_road ? RGB(214, 186, 146) : RGB(226, 230, 236);
        spawn_part(c->x - fx * 7.0f + (sp_rndf() - 0.5f) * 5.0f,
                   c->y - fy * 7.0f + (sp_rndf() - 0.5f) * 5.0f,
                   (sp_rndf() - 0.5f) * 18.0f, (sp_rndf() - 0.5f) * 18.0f,
                   0.30f, dc, 2);
    }

    /* Checkpoint & lap progression */
    int cp = (c->seg * N_CP) / N_PTS;
    if (cp == c->next_cp || cp == (c->next_cp + 1) % N_CP) {
        if (c->next_cp == 0 && c->cp_hit >= N_CP - 2) {
            c->lap++;
            c->cp_hit = 0;
            c->next_cp = 1;
            if (c->lap >= TOTAL_LAPS && !c->finished) {
                c->finished = true;
                c->finish_t = race_t;
                if (winner == 0) {
                    winner = idx + 1;
                    over_t = 1.65f;
                    bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
                    if (i_won) sp_sfx_win(); else sp_sfx_bad();
                    for (int k = 0; k < 20; k++) {
                        float a = sp_rndf() * SP_TAU;
                        float s = 30.0f + sp_rndf() * 90.0f;
                        px_t cc = k % 3 == 0 ? SP_GOLD : (k % 3 == 1 ? SP_CYAN : SP_WHITE);
                        spawn_part(c->x, c->y, cosf(a) * s, sinf(a) * s, 0.7f + sp_rndf() * 0.5f, cc, 2);
                    }
                }
            } else if (mp_role < 0 ? (idx == 0) : (idx == mp_role)) {
                sp_sweep(440, 880, 120);
            }
        } else {
            if (cp == (c->next_cp + 1) % N_CP) c->cp_hit++;
            c->cp_hit++;
            c->next_cp = (cp + 1) % N_CP;
        }
    }

    /* Continuous race progress (handles wrap at segment 0 cleanly) */
    int eff_seg = c->seg;
    if (c->cp_hit < 2 && eff_seg > N_PTS - 12) eff_seg -= N_PTS;
    c->prog = (float)(c->lap * N_PTS + eff_seg);
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!W) return false;
    anim_t += dt;
    if (shake_t > 0.0f) shake_t -= dt;

    /* Update particles */
    for (int i = 0; i < MAX_PARTS; i++) {
        part_t *p = &W->parts[i];
        if (p->life > 0.0f) {
            p->life -= dt;
            p->x += p->vx * dt;
            p->y += p->vy * dt;
            p->vx *= expf(-3.0f * dt);
            p->vy *= expf(-3.0f * dt);
        }
    }
    /* Slowly fade skid marks */
    for (int i = 0; i < MAX_SKIDS; i++) {
        if (W->skids[i].life > 1) W->skids[i].life--;
    }

    /* Pre-race countdown */
    if (count_t > 0.0f) {
        count_t -= dt;
        int sec = (int)ceilf(count_t / 0.6f);
        if (sec < last_beep && sec >= 1) {
            last_beep = sec;
            sp_tone(440, 70);
        }
        if (count_t <= 0.0f) {
            count_t = 0.0f;
            sp_tone(880, 140);
        }
    } else if (winner == 0) {
        race_t += dt;
        sp_in_t ai_in;
        const sp_in_t *in2 = p2;
        if (mp_role < 0) {
            compute_ai_input(&cars[1], &cars[0], &ai_in, dt);
            in2 = &ai_in;
        }
        step_car(0, &cars[0], p1, dt);
        step_car(1, &cars[1], in2, dt);

        /* Elastic car-to-car bump */
        float dx = cars[1].x - cars[0].x;
        float dy = cars[1].y - cars[0].y;
        float d2 = dx * dx + dy * dy;
        const float min_d = 16.0f;
        if (d2 > 0.001f && d2 < min_d * min_d) {
            float d = sqrtf(d2);
            float nx = dx / d, ny = dy / d;
            float ov = (min_d - d) * 0.55f;
            cars[0].x -= nx * ov; cars[0].y -= ny * ov;
            cars[1].x += nx * ov; cars[1].y += ny * ov;
            float rvx = cars[1].vx - cars[0].vx;
            float rvy = cars[1].vy - cars[0].vy;
            float vn = rvx * nx + rvy * ny;
            if (vn < 0.0f) {
                float imp = -0.75f * vn;
                cars[0].vx -= nx * imp; cars[0].vy -= ny * imp;
                cars[1].vx += nx * imp; cars[1].vy += ny * imp;
                shake_t = 0.14f;
                sp_sfx_hit();
                float mx = (cars[0].x + cars[1].x) * 0.5f;
                float my = (cars[0].y + cars[1].y) * 0.5f;
                for (int k = 0; k < 5; k++) {
                    float a = sp_rndf() * SP_TAU;
                    spawn_part(mx, my, cosf(a) * 65.0f, sinf(a) * 65.0f, 0.22f, SP_GOLD, 1);
                }
            }
        }
    } else {
        /* Post-finish roll-out */
        for (int i = 0; i < 2; i++) {
            cars[i].vx *= expf(-3.0f * dt);
            cars[i].vy *= expf(-3.0f * dt);
            cars[i].x = sp_clampf(cars[i].x + cars[i].vx * dt, 22.0f, WORLD_W - 22.0f);
            cars[i].y = sp_clampf(cars[i].y + cars[i].vy * dt, 22.0f, WORLD_H - 22.0f);
        }
        over_t -= dt;
        if (over_t <= 0.0f)
            return false;
    }

    /* Smooth personal camera tracking with forward look-ahead */
    const car_t *me = &cars[mp_role == 1 ? 1 : 0];
    float look_x = me->x + cosf(me->ang) * 28.0f - (float)SP_W * 0.5f;
    float look_y = me->y + sinf(me->ang) * 28.0f - (float)SP_H * 0.5f;
    look_x = sp_clampf(look_x, 0.0f, WORLD_W - (float)SP_W);
    look_y = sp_clampf(look_y, 0.0f, WORLD_H - (float)SP_H);
    float sm = sp_clampf(dt * 7.5f, 0.0f, 1.0f);
    cam_x = sp_lerp(cam_x, look_x, sm);
    cam_y = sp_lerp(cam_y, look_y, sm);
    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    sp_in_t empty;
    memset(&empty, 0, sizeof empty);
    return update_mp(in, &empty, dt);
}

/* ---- drawing: tabletop, track, props, cars, minimap ------------------------- */
static void draw_tabletop(int cx, int cy)
{
    if (mode_cur == 0) {
        /* DESK: warm oak drafting planks with woodgrain, knots & staggered joints */
        const px_t oak0 = RGB(180, 122, 68);
        const px_t oak1 = RGB(166, 108, 56);
        const px_t seam = RGB(118, 70, 32);
        const px_t grn_hi = RGB(196, 138, 82);
        const px_t grn_lo = RGB(150, 94, 46);
        const int ph = 32;
        int first_row = cy / ph;
        int y0 = -(cy % ph);
        for (int y = y0, row = first_row; y < SP_H; y += ph, row++) {
            px_t base = (row & 1) ? oak1 : oak0;
            sp_fill(0, y, SP_W, ph, base);
            sp_fill(0, y, SP_W, 1, seam);
            sp_fill(0, y + 1, SP_W, 1, grn_hi);
            sp_fill(0, y + 8, SP_W, 1, grn_hi);
            sp_fill(0, y + 15, SP_W, 1, grn_lo);
            sp_fill(0, y + 23, SP_W, 1, grn_lo);
            /* Staggered vertical plank joint + subtle wood knot */
            int jx = ((row * 97 + 40) % 200) - (cx % 200);
            for (int x = jx; x < SP_W; x += 200) {
                if (x >= 0) {
                    sp_fill(x, y, 1, ph, seam);
                    sp_fill(x + 1, y + 1, 1, ph - 1, grn_hi);
                }
            }
            if ((row & 3) == 1) {
                int kx = ((row * 131 + 90) % 260) - (cx % 260);
                for (int x = kx; x < SP_W + 16; x += 260) {
                    if (x > -16 && x < SP_W + 16) {
                        sp_ellipse(x, y + 17, 7, 3, grn_lo);
                        sp_ellipse(x, y + 17, 3, 1, seam);
                    }
                }
            }
        }
    } else if (mode_cur == 1) {
        /* BENCH: dark walnut clockmaker's workbench with brass pins & grain */
        const px_t wal0 = RGB(62, 44, 34);
        const px_t wal1 = RGB(52, 36, 28);
        const px_t seam = RGB(30, 20, 14);
        const px_t grn  = RGB(76, 56, 44);
        const int ph = 36;
        int first_row = cy / ph;
        int y0 = -(cy % ph);
        for (int y = y0, row = first_row; y < SP_H; y += ph, row++) {
            sp_fill(0, y, SP_W, ph, (row & 1) ? wal1 : wal0);
            sp_fill(0, y, SP_W, 1, seam);
            sp_fill(0, y + 1, SP_W, 1, grn);
            sp_fill(0, y + 13, SP_W, 1, grn);
            sp_fill(0, y + 25, SP_W, 1, RGB(42, 29, 22));
            int jx = ((row * 83 + 50) % 160) - (cx % 160);
            for (int x = jx; x < SP_W; x += 160) {
                if (x >= 0) {
                    sp_fill(x, y, 1, ph, seam);
                    /* Tiny brass dowel pin at plank join */
                    sp_disc(x + 6, y + 8, 1, RGB(196, 154, 58));
                    sp_disc(x + 6, y + ph - 8, 1, RGB(196, 154, 58));
                }
            }
        }
    } else {
        /* BISTRO: Parisian red-and-cream gingham tablecloth with woven thread lines */
        const px_t cream = RGB(246, 236, 218);
        const px_t rose  = RGB(220, 112, 114);
        const px_t deep  = RGB(182, 48, 58);
        const px_t thr   = RGB(236, 168, 166);
        const int sq = 22;
        int oy = -(cy % (sq * 2));
        int ox = -(cx % (sq * 2));
        sp_clear(cream);
        for (int y = oy - sq * 2; y < SP_H; y += sq * 2) {
            sp_fill(0, y, SP_W, sq, rose);
            sp_fill(0, y + 2, SP_W, 1, thr);
            sp_fill(0, y + sq - 3, SP_W, 1, thr);
        }
        for (int x = ox - sq * 2; x < SP_W; x += sq * 2) {
            for (int y = oy - sq * 2; y < SP_H; y += sq * 2) {
                sp_fill(x, y, sq, sq, deep);
                sp_fill(x, y + sq, sq, sq, rose);
                sp_fill(x + 2, y + sq, 1, sq, thr);
                sp_fill(x + sq - 3, y + sq, 1, sq, thr);
            }
        }
    }
}

static void draw_quad(float x0, float y0, float x1, float y1,
                      float x2, float y2, float x3, float y3,
                      int cx, int cy, px_t col)
{
    int16_t xy[8] = {
        (int16_t)lroundf(x0) - (int16_t)cx, (int16_t)lroundf(y0) - (int16_t)cy,
        (int16_t)lroundf(x1) - (int16_t)cx, (int16_t)lroundf(y1) - (int16_t)cy,
        (int16_t)lroundf(x2) - (int16_t)cx, (int16_t)lroundf(y2) - (int16_t)cy,
        (int16_t)lroundf(x3) - (int16_t)cx, (int16_t)lroundf(y3) - (int16_t)cy,
    };
    sp_poly_fill(xy, 4, col);
}

static bool seg_visible(const tpt_t *a, const tpt_t *b, int cx, int cy)
{
    float minx = a->x < b->x ? a->x : b->x;
    float maxx = a->x > b->x ? a->x : b->x;
    float miny = a->y < b->y ? a->y : b->y;
    float maxy = a->y > b->y ? a->y : b->y;
    float pad = ROAD_HW + 18.0f;
    return !(maxx + pad < (float)cx || minx - pad > (float)(cx + SP_W) ||
             maxy + pad < (float)cy || miny - pad > (float)(cy + SP_H));
}

static void draw_track(int cx, int cy)
{
    px_t road_col, rim_col, sh_col, curb_a, curb_b, dash_col;
    if (mode_cur == 0) {
        road_col = RGB(236, 240, 232);          /* crisp graph paper */
        rim_col  = RGB(88, 108, 134);           /* drafting ink border */
        sh_col   = RGB(116, 72, 36);            /* paper drop shadow on oak */
        curb_a   = RGB(224, 54, 54);
        curb_b   = RGB(250, 250, 248);
        dash_col = RGB(144, 186, 218);          /* graph-paper cyan centerline */
    } else if (mode_cur == 1) {
        road_col = RGB(74, 82, 96);             /* brushed slate metal */
        rim_col  = RGB(188, 154, 72);           /* brass rail edge */
        sh_col   = RGB(26, 18, 14);
        curb_a   = RGB(236, 186, 42);           /* hazard yellow */
        curb_b   = RGB(34, 36, 42);             /* hazard charcoal */
        dash_col = RGB(214, 178, 84);
    } else {
        road_col = RGB(58, 62, 72);             /* dark bistro slate tray */
        rim_col  = RGB(244, 232, 212);          /* porcelain cream trim */
        sh_col   = RGB(122, 40, 46);
        curb_a   = RGB(228, 48, 60);            /* peppermint red */
        curb_b   = RGB(250, 246, 240);          /* peppermint white */
        dash_col = RGB(238, 198, 102);
    }

    /* Pass 1: Drop shadow & outer border */
    for (int i = 0; i < N_PTS; i++) {
        const tpt_t *a = &W->pts[i];
        const tpt_t *b = &W->pts[(i + 1) % N_PTS];
        if (!seg_visible(a, b, cx, cy)) continue;
        draw_quad(a->clx + 3.0f, a->cly + 4.0f, a->crx + 3.0f, a->cry + 4.0f,
                  b->crx + 3.0f, b->cry + 4.0f, b->clx + 3.0f, b->cly + 4.0f,
                  cx, cy, sh_col);
    }

    /* Pass 2: Curbs / road trim */
    for (int i = 0; i < N_PTS; i++) {
        const tpt_t *a = &W->pts[i];
        const tpt_t *b = &W->pts[(i + 1) % N_PTS];
        if (!seg_visible(a, b, cx, cy)) continue;
        px_t ccol = (i & 1) ? curb_a : curb_b;
        px_t lcol = (a->curb == -1 || a->curb == 2) ? ccol : rim_col;
        px_t rcol = (a->curb ==  1 || a->curb == 2) ? ccol : rim_col;
        draw_quad(a->clx, a->cly, a->lx, a->ly, b->lx, b->ly, b->clx, b->cly, cx, cy, lcol);
        draw_quad(a->rx, a->ry, a->crx, a->cry, b->crx, b->cry, b->rx, b->ry, cx, cy, rcol);
    }

    /* Pass 3: Main track deck */
    for (int i = 0; i < N_PTS; i++) {
        const tpt_t *a = &W->pts[i];
        const tpt_t *b = &W->pts[(i + 1) % N_PTS];
        if (!seg_visible(a, b, cx, cy)) continue;
        draw_quad(a->lx, a->ly, a->rx, a->ry, b->rx, b->ry, b->lx, b->ly, cx, cy, road_col);
        /* Crisp 2D graph-paper grid & notebook margin lines on DESK */
        if (mode_cur == 0) {
            px_t grid = RGB(194, 218, 236);
            px_t marg = RGB(230, 166, 174);
            sp_line((int)lroundf(a->lx) - cx, (int)lroundf(a->ly) - cy,
                    (int)lroundf(a->rx) - cx, (int)lroundf(a->ry) - cy, grid);
            /* Longitudinal graph lines */
            for (int g = -1; g <= 1; g += 2) {
                float off = (float)g * 22.0f;
                sp_line((int)lroundf(a->x + a->nx * off) - cx, (int)lroundf(a->y + a->ny * off) - cy,
                        (int)lroundf(b->x + b->nx * off) - cx, (int)lroundf(b->y + b->ny * off) - cy, grid);
            }
            /* Thin notebook margin line near outer edge */
            sp_line((int)lroundf(a->x + a->nx * 36.0f) - cx, (int)lroundf(a->y + a->ny * 36.0f) - cy,
                    (int)lroundf(b->x + b->nx * 36.0f) - cx, (int)lroundf(b->y + b->ny * 36.0f) - cy, marg);
        } else if (mode_cur == 1) {
            /* Brass rivet dots along clockmaker metal rails */
            if ((i & 1) == 0) {
                sp_px((int)lroundf(a->x - a->nx * (ROAD_HW + 3.0f)) - cx,
                      (int)lroundf(a->y - a->ny * (ROAD_HW + 3.0f)) - cy, RGB(246, 218, 126));
                sp_px((int)lroundf(a->x + a->nx * (ROAD_HW + 3.0f)) - cx,
                      (int)lroundf(a->y + a->ny * (ROAD_HW + 3.0f)) - cy, RGB(246, 218, 126));
            }
        } else {
            /* Gold bistro tray pinstripe inside porcelain rim */
            px_t gold = RGB(196, 158, 74);
            sp_line((int)lroundf(a->x - a->nx * (ROAD_HW - 3.0f)) - cx,
                    (int)lroundf(a->y - a->ny * (ROAD_HW - 3.0f)) - cy,
                    (int)lroundf(b->x - b->nx * (ROAD_HW - 3.0f)) - cx,
                    (int)lroundf(b->y - b->ny * (ROAD_HW - 3.0f)) - cy, gold);
            sp_line((int)lroundf(a->x + a->nx * (ROAD_HW - 3.0f)) - cx,
                    (int)lroundf(a->y + a->ny * (ROAD_HW - 3.0f)) - cy,
                    (int)lroundf(b->x + b->nx * (ROAD_HW - 3.0f)) - cx,
                    (int)lroundf(b->y + b->ny * (ROAD_HW - 3.0f)) - cy, gold);
        }
        /* Dashed centerline */
        if (i & 1) {
            sp_line((int)lroundf(a->x) - cx, (int)lroundf(a->y) - cy,
                    (int)lroundf(b->x) - cx, (int)lroundf(b->y) - cy, dash_col);
        }
        /* Boost strips with glowing twin chevrons */
        if (a->boost) {
            float pulse = 0.5f + 0.5f * sp_sin(anim_t * 9.0f);
            px_t bc = mode_cur == 0 ? sp_mix(RGB(34, 178, 246), SP_GOLD, (int)(pulse * 220.0f))
                    : mode_cur == 1 ? sp_mix(SP_GOLD, SP_WHITE, (int)(pulse * 180.0f))
                                    : sp_mix(RGB(72, 236, 176), SP_GOLD, (int)(pulse * 200.0f));
            for (int k = 0; k < 2; k++) {
                float u = 0.22f + (float)k * 0.48f;
                float mx = sp_lerp(a->x, b->x, u);
                float my = sp_lerp(a->y, b->y, u);
                float tx = a->tx, ty = a->ty, nx = a->nx, ny = a->ny;
                int x_tip = (int)lroundf(mx + tx * 9.0f) - cx;
                int y_tip = (int)lroundf(my + ty * 9.0f) - cy;
                int x_l   = (int)lroundf(mx - tx * 5.0f - nx * 16.0f) - cx;
                int y_l   = (int)lroundf(my - ty * 5.0f - ny * 16.0f) - cy;
                int x_r   = (int)lroundf(mx - tx * 5.0f + nx * 16.0f) - cx;
                int y_r   = (int)lroundf(my - ty * 5.0f + ny * 16.0f) - cy;
                sp_disc_add((int)lroundf(mx) - cx, (int)lroundf(my) - cy, 11, sp_scale(bc, 55));
                sp_line(x_l, y_l, x_tip, y_tip, bc);
                sp_line(x_r, y_r, x_tip, y_tip, bc);
                sp_line(x_l + 1, y_l, x_tip + 1, y_tip, bc);
                sp_line(x_r + 1, y_r, x_tip + 1, y_tip, bc);
                sp_line(x_l, y_l + 1, x_tip, y_tip + 1, SP_WHITE);
                sp_line(x_r, y_r + 1, x_tip, y_tip + 1, SP_WHITE);
            }
        }
    }

    /* Translucent masking-tape strips holding the DESK paper track to the oak planks! */
    if (mode_cur == 0) {
        static const int tape_segs[3] = { 18, 41, 61 };
        for (int k = 0; k < 3; k++) {
            const tpt_t *s = &W->pts[tape_segs[k]];
            if (!seg_visible(s, &W->pts[(tape_segs[k] + 1) % N_PTS], cx, cy)) continue;
            float side = (k & 1) ? -1.0f : 1.0f;
            float bx = s->x + s->nx * (side * (ROAD_HW + 4.0f));
            float by = s->y + s->ny * (side * (ROAD_HW + 4.0f));
            float ux = s->nx * side, uy = s->ny * side;
            float vx = s->tx, vy = s->ty;
            draw_quad(bx - ux * 10.0f - vx * 5.0f, by - uy * 10.0f - vy * 5.0f,
                      bx + ux * 12.0f - vx * 5.0f, by + uy * 12.0f - vy * 5.0f,
                      bx + ux * 12.0f + vx * 5.0f, by + uy * 12.0f + vy * 5.0f,
                      bx - ux * 10.0f + vx * 5.0f, by - uy * 10.0f + vy * 5.0f,
                      cx, cy, RGB(236, 224, 178));
            sp_line((int)lroundf(bx - ux * 10.0f - vx * 5.0f) - cx,
                    (int)lroundf(by - uy * 10.0f - vy * 5.0f) - cy,
                    (int)lroundf(bx + ux * 12.0f - vx * 5.0f) - cx,
                    (int)lroundf(by + uy * 12.0f - vy * 5.0f) - cy, RGB(250, 244, 214));
        }
    }

    /* Checkered start/finish line at segment 0 */
    {
        const tpt_t *s = &W->pts[0];
        if (seg_visible(s, &W->pts[1], cx, cy)) {
            const int nsq = 8;
            float step = (ROAD_HW * 2.0f) / (float)nsq;
            for (int row = 0; row < 2; row++) {
                float fwd0 = ((float)row - 1.0f) * 6.0f;
                float fwd1 = fwd0 + 6.0f;
                for (int col = 0; col < nsq; col++) {
                    float lat0 = -ROAD_HW + (float)col * step;
                    float lat1 = lat0 + step;
                    px_t cc = ((row + col) & 1) ? RGB(24, 26, 32) : RGB(248, 250, 252);
                    draw_quad(s->x + s->nx * lat0 + s->tx * fwd0, s->y + s->ny * lat0 + s->ty * fwd0,
                              s->x + s->nx * lat1 + s->tx * fwd0, s->y + s->ny * lat1 + s->ty * fwd0,
                              s->x + s->nx * lat1 + s->tx * fwd1, s->y + s->ny * lat1 + s->ty * fwd1,
                              s->x + s->nx * lat0 + s->tx * fwd1, s->y + s->ny * lat0 + s->ty * fwd1,
                              cx, cy, cc);
                }
            }
        }
    }

    /* Oil slicks (BENCH mode) */
    for (int k = 0; k < W->n_oils; k++) {
        int sx = (int)lroundf(W->oils[k].x) - cx;
        int sy = (int)lroundf(W->oils[k].y) - cy;
        if (sx < -24 || sx > SP_W + 24 || sy < -24 || sy > SP_H + 24) continue;
        int r = (int)W->oils[k].r;
        sp_ellipse(sx, sy, r + 1, r - 2, RGB(18, 20, 28));
        sp_ellipse(sx + 4, sy - 2, r - 4, r - 6, RGB(28, 32, 46));
        /* Iridescent oil sheen */
        sp_ellipse(sx - 3, sy - 3, 5, 2, RGB(96, 62, 138));
        sp_ellipse(sx + 3, sy + 2, 4, 2, RGB(44, 128, 126));
    }

    /* Skid marks */
    for (int i = 0; i < MAX_SKIDS; i++) {
        const skid_t *s = &W->skids[i];
        if (s->life <= 1) continue;
        int x0 = s->x0 - cx, y0 = s->y0 - cy;
        int x1 = s->x1 - cx, y1 = s->y1 - cy;
        if ((x0 < -8 && x1 < -8) || (x0 > SP_W + 8 && x1 > SP_W + 8) ||
            (y0 < -8 && y1 < -8) || (y0 > SP_H + 8 && y1 > SP_H + 8))
            continue;
        px_t sc = s->oil ? RGB(22, 24, 34) : (mode_cur == 0 ? RGB(154, 158, 152) : RGB(36, 40, 48));
        sp_line(x0, y0, x1, y1, sc);
    }
}

static void draw_prop(const prop_t *p, int cx, int cy)
{
    int sx = (int)lroundf(p->x) - cx;
    int sy = (int)lroundf(p->y) - cy;
    int pad = (int)p->sz + 20;
    if (sx < -pad || sx > SP_W + pad || sy < -pad || sy > SP_H + pad) return;

    float ca = cosf(p->ang), sa = sinf(p->ang);
    float nx = -sa, ny = ca;

    if (p->kind == PROP_PENCIL) {
        /* 3-facet hexagonal pencil with ribbed ferrule, rounded eraser & sharp graphite tip */
        float hl = p->sz * 0.5f, hw = 4.6f;
        px_t sh   = RGB(92, 54, 24);
        px_t body = p->var == 0 ? RGB(242, 190, 42) : RGB(46, 158, 108);
        px_t hi   = p->var == 0 ? RGB(255, 232, 134): RGB(118, 222, 168);
        px_t lo   = p->var == 0 ? RGB(186, 132, 18) : RGB(24, 104, 68);
        /* Soft cast shadow */
        draw_quad(p->x - ca * (hl + 7) - nx * hw + 3.5f, p->y - sa * (hl + 7) - ny * hw + 4.5f,
                  p->x + ca * (hl + 2) - nx * hw + 3.5f, p->y + sa * (hl + 2) - ny * hw + 4.5f,
                  p->x + ca * (hl + 2) + nx * hw + 3.5f, p->y + sa * (hl + 2) + ny * hw + 4.5f,
                  p->x - ca * (hl + 7) + nx * hw + 3.5f, p->y - sa * (hl + 7) + ny * hw + 4.5f,
                  cx, cy, sh);
        /* Lower dark facet + main body + upper bright facet */
        draw_quad(p->x - ca * hl - nx * hw, p->y - sa * hl - ny * hw,
                  p->x + ca * (hl - 9) - nx * hw, p->y + sa * (hl - 9) - ny * hw,
                  p->x + ca * (hl - 9) + nx * hw, p->y + sa * (hl - 9) + ny * hw,
                  p->x - ca * hl + nx * hw, p->y - sa * hl + ny * hw,
                  cx, cy, lo);
        draw_quad(p->x - ca * hl - nx * (hw * 0.72f), p->y - sa * hl - ny * (hw * 0.72f),
                  p->x + ca * (hl - 9) - nx * (hw * 0.72f), p->y + sa * (hl - 9) - ny * (hw * 0.72f),
                  p->x + ca * (hl - 9) + nx * (hw * 0.35f), p->y + sa * (hl - 9) + ny * (hw * 0.35f),
                  p->x - ca * hl + nx * (hw * 0.35f), p->y - sa * hl + ny * (hw * 0.35f),
                  cx, cy, body);
        sp_line((int)lroundf(p->x - ca * hl - nx * 2.1f) - cx,
                (int)lroundf(p->y - sa * hl - ny * 2.1f) - cy,
                (int)lroundf(p->x + ca * (hl - 9) - nx * 2.1f) - cx,
                (int)lroundf(p->y + sa * (hl - 9) - ny * 2.1f) - cy, hi);
        /* Pink eraser endcap + ribbed silver ferrule */
        draw_quad(p->x - ca * (hl + 7.5f) - nx * hw, p->y - sa * (hl + 7.5f) - ny * hw,
                  p->x - ca * (hl + 2.0f) - nx * hw, p->y - sa * (hl + 2.0f) - ny * hw,
                  p->x - ca * (hl + 2.0f) + nx * hw, p->y - sa * (hl + 2.0f) + ny * hw,
                  p->x - ca * (hl + 7.5f) + nx * hw, p->y - sa * (hl + 7.5f) + ny * hw,
                  cx, cy, RGB(238, 124, 146));
        sp_line((int)lroundf(p->x - ca * (hl + 7) - nx * 1.8f) - cx,
                (int)lroundf(p->y - sa * (hl + 7) - ny * 1.8f) - cy,
                (int)lroundf(p->x - ca * (hl + 2) - nx * 1.8f) - cx,
                (int)lroundf(p->y - sa * (hl + 2) - ny * 1.8f) - cy, RGB(255, 178, 194));
        draw_quad(p->x - ca * (hl + 2.5f) - nx * hw, p->y - sa * (hl + 2.5f) - ny * hw,
                  p->x - ca * (hl - 2.5f) - nx * hw, p->y - sa * (hl - 2.5f) - ny * hw,
                  p->x - ca * (hl - 2.5f) + nx * hw, p->y - sa * (hl - 2.5f) + ny * hw,
                  p->x - ca * (hl + 2.5f) + nx * hw, p->y - sa * (hl + 2.5f) + ny * hw,
                  cx, cy, RGB(206, 214, 224));
        sp_line((int)lroundf(p->x - ca * hl - nx * hw) - cx, (int)lroundf(p->y - sa * hl - ny * hw) - cy,
                (int)lroundf(p->x - ca * hl + nx * hw) - cx, (int)lroundf(p->y - sa * hl + ny * hw) - cy,
                RGB(118, 126, 138));
        /* Sharpened cedar cone + shaded underside + sharp graphite tip */
        int tx0 = (int)lroundf(p->x + ca * (hl - 9) - nx * hw) - cx;
        int ty0 = (int)lroundf(p->y + sa * (hl - 9) - ny * hw) - cy;
        int tx1 = (int)lroundf(p->x + ca * (hl - 9) + nx * hw) - cx;
        int ty1 = (int)lroundf(p->y + sa * (hl - 9) + ny * hw) - cy;
        int tm_x = (int)lroundf(p->x + ca * (hl - 9)) - cx;
        int tm_y = (int)lroundf(p->y + sa * (hl - 9)) - cy;
        int tipx = (int)lroundf(p->x + ca * (hl + 6)) - cx;
        int tipy = (int)lroundf(p->y + sa * (hl + 6)) - cy;
        sp_tri(tx0, ty0, tx1, ty1, tipx, tipy, RGB(236, 202, 152));
        sp_tri(tm_x, tm_y, tx1, ty1, tipx, tipy, RGB(196, 156, 108));
        int gx0 = (int)lroundf(p->x + ca * (hl + 1.5f) - nx * 1.6f) - cx;
        int gy0 = (int)lroundf(p->y + sa * (hl + 1.5f) - ny * 1.6f) - cy;
        int gx1 = (int)lroundf(p->x + ca * (hl + 1.5f) + nx * 1.6f) - cx;
        int gy1 = (int)lroundf(p->y + sa * (hl + 1.5f) + ny * 1.6f) - cy;
        sp_tri(gx0, gy0, gx1, gy1, tipx, tipy, RGB(38, 42, 50));
    } else if (p->kind == PROP_ERASER) {
        /* 3D beveled two-tone Pelikan eraser with height extrusion & paper sleeve */
        float hl = p->sz * 0.72f, hw = p->sz * 0.44f;
        /* Ground drop shadow */
        draw_quad(p->x - ca * hl - nx * hw + 4.5f, p->y - sa * hl - ny * hw + 5.5f,
                  p->x + ca * hl - nx * hw + 4.5f, p->y + sa * hl - ny * hw + 5.5f,
                  p->x + ca * hl + nx * hw + 4.5f, p->y + sa * hl + ny * hw + 5.5f,
                  p->x - ca * hl + nx * hw + 4.5f, p->y - sa * hl + ny * hw + 5.5f,
                  cx, cy, RGB(88, 52, 24));
        /* 3D thick bottom extrusion wall */
        draw_quad(p->x - ca * hl - nx * hw + 1.5f, p->y - sa * hl - ny * hw + 2.5f,
                  p->x + ca * 2  - nx * hw + 1.5f, p->y + sa * 2  - ny * hw + 2.5f,
                  p->x + ca * 2  + nx * hw + 1.5f, p->y + sa * 2  + ny * hw + 2.5f,
                  p->x - ca * hl + nx * hw + 1.5f, p->y - sa * hl + ny * hw + 2.5f,
                  cx, cy, RGB(172, 74, 92));
        draw_quad(p->x + ca * 2  - nx * hw + 1.5f, p->y + sa * 2  - ny * hw + 2.5f,
                  p->x + ca * hl - nx * hw + 1.5f, p->y + sa * hl - ny * hw + 2.5f,
                  p->x + ca * hl + nx * hw + 1.5f, p->y + sa * hl + ny * hw + 2.5f,
                  p->x + ca * 2  + nx * hw + 1.5f, p->y + sa * 2  + ny * hw + 2.5f,
                  cx, cy, RGB(42, 86, 152));
        /* Top face: coral pink half */
        draw_quad(p->x - ca * hl - nx * hw, p->y - sa * hl - ny * hw,
                  p->x + ca * 2  - nx * hw, p->y + sa * 2  - ny * hw,
                  p->x + ca * 2  + nx * hw, p->y + sa * 2  + ny * hw,
                  p->x - ca * hl + nx * hw, p->y - sa * hl + ny * hw,
                  cx, cy, RGB(242, 122, 142));
        /* Top face: cobalt ink-eraser half */
        draw_quad(p->x + ca * 2  - nx * hw, p->y + sa * 2  - ny * hw,
                  p->x + ca * hl - nx * hw, p->y + sa * hl - ny * hw,
                  p->x + ca * hl + nx * hw, p->y + sa * hl + ny * hw,
                  p->x + ca * 2  + nx * hw, p->y + sa * 2  + ny * hw,
                  cx, cy, RGB(78, 142, 222));
        /* Crisp white cardboard wrapper sleeve around the middle */
        draw_quad(p->x - ca * 3.5f - nx * (hw + 0.5f), p->y - sa * 3.5f - ny * (hw + 0.5f),
                  p->x + ca * 3.5f - nx * (hw + 0.5f), p->y + sa * 3.5f - ny * (hw + 0.5f),
                  p->x + ca * 3.5f + nx * (hw + 0.5f), p->y + sa * 3.5f + ny * (hw + 0.5f),
                  p->x - ca * 3.5f + nx * (hw + 0.5f), p->y - sa * 3.5f + ny * (hw + 0.5f),
                  cx, cy, RGB(246, 244, 236));
        /* Subtle top-edge highlight */
        sp_line((int)lroundf(p->x - ca * hl - nx * hw) - cx,
                (int)lroundf(p->y - sa * hl - ny * hw) - cy,
                (int)lroundf(p->x + ca * hl - nx * hw) - cx,
                (int)lroundf(p->y + sa * hl - ny * hw) - cy, RGB(255, 214, 222));
    } else if (p->kind == PROP_RULER) {
        int rw = (int)(p->sz * 2.0f), rh = 17;
        int rx = sx - rw / 2, ry = sy - rh / 2;
        sp_fill(rx + 3, ry + 4, rw, rh, mode_cur == 0 ? RGB(78, 48, 24) : RGB(20, 14, 10));
        px_t rcol = p->var == 0 ? RGB(238, 198, 76) : RGB(178, 186, 198);
        px_t rhi  = p->var == 0 ? RGB(255, 232, 140): RGB(224, 232, 242);
        px_t rlo  = p->var == 0 ? RGB(178, 134, 34) : RGB(112, 120, 132);
        sp_fill(rx, ry, rw, rh, rcol);
        sp_fill(rx + 1, ry + 1, rw - 2, 2, rhi);
        sp_fill(rx + 1, ry + rh - 3, rw - 2, 2, rlo);
        sp_frame(rx, ry, rw, rh, rlo);
        /* Hanging hole on right end */
        sp_disc(rx + rw - 9, ry + rh / 2, 3, mode_cur == 0 ? RGB(154, 98, 52) : RGB(48, 34, 26));
        sp_circle(rx + rw - 9, ry + rh / 2, 3, rlo);
        for (int tx = rx + 6; tx < rx + rw - 16; tx += 5) {
            int idx = (tx - rx - 6) / 5;
            int th = (idx % 5 == 0) ? 8 : 4;
            px_t tc = (idx % 5 == 0) ? RGB(184, 36, 42) : RGB(44, 34, 24);
            sp_fill(tx, ry + rh - th, 1, th, tc);
        }
    } else if (p->kind == PROP_CLIP) {
        /* Metallic paperclip with subtle shadow */
        sp_rrect_frame(sx - 8, sy - 3, 18, 8, 3, RGB(118, 74, 38));
        sp_rrect_frame(sx - 9, sy - 4, 18, 8, 3, RGB(224, 234, 244));
        sp_rrect_frame(sx - 6, sy - 2, 12, 5, 2, RGB(148, 162, 176));
    } else if (p->kind == PROP_COFFEE) {
        /* Realistic coffee cup stain ring */
        int r = (int)p->sz;
        sp_circle(sx, sy, r, RGB(116, 68, 30));
        sp_circle(sx + 1, sy, r - 1, RGB(136, 84, 42));
        sp_circle(sx, sy + 1, r - 2, RGB(148, 94, 48));
    } else if (p->kind == PROP_GEAR) {
        /* Gleaming precision brass clockwork gear (slowly rotating!) */
        int r = (int)p->sz;
        float rot = p->ang + anim_t * (p->var == 0 ? 0.5f : (p->var == 1 ? -0.8f : 0.7f));
        sp_disc(sx + 3, sy + 4, r + 3, RGB(22, 16, 12));
        const int teeth = 10;
        for (int k = 0; k < teeth; k++) {
            float a = rot + (float)k * (SP_TAU / (float)teeth);
            int tx = sx + (int)lroundf(cosf(a) * (float)(r + 2));
            int ty = sy + (int)lroundf(sinf(a) * (float)(r + 2));
            sp_disc(tx, ty, 3, RGB(192, 146, 44));
            sp_px(tx - 1, ty - 1, RGB(250, 224, 134));
        }
        sp_disc(sx, sy, r, RGB(214, 168, 56));
        sp_circle(sx, sy, r, RGB(252, 226, 132));
        sp_circle(sx, sy, r - 1, RGB(154, 114, 30));
        sp_disc(sx, sy, r - 5, RGB(76, 54, 36));
        sp_circle(sx, sy, r - 5, RGB(236, 194, 82));
        /* 5 beveled brass spokes */
        for (int k = 0; k < 5; k++) {
            float a = rot + (float)k * (SP_TAU / 5.0f);
            int ex = sx + (int)lroundf(cosf(a) * (float)(r - 4));
            int ey = sy + (int)lroundf(sinf(a) * (float)(r - 4));
            sp_line(sx, sy, ex, ey, RGB(228, 186, 74));
            sp_line(sx - 1, sy - 1, ex - 1, ey - 1, RGB(250, 220, 124));
        }
        sp_disc(sx, sy, 6, RGB(198, 156, 52));
        sp_disc(sx, sy, 3, RGB(44, 48, 58));
        sp_px(sx - 1, sy - 1, RGB(180, 192, 206));
    } else if (p->kind == PROP_BOLT) {
        int r = (int)p->sz;
        int16_t xy[12];
        for (int k = 0; k < 6; k++) {
            float a = p->ang + (float)k * (SP_TAU / 6.0f);
            xy[k * 2]     = (int16_t)(sx + (int)lroundf(cosf(a) * (float)r));
            xy[k * 2 + 1] = (int16_t)(sy + (int)lroundf(sinf(a) * (float)r));
        }
        sp_disc(sx + 2, sy + 3, r, RGB(20, 14, 10));
        sp_poly_fill(xy, 6, RGB(154, 166, 180));
        sp_poly(xy, 6, RGB(232, 240, 248));
        sp_disc(sx, sy, r / 2 + 1, RGB(92, 102, 114));
        sp_disc(sx, sy, r / 2 - 1, RGB(40, 44, 54));
        sp_circle(sx, sy, r / 2, RGB(196, 206, 218));
    } else if (p->kind == PROP_SAUCER) {
        int r = (int)p->sz;
        /* Porcelain saucer with golden rim & drop shadow */
        sp_disc(sx + 3, sy + 4, r, RGB(118, 38, 46));
        sp_disc(sx, sy, r, RGB(250, 248, 242));
        sp_circle(sx, sy, r, RGB(214, 186, 126));
        sp_circle(sx, sy, r - 3, RGB(224, 214, 198));
        /* Curved cup handle */
        int hx = sx + (int)lroundf(ca * (float)(r - 6));
        int hy = sy + (int)lroundf(sa * (float)(r - 6));
        sp_disc(hx + 1, hy + 2, 4, RGB(192, 184, 174));
        sp_disc(hx, hy, 4, RGB(252, 250, 246));
        sp_disc(hx, hy, 2, RGB(224, 216, 206));
        /* Espresso cup + rich crema swirl */
        int cr = (r * 58) / 100;
        sp_disc(sx + 2, sy + 3, cr, RGB(184, 176, 166));
        sp_disc(sx, sy, cr, RGB(254, 252, 248));
        sp_circle(sx, sy, cr, RGB(216, 188, 128));
        sp_disc(sx, sy, cr - 2, RGB(64, 32, 16));
        sp_circle(sx, sy, cr - 4, RGB(172, 114, 56));
        sp_disc(sx - 2, sy - 2, 2, RGB(216, 168, 108));
        /* Gentle animated rising steam wisp */
        float st = fmodf(anim_t * 0.55f + (float)p->var * 0.5f, 1.0f);
        int wy = sy - 3 - (int)(st * 12.0f);
        int wx = sx + (int)(sp_sin(st * SP_TAU + (float)p->var) * 3.0f);
        int alpha = (int)(sp_sin(st * SP_PI) * 110.0f);
        if (alpha > 15)
            sp_disc_add(wx, wy, 3, sp_scale(SP_WHITE, alpha));
    } else if (p->kind == PROP_SUGAR) {
        /* Rotated 3D sugar cube with crystalline highlight */
        float hl = p->sz * 0.52f;
        draw_quad(p->x - ca * hl - nx * hl + 2.5f, p->y - sa * hl - ny * hl + 3.5f,
                  p->x + ca * hl - nx * hl + 2.5f, p->y + sa * hl - ny * hl + 3.5f,
                  p->x + ca * hl + nx * hl + 2.5f, p->y + sa * hl + ny * hl + 3.5f,
                  p->x - ca * hl + nx * hl + 2.5f, p->y - sa * hl + ny * hl + 3.5f,
                  cx, cy, RGB(122, 42, 48));
        draw_quad(p->x - ca * hl - nx * hl + 1.0f, p->y - sa * hl - ny * hl + 1.8f,
                  p->x + ca * hl - nx * hl + 1.0f, p->y + sa * hl - ny * hl + 1.8f,
                  p->x + ca * hl + nx * hl + 1.0f, p->y + sa * hl + ny * hl + 1.8f,
                  p->x - ca * hl + nx * hl + 1.0f, p->y - sa * hl + ny * hl + 1.8f,
                  cx, cy, RGB(212, 204, 192));
        draw_quad(p->x - ca * hl - nx * hl, p->y - sa * hl - ny * hl,
                  p->x + ca * hl - nx * hl, p->y + sa * hl - ny * hl,
                  p->x + ca * hl + nx * hl, p->y + sa * hl + ny * hl,
                  p->x - ca * hl + nx * hl, p->y - sa * hl + ny * hl,
                  cx, cy, RGB(252, 250, 246));
        sp_px(sx - 2, sy - 2, SP_WHITE);
        sp_px(sx + 2, sy + 1, RGB(224, 218, 208));
    } else if (p->kind == PROP_CANDY) {
        /* Peppermint swirl candy with twisted cellophane ends */
        int r = (int)p->sz;
        /* Cellophane wrapper wings */
        for (int side = -1; side <= 1; side += 2) {
            float bx = p->x + ca * ((float)side * (float)(r - 1));
            float by = p->y + sa * ((float)side * (float)(r - 1));
            float ox = p->x + ca * ((float)side * (float)(r + 5));
            float oy = p->y + sa * ((float)side * (float)(r + 5));
            sp_tri((int)lroundf(bx) - cx, (int)lroundf(by) - cy,
                   (int)lroundf(ox - nx * 4.0f) - cx, (int)lroundf(oy - ny * 4.0f) - cy,
                   (int)lroundf(ox + nx * 4.0f) - cx, (int)lroundf(oy + ny * 4.0f) - cy,
                   RGB(246, 236, 234));
        }
        sp_disc(sx + 2, sy + 3, r, RGB(118, 38, 44));
        sp_disc(sx, sy, r, RGB(254, 250, 246));
        sp_circle(sx, sy, r, RGB(214, 186, 184));
        for (int k = 0; k < 6; k++) {
            float a = p->ang + (float)k * (SP_TAU / 6.0f);
            sp_line(sx, sy, sx + (int)lroundf(cosf(a) * (float)(r - 1)),
                    sy + (int)lroundf(sinf(a) * (float)(r - 1)), RGB(224, 38, 54));
        }
        sp_disc(sx, sy, 2, RGB(224, 38, 54));
        sp_px(sx - 2, sy - 3, SP_WHITE);
    }
}

static void draw_car_at(float wx, float wy, float ang, float steer_vis, int who, float boost_t, int cx, int cy)
{
    int sx = (int)lroundf(wx) - cx;
    int sy = (int)lroundf(wy) - cy;
    if (sx < -26 || sx > SP_W + 26 || sy < -26 || sy > SP_H + 26) return;

    float fx = cosf(ang), fy = sinf(ang);
    float rx = -fy, ry = fx;

    /* Colors: P1 Cobalt-Blue + White stripe; P2 Cherry-Red + Gold stripe */
    px_t body   = who == 0 ? RGB(38, 122, 252)  : RGB(234, 48, 72);
    px_t hi     = who == 0 ? RGB(108, 184, 255) : RGB(255, 118, 134);
    px_t dark   = who == 0 ? RGB(16, 48, 128)   : RGB(126, 16, 34);
    px_t stripe = who == 0 ? RGB(248, 250, 255) : RGB(255, 214, 68);
    px_t glass  = who == 0 ? RGB(144, 224, 255) : RGB(255, 224, 148);
    px_t tire   = RGB(22, 24, 30);

    /* Subtle additive headlight beam on darker surfaces (BENCH / BISTRO) */
    if (mode_cur != 0) {
        int hx = (int)lroundf(wx + fx * 15.0f) - cx;
        int hy = (int)lroundf(wy + fy * 15.0f) - cy;
        sp_disc_add(hx, hy, 7, RGB(34, 32, 20));
    }

    /* Ground drop shadow */
    draw_quad(wx - fx * 9.5f - rx * 6.0f + 2.5f, wy - fy * 9.5f - ry * 6.0f + 3.5f,
              wx + fx * 10.0f - rx * 5.2f + 2.5f, wy + fy * 10.0f - ry * 5.2f + 3.5f,
              wx + fx * 10.0f + rx * 5.2f + 2.5f, wy + fy * 10.0f + ry * 5.2f + 3.5f,
              wx - fx * 9.5f + rx * 6.0f + 2.5f, wy - fy * 9.5f + ry * 6.0f + 3.5f,
              cx, cy, RGB(24, 22, 26));

    /* 4 rubber wheels — front pair visibly turns with steer_vis! */
    static const float wf[4] = {  5.4f,  5.4f, -5.4f, -5.4f };
    static const float wr[4] = { -5.8f,  5.8f, -6.0f,  6.0f };
    for (int k = 0; k < 4; k++) {
        float wcx = wx + fx * wf[k] + rx * wr[k];
        float wcy = wy + fy * wf[k] + ry * wr[k];
        float wa = ang + (k < 2 ? steer_vis * 0.42f : 0.0f);
        float wfx = cosf(wa), wfy = sinf(wa);
        int x0 = (int)lroundf(wcx - wfx * 2.4f) - cx;
        int y0 = (int)lroundf(wcy - wfy * 2.4f) - cy;
        int x1 = (int)lroundf(wcx + wfx * 2.4f) - cx;
        int y1 = (int)lroundf(wcy + wfy * 2.4f) - cy;
        sp_disc((int)lroundf(wcx) - cx, (int)lroundf(wcy) - cy, 2, tire);
        sp_line(x0, y0, x1, y1, tire);
    }

    /* Crisp dark chassis outline + body + bright top highlight */
    draw_quad(wx - fx * 9.4f - rx * 5.6f, wy - fy * 9.4f - ry * 5.6f,
              wx + fx * 10.0f - rx * 4.4f, wy + fy * 10.0f - ry * 4.4f,
              wx + fx * 10.0f + rx * 4.4f, wy + fy * 10.0f + ry * 4.4f,
              wx - fx * 9.4f + rx * 5.6f, wy - fy * 9.4f + ry * 5.6f,
              cx, cy, dark);
    draw_quad(wx - fx * 8.2f - rx * 4.5f, wy - fy * 8.2f - ry * 4.5f,
              wx + fx * 8.8f - rx * 3.5f, wy + fy * 8.8f - ry * 3.5f,
              wx + fx * 8.8f + rx * 3.5f, wy + fy * 8.8f + ry * 3.5f,
              wx - fx * 8.2f + rx * 4.5f, wy - fy * 8.2f + ry * 4.5f,
              cx, cy, body);
    /* Subtle bonnet highlight edge */
    sp_line((int)lroundf(wx + fx * 3.5f - rx * 2.8f) - cx, (int)lroundf(wy + fy * 3.5f - ry * 2.8f) - cy,
            (int)lroundf(wx + fx * 8.2f - rx * 2.4f) - cx, (int)lroundf(wy + fy * 8.2f - ry * 2.4f) - cy, hi);

    /* Center racing stripe */
    sp_line((int)lroundf(wx - fx * 7.6f) - cx, (int)lroundf(wy - fy * 7.6f) - cy,
            (int)lroundf(wx + fx * 8.4f) - cx, (int)lroundf(wy + fy * 8.4f) - cy, stripe);

    /* Rear sport wing spoiler */
    draw_quad(wx - fx * 9.0f - rx * 5.2f, wy - fy * 9.0f - ry * 5.2f,
              wx - fx * 6.8f - rx * 5.2f, wy - fy * 6.8f - ry * 5.2f,
              wx - fx * 6.8f + rx * 5.2f, wy - fy * 6.8f + ry * 5.2f,
              wx - fx * 9.0f + rx * 5.2f, wy - fy * 9.0f + ry * 5.2f,
              cx, cy, dark);
    sp_line((int)lroundf(wx - fx * 8.0f - rx * 4.6f) - cx, (int)lroundf(wy - fy * 8.0f - ry * 4.6f) - cy,
            (int)lroundf(wx - fx * 8.0f + rx * 4.6f) - cx, (int)lroundf(wy - fy * 8.0f + ry * 4.6f) - cy, stripe);

    /* Windshield & cockpit canopy with specular glint */
    draw_quad(wx - fx * 0.6f - rx * 3.3f, wy - fy * 0.6f - ry * 3.3f,
              wx + fx * 4.2f - rx * 2.7f, wy + fy * 4.2f - ry * 2.7f,
              wx + fx * 4.2f + rx * 2.7f, wy + fy * 4.2f + ry * 2.7f,
              wx - fx * 0.6f + rx * 3.3f, wy - fy * 0.6f + ry * 3.3f,
              cx, cy, glass);
    sp_px((int)lroundf(wx + fx * 2.6f - rx * 1.4f) - cx, (int)lroundf(wy + fy * 2.6f - ry * 1.4f) - cy, SP_WHITE);

    /* Headlights & tiny red tail lights */
    sp_px((int)lroundf(wx + fx * 9.0f - rx * 2.6f) - cx, (int)lroundf(wy + fy * 9.0f - ry * 2.6f) - cy, SP_WHITE);
    sp_px((int)lroundf(wx + fx * 9.0f + rx * 2.6f) - cx, (int)lroundf(wy + fy * 9.0f + ry * 2.6f) - cy, SP_WHITE);
    sp_px((int)lroundf(wx - fx * 9.1f - rx * 3.2f) - cx, (int)lroundf(wy - fy * 9.1f - ry * 3.2f) - cy, RGB(255, 68, 68));
    sp_px((int)lroundf(wx - fx * 9.1f + rx * 3.2f) - cx, (int)lroundf(wy - fy * 9.1f + ry * 3.2f) - cy, RGB(255, 68, 68));

    /* Twin turbo exhaust glow */
    if (boost_t > 0.0f) {
        int ex = (int)lroundf(wx - fx * 11.2f) - cx;
        int ey = (int)lroundf(wy - fy * 11.2f) - cy;
        sp_disc_add(ex, ey, 5, SP_ORANGE);
        sp_disc(ex, ey, 2, SP_GOLD);
        sp_px(ex, ey, SP_WHITE);
    }
}

static void draw_minimap(void)
{
    /* Safely inside lower-right visible area (clear of 42px round corner!) */
    const int mx = 172, my = 196, mw = 48, mh = 42;
    sp_rrect(mx, my, mw, mh, 5, sp_scale(sp_th.bg, 210));
    sp_rrect_frame(mx, my, mw, mh, 5, sp_th.accent);

    /* Track loop */
    for (int i = 0; i < N_PTS; i += 2) {
        const tpt_t *a = &W->pts[i];
        const tpt_t *b = &W->pts[(i + 2) % N_PTS];
        int x0 = mx + 4 + (int)(a->x * (float)(mw - 8) / WORLD_W);
        int y0 = my + 4 + (int)(a->y * (float)(mh - 8) / WORLD_H);
        int x1 = mx + 4 + (int)(b->x * (float)(mw - 8) / WORLD_W);
        int y1 = my + 4 + (int)(b->y * (float)(mh - 8) / WORLD_H);
        sp_line(x0, y0, x1, y1, RGB(176, 188, 204));
    }

    /* P1 & P2 dots */
    for (int i = 1; i >= 0; i--) {
        int dx = mx + 4 + (int)(cars[i].x * (float)(mw - 8) / WORLD_W);
        int dy = my + 4 + (int)(cars[i].y * (float)(mh - 8) / WORLD_H);
        sp_disc(dx, dy, 2, i == 0 ? RGB(54, 152, 255) : RGB(255, 64, 86));
        sp_px(dx, dy, SP_WHITE);
    }
}

static void draw(void)
{
    if (!W) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, SP_H / 2, "OUT OF MEMORY", SP_RED);
        return;
    }

    int sx = 0, sy = 0;
    if (shake_t > 0.0f) {
        sx = (int)(sp_sin(anim_t * 62.0f) * 3.0f);
        sy = (int)(sp_cos(anim_t * 53.0f) * 3.0f);
    }
    int cx = sp_clampi((int)lroundf(cam_x) + sx, 0, (int)WORLD_W - SP_W);
    int cy = sp_clampi((int)lroundf(cam_y) + sy, 0, (int)WORLD_H - SP_H);

    draw_tabletop(cx, cy);
    draw_track(cx, cy);

    /* Props */
    for (int i = 0; i < W->n_props; i++)
        draw_prop(&W->props[i], cx, cy);

    /* Particles */
    for (int i = 0; i < MAX_PARTS; i++) {
        const part_t *p = &W->parts[i];
        if (p->life <= 0.0f) continue;
        int px = (int)lroundf(p->x) - cx;
        int py = (int)lroundf(p->y) - cy;
        sp_disc(px, py, p->sz, p->col);
    }

    /* Cars */
    for (int i = 0; i < 2; i++)
        draw_car_at(cars[i].x, cars[i].y, cars[i].ang, cars[i].steer_vis, i, cars[i].boost_t, cx, cy);

    /* Tiny player indicator triangle above rival if on screen */
    int my_i = (mp_role == 1) ? 1 : 0;
    int rv_i = 1 - my_i;
    int rvx = (int)lroundf(cars[rv_i].x) - cx;
    int rvy = (int)lroundf(cars[rv_i].y) - cy - 15;
    if (rvx > 16 && rvx < SP_W - 16 && rvy > 44 && rvy < SP_H - 22) {
        px_t tc = rv_i == 0 ? RGB(80, 174, 255) : RGB(255, 84, 100);
        sp_tri(rvx, rvy + 4, rvx - 4, rvy - 1, rvx + 4, rvy - 1, tc);
    }

    /* Top HUD (safe from 42px round corners; use separate buffers, not double sp_fmt!) */
    int pos = (cars[my_i].prog >= cars[rv_i].prog) ? 1 : 2;
    int lap_disp = sp_clampi(cars[my_i].lap + 1, 1, TOTAL_LAPS);
    int mins = sp_clampi((int)(race_t / 60.0f), 0, 99);
    float secs = sp_clampf(race_t - (float)(mins * 60), 0.0f, 59.9f);
    char lap_s[24], time_s[32];
    snprintf(lap_s, sizeof lap_s, "%d/%d", lap_disp, TOTAL_LAPS);
    snprintf(time_s, sizeof time_s, "%d:%04.1f", mins, (double)secs);
    sp_hud_row("POS", pos == 1 ? "1ST" : "2ND", "LAP", lap_s, "TIME", time_s);

    /* Bottom-left Boost gauge (safely clear of 42px bottom-left corner!) */
    const int bx = 42, by = 248, bw = 114, bh = 14;
    sp_rrect(bx, by, bw, bh, 4, sp_scale(sp_th.bg, 210));
    sp_rrect_frame(bx, by, bw, bh, 4, sp_th.dim);
    sp_text(SP_F_S, bx + 5, by + 2, "TURBO", cars[my_i].boost >= 0.20f ? SP_GOLD : SP_MUTED);
    px_t bcol = cars[my_i].boost_t > 0.0f ? SP_ORANGE : (cars[my_i].boost >= 0.20f ? SP_GOLD : sp_th.dim);
    sp_bar(bx + 44, by + 4, bw - 50, 6, cars[my_i].boost, bcol);

    /* Lower-right mini-map */
    draw_minimap();

    /* Countdown lights / GO banner */
    if (count_t > 0.0f) {
        int sec = (int)ceilf(count_t / 0.6f);
        sp_banner(SP_W / 2, 114, sp_fmt("READY  %d", sec), sec == 1 ? SP_GOLD : SP_RED);
    } else if (race_t < 0.7f && winner == 0) {
        sp_banner(SP_W / 2, 114, "GO!", SP_GREEN);
    } else if (winner != 0) {
        bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
        const char *msg = i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
        sp_banner(SP_W / 2, 114, msg, i_won ? SP_GOLD : SP_RED);
    }
}

/* ---- score & verdict -------------------------------------------------------- */
static int32_t score(void)
{
    int my_i = (mp_role == 1) ? 1 : 0;
    bool i_won = (mp_role < 0) ? (winner == 1) : (winner == mp_role + 1);
    int32_t pts = cars[my_i].lap * 250 + boosts_used[my_i] * 25;
    if (i_won) {
        int32_t time_bonus = (int32_t)((90.0f - race_t) * 20.0f);
        if (time_bonus < 0) time_bonus = 0;
        pts += 1000 + time_bonus;
    }
    return pts;
}

static const char *verdict(void)
{
    if (mp_role >= 0) {
        bool i_won = (winner == mp_role + 1);
        return i_won ? "YOU WIN!" : (winner == 1 ? "P1 WINS!" : "P2 WINS!");
    }
    return winner == 1 ? "CHECKERED FLAG!" : "OUTPACED!";
}

/* ---- palettes, launcher icon, boot mascot & MML music ----------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 236, 152, 52 },  { 255, 226, 164 }, { 24, 15, 8 },  { 48, 30, 16 } },    /* DESK: warm oak */
    { { 228, 184, 62 },  { 255, 238, 174 }, { 14, 14, 18 }, { 32, 30, 38 } },    /* BENCH: walnut & brass */
    { { 232, 68, 78 },   { 255, 226, 214 }, { 26, 10, 12 }, { 52, 20, 24 } },    /* BISTRO: Parisian gingham */
};

/* Launcher card icon strictly clipped inside [cx-99..cx+99, cy-49..cy+49] */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;

    const int x0 = cx - 99, y0 = cy - 49, w = 198, h = 98;
    /* Tabletop background */
    if (m == 0) {
        for (int y = 0; y < h; y += 16) {
            int hh = y + 16 <= h ? 16 : h - y;
            sp_fill(x0, y0 + y, w, hh, ((y / 16) & 1) ? RGB(166, 108, 58) : RGB(178, 120, 66));
            sp_fill(x0, y0 + y, w, 1, RGB(126, 78, 38));
        }
    } else if (m == 1) {
        for (int y = 0; y < h; y += 18) {
            int hh = y + 18 <= h ? 18 : h - y;
            sp_fill(x0, y0 + y, w, hh, ((y / 18) & 1) ? RGB(54, 38, 30) : RGB(64, 46, 36));
            sp_fill(x0, y0 + y, w, 1, RGB(34, 24, 18));
        }
    } else {
        sp_fill(x0, y0, w, h, RGB(244, 232, 212));
        for (int y = 0; y < h; y += 20)
            sp_fill(x0, y0 + y, w, y + 10 <= h ? 10 : h - y, RGB(218, 108, 108));
        for (int x = 0; x < w; x += 20) {
            int ww = x + 10 <= w ? 10 : w - x;
            for (int y = 0; y < h; y += 20) {
                sp_fill(x0 + x, y0 + y, ww, y + 10 <= h ? 10 : h - y, RGB(186, 56, 64));
                if (y + 10 < h)
                    sp_fill(x0 + x, y0 + y + 10, ww, y + 20 <= h ? 10 : h - (y + 10), RGB(218, 108, 108));
            }
        }
    }

    /* Complete closed miniature oval circuit (zero teleporting!) */
    px_t road = m == 0 ? RGB(236, 240, 232) : (m == 1 ? RGB(74, 82, 96) : RGB(58, 62, 72));
    px_t sh_c = m == 0 ? RGB(116, 72, 36)   : (m == 1 ? RGB(26, 18, 14) : RGB(118, 38, 46));
    px_t ca   = m == 1 ? RGB(236, 186, 42) : RGB(224, 54, 54);
    px_t cb   = m == 1 ? RGB(34, 36, 42)   : RGB(250, 250, 248);
    px_t dash = m == 0 ? RGB(144, 186, 218) : RGB(224, 186, 86);

    const int nseg = 24;
    const float ox = (float)(cx - 18), oy = (float)(cy + 1);
    const float rx_in = 36.0f, ry_in = 14.0f;
    const float rx_out = 64.0f, ry_out = 36.0f;

    /* Subtle drop shadow under closed track ribbon */
    for (int i = 0; i < nseg; i++) {
        float a0 = (float)i * (SP_TAU / (float)nseg);
        float a1 = (float)(i + 1) * (SP_TAU / (float)nseg);
        float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
        int16_t q[8] = {
            (int16_t)sp_clampi((int)lroundf(ox + c0 * (rx_in - 3.0f) + 2.0f), x0, x0 + w - 1),
            (int16_t)sp_clampi((int)lroundf(oy + s0 * (ry_in - 3.0f) + 3.0f), y0, y0 + h - 1),
            (int16_t)sp_clampi((int)lroundf(ox + c0 * (rx_out + 4.0f) + 2.0f), x0, x0 + w - 1),
            (int16_t)sp_clampi((int)lroundf(oy + s0 * (ry_out + 4.0f) + 3.0f), y0, y0 + h - 1),
            (int16_t)sp_clampi((int)lroundf(ox + c1 * (rx_out + 4.0f) + 2.0f), x0, x0 + w - 1),
            (int16_t)sp_clampi((int)lroundf(oy + s1 * (ry_out + 4.0f) + 3.0f), y0, y0 + h - 1),
            (int16_t)sp_clampi((int)lroundf(ox + c1 * (rx_in - 3.0f) + 2.0f), x0, x0 + w - 1),
            (int16_t)sp_clampi((int)lroundf(oy + s1 * (ry_in - 3.0f) + 3.0f), y0, y0 + h - 1),
        };
        sp_poly_fill(q, 4, sh_c);
    }

    for (int i = 0; i < nseg; i++) {
        float a0 = (float)i * (SP_TAU / (float)nseg);
        float a1 = (float)(i + 1) * (SP_TAU / (float)nseg);
        float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
        px_t cc = (i & 1) ? ca : cb;
        int16_t q[8];
        float pts[4][2] = {
            { ox + c0 * (rx_in - 3.0f),  oy + s0 * (ry_in - 3.0f) },
            { ox + c0 * (rx_out + 3.0f), oy + s0 * (ry_out + 3.0f) },
            { ox + c1 * (rx_out + 3.0f), oy + s1 * (ry_out + 3.0f) },
            { ox + c1 * (rx_in - 3.0f),  oy + s1 * (ry_in - 3.0f) },
        };
        for (int k = 0; k < 4; k++) {
            q[k * 2]     = (int16_t)sp_clampi((int)lroundf(pts[k][0]), x0, x0 + w - 1);
            q[k * 2 + 1] = (int16_t)sp_clampi((int)lroundf(pts[k][1]), y0, y0 + h - 1);
        }
        sp_poly_fill(q, 4, cc);

        float rpts[4][2] = {
            { ox + c0 * rx_in,  oy + s0 * ry_in },
            { ox + c0 * rx_out, oy + s0 * ry_out },
            { ox + c1 * rx_out, oy + s1 * ry_out },
            { ox + c1 * rx_in,  oy + s1 * ry_in },
        };
        for (int k = 0; k < 4; k++) {
            q[k * 2]     = (int16_t)sp_clampi((int)lroundf(rpts[k][0]), x0, x0 + w - 1);
            q[k * 2 + 1] = (int16_t)sp_clampi((int)lroundf(rpts[k][1]), y0, y0 + h - 1);
        }
        sp_poly_fill(q, 4, road);

        if (i & 1) {
            float rxm = (rx_in + rx_out) * 0.5f, rym = (ry_in + ry_out) * 0.5f;
            int lx0 = sp_clampi((int)lroundf(ox + c0 * rxm), x0, x0 + w - 1);
            int ly0 = sp_clampi((int)lroundf(oy + s0 * rym), y0, y0 + h - 1);
            int lx1 = sp_clampi((int)lroundf(ox + c1 * rxm), x0, x0 + w - 1);
            int ly1 = sp_clampi((int)lroundf(oy + s1 * rym), y0, y0 + h - 1);
            sp_line(lx0, ly0, lx1, ly1, dash);
        }
    }

    /* Checkered start/finish line on bottom straight */
    int sfx = (int)lroundf(ox) - 3;
    int sfy = (int)lroundf(oy + ry_in) + 1;
    int sfh = (int)lroundf(ry_out - ry_in) - 1;
    for (int y = 0; y < sfh; y += 3) {
        int h3 = (y + 3 <= sfh) ? 3 : (sfh - y);
        sp_fill(sfx,     sfy + y, 3, h3, ((y / 3) & 1) ? SP_WHITE : RGB(28, 30, 36));
        sp_fill(sfx + 3, sfy + y, 3, h3, ((y / 3) & 1) ? RGB(28, 30, 36) : SP_WHITE);
    }

    /* Mode-specific tabletop props tucked neatly inside the infield & right edge */
    if (m == 0) {
        /* 3D hexagonal yellow pencil on right edge */
        sp_fill(cx + 68, cy - 39, 8, 60, RGB(92, 54, 24));
        sp_fill(cx + 65, cy - 36, 8, 54, RGB(186, 132, 18));
        sp_fill(cx + 65, cy - 36, 6, 54, RGB(242, 190, 42));
        sp_fill(cx + 66, cy - 36, 2, 54, RGB(255, 232, 134));
        sp_fill(cx + 65, cy - 42, 8, 6, RGB(238, 124, 146));
        sp_fill(cx + 65, cy - 36, 8, 3, RGB(206, 214, 224));
        sp_fill(cx + 65, cy - 35, 8, 1, RGB(118, 126, 138));
        sp_tri(cx + 65, cy + 18, cx + 73, cy + 18, cx + 69, cy + 29, RGB(236, 202, 152));
        sp_tri(cx + 68, cy + 25, cx + 70, cy + 25, cx + 69, cy + 29, RGB(38, 42, 50));
        /* 3D Pelikan pink/blue eraser tucked in the oval infield */
        sp_fill(cx - 32, cy - 5, 28, 12, RGB(92, 54, 24));
        sp_fill(cx - 34, cy - 7, 15, 11, RGB(242, 122, 142));
        sp_fill(cx - 19, cy - 7, 12, 11, RGB(78, 142, 222));
        sp_fill(cx - 22, cy - 8, 6, 13, RGB(246, 244, 236));
        sp_fill(cx - 34, cy + 4, 15, 2, RGB(172, 74, 92));
        sp_fill(cx - 19, cy + 4, 12, 2, RGB(42, 86, 152));
    } else if (m == 1) {
        /* Spinning precision brass gear on right edge */
        int gx = cx + 68, gy = cy + 6;
        sp_disc(gx + 2, gy + 3, 17, RGB(22, 16, 12));
        for (int k = 0; k < 8; k++) {
            float a = t * 0.9f + (float)k * (SP_TAU / 8.0f);
            sp_disc(gx + (int)lroundf(cosf(a) * 16.0f), gy + (int)lroundf(sinf(a) * 16.0f), 3, RGB(192, 146, 44));
        }
        sp_disc(gx, gy, 14, RGB(214, 168, 56));
        sp_circle(gx, gy, 14, RGB(252, 226, 132));
        sp_disc(gx, gy, 9, RGB(76, 54, 36));
        sp_disc(gx, gy, 4, RGB(44, 48, 58));
        /* Hex bolt in infield */
        sp_disc(cx - 18, cy + 1, 7, RGB(154, 166, 180));
        sp_circle(cx - 18, cy + 1, 7, RGB(232, 240, 248));
        sp_disc(cx - 18, cy + 1, 3, RGB(40, 44, 54));
    } else {
        /* Miniature espresso saucer on right edge */
        int sx = cx + 67, sy = cy + 6;
        sp_disc(sx + 2, sy + 3, 18, RGB(118, 38, 46));
        sp_disc(sx, sy, 18, RGB(250, 248, 242));
        sp_circle(sx, sy, 18, RGB(214, 186, 126));
        sp_disc(sx, sy, 11, RGB(64, 32, 16));
        sp_circle(sx, sy, 9, RGB(172, 114, 56));
        /* Sugar cubes in infield */
        sp_fill(cx - 28, cy - 3, 8, 8, RGB(122, 42, 48));
        sp_fill(cx - 29, cy - 5, 8, 8, RGB(252, 250, 246));
        sp_fill(cx - 16, cy - 1, 8, 8, RGB(122, 42, 48));
        sp_fill(cx - 17, cy - 3, 8, 8, RGB(252, 250, 246));
    }

    /* Continuous seamless laps for P1 (blue) & P2 (red) — zero teleporting! */
    float a1 = t * 1.48f;
    float a2 = a1 - 0.58f + sp_sin(t * 0.9f) * 0.14f;
    float rx1 = 46.0f, ry1 = 22.0f;
    float rx2 = 55.0f, ry2 = 28.0f;
    float c1x = ox + cosf(a1) * rx1, c1y = oy + sinf(a1) * ry1;
    float c2x = ox + cosf(a2) * rx2, c2y = oy + sinf(a2) * ry2;
    float h1 = atan2f(ry1 * cosf(a1), -rx1 * sinf(a1));
    float h2 = atan2f(ry2 * cosf(a2), -rx2 * sinf(a2));
    /* Drift dust puffs trailing cleanly behind P1 */
    for (int k = 1; k <= 3; k++) {
        float da = a1 - (float)k * 0.14f;
        int px = sp_clampi((int)lroundf(ox + cosf(da) * (rx1 + 2.0f)), x0 + 3, x0 + w - 4);
        int py = sp_clampi((int)lroundf(oy + sinf(da) * (ry1 + 1.0f)), y0 + 3, y0 + h - 4);
        sp_disc(px, py, 3 - k / 2, RGB(220, 224, 228));
    }
    int saved_mode = mode_cur;
    mode_cur = m;
    draw_car_at(c2x, c2y, h2 + 0.12f, 0.5f, 1, 0.0f, 0, 0);
    draw_car_at(c1x, c1y, h1 + 0.16f, 0.6f, 0, 0.2f, 0, 0);
    mode_cur = saved_mode;
}

/* Boot parade mascot: cobalt-blue wind-up toy racer zipping right (fixed RGB only!) */
static void mascot(int x, int y, float t)
{
    int bob = (int)(sp_sin(t * 14.0f) * 1.2f);
    int cy = y - 10 + bob;

    /* Brass wind-up key spinning on rear deck */
    float ks = sp_sin(t * 9.0f);
    int kw = 3 + (int)(fabsf(ks) * 4.0f);
    sp_fill(x - 10, cy - 11, 2, 7, RGB(214, 168, 48));
    sp_ellipse(x - 12, cy - 13, kw, 3, RGB(246, 206, 78));
    sp_ellipse(x - 7,  cy - 13, kw, 3, RGB(246, 206, 78));
    sp_px(x - 12, cy - 13, RGB(144, 102, 24));
    sp_px(x - 7,  cy - 13, RGB(144, 102, 24));

    /* Rounded toy racer body */
    sp_rrect(x - 14, cy - 4, 28, 10, 4, RGB(32, 114, 248));
    sp_fill(x - 12, cy + 2, 24, 3, RGB(18, 62, 164));
    /* Crisp white racing stripe */
    sp_fill(x - 12, cy - 1, 24, 2, RGB(248, 250, 255));
    /* Cute canopy & windshield glint */
    sp_rrect(x - 5, cy - 9, 12, 6, 3, RGB(148, 222, 255));
    sp_fill(x + 2, cy - 8, 3, 2, SP_WHITE);
    /* Headlight */
    sp_disc(x + 13, cy - 1, 2, RGB(255, 232, 126));

    /* Bouncing rubber wheels with silver hubcaps */
    int w1y = y - 3 + (int)(sp_sin(t * 18.0f) * 0.8f);
    int w2y = y - 3 + (int)(sp_cos(t * 18.0f) * 0.8f);
    sp_disc(x - 8, w1y, 4, RGB(26, 28, 34));
    sp_disc(x - 8, w1y, 2, RGB(204, 214, 226));
    sp_disc(x + 8, w2y, 4, RGB(26, 28, 34));
    sp_disc(x + 8, w2y, 2, RGB(204, 214, 226));
}

/* Jaunty upbeat tabletop racing tune: 16 bars, exact 64.00 quarter notes per voice */
static const sp_song_t song = {
    .bpm = 152, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 9 },
    .ch = {
        /* Voice 0: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o5 c e g a g e c d | e g >c< b a g e4 | f a >c d c< a f g | a g f e d4 r4 |"
        " c e g a g e c d | e g >c d e d c< g | a >c< b g f e d c | d4 g4 c4 r4 |"
        " o5 a4 f a g4 e g | f e d e f4 r4 | b4 g b >c4< a >c | d c< b a g4 r4 |"
        " >c< g e g a f d f | g e c e d g b >d | c< b a g f e d g | c4 e4 c4 r4",
        /* Voice 1: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o3 c g e g c g e g | c g e g c g e g | f >c< a >c< f >c< a >c< | g >d< b >d< g d <g> d |"
        " c g e g c g e g | c g e g c g e g | f >c< g >d< a >e< f >c< | g >d< g b >c< g e c |"
        " f >c< a >c< e >c< g >c< | d a f a d a f a | g >d< b >d< a >e< c >e< | g >d< b >d< g f e d |"
        " c g e g f >c< a >c< | c g e g g >d< b >d< | c g a >e< f >c< g >d< | c g c e c4 r4",
    },
};

const sp_game_t game_rally = {
    .name = "DESK RALLY", .sub = "MICRO WORKBENCH RACER",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: STEER   B / UP: GAS", "A: TURBO BOOST (DRIFT FILLS)", "3 LAPS - BEAT RIVAL TO FINISH" },
    .unit = " PTS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "DESK", "BENCH", "BISTRO" },
    .start_mp = start_mp, .update_mp = update_mp,
};
