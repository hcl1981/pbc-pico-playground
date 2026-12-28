/* apexwire.c -- SUNSET GLIDE: a hover glider on a skyway into an eighties sunset.
 *
 * The world of PICO PLAYGROUND: a striped sun on the horizon, mountain and
 * palm silhouettes, a filled road with kerbs and guard walls in pink and
 * turquoise. The rules are APEXWIRE's, unchanged:
 *
 * After original/apexwire.html. The page lets one pick a track and race it
 * for a medal; its leaderboard score is the "cup": the points of the three
 * tracks of a mode added up. Here the three tracks of the mode are raced one
 * after the other and the score is that sum. Physics, tracks, camera and the
 * points are the page's; no ghost, no personal bests per track.
 *
 * Added: a track not finished after 99.999 s is given up without points, so
 * that a cup always comes to an end.
 *
 *   B or stick up   gas
 *   A               airbrake; with steering above 134 km/h: drift
 *   stick pressed   back to the last checkpoint
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

#define SEG_LEN      6.0f
#define SPEED_TO_KMH 3.2f
#define BRAKE_DECEL  82.0f
#define COAST_DECEL  16.0f
#define GRAVITY      72.0f
#define CAR_HALF_W   2.0f
#define Z_NEAR       1.4f
#define CX           (SP_W / 2)
#define CY           148                    /* the eye's height on the screen */
#define DRAW_AHEAD   92
#define DRAW_BEHIND  5

/* ---- the tracks (made from the page's tables by a script) -------------------- */
/* section flags; the upper three are set on single nodes only */
enum { GAP = 1, WALL = 2, BOOST = 4, CP = 8, FIN = 16, N_START = 32, N_ARCH = 64, N_FINISH = 128 };
typedef struct {
    uint8_t n;                  /* nodes */
    int16_t turn;               /* curvature * 10000 */
    int8_t slope, bank;         /* * 100 */
    uint8_t w, flags;           /* half width * 10 */
} sec_t;
typedef struct {
    const char *tag, *name;
    uint8_t first, count;
    uint16_t medal[4];          /* bronze, silver, gold, arc: milliseconds */
} trackdef_t;

static const sec_t SECS[] = {
    /* ARC CIRCUIT */
    { 22, 0, 0, 0, 135, WALL },
    { 10, 0, 4, 0, 135, WALL|BOOST },
    { 26, -52, 4, -18, 135, WALL },
    { 12, 0, 0, 0, 135, WALL|CP },
    { 14, 0, 24, 0, 135, WALL|BOOST },
    { 7, 0, -8, 0, 140, GAP },
    { 18, 0, -16, 0, 145, WALL },
    { 24, 68, -2, 22, 135, WALL },
    { 24, -68, 2, -22, 135, WALL },
    { 10, 0, 0, 0, 140, WALL|CP },
    { 32, 108, 2, 26, 160, WALL },
    { 14, 0, -14, 0, 135, WALL|BOOST },
    { 12, 0, 26, 0, 135, WALL|BOOST },
    { 9, 0, -12, 0, 145, GAP },
    { 18, 0, -14, 0, 145, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 28, -56, 3, -20, 140, WALL },
    { 14, 0, 0, 0, 140, WALL|BOOST },
    { 18, 0, 0, 0, 140, WALL|FIN },
    /* SOLAR LOOP */
    { 18, 0, 2, 0, 135, WALL|BOOST },
    { 30, 64, 6, 24, 140, WALL },
    { 10, 0, 2, 0, 135, WALL|CP },
    { 22, -32, 0, -8, 114, 0 },
    { 12, 0, 22, 0, 130, WALL|BOOST },
    { 7, 0, -8, 0, 140, GAP },
    { 16, 0, -14, 0, 140, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 34, -86, 4, -26, 145, WALL },
    { 14, 0, -12, 0, 135, WALL|BOOST },
    { 24, 72, -2, 22, 135, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 13, 0, 24, 0, 135, WALL|BOOST },
    { 8, 0, -10, 0, 140, GAP },
    { 18, 0, -12, 0, 140, WALL },
    { 24, 48, 2, 16, 140, WALL },
    { 12, 0, 0, 0, 140, WALL|BOOST },
    { 18, 0, 0, 0, 140, WALL|FIN },
    /* PULSE RIDGE */
    { 16, 0, 12, 0, 130, WALL },
    { 14, 0, -16, 0, 130, WALL|BOOST },
    { 24, -74, 4, -22, 135, WALL },
    { 10, 0, 0, 0, 130, WALL|CP },
    { 22, 78, 4, 24, 130, WALL },
    { 22, -78, -4, -24, 130, WALL },
    { 12, 0, 25, 0, 125, WALL|BOOST },
    { 8, 0, -10, 0, 135, GAP },
    { 16, 0, -14, 0, 135, WALL },
    { 10, 0, 0, 0, 130, WALL|CP },
    { 26, 56, 2, 18, 112, 0 },
    { 32, -112, 2, -26, 150, WALL },
    { 10, 0, 0, 0, 135, WALL|CP },
    { 14, 0, -18, 0, 135, WALL|BOOST },
    { 13, 0, 25, 0, 130, WALL|BOOST },
    { 9, 0, -12, 0, 140, GAP },
    { 20, 0, -10, 0, 140, WALL|FIN },
    /* VOLT CANYON */
    { 16, 0, -14, 0, 115, WALL },
    { 12, 0, -6, 0, 110, WALL|BOOST },
    { 13, 0, 28, 0, 105, BOOST },
    { 11, 0, -12, 0, 110, GAP },
    { 16, 0, -14, 0, 108, 0 },
    { 10, 0, 0, 0, 110, WALL|CP },
    { 26, 88, 6, 24, 98, 0 },
    { 28, -92, -4, -24, 98, 0 },
    { 10, 0, 2, 0, 105, WALL|CP },
    { 24, 56, 4, 12, 82, 0 },
    { 20, -56, -4, -12, 82, 0 },
    { 14, 0, -20, 0, 105, WALL|BOOST },
    { 12, 0, 26, 0, 98, BOOST },
    { 11, 0, -14, 0, 105, GAP },
    { 18, 0, -12, 0, 102, 0 },
    { 10, 0, 0, 0, 110, WALL|CP },
    { 34, -126, 2, -24, 115, 0 },
    { 13, 0, 4, 0, 105, WALL|BOOST },
    { 12, 0, 26, 0, 96, BOOST },
    { 10, 0, -10, 0, 105, GAP },
    { 20, 0, -8, 0, 105, FIN },
    /* CRIMSON DROP */
    { 16, 0, -18, 0, 110, WALL|BOOST },
    { 24, -64, -4, -18, 88, 0 },
    { 10, 0, 2, 0, 105, WALL|CP },
    { 13, 0, 28, 0, 98, BOOST },
    { 11, 0, -12, 0, 102, GAP },
    { 18, 0, -14, 0, 100, BOOST },
    { 12, 0, 26, 0, 96, BOOST },
    { 11, 0, -12, 0, 104, GAP },
    { 18, 0, -10, 0, 105, 0 },
    { 10, 0, 0, 0, 108, WALL|CP },
    { 32, 124, 4, 24, 114, 0 },
    { 26, -86, 4, -22, 94, 0 },
    { 26, 86, -6, 22, 94, 0 },
    { 10, 0, 0, 0, 105, WALL|CP },
    { 18, 0, -10, 0, 86, BOOST },
    { 12, 0, 26, 0, 92, BOOST },
    { 10, 0, -10, 0, 102, GAP },
    { 20, 0, -8, 0, 102, FIN },
    /* RAZOR SPINE */
    { 16, 0, 2, 0, 108, WALL|BOOST },
    { 22, 84, 4, 22, 92, 0 },
    { 22, -88, -2, -22, 92, 0 },
    { 22, 84, 2, 22, 92, 0 },
    { 10, 0, 0, 0, 102, WALL|CP },
    { 13, 0, 28, 0, 94, BOOST },
    { 11, 0, -12, 0, 98, GAP },
    { 18, 0, -14, 0, 94, 0 },
    { 34, -128, 2, -24, 112, 0 },
    { 10, 0, 0, 0, 102, WALL|CP },
    { 22, 62, 4, 14, 80, 0 },
    { 22, -62, -4, -14, 80, 0 },
    { 10, 0, 0, 0, 100, WALL|CP },
    { 16, 0, -22, 0, 96, BOOST },
    { 13, 0, 28, 0, 94, BOOST },
    { 11, 0, -12, 0, 102, GAP },
    { 20, 0, -8, 0, 102, FIN },
    /* HYPER VORTEX */
    { 16, 0, 2, 0, 105, WALL|BOOST },
    { 34, 96, 10, 28, 96, 0 },
    { 10, 0, 4, 0, 100, WALL|CP },
    { 13, 0, 29, 0, 88, BOOST },
    { 12, 0, -14, 0, 96, GAP },
    { 18, 0, -18, 0, 96, 0 },
    { 30, -128, -2, -24, 108, 0 },
    { 12, 0, 0, 0, 102, WALL|CP },
    { 30, 132, 4, 24, 106, 0 },
    { 26, -82, 6, -22, 88, 0 },
    { 26, 82, -4, 22, 88, 0 },
    { 16, 0, -18, 0, 98, BOOST },
    { 12, 0, -4, 0, 98, WALL|CP },
    { 24, -68, 4, -16, 74, 0 },
    { 24, 68, -2, 16, 74, 0 },
    { 10, 0, 0, 0, 95, WALL|CP },
    { 28, -88, 8, -24, 92, BOOST },
    { 13, 0, 29, 0, 86, BOOST },
    { 12, 0, -12, 0, 96, GAP },
    { 20, 0, -10, 0, 96, FIN },
    /* ABYSS HELIX */
    { 14, 0, 4, 0, 100, WALL|BOOST },
    { 38, -108, 10, -28, 92, 0 },
    { 10, 0, 4, 0, 95, WALL|CP },
    { 13, 0, 29, 0, 86, BOOST },
    { 13, 0, -14, 0, 92, GAP },
    { 18, 0, -16, 0, 90, BOOST },
    { 13, 0, 29, 0, 86, BOOST },
    { 13, 0, -14, 0, 92, GAP },
    { 18, 0, -12, 0, 92, 0 },
    { 10, 0, 0, 0, 95, WALL|CP },
    { 38, 114, -8, 28, 92, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 24, -70, 4, -16, 72, 0 },
    { 24, 70, -2, 16, 72, 0 },
    { 10, 0, 0, 0, 92, WALL|CP },
    { 30, -132, 2, -24, 104, 0 },
    { 14, 0, 4, 0, 88, BOOST },
    { 13, 0, 29, 0, 84, BOOST },
    { 12, 0, -12, 0, 92, GAP },
    { 20, 0, -10, 0, 92, FIN },
    /* SINGULARITY */
    { 14, 0, -10, 0, 96, WALL|BOOST },
    { 32, 132, 2, 24, 102, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 14, 0, 24, 0, 84, BOOST },
    { 12, 0, -22, 0, 84, 0 },
    { 13, 0, 29, 0, 84, BOOST },
    { 13, 0, -14, 0, 90, GAP },
    { 18, 0, -16, 0, 90, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 22, -76, 4, -18, 70, 0 },
    { 24, 78, -4, 18, 70, 0 },
    { 22, -76, 2, -18, 70, 0 },
    { 10, 0, 0, 0, 92, WALL|CP },
    { 30, 135, 4, 24, 102, 0 },
    { 30, -135, -2, -24, 102, 0 },
    { 10, 0, 0, 0, 94, WALL|CP },
    { 16, 0, -22, 0, 88, BOOST },
    { 13, 0, 30, 0, 84, BOOST },
    { 13, 0, -14, 0, 90, GAP },
    { 22, 0, -10, 0, 92, FIN },
};
static const trackdef_t TRACKS[9] = {
    { "N1 PALM", "PALM AVENUE", 0, 19, { 18800, 16200, 14900, 14350 } },
    { "N2 COAST", "COAST ROAD", 19, 18, { 17000, 14500, 13200, 12600 } },
    { "N3 PIER", "PIER LOOP", 37, 17, { 17500, 15000, 13650, 13000 } },
    { "F1 CANYON", "NEON CANYON", 54, 21, { 18800, 16200, 14750, 14100 } },
    { "F2 DROP", "CORAL DROP", 75, 18, { 16500, 13900, 12500, 11850 } },
    { "F3 RAZOR", "RAZOR RIDGE", 93, 17, { 17000, 14300, 12900, 12250 } },
    { "E1 MILE", "MIDNIGHT RUN", 110, 20, { 20000, 17100, 15500, 14750 } },
    { "E2 HELIX", "STAR HELIX", 130, 20, { 19000, 16100, 14500, 13750 } },
    { "E3 ECLIPSE", "ECLIPSE", 150, 20, { 18500, 15600, 13950, 13200 } },
};
/* max nodes 410, sections 170 */

#define MAX_NODES 412
#define MAX_CP    10

typedef struct {
    float max_speed, boost_max, accel, cent, scrub;
    px_t rail, boost;
} diff_t;
static const diff_t DIFF[3] = {
    { 104, 146, 64, 1.00f, 0.90f, RGB(60, 240, 226), RGB(255, 226, 90) },
    { 114, 160, 70, 1.15f, 0.86f, RGB(255, 96, 190), RGB(255, 200, 80) },
    { 124, 172, 76, 1.26f, 0.82f, RGB(120, 200, 255), RGB(255, 120, 220) },
};

/* The look of the three moods: sunset, dusk, midnight. */
typedef struct {
    px_t sky[4];                /* zenith, upper-mid, lower-mid, horizon */
    px_t sun[2], bloom;         /* top/bottom of sliced sun, atmospheric bloom */
    px_t gnd[2];                /* the plain: at the horizon, at the feet */
    px_t line, grid, haze;      /* horizon line, synthwave grid, distance fog */
    px_t far, ridge, rim;       /* far & near mountain silhouettes, ridge rim-light */
    px_t deck[2], kerb[2];      /* road asphalt and neon kerbs, alternating */
    px_t wall[2], strut;        /* guard walls, struts/palms */
    px_t bdeck[2];              /* boost pad */
    px_t dash;                  /* center speed-stripes */
    uint8_t stars;
} world_t;
static const world_t WORLD[3] = {
    {   /* sunset: ultraviolet -> hot magenta -> glowing tangerine -> warm gold */
        { RGB(24, 8, 62), RGB(136, 22, 118), RGB(244, 96, 86), RGB(255, 198, 92) },
        { RGB(255, 246, 134), RGB(255, 44, 146) }, RGB(48, 16, 24),
        { RGB(96, 22, 102), RGB(14, 4, 34) },
        RGB(255, 206, 230), RGB(150, 34, 136), RGB(156, 48, 120),
        RGB(122, 30, 108), RGB(38, 10, 62), RGB(255, 96, 196),
        { RGB(34, 16, 68), RGB(48, 22, 92) }, { RGB(255, 62, 174), RGB(246, 242, 255) },
        { RGB(12, 74, 98), RGB(18, 98, 124) }, RGB(28, 6, 46),
        { RGB(0, 126, 138), RGB(0, 158, 168) }, RGB(72, 244, 236), 24,
    },
    {   /* dusk: deep indigo -> violet -> neon rose -> warm coral */
        { RGB(10, 8, 52), RGB(76, 22, 128), RGB(194, 48, 132), RGB(255, 124, 120) },
        { RGB(255, 206, 122), RGB(224, 34, 174) }, RGB(40, 14, 34),
        { RGB(64, 22, 112), RGB(8, 5, 30) },
        RGB(255, 164, 220), RGB(48, 86, 168), RGB(98, 36, 128),
        RGB(74, 26, 114), RGB(20, 9, 54), RGB(64, 236, 244),
        { RGB(22, 18, 68), RGB(32, 28, 92) }, { RGB(46, 236, 232), RGB(240, 250, 255) },
        { RGB(104, 20, 96), RGB(134, 28, 118) }, RGB(14, 6, 38),
        { RGB(148, 86, 0), RGB(178, 110, 0) }, RGB(255, 104, 204), 42,
    },
    {   /* midnight: abyssal navy -> royal indigo -> electric violet -> neon lilac */
        { RGB(2, 3, 18), RGB(14, 12, 60), RGB(54, 24, 122), RGB(114, 58, 182) },
        { RGB(238, 252, 255), RGB(118, 110, 255) }, RGB(20, 16, 46),
        { RGB(30, 18, 86), RGB(2, 3, 16) },
        RGB(186, 166, 255), RGB(68, 42, 166), RGB(46, 28, 108),
        RGB(34, 22, 88), RGB(8, 6, 32), RGB(196, 124, 255),
        { RGB(12, 12, 44), RGB(20, 20, 66) }, { RGB(184, 86, 255), RGB(228, 238, 255) },
        { RGB(18, 42, 108), RGB(26, 58, 136) }, RGB(6, 4, 24),
        { RGB(118, 20, 112), RGB(148, 28, 138) }, RGB(104, 228, 255), 72,
    },
};
#define C_OPEN   RGB(255, 214, 60)          /* the edge where no wall is: mind the drop */
#define C_OPEN2  RGB(60, 30, 40)
#define C_START  RGB(250, 240, 255)

typedef struct {
    float x, y, z, pitch, bank, kappa, hw, slope;
    float f[3], r[3], u[3];
    uint8_t fl;
    int8_t cp;
} node_t;

/* a place between two nodes */
typedef struct {
    float x, y, z, pitch, bank, kappa, hw, slope;
    float f[3], r[3], u[3];
    bool boost, gap, wall;
} pt_t;

typedef struct { float x, y, z, vx, vy, vz, life, max; px_t col; } spark_t;
typedef struct { float l[3], r[3], life; px_t col; } trail_t;
#define N_SPARK 48
#define N_TRAIL 36
#define TRAIL_LIFE 0.46f

enum { ST_COUNT, ST_RACE, ST_FINISH };

typedef struct {
    node_t node[MAX_NODES];
    int n_node, start_idx;
    struct { float s; int16_t node; bool fin; } cps[MAX_CP];
    int n_cp;
    float min_x, min_z, map_scale, map_ox, map_oz;

    int mode, trk, state;
    const diff_t *d;
    const world_t *w;
    const trackdef_t *def;
    float race_t, count_t, go_t, global_t, split_t, boost_cd, wall_cd, fin_t;
    int last_count;
    char split[24];
    int32_t cup, last_pts;
    int last_ms, medal;         /* 0 bronze .. 3 arc, 4 none, 5 not finished */
    int n_fin;                  /* tracks finished */
    bool over, brake;

    struct {
        float s, lat, y, vy, speed, v_lat, yaw_off, roll, pitch;
        bool airborne, drifting, falling;
        float boosting, fall_t;
        int cp_index;
        float cp_s;
    } car;
    struct { float x, y, z, tx, ty, tz, bank, fov, shake; } cam;
    struct { float p[3], f[3], r[3], u[3], focal; } cb;

    spark_t spark[N_SPARK];
    int n_spark;
    trail_t trail[N_TRAIL];
    int n_trail;
    float cp3[49][3];           /* the glider's corners, in the world */
} game_t;
static game_t *G;

/* ---- building a track --------------------------------------------------------- */
static void build_track(const trackdef_t *def)
{
    node_t *nd = G->node;
    int n = 0;
    float x = 0, y = 32, z = 0, yaw = 0;
    float turn = 0, slope = 0, bank = 0, w = 13.5f;
    int cp_num = 0;
    G->n_cp = 0;

    for (int i = -8; i < 0; i++) {          /* lead-in behind the start line */
        node_t *p = &nd[n++];
        memset(p, 0, sizeof *p);
        p->y = 32; p->z = (float)i * SEG_LEN; p->hw = 13.5f;
        p->fl = WALL; p->cp = -1;
    }
    G->start_idx = n;

    for (int si = 0; si < def->count; si++) {
        const sec_t *sec = &SECS[def->first + si];
        float t_turn = (float)sec->turn * 0.0001f, t_slope = (float)sec->slope * 0.01f;
        float t_bank = (float)sec->bank * 0.01f, t_w = (float)sec->w * 0.1f;
        bool gap = sec->flags & GAP;
        for (int k = 0; k < sec->n && n < MAX_NODES - 16; k++) {
            float smooth = gap ? 0.35f : 0.22f;
            turn += (t_turn - turn) * smooth;
            slope += (t_slope - slope) * smooth;
            bank += (t_bank - bank) * smooth;
            w += (t_w - w) * 0.18f;

            node_t *p = &nd[n];
            memset(p, 0, sizeof *p);
            p->cp = -1;
            if (n == G->start_idx) p->fl |= N_START;
            if ((sec->flags & CP) && k == sec->n / 2) { p->cp = (int8_t)++cp_num; p->fl |= N_ARCH; }
            if ((sec->flags & FIN) && k == sec->n - 8) { p->cp = (int8_t)++cp_num; p->fl |= N_ARCH | N_FINISH; }
            float pitch = atanf(slope);
            p->x = x; p->y = y; p->z = z;
            p->pitch = pitch; p->bank = bank; p->kappa = turn; p->hw = w;
            if ((sec->flags & BOOST) && !gap) p->fl |= BOOST;
            if (gap) p->fl |= GAP;
            if ((sec->flags & WALL) && !gap) p->fl |= WALL;
            if (p->cp > 0 && G->n_cp < MAX_CP) {
                G->cps[G->n_cp].s = (float)(n - G->start_idx) * SEG_LEN;
                G->cps[G->n_cp].node = (int16_t)n;
                G->cps[G->n_cp].fin = p->fl & N_FINISH;
                G->n_cp++;
            }
            n++;

            yaw += turn * SEG_LEN;
            float cp = cosf(pitch);
            x += sinf(yaw) * cp * SEG_LEN;
            z += cosf(yaw) * cp * SEG_LEN;
            y += sinf(pitch) * SEG_LEN;
            if (y < 6) y = 6;
        }
    }
    for (int k = 0; k < 16; k++) {          /* run-out past the finish */
        turn *= 0.8f; slope *= 0.8f; bank *= 0.8f;
        node_t *p = &nd[n++];
        memset(p, 0, sizeof *p);
        p->x = x; p->y = y; p->z = z;
        p->pitch = atanf(slope); p->bank = bank; p->kappa = turn; p->hw = w;
        p->fl = WALL; p->cp = -1;
        yaw += turn * SEG_LEN;
        x += sinf(yaw) * SEG_LEN;
        z += cosf(yaw) * SEG_LEN;
    }
    G->n_node = n;

    /* forward, right, up of every node */
    float min_x = 1e9f, max_x = -1e9f, min_z = 1e9f, max_z = -1e9f;
    for (int i = 0; i < n; i++) {
        node_t *a = &nd[i];
        if (i == n - 1) {                   /* the last has no next: as the one before */
            memcpy(a->f, a[-1].f, sizeof a->f);
            memcpy(a->r, a[-1].r, sizeof a->r);
            memcpy(a->u, a[-1].u, sizeof a->u);
            a->slope = a[-1].slope;
            break;
        }
        const node_t *b = &nd[i + 1];
        float fx = b->x - a->x, fy = b->y - a->y, fz = b->z - a->z;
        float fl = sqrtf(fx * fx + fy * fy + fz * fz);
        if (fl < 1e-6f) fl = 1;
        fx /= fl; fy /= fl; fz /= fl;
        float rx = fz, rz = -fx;
        float rl = sqrtf(rx * rx + rz * rz);
        if (rl < 1e-6f) rl = 1;
        rx /= rl; rz /= rl;
        float ux = fy * rz, uy = fz * rx - fx * rz, uz = -fy * rx;
        float ul = sqrtf(ux * ux + uy * uy + uz * uz);
        if (ul < 1e-6f) ul = 1;
        ux /= ul; uy /= ul; uz /= ul;
        float cb = cosf(a->bank), sb = sinf(a->bank);
        a->f[0] = fx; a->f[1] = fy; a->f[2] = fz;
        a->r[0] = rx * cb + ux * sb; a->r[1] = uy * sb; a->r[2] = rz * cb + uz * sb;
        a->u[0] = ux * cb - rx * sb; a->u[1] = uy * cb; a->u[2] = uz * cb - rz * sb;
        float h = sqrtf(fx * fx + fz * fz);
        a->slope = fy / (h < 0.2f ? 0.2f : h);
        if (i >= G->start_idx) {
            if (a->x < min_x) min_x = a->x;
            if (a->x > max_x) max_x = a->x;
            if (a->z < min_z) min_z = a->z;
            if (a->z > max_z) max_z = a->z;
        }
    }
    /* the little map: 48 x 48 pixels */
    float span_x = max_x - min_x, span_z = max_z - min_z;
    if (span_x < 40) span_x = 40;
    if (span_z < 40) span_z = 40;
    float sc = 48.0f / (span_x > span_z ? span_x : span_z);
    G->map_scale = sc;
    G->map_ox = (48.0f - span_x * sc) * 0.5f - min_x * sc;
    G->map_oz = (48.0f - span_z * sc) * 0.5f - min_z * sc;
}

static void sample(float s, pt_t *o)
{
    float fi = (float)G->start_idx + s / SEG_LEN;
    fi = sp_clampf(fi, 0, (float)(G->n_node - 2));
    int i0 = (int)fi;
    if (i0 > G->n_node - 2) i0 = G->n_node - 2;
    float t = fi - (float)i0;
    const node_t *a = &G->node[i0], *b = a + 1;
#define L(m) o->m = a->m + (b->m - a->m) * t
    L(x); L(y); L(z); L(pitch); L(bank); L(kappa); L(hw); L(slope);
    for (int k = 0; k < 3; k++) { L(f[k]); L(r[k]); L(u[k]); }
#undef L
    o->boost = (a->fl | b->fl) & BOOST;
    o->gap = a->fl & b->fl & GAP;
    o->wall = (a->fl | b->fl) & WALL;
}

/* ---- a race ------------------------------------------------------------------- */
static void emit(float x, float y, float z, float vx, float vy, float vz, px_t col, float life)
{
    if (G->n_spark >= N_SPARK)
        return;
    spark_t *p = &G->spark[G->n_spark++];
    p->x = x; p->y = y; p->z = z; p->vx = vx; p->vy = vy; p->vz = vz;
    p->life = p->max = life; p->col = col;
}

static void show_split(const char *s)
{
    strncpy(G->split, s, sizeof G->split - 1);
    G->split[sizeof G->split - 1] = 0;
    G->split_t = 1.9f;
}

static void reset_car(void)
{
    pt_t p0;
    sample(0, &p0);
    memset(&G->car, 0, sizeof G->car);
    G->car.y = p0.y;
    G->car.pitch = p0.pitch;
    G->n_spark = G->n_trail = 0;
    G->cam.x = p0.x - p0.f[0] * 19 + p0.u[0] * 7.2f;
    G->cam.y = p0.y - p0.f[1] * 19 + p0.u[1] * 7.2f;
    G->cam.z = p0.z - p0.f[2] * 19 + p0.u[2] * 7.2f;
    G->cam.tx = p0.x + p0.f[0] * 28;
    G->cam.ty = p0.y + p0.f[1] * 28 + 2.5f;
    G->cam.tz = p0.z + p0.f[2] * 28;
    G->cam.bank = p0.bank;
    G->cam.fov = 68;
    G->cam.shake = 0;
    G->split_t = 0;
}

static void start_race(int trk)
{
    G->trk = trk;
    G->def = &TRACKS[G->mode * 3 + trk];
    build_track(G->def);
    reset_car();
    G->race_t = 0;
    G->state = ST_COUNT;
    G->count_t = 1.75f;
    G->last_count = -1;
    G->go_t = 0;
    G->brake = false;
}

/* the sounds of the world: a sawtooth synthesizer */
static void snd_count(void) { sp_tone(330, 70); }
static void snd_go(void) { sp_sweep(440, 880, 130); }
static void snd_boost(void) { sp_sweep(220, 990, 120); }
static void snd_wall(void) { sp_noise(18); sp_sweep(520, 260, 36); }
static void snd_land(void) { sp_sweep(200, 70, 70); }
static void snd_gate(void) { sp_tone(659, 40); sp_tone(988, 40); sp_tone(1319, 70); }
static void snd_back(void) { sp_sweep(700, 250, 110); }
static void snd_finish(void) { sp_tone(440, 60); sp_tone(554, 60); sp_tone(659, 60); sp_tone(880, 60); sp_tone(1109, 140); }
static void snd_time_up(void) { sp_sweep(400, 150, 140); }

static void respawn(void)
{
    pt_t sp;
    sample(G->car.cp_s, &sp);
    G->car.s = G->car.cp_s;
    G->car.lat = 0;
    G->car.y = sp.y + 0.4f;
    G->car.vy = 0;
    if (G->car.speed > 18) G->car.speed = 18;
    G->car.v_lat = 0;
    G->car.yaw_off = 0;
    G->car.airborne = G->car.falling = false;
    G->car.fall_t = 0;
    G->car.boosting = 0;
    G->cam.shake = 0.25f;
    show_split(sp_fmt("BACK TO GATE %d", G->car.cp_index));
    snd_back();
}

static int32_t track_points(const trackdef_t *def, int ms)
{
    /* round(10000 - (t - arc) * 1600), at least 500 */
    int32_t raw = 10000 - ((ms - (int32_t)def->medal[3]) * 16 + (ms >= def->medal[3] ? 5 : -5)) / 10;
    return raw < 500 ? 500 : raw;
}

static void finish_race(void)
{
    G->state = ST_FINISH;
    G->fin_t = 0;
    G->car.boosting = 0;
    sp_snd_flush();
    snd_finish();
    int ms = (int)(G->race_t * 1000.0f + 0.5f);
    G->last_ms = ms;
    G->last_pts = track_points(G->def, ms);
    G->cup += G->last_pts;
    G->n_fin++;
    G->medal = 4;
    for (int m = 0; m < 4; m++)
        if (ms <= G->def->medal[m])
            G->medal = m;
}

/* Not on the page, where a race may last for ever: when the clock is full
 * (99.999 s) the track is given up without points, so that a cup always ends. */
#define TIME_UP_MS 99999
static void time_up(void)
{
    G->state = ST_FINISH;
    G->fin_t = 0;
    G->last_ms = TIME_UP_MS;
    G->last_pts = 0;
    G->medal = 5;
    snd_time_up();
}

static void update_camera(float dt)
{
    pt_t pt, ah;
    sample(G->car.s, &pt);
    float lat = G->car.lat;
    float wx = pt.x + pt.r[0] * lat, wy = G->car.y, wz = pt.z + pt.r[2] * lat;
    sample(G->car.s + 32, &ah);
    float ax = ah.x + ah.r[0] * (lat * 0.45f);
    float ay = ah.y + (G->car.airborne ? 0.5f : 2.2f);
    float az = ah.z + ah.r[2] * (lat * 0.45f);

    float sr = G->car.speed / G->d->max_speed;
    float target_fov = 66 + sr * 14 + (G->car.boosting > 0 ? 12.0f : 0.0f);
    G->cam.fov += (target_fov - G->cam.fov) * fminf(1, dt * 6);
    float back = 18.5f + sr * 3.5f;
    float up = 6.6f + (G->car.airborne ? 2.0f : 0.0f);
    float dx = wx - pt.f[0] * back + pt.u[0] * up;
    float dy = wy - pt.f[1] * back + pt.u[1] * up + (G->car.airborne ? 1.0f : 0.0f);
    float dz = wz - pt.f[2] * back + pt.u[2] * up;
    float lag = fminf(1, dt * 11);
    G->cam.x += (dx - G->cam.x) * lag;
    G->cam.y += (dy - G->cam.y) * fminf(1, dt * 8);
    G->cam.z += (dz - G->cam.z) * lag;
    G->cam.tx += (ax - G->cam.tx) * fminf(1, dt * 12);
    G->cam.ty += (ay - G->cam.ty) * fminf(1, dt * 10);
    G->cam.tz += (az - G->cam.tz) * fminf(1, dt * 12);
    G->cam.bank += (pt.bank * 0.55f - G->cam.bank) * fminf(1, dt * 7);
    if (G->cam.shake > 0) G->cam.shake = fmaxf(0, G->cam.shake - dt * 1.4f);
}

static float rnd_pm(float span) { return (sp_rndf() - 0.5f) * span; }

/* one step of the race */
static void race(const sp_in_t *in, float dt)
{
    const diff_t *d = G->d;
    G->race_t += dt;
    if (G->race_t * 1000.0f >= (float)TIME_UP_MS) {
        time_up();
        return;
    }

    float steer = (float)in->dx;
    bool gas = in->held & (SP_B | SP_UP);
    bool brake = in->held & SP_A;
    G->brake = brake;
    if (in->pressed & SP_C) {
        respawn();
        update_camera(dt);
        return;
    }

    if (G->car.falling) {                   /* into the abyss: back to the checkpoint */
        G->car.fall_t += dt;
        G->car.vy -= GRAVITY * dt;
        G->car.y += G->car.vy * dt;
        G->car.s += G->car.speed * 0.45f * dt;
        G->car.lat += G->car.v_lat * dt;
        if (G->car.fall_t >= 0.65f)
            respawn();
        update_camera(dt);
        return;
    }

    pt_t pt, np;
    sample(G->car.s, &pt);
    bool over_deck = !pt.gap && fabsf(G->car.lat) <= pt.hw + 0.8f;

    if (!G->car.airborne && over_deck && pt.boost) {
        if (G->car.boosting < 0.42f) G->car.boosting = 0.42f;
        if (G->boost_cd <= 0) {
            snd_boost();
            G->boost_cd = 0.38f;
        }
    }
    if (G->car.boosting > 0) G->car.boosting = fmaxf(0, G->car.boosting - dt);

    bool drift = !G->car.airborne && brake && steer != 0 && G->car.speed > 42;
    G->car.drifting = drift;

    float max_spd = d->max_speed;
    float cur_max = G->car.boosting > 0 ? d->boost_max : max_spd;
    if (!G->car.airborne) {
        G->car.speed -= pt.slope * 26 * dt;
        if (G->car.boosting > 0)
            G->car.speed += 132 * dt;
        else if (gas && !drift)
            G->car.speed += d->accel * (1 - 0.42f * fminf(1, G->car.speed / max_spd)) * dt;
        else if (drift)
            G->car.speed += (gas ? -12.0f : -28.0f) * dt;
        else if (brake)
            G->car.speed -= BRAKE_DECEL * dt;
        else
            G->car.speed -= COAST_DECEL * dt;
        if (G->car.speed > cur_max)
            G->car.speed += (cur_max - G->car.speed) * fminf(1, dt * 2.4f);
        if (G->car.speed < 0) G->car.speed = 0;
    } else
        G->car.speed = fmaxf(0, G->car.speed - 4 * dt);

    /* steering against the pull of the curve; the bank holds the glider in */
    float speed_n = fminf(1, G->car.speed / 70);
    float authority = G->car.airborne ? 10.0f : drift ? 64.0f : 45.0f;
    float grip = G->car.airborne ? 0.5f : drift ? 3.2f : 6.4f;
    float centrifugal = G->car.airborne ? 0
        : G->car.speed * G->car.speed * pt.kappa * d->cent - sp_sin(pt.bank) * 40;
    float target_v = steer * authority * (0.28f + 0.72f * speed_n);
    G->car.v_lat += (target_v - G->car.v_lat) * fminf(1, grip * dt);
    G->car.v_lat -= centrifugal * dt;
    G->car.v_lat = sp_clampf(G->car.v_lat, -52, 52);

    float target_yaw = steer * (drift ? 0.32f : 0.13f) * speed_n + G->car.v_lat * 0.0045f;
    G->car.yaw_off += (target_yaw - G->car.yaw_off) * fminf(1, dt * 10);
    float target_roll = -steer * (drift ? 0.56f : 0.36f) * (0.35f + 0.65f * speed_n);
    G->car.roll += (target_roll - G->car.roll) * fminf(1, dt * 9);

    float prev_s = G->car.s;
    G->car.s += G->car.speed * dt;
    G->car.lat += G->car.v_lat * dt;

    sample(G->car.s, &np);
    bool has_deck = !np.gap && fabsf(G->car.lat) <= np.hw + 0.9f;
    float deck_y = np.y + sp_sin(np.bank) * G->car.lat;

    /* rail or open edge */
    if ((!G->car.airborne || fabsf(G->car.y - deck_y) < 4.5f) && np.wall && !np.gap) {
        float max_lat = np.hw - CAR_HALF_W;
        if (fabsf(G->car.lat) > max_lat) {
            float sign = G->car.lat > 0 ? 1.0f : -1.0f;
            G->car.lat = sign * max_lat;
            G->car.v_lat = -sign * fabsf(G->car.v_lat) * 0.35f;
            G->car.speed *= d->scrub;
            if (G->cam.shake < 0.25f) G->cam.shake = 0.25f;
            if (G->wall_cd <= 0) {
                snd_wall();
                G->wall_cd = 0.18f;
            }
            float wx = np.x + np.r[0] * G->car.lat, wz = np.z + np.r[2] * G->car.lat;
            for (int k = 0; k < 5; k++)
                emit(wx, deck_y + 1.0f, wz, rnd_pm(18), 6 + sp_rndf() * 14, rnd_pm(18), sp_th.bright, 0.28f);
        }
    }

    /* up and down: ramps, crests, landing */
    if (!G->car.airborne) {
        if (!has_deck) {
            G->car.airborne = true;
            G->car.vy = G->car.speed * sinf(pt.pitch);
            if (fabsf(G->car.lat) > np.hw + 0.9f && !np.gap) {
                G->car.falling = true;
                G->car.fall_t = 0;
            }
        } else {
            float expected_vy = G->car.speed * sinf(pt.pitch);
            float predicted = G->car.y + expected_vy * dt - 0.5f * GRAVITY * dt * dt;
            if (predicted > deck_y + 0.38f && G->car.speed > 55) {
                G->car.airborne = true;
                G->car.vy = expected_vy;
                G->car.y = predicted;
            } else {
                G->car.y = deck_y;
                G->car.vy = G->car.speed * sinf(np.pitch);
                G->car.pitch += (np.pitch - G->car.pitch) * fminf(1, dt * 14);
            }
        }
    } else {
        G->car.vy -= GRAVITY * dt;
        G->car.y += G->car.vy * dt;
        float air_pitch = atan2f(G->car.vy, fmaxf(25, G->car.speed)) * 0.85f;
        G->car.pitch += (air_pitch - G->car.pitch) * fminf(1, dt * 6);
        if (has_deck && G->car.y <= deck_y && G->car.vy <= 8 && G->car.y >= deck_y - 6.5f) {
            float impact = fabsf(G->car.vy);
            G->car.y = deck_y;
            G->car.vy = 0;
            G->car.airborne = false;
            if (impact > 12) {
                snd_land();
                G->cam.shake = fminf(0.35f, impact * 0.008f);
                float wx = np.x + np.r[0] * G->car.lat, wz = np.z + np.r[2] * G->car.lat;
                for (int k = 0; k < 10; k++)
                    emit(wx, deck_y + 0.5f, wz, rnd_pm(24), 5 + sp_rndf() * 14, rnd_pm(24), sp_th.accent, 0.36f);
            }
        } else if (G->car.y < np.y - 24 || G->car.y < 1) {
            G->car.falling = true;
            G->car.fall_t = 0.35f;
        }
    }

    /* sparks and the two trails of the wing tips */
    if ((G->car.drifting || G->car.boosting > 0) && G->car.speed > 35) {
        float wx = np.x + np.r[0] * G->car.lat, wz = np.z + np.r[2] * G->car.lat;
        px_t col = G->car.boosting > 0 ? d->boost : sp_th.bright;
        if (!G->car.airborne && sp_rndf() < 0.72f)
            emit(wx + rnd_pm(2.4f), G->car.y + 0.55f, wz + rnd_pm(2.4f),
                 -np.f[0] * 14 + rnd_pm(14), 3 + sp_rndf() * 9, -np.f[2] * 14 + rnd_pm(14), col, 0.25f);
        float hover = 0.85f + sp_sin(G->global_t * 6.5f) * 0.12f;
        float rs = sp_sin(G->car.roll), rc = sp_cos(G->car.roll);
        const float span = 2.65f;
        if (G->n_trail == N_TRAIL) {
            memmove(G->trail, G->trail + 1, sizeof(trail_t) * (N_TRAIL - 1));
            G->n_trail--;
        }
        trail_t *t = &G->trail[G->n_trail++];
        t->l[0] = wx - np.r[0] * (span * rc) - np.f[0] * 2.3f;
        t->l[1] = G->car.y + hover - span * rs + 0.45f;
        t->l[2] = wz - np.r[2] * (span * rc) - np.f[2] * 2.3f;
        t->r[0] = wx + np.r[0] * (span * rc) - np.f[0] * 2.3f;
        t->r[1] = G->car.y + hover + span * rs + 0.45f;
        t->r[2] = wz + np.r[2] * (span * rc) - np.f[2] * 2.3f;
        t->col = col;
        t->life = TRAIL_LIFE;
    }

    /* checkpoints and the finish */
    if (G->car.cp_index < G->n_cp) {
        float cs = G->cps[G->car.cp_index].s;
        if (prev_s < cs && G->car.s >= cs) {
            bool fin = G->cps[G->car.cp_index].fin;
            G->car.cp_index++;
            G->car.cp_s = cs;
            if (fin) {
                finish_race();
                return;
            }
            int cs100 = (int)(G->race_t * 100.0f);
            show_split(sp_fmt("GATE %d  %d.%02ds", G->car.cp_index, cs100 / 100, cs100 % 100));
            snd_gate();
        }
    }
    update_camera(dt);
}

static void start(int mode)
{
    G = sp_alloc(sizeof *G);
    if (!G)
        return;
    G->mode = mode;
    G->d = &DIFF[mode];
    G->w = &WORLD[mode];
    sp_voice(SP_WV_SAW);
    start_race(0);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!G)
        return !(in->pressed & SP_B);
    G->global_t += dt;
    if (G->boost_cd > 0) G->boost_cd -= dt;
    if (G->wall_cd > 0) G->wall_cd -= dt;
    if (G->split_t > 0) G->split_t -= dt;
    if (G->go_t > 0) G->go_t -= dt;

    for (int i = G->n_spark - 1; i >= 0; i--) {
        spark_t *p = &G->spark[i];
        p->life -= dt;
        if (p->life <= 0) { *p = G->spark[--G->n_spark]; continue; }
        p->x += p->vx * dt; p->y += p->vy * dt; p->z += p->vz * dt;
        p->vy -= 42 * dt;
    }
    int keep = 0;
    for (int i = 0; i < G->n_trail; i++) {
        G->trail[i].life -= dt;
        if (G->trail[i].life > 0)
            G->trail[keep++] = G->trail[i];
    }
    G->n_trail = keep;

    switch (G->state) {
    case ST_COUNT: {
        G->count_t -= dt;
        int num = (int)ceilf(G->count_t * 1.7f);
        if (num != G->last_count && num >= 1) {
            G->last_count = num;
            snd_count();
        }
        if (G->count_t <= 0) {
            G->state = ST_RACE;
            G->go_t = 0.42f;
            snd_go();
        }
        break;
    }
    case ST_RACE:
        race(in, dt);
        break;
    case ST_FINISH: {
        /* the page's slow circle around the glider, under its result */
        pt_t p0;
        sample(G->car.s, &p0);
        float a = G->global_t * 0.28f;
        G->cam.x = p0.x + sp_sin(a) * 26;
        G->cam.y = p0.y + 11 + sp_sin(G->global_t * 0.7f) * 1.6f;
        G->cam.z = p0.z - sp_cos(a) * 26;
        G->cam.tx = p0.x; G->cam.ty = p0.y + 2; G->cam.tz = p0.z;
        G->cam.bank = 0;
        G->cam.fov = 66;
        G->car.speed *= 1 - fminf(1, dt * 3);
        G->fin_t += dt;
        if (G->fin_t > 3.2f || (G->fin_t > 0.8f && (in->pressed & SP_B))) {
            if (G->trk == 2) {
                G->over = true;
                return false;
            }
            start_race(G->trk + 1);
        }
        break;
    }
    }
    return true;
}

/* ---- the camera and its lines -------------------------------------------------- */
static void cam_basis(void)
{
    float shx = 0, shy = 0;
    if (G->cam.shake > 0 && !G->over) {
        shx = rnd_pm(G->cam.shake * 1.6f);
        shy = rnd_pm(G->cam.shake * 1.6f);
    }
    G->cb.p[0] = G->cam.x + shx; G->cb.p[1] = G->cam.y + shy; G->cb.p[2] = G->cam.z;
    float fx = G->cam.tx - G->cb.p[0], fy = G->cam.ty - G->cb.p[1], fz = G->cam.tz - G->cb.p[2];
    float fl = sqrtf(fx * fx + fy * fy + fz * fz);
    if (fl < 1e-6f) fl = 1;
    fx /= fl; fy /= fl; fz /= fl;
    float rx = fz, rz = -fx;
    float rl = sqrtf(rx * rx + rz * rz);
    if (rl < 1e-6f) rl = 1;
    rx /= rl; rz /= rl;
    float ux = fy * rz, uy = fz * rx - fx * rz, uz = -fy * rx;
    float ul = sqrtf(ux * ux + uy * uy + uz * uz);
    if (ul < 1e-6f) ul = 1;
    ux /= ul; uy /= ul; uz /= ul;
    float cb = sp_cos(G->cam.bank), sb = sp_sin(G->cam.bank);
    G->cb.f[0] = fx; G->cb.f[1] = fy; G->cb.f[2] = fz;
    G->cb.r[0] = rx * cb + ux * sb; G->cb.r[1] = uy * sb; G->cb.r[2] = rz * cb + uz * sb;
    G->cb.u[0] = ux * cb - rx * sb; G->cb.u[1] = uy * cb; G->cb.u[2] = uz * cb - rz * sb;
    G->cb.focal = (float)CX / tanf(G->cam.fov * (SP_PI / 360.0f));
}

static inline void to_cam(const float *w, float *c)
{
    float dx = w[0] - G->cb.p[0], dy = w[1] - G->cb.p[1], dz = w[2] - G->cb.p[2];
    c[0] = dx * G->cb.r[0] + dy * G->cb.r[1] + dz * G->cb.r[2];
    c[1] = dx * G->cb.u[0] + dy * G->cb.u[1] + dz * G->cb.u[2];
    c[2] = dx * G->cb.f[0] + dy * G->cb.f[1] + dz * G->cb.f[2];
}

static inline void to_screen(const float *c, int *x, int *y)
{
    float inv = G->cb.focal / c[2];
    *x = (int)sp_clampf((float)CX + c[0] * inv, -6000, 6000);
    *y = (int)sp_clampf((float)CY - c[1] * inv, -6000, 6000);
}

enum { L_PLAIN, L_ADD, L_GLOW };

/* a line between two points of the world, cut at the near plane */
static void line3(const float *wa, const float *wb, px_t c, int how)
{
    float a[3], b[3];
    to_cam(wa, a);
    to_cam(wb, b);
    if (a[2] < Z_NEAR && b[2] < Z_NEAR)
        return;
    if (a[2] < Z_NEAR) {
        float t = (Z_NEAR - a[2]) / (b[2] - a[2]);
        a[0] += (b[0] - a[0]) * t; a[1] += (b[1] - a[1]) * t; a[2] = Z_NEAR;
    } else if (b[2] < Z_NEAR) {
        float t = (Z_NEAR - b[2]) / (a[2] - b[2]);
        b[0] += (a[0] - b[0]) * t; b[1] += (a[1] - b[1]) * t; b[2] = Z_NEAR;
    }
    int x0, y0, x1, y1;
    to_screen(a, &x0, &y0);
    to_screen(b, &x1, &y1);
    if ((x0 < 0 && x1 < 0) || (x0 >= SP_W && x1 >= SP_W) || (y0 < 0 && y1 < 0) || (y0 >= SP_H && y1 >= SP_H))
        return;
    if (how == L_PLAIN) sp_line(x0, y0, x1, y1, c);
    else if (how == L_ADD) sp_line_add(x0, y0, x1, y1, c);
    else sp_glow_line(x0, y0, x1, y1, c);
}

/* a filled polygon of the world (convex, up to 5 corners), cut at the near
 * plane; `edge` draws its outline too */
static void poly3(const float (*w)[3], int n, px_t fill, bool has_edge, px_t edge)
{
    float c[5][3], cl[8][3];
    int m = 0;
    bool any = false;
    for (int i = 0; i < n; i++) {
        to_cam(w[i], c[i]);
        if (c[i][2] >= Z_NEAR) any = true;
    }
    if (!any)
        return;
    for (int i = 0; i < n; i++) {
        const float *cur = c[i], *nxt = c[(i + 1) % n];
        bool cin = cur[2] >= Z_NEAR, nin = nxt[2] >= Z_NEAR;
        if (cin) { cl[m][0] = cur[0]; cl[m][1] = cur[1]; cl[m][2] = cur[2]; m++; }
        if (cin != nin) {
            float t = (Z_NEAR - cur[2]) / (nxt[2] - cur[2]);
            cl[m][0] = cur[0] + (nxt[0] - cur[0]) * t;
            cl[m][1] = cur[1] + (nxt[1] - cur[1]) * t;
            cl[m][2] = Z_NEAR;
            m++;
        }
    }
    if (m < 3)
        return;
    int16_t xy[16];
    int lo_x = 32767, hi_x = -32768, lo_y = 32767, hi_y = -32768;
    for (int i = 0; i < m; i++) {
        int x, y;
        to_screen(cl[i], &x, &y);
        xy[2 * i] = (int16_t)x; xy[2 * i + 1] = (int16_t)y;
        if (x < lo_x) lo_x = x;
        if (x > hi_x) hi_x = x;
        if (y < lo_y) lo_y = y;
        if (y > hi_y) hi_y = y;
    }
    if (hi_x < 0 || lo_x >= SP_W || hi_y < 0 || lo_y >= SP_H)
        return;
    sp_poly_fill(xy, m, fill);
    if (has_edge)
        for (int i = 0; i < m; i++) {
            int j = (i + 1) % m;
            sp_line(xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], edge);
        }
}

static inline px_t fogc(px_t c, float fog)
{
    return fog >= 1 ? c : sp_mix(G->w->haze, c, (int)(fog * 256.0f));
}

/* a point on a node: `lat` to the right, `up` above the deck */
static inline void at(float *o, const node_t *n, float lat, float up)
{
    o[0] = n->x + n->r[0] * lat + n->u[0] * up;
    o[1] = n->y + n->r[1] * lat + n->u[1] * up;
    o[2] = n->z + n->r[2] * lat + n->u[2] * up;
}

/* ---- the track ------------------------------------------------------------------ */
static void quad3(const float *a, const float *b, const float *c, const float *d, px_t fill)
{
    float q[4][3];
    memcpy(q[0], a, sizeof q[0]); memcpy(q[1], b, sizeof q[0]);
    memcpy(q[2], c, sizeof q[0]); memcpy(q[3], d, sizeof q[0]);
    poly3(q, 4, fill, false, 0);
}

/* a sleek neon overhead checkpoint gate / finish arch */
static void draw_arch(int i, float fog, bool near)
{
    const node_t *a = &G->node[i];
    const world_t *w = G->w;
    bool fin = a->fl & N_FINISH, st = a->fl & N_START;
    float h = fin ? 14.5f : 12.2f;
    const float bh = fin ? 3.5f : st ? 1.8f : 2.8f;
    px_t col = fogc(fin ? C_OPEN : st ? C_START : G->d->rail, fog);
    float aL[3], aR[3], tL[3], tR[3], bL[3], bR[3];
    at(aL, a, -a->hw, 0); at(aR, a, a->hw, 0);
    at(tL, a, -a->hw, h); at(tR, a, a->hw, h);
    at(bL, a, -a->hw, h - bh); at(bR, a, a->hw, h - bh);
    /* inner pillar struts for sharper architectural neon framing */
    if (near) {
        float iL0[3], iL1[3], iR0[3], iR1[3];
        at(iL0, a, -a->hw + 0.9f, 0); at(iL1, a, -a->hw + 0.9f, h - bh);
        at(iR0, a, a->hw - 0.9f, 0);  at(iR1, a, a->hw - 0.9f, h - bh);
        quad3(aL, iL0, iL1, bL, fogc(w->wall[0], fog));
        quad3(iR0, aR, bR, iR1, fogc(w->wall[0], fog));
    }
    int how = near ? L_GLOW : L_PLAIN;
    line3(aL, tL, col, how);
    line3(aR, tR, col, how);
    quad3(tL, tR, bR, bL, fogc(fin ? SP_WHITE : w->wall[1], fog));
    if (fin && near) {                      /* the chequers */
        px_t dark = fogc(RGB(26, 8, 46), fog);
        for (int c = 0; c < 8; c++) {
            float q[4][3];
            float u0 = (float)c / 8.0f, u1 = (float)(c + 1) / 8.0f;
            float v0 = (c & 1) ? 0.5f : 0.0f, v1 = v0 + 0.5f;
            for (int k = 0; k < 3; k++) {
                float dx = tR[k] - tL[k], dy = bL[k] - tL[k];
                q[0][k] = tL[k] + dx * u0 + dy * v0;
                q[1][k] = tL[k] + dx * u1 + dy * v0;
                q[2][k] = tL[k] + dx * u1 + dy * v1;
                q[3][k] = tL[k] + dx * u0 + dy * v1;
            }
            poly3(q, 4, dark, false, 0);
        }
    } else if (!fin) {                      /* double neon stripe along sign board */
        float mL[3], mR[3];
        at(mL, a, -a->hw, h - bh * 0.5f); at(mR, a, a->hw, h - bh * 0.5f);
        line3(mL, mR, fogc(w->kerb[0], fog), near ? L_GLOW : L_PLAIN);
    }
    line3(tL, tR, fogc(SP_WHITE, fog), how);
    line3(bL, bR, col, L_PLAIN);
    if (fin || st)
        line3(aL, aR, col, how);
}

/* what stands at single nodes, under the deck: stilts, the arrows over a gap */
static void draw_under(int i, float fog)
{
    const node_t *a = &G->node[i];
    if (a->fl & GAP) {
        if (i % 3 == 0) {
            float gL[3] = { a->x - a->r[0] * 3.5f, a->y - 1.5f, a->z - a->r[2] * 3.5f };
            float gR[3] = { a->x + a->r[0] * 3.5f, a->y - 1.5f, a->z + a->r[2] * 3.5f };
            float gT[3] = { a->x + a->f[0] * 3.2f, a->y - 1.5f, a->z + a->f[2] * 3.2f };
            px_t c = sp_scale(G->d->boost, (int)(150.0f * fog));
            line3(gL, gT, c, L_ADD);
            line3(gR, gT, c, L_ADD);
        }
    } else if (i % 10 == 0) {
        float pL[3], pR[3];
        at(pL, a, -a->hw * 0.85f, 0);
        at(pR, a, a->hw * 0.85f, 0);
        float fL[3] = { pL[0], 0, pL[2] }, fR[3] = { pR[0], 0, pR[2] }, mL[3] = { pL[0], pL[1] * 0.5f, pL[2] };
        px_t c = fogc(G->w->strut, fog);
        line3(pL, fL, c, L_PLAIN);
        line3(pR, fR, c, L_PLAIN);
        line3(mL, pR, c, L_PLAIN);
    }
}

#define KERB 1.25f
/* the road from node k to node e: asphalt, kerbs, guard walls */
static void draw_deck(int k, int e, int dist, int step, float fog)
{
    const node_t *a = &G->node[k], *b = &G->node[e];
    const diff_t *d = G->d;
    const world_t *w = G->w;
    float q[4][3], dq[4][3];
    at(q[0], a, -a->hw, 0); at(q[1], a, a->hw, 0);
    at(q[2], b, b->hw, 0);  at(q[3], b, -b->hw, 0);
    memcpy(dq, q, sizeof q);
    /* slightly overlap the far edge onto the already-drawn next slab so no
     * 1-pixel seam ever opens up to let the background grid/horizon shine through */
    float ov = (b->fl & GAP) ? 0.0f : 0.45f * (float)step;
    if (ov > 0.0f) {
        for (int j = 0; j < 3; j++) {
            dq[2][j] += b->f[j] * ov;
            dq[3][j] += b->f[j] * ov;
        }
    }
    bool boost = a->fl & BOOST, near = dist < 14, wall = a->fl & WALL;
    int alt = (k / step) & 1;
    px_t deck = fogc(boost ? w->bdeck[alt] : w->deck[alt], fog);
    poly3(dq, 4, deck, false, 0);
    if (near) {
        /* draw kerbs ONLY as narrow side strips (never underneath the road interior) */
        px_t kc = fogc(wall ? w->kerb[alt] : alt ? C_OPEN : C_OPEN2, fog);
        float in[4][3], kl[4][3], kr[4][3];
        at(in[0], a, -a->hw + KERB, 0); at(in[1], a, a->hw - KERB, 0);
        at(in[2], b, b->hw - KERB, 0);  at(in[3], b, -b->hw + KERB, 0);
        for (int j = 0; j < 3; j++) {
            kl[0][j] = q[0][j];  kl[1][j] = in[0][j];
            kl[2][j] = in[3][j] + b->f[j] * ov; kl[3][j] = dq[3][j];
            kr[0][j] = in[1][j]; kr[1][j] = q[1][j];
            kr[2][j] = dq[2][j]; kr[3][j] = in[2][j] + b->f[j] * ov;
        }
        poly3(kl, 4, kc, false, 0);
        poly3(kr, 4, kc, false, 0);
        px_t sh = fogc(wall ? d->rail : C_OPEN, fog);
        line3(in[0], in[3], sh, L_PLAIN);
        line3(in[1], in[2], sh, L_PLAIN);
    } else {
        px_t edge = fogc(wall ? w->kerb[0] : C_OPEN, fog);
        line3(q[0], q[3], edge, L_PLAIN);
        line3(q[1], q[2], edge, L_PLAIN);
    }

    if (wall && (b->fl & WALL)) {           /* the guard walls */
        float aLT[3], aRT[3], bLT[3], bRT[3];
        at(aLT, a, -a->hw, 2.05f); at(aRT, a, a->hw, 2.05f);
        at(bLT, b, -b->hw, 2.05f); at(bRT, b, b->hw, 2.05f);
        if (dist < 26) {
            px_t wc = fogc(w->wall[alt], fog);
            quad3(q[0], q[3], bLT, aLT, wc);
            quad3(q[1], q[2], bRT, aRT, wc);
        }
        px_t top = fogc(d->rail, fog);
        int how = dist < 5 ? L_GLOW : L_PLAIN;
        line3(aLT, bLT, top, how);
        line3(aRT, bRT, top, how);
    }
    if (!alt && !boost) {                   /* the dashes down the middle */
        if (near) {
            float m[4][3];
            at(m[0], a, -0.2f, 0); at(m[1], a, 0.2f, 0);
            at(m[2], b, 0.2f, 0);  at(m[3], b, -0.2f, 0);
            poly3(m, 4, w->dash, false, 0);
        } else {
            float ca[3] = { a->x, a->y, a->z }, cb[3] = { b->x, b->y, b->z };
            line3(ca, cb, fogc(w->dash, fog), L_PLAIN);
        }
    }
    if (boost) {                            /* the arrows of a boost pad, running */
        float pulse = 0.55f + 0.45f * sp_sin(G->global_t * 14 - (float)k * 0.9f);
        float wc = a->hw * 0.52f;
        float t3[3][3];
        at(t3[0], a, -wc, 0);
        at(t3[1], a, wc, 0);
        t3[2][0] = b->x; t3[2][1] = b->y; t3[2][2] = b->z;
        poly3(t3, 3, fogc(sp_mix(w->bdeck[alt], d->boost, (int)(256.0f * pulse)), fog), false, 0);
    }
}

static void draw_track(void)
{
    const node_t *nd = G->node;
    int cur = sp_clampi((int)floorf((float)G->start_idx + G->car.s / SEG_LEN), 0, G->n_node - 1);
    int i_start = cur - DRAW_BEHIND, i_end = cur + DRAW_AHEAD;
    if (i_start < 0) i_start = 0;
    if (i_end > G->n_node - 2) i_end = G->n_node - 2;

    /* from the far end towards the eye; far away, several nodes make one piece */
    for (int i = i_end; i >= i_start;) {
        int dist = i - cur;
        int step = dist >= 44 ? 4 : dist >= 20 ? 2 : 1;
        int a = i - i % step;
        if (a < i_start) a = i_start;
        float fog = dist > 48 ? fmaxf(0.08f, 1 - (float)(dist - 48) / (float)(DRAW_AHEAD - 48)) : 1.0f;
        for (int k = a; k <= i; k++)
            draw_under(k, fog);
        for (int k = a; k <= i;) {
            if (nd[k].fl & GAP) { k++; continue; }
            int e = k + 1;
            while (e <= i && !(nd[e].fl & GAP))
                e++;
            draw_deck(k, e, dist, step, fog);
            k = e;
        }
        for (int k = a; k <= i; k++)
            if (!(nd[k].fl & GAP) && (nd[k].fl & (N_START | N_ARCH)))
                draw_arch(k, fog, dist < 24);
        i = a - 1;
    }
}

/* ---- the glider ------------------------------------------------------------------ */
static const float CAR_P[25][3] = {
    { -0.84f, 0.28f, 4.25f }, { 0.84f, 0.28f, 4.25f },      /*  0 the two prongs of the bow */
    { 0, 0.36f, 2.05f },                                    /*  2 the notch between them */
    { -0.46f, 0.34f, 2.35f }, { 0.46f, 0.34f, 2.35f },      /*  3 */
    { -1.38f, 0.44f, 1.25f }, { 1.38f, 0.44f, 1.25f },      /*  5 shoulders */
    { -0.78f, -0.02f, 1.65f }, { 0.78f, -0.02f, 1.65f },    /*  7 keels */
    { 0, 0.78f, 1.55f }, { 0, 1.24f, -0.18f },              /*  9 canopy front, top */
    { -0.68f, 0.82f, -0.22f }, { 0.68f, 0.82f, -0.22f },    /* 11 canopy sides */
    { 0, 0.96f, -2.52f },                                   /* 13 end of the spine */
    { -1.12f, 0.74f, -2.58f }, { 1.12f, 0.74f, -2.58f },    /* 14 engine */
    { -0.96f, 0.10f, -2.48f }, { 0.96f, 0.10f, -2.48f },    /* 16 belly */
    { -2.32f, 0.38f, -0.78f }, { 2.32f, 0.38f, -0.78f },    /* 18 wings */
    { -2.82f, 0.46f, -2.35f }, { 2.82f, 0.46f, -2.35f },    /* 20 wing tips */
    { -3.04f, 1.28f, -2.74f }, { 3.04f, 1.28f, -2.74f },    /* 22 fins */
    { 0, 1.42f, -2.42f },                                   /* 24 the fin on the spine */
};

static void car_poly(int n, int a, int b, int c, int d, px_t fill, px_t edge)
{
    float w[4][3];
    const int idx[4] = { a, b, c, d };
    for (int i = 0; i < n; i++)
        memcpy(w[i], G->cp3[idx[i]], sizeof w[i]);
    poly3(w, n, fill, edge != 0, edge);
}

static void car_line(int a, int b, px_t c)
{
    line3(G->cp3[a], G->cp3[b], c, L_PLAIN);
}

/* Sleek OutRun cyber-coupe / vector interceptor palette */
#define C_BODY   RGB(244, 238, 255)
#define C_SHADE  RGB(168, 152, 212)
#define C_UNDER  RGB(86, 68, 142)
#define C_INK    RGB(26, 10, 50)
#define C_WING   RGB(255, 58, 166)
#define C_WING2  RGB(186, 26, 124)
#define C_FIN    RGB(44, 236, 232)
#define C_GLASS  RGB(22, 18, 76)
#define C_GLASS2 RGB(74, 108, 206)
#define C_TAIL   RGB(255, 36, 74)

static void draw_glider(void)
{
    const diff_t *d = G->d;
    pt_t nd;
    sample(G->car.s, &nd);
    float wx = nd.x + nd.r[0] * G->car.lat, wy = G->car.y, wz = nd.z + nd.r[2] * G->car.lat;
    bool boosting = G->car.boosting > 0;
    bool braking = G->car.drifting || G->brake;

    /* yaw about the track's up, pitch about the right, roll about forward */
    float cy = sp_cos(G->car.yaw_off), sy = sp_sin(G->car.yaw_off);
    float dp = G->car.pitch - nd.pitch;
    float cp = sp_cos(dp), sp = sp_sin(dp);
    float cr = sp_cos(G->car.roll), sr = sp_sin(G->car.roll);
    float f[3], r0[3], u0[3], r[3], u[3];
    for (int k = 0; k < 3; k++) {
        float f0 = nd.f[k] * cy + nd.r[k] * sy;
        r0[k] = nd.r[k] * cy - nd.f[k] * sy;
        f[k] = f0 * cp + nd.u[k] * sp;
        u0[k] = nd.u[k] * cp - f0 * sp;
        r[k] = r0[k] * cr + u0[k] * sr;
        u[k] = u0[k] * cr - r0[k] * sr;
    }
    const float w[3] = { wx, wy, wz };

    /* soft elliptical ground shadow + subtle neon underglow on the asphalt */
    if (!G->car.airborne) {
        float gpos[3] = { w[0] + u0[0] * 0.12f, w[1] + u0[1] * 0.12f, w[2] + u0[2] * 0.12f };
        float gc[3];
        to_cam(gpos, gc);
        if (gc[2] >= Z_NEAR) {
            int sx, sy_s;
            to_screen(gc, &sx, &sy_s);
            float sc = G->cb.focal / gc[2];
            int rx = sp_clampi((int)(3.0f * sc), 6, 46);
            int ry = sp_clampi((int)(0.85f * sc), 2, 14);
            sp_shadow_ellipse(sx, sy_s + 2, rx, ry, 118);
            sp_ellipse_add(sx, sy_s + 1, rx * 7 / 10, ry * 2 / 3 > 1 ? ry * 2 / 3 : 1,
                           boosting ? RGB(36, 26, 8) : RGB(24, 6, 30));
        }
    }

    float hover = 0.78f + sp_sin(G->global_t * 6.5f) * 0.11f;
    float ab = braking ? 0.55f : 0.08f;
    float thrust = boosting ? 1.55f : fmaxf(0.18f, G->car.speed / d->max_speed);
    float flame = (1.1f + thrust * 2.9f) * (0.86f + sp_rndf() * 0.28f);
#define P(i, lx, ly, lz) do { for (int k_ = 0; k_ < 3; k_++) \
        G->cp3[i][k_] = w[k_] + r[k_] * (lx) + u[k_] * ((ly) + hover) + f[k_] * (lz); } while (0)
    for (int i = 0; i < 25; i++)
        P(i, CAR_P[i][0], CAR_P[i][1], CAR_P[i][2]);
    for (int s = 0; s < 2; s++) {
        float m = s ? 1.0f : -1.0f;
        int o = 25 + s * 4;                 /* rear spoiler / airbrake flaps */
        P(o, m * 1.18f, 0.72f, -2.25f);
        P(o + 1, m * 2.22f, 0.56f, -2.35f);
        P(o + 2, m * 2.28f, 0.56f + ab, -2.72f);
        P(o + 3, m * 1.20f, 0.72f + ab, -2.65f);
        float sx = m * 0.58f;
        o = 33 + s * 8;                     /* twin nozzles and afterburner flame */
        P(o, sx, 0.60f, -2.62f);
        P(o + 1, sx, 0.20f, -2.62f);
        P(o + 2, sx - 0.34f, 0.40f, -2.62f);
        P(o + 3, sx + 0.34f, 0.40f, -2.62f);
        P(o + 4, sx, 0.40f, -2.62f - flame);
        P(o + 5, sx, 0.40f, -2.62f - flame * 0.62f);
        P(o + 6, sx - 0.16f, 0.40f, -2.64f);
        P(o + 7, sx + 0.16f, 0.40f, -2.64f);
    }
#undef P

    /* banked lean shading: sunlit outer flank brightens as the coupe banks */
    px_t left_deck  = G->car.roll > 0.08f ? C_BODY : C_SHADE;
    px_t right_deck = G->car.roll < -0.08f ? C_SHADE : C_BODY;

    car_poly(4, 0, 3, 5, 7, C_UNDER, C_INK);            /* sculpted nose flanks */
    car_poly(4, 1, 4, 6, 8, C_UNDER, C_INK);
    car_poly(4, 0, 5, 11, 3, C_BODY, C_INK);            /* wedge hood */
    car_poly(4, 1, 6, 12, 4, C_BODY, C_INK);
    car_poly(4, 3, 2, 4, 9, C_SHADE, C_INK);
    car_poly(4, 5, 18, 20, 14, C_WING, C_INK);          /* wide swept fenders */
    car_poly(4, 6, 19, 21, 15, C_WING, C_INK);
    car_poly(3, 18, 20, 22, 0, C_FIN, C_INK);           /* cyan winglets */
    car_poly(3, 19, 21, 23, 0, C_FIN, C_INK);
    car_line(5, 18, SP_WHITE);
    car_line(6, 19, SP_WHITE);
    car_poly(3, 9, 11, 10, 0, C_GLASS, C_GLASS2);       /* dark tinted coupe canopy */
    car_poly(3, 9, 12, 10, 0, C_GLASS2, SP_WHITE);
    car_poly(4, 10, 11, 14, 13, left_deck, C_INK);      /* sloping rear fastback deck */
    car_poly(4, 10, 12, 15, 13, right_deck, C_INK);

    /* OutRun rear deck louvers across the sloping fastback */
    for (int lv = 1; lv <= 3; lv++) {
        float t = (float)lv * 0.24f;
        float la[3], lb[3];
        for (int k = 0; k < 3; k++) {
            la[k] = G->cp3[11][k] + (G->cp3[14][k] - G->cp3[11][k]) * t;
            lb[k] = G->cp3[12][k] + (G->cp3[15][k] - G->cp3[12][k]) * t;
        }
        line3(la, lb, C_INK, L_PLAIN);
    }

    car_poly(3, 10, 24, 13, 0, C_FIN, C_INK);           /* central aero fin */
    car_poly(4, 14, 15, 17, 16, C_INK, C_UNDER);        /* rear fascia */

    /* glowing full-width crimson OutRun tail-light bar + soft additive bloom */
    {
        float tl[3], tr[3], tm[3], tc[3];
        for (int k = 0; k < 3; k++) {
            tl[k] = G->cp3[14][k] * 0.72f + G->cp3[16][k] * 0.28f;
            tr[k] = G->cp3[15][k] * 0.72f + G->cp3[17][k] * 0.28f;
            tm[k] = (tl[k] + tr[k]) * 0.5f;
        }
        line3(tl, tr, braking ? SP_WHITE : C_TAIL, L_GLOW);
        to_cam(tm, tc);
        if (tc[2] >= Z_NEAR) {
            int tx, ty;
            to_screen(tc, &tx, &ty);
            int brx = sp_clampi((int)(1.5f * G->cb.focal / tc[2]), 5, 22);
            sp_ellipse_add(tx, ty, brx, brx / 3 > 2 ? brx / 3 : 2,
                           braking ? RGB(110, 22, 32) : RGB(64, 10, 22));
        }
    }

    px_t abf = braking ? SP_RED : C_WING2, abc = braking ? SP_WHITE : C_INK;
    car_poly(4, 25, 26, 27, 28, abf, abc);
    car_poly(4, 29, 30, 31, 32, abf, abc);

    px_t jet = boosting ? d->boost : RGB(255, 150, 40);
    for (int s = 0; s < 2; s++) {
        int o = 33 + s * 8;
        car_poly(4, o, o + 3, o + 1, o + 2, jet, SP_WHITE);
        car_poly(3, o + 2, o + 3, o + 4, 0, sp_scale(jet, 200), 0);
        car_poly(3, o, o + 1, o + 4, 0, sp_scale(jet, 200), 0);
        car_poly(3, o + 6, o + 7, o + 5, 0, SP_WHITE, 0);
        float jc[3];
        to_cam(G->cp3[o + 5], jc);
        if (jc[2] >= Z_NEAR) {
            int jx, jy;
            to_screen(jc, &jx, &jy);
            sp_ellipse_add(jx, jy, boosting ? 7 : 4, boosting ? 5 : 3,
                           boosting ? RGB(60, 48, 12) : RGB(44, 22, 6));
        }
    }
}

/* ---- the sky --------------------------------------------------------------------- */
/* Horizontal-sliced 80s retro sun with soft atmospheric bloom (`sp_ellipse_add`) */
static void draw_sun(int cx, int cy, int r, int clip, float t, const world_t *w)
{
    /* soft atmospheric bloom behind the sun */
    sp_ellipse_add(cx, cy, r + r / 4, r + r / 5, sp_scale(w->bloom, 150));

    int scroll = (int)(t * 3.5f);
    for (int dy = -r; dy <= r; dy++) {
        int y = cy + dy;
        if (y >= clip)
            break;
        int s = dy + r / 3;
        if (s >= 0 && (s + scroll) % 8 < 2 + s * 3 / r)
            continue;
        int half = (int)sqrtf((float)(r * r - dy * dy));
        sp_fill(cx - half, y, 2 * half + 1, 1, sp_mix(w->sun[0], w->sun[1], (dy + r) * 256 / (2 * r)));
    }
}

/* refined curved silhouette palm tree with graceful arched fronds */
static void draw_palm(int x, int base, int h, int lean, px_t c, px_t rim)
{
    int tx = x + lean, ty = base - h;
    int m1x = x + lean / 6, m1y = base - h / 3;
    int m2x = x + lean * 5 / 9, m2y = base - h * 2 / 3;
    /* smoothly tapered curved trunk in 3 segments */
    sp_tri(x - 2, base, x + 2, base, m1x + 1, m1y, c);
    sp_tri(x - 2, base, m1x - 2, m1y, m1x + 1, m1y, c);
    sp_tri(m1x - 2, m1y, m1x + 1, m1y, m2x + 1, m2y, c);
    sp_tri(m1x - 2, m1y, m2x - 1, m2y, m2x + 1, m2y, c);
    sp_tri(m2x - 1, m2y, m2x + 1, m2y, tx, ty, c);
    /* subtle sunset rim-light along trunk curve */
    sp_line(x + 2, base, m1x + 1, m1y, rim);
    sp_line(m1x + 1, m1y, m2x + 1, m2y, rim);
    /* 7 arched sweeping palm fronds (two segments each for graceful droop) */
    static const int8_t FR[7][4] = {
        { -9, -7, -18, 2 }, { -8, -2, -15, 10 }, { -6, -11, -13, -9 }, { 1, -12, 4, -15 },
        { 7, -10, 14, -8 }, { 9, -6, 18, 3 }, { 7, -1, 14, 11 },
    };
    for (int i = 0; i < 7; i++) {
        int bx = tx + FR[i][0] * h / 32, by = ty + FR[i][1] * h / 32;
        int ex = tx + FR[i][2] * h / 32, ey = ty + FR[i][3] * h / 32;
        sp_tri(tx, ty - 1, bx, by - 2, ex, ey, c);
        sp_tri(tx, ty + 1, bx, by + 1, ex, ey, c);
        if (i == 2 || i == 3 || i == 4)
            sp_line(tx, ty - 1, bx, by - 2, rim);
    }
    sp_disc(tx, ty, 2, c);
}

#define RIDGE_N 90
#define PX_RAD  133.0f
static int ridge_h(int k, bool far)
{
    k = ((k % RIDGE_N) + RIDGE_N) % RIDGE_N;
    float a = (float)k * (SP_TAU / RIDGE_N);
    if (far)
        return 14 + (int)(fabsf(sp_sin(a * 3 + 2.0f)) * 28) + (int)(sp_hash((uint32_t)k + 77u) % 6u);
    return (int)(fabsf(sp_sin(a * 4)) * 24 + fabsf(sp_sin(a * 9 + 1.4f)) * 13) + (int)(sp_hash((uint32_t)k) % 7u);
}

static void ridge_piece(int x0, int h0, int x1, int h1, int hy, px_t c)
{
    int16_t q[8] = { (int16_t)x0, (int16_t)(hy - h0), (int16_t)x1, (int16_t)(hy - h1),
                     (int16_t)x1, (int16_t)(hy + 1), (int16_t)x0, (int16_t)(hy + 1) };
    sp_poly_fill(q, 4, c);
}

static void draw_sky(void)
{
    const world_t *w = G->w;
    float yaw = atan2f(G->cb.f[0], G->cb.f[2]);
    int hy = CY + (int)(G->cb.f[1] * G->cb.focal * 0.78f);

    /* silky 3-band 80s sunset sky gradient via sp_vgrad */
    if (hy > 0) {
        int b1 = hy * 38 / 100;
        int b2 = hy * 74 / 100;
        sp_vgrad(0, 0, SP_W, b1, w->sky[0], w->sky[1]);
        sp_vgrad(0, b1, SP_W, b2 - b1, w->sky[1], w->sky[2]);
        sp_vgrad(0, b2, SP_W, hy - b2, w->sky[2], w->sky[3]);
    }
    /* twinkling upper-sky stars */
    int yaw_px = (int)(yaw * PX_RAD);
    for (int i = 0; i < w->stars; i++) {
        uint32_t h = sp_hash((uint32_t)i * 7919u + 1u);
        int x = ((int)(h % 836u) - yaw_px) % 836;
        if (x < 0) x += 836;
        int y = 34 + (int)((h >> 10) % 92u);
        if (x < SP_W && y < hy - 14) {
            int tw = (int)(110.0f + 140.0f * (0.5f + 0.5f * sp_sin(G->global_t * (2.0f + (float)(i & 3) * 0.7f) + (float)i)));
            px_t sc = sp_scale((i & 7) == 0 ? RGB(255, 220, 255) : SP_WHITE, tw);
            sp_px_add(x, y, sc);
            if ((i & 15) == 0 && tw > 180) {
                sp_px_add(x - 1, y, sp_scale(sc, 90));
                sp_px_add(x + 1, y, sp_scale(sc, 90));
                sp_px_add(x, y - 1, sp_scale(sc, 90));
                sp_px_add(x, y + 1, sp_scale(sc, 90));
            }
        }
    }

    /* retro sliced sun with atmospheric bloom */
    int sx = CX - (int)(sp_sin(yaw) * 96.0f);
    draw_sun(sx, hy - 22, 46, hy, G->global_t, w);

    /* two mountain ranges with glowing magenta/cyan ridge rim-lights */
    const float da = SP_TAU / RIDGE_N;
    int k0 = (int)floorf((yaw - 0.95f) / da);
    k0 -= k0 & 1;
    px_t far_rim = sp_mix(w->far, w->rim, 90);
    for (int k = k0; k < k0 + 30; k += 2) {
        int x0 = CX + (int)(((float)k * da - yaw) * PX_RAD), x1 = CX + (int)(((float)(k + 2) * da - yaw) * PX_RAD);
        int h0 = ridge_h(k, true), h1 = ridge_h(k + 2, true);
        ridge_piece(x0, h0, x1, h1, hy, w->far);
        sp_line(x0, hy - h0, x1, hy - h1, far_rim);
    }
    px_t rim = sp_mix(w->ridge, w->rim, 200);
    for (int k = k0; k < k0 + 30; k++) {
        int x0 = CX + (int)(((float)k * da - yaw) * PX_RAD), x1 = CX + (int)(((float)(k + 1) * da - yaw) * PX_RAD);
        int h0 = ridge_h(k, false), h1 = ridge_h(k + 1, false);
        ridge_piece(x0, h0, x1, h1, hy, w->ridge);
        sp_line(x0, hy - h0, x1, hy - h1, rim);
    }
    px_t palm_rim = sp_mix(w->strut, w->rim, 110);
    for (int i = 0; i < 9; i++) {
        uint32_t h = sp_hash((uint32_t)i + 300u);
        float a = (float)i * (SP_TAU / 9.0f) + (float)(h % 40u) * 0.01f - yaw;
        while (a > SP_PI) a -= SP_TAU;
        while (a < -SP_PI) a += SP_TAU;
        int x = CX + (int)(a * PX_RAD);
        if (x > -30 && x < SP_W + 30)
            draw_palm(x, hy + 1, 30 + (int)((h >> 8) % 18u), (int)((h >> 16) % 15u) - 7, w->strut, palm_rim);
    }

    if (hy < SP_H) {
        int y0 = hy < 0 ? 0 : hy;
        sp_vgrad(0, y0, SP_W, SP_H - y0, w->gnd[0], w->gnd[1]);
        sp_fill_add(0, hy - 1, SP_W, 1, sp_scale(w->line, 80));
        sp_fill(0, hy, SP_W, 1, w->line);
        sp_fill_add(0, hy + 1, SP_W, 3, sp_scale(w->line, 70));
        /* shimmering sun reflection on the synthwave horizon plain */
        for (int j = 0; j < 6; j++) {
            int hw = 42 - j * 6;
            sp_fill_add(sx - hw, hy + 4 + j * 5 + j * j / 2, 2 * hw, 2, sp_scale(w->sun[1], 115 - j * 15));
        }
    }

    /* crisp glowing perspective synthwave grid beside the highway */
    const float span = 240, stp = 40;
    float gx0 = floorf(G->cb.p[0] / stp) * stp, gz0 = floorf(G->cb.p[2] / stp) * stp;
    for (float g = -span; g <= span; g += stp) {
        float a[3] = { gx0 + g, 0, gz0 - span }, b[3] = { gx0 + g, 0, gz0 + span };
        line3(a, b, w->grid, L_ADD);
        float c[3] = { gx0 - span, 0, gz0 + g }, e[3] = { gx0 + span, 0, gz0 + g };
        line3(c, e, w->grid, L_ADD);
    }
}

static void draw_fx(void)
{
    for (int i = 1; i < G->n_trail; i++) {
        const trail_t *t0 = &G->trail[i - 1], *t1 = &G->trail[i];
        float dx = t1->l[0] - t0->l[0], dz = t1->l[2] - t0->l[2];
        if (dx * dx + dz * dz > 144)
            continue;
        px_t c = sp_scale(t1->col, (int)(t1->life / TRAIL_LIFE * 184.0f));
        line3(t0->l, t1->l, c, L_ADD);
        line3(t0->r, t1->r, c, L_ADD);
    }
}

static void draw_sparks(void)
{
    for (int i = 0; i < G->n_spark; i++) {
        const spark_t *s = &G->spark[i];
        float a[3] = { s->x, s->y, s->z };
        float b[3] = { s->x - s->vx * 0.04f, s->y - s->vy * 0.04f, s->z - s->vz * 0.04f };
        line3(a, b, sp_scale(s->col, (int)(s->life / s->max * 256.0f)), L_ADD);
    }
    /* lines rushing past at the edge of sight, at full speed and on a boost */
    float sr = G->car.speed / G->d->max_speed;
    if (G->state == ST_RACE && (G->car.boosting > 0 || sr > 0.94f)) {
        bool boost = G->car.boosting > 0;
        float inten = boost ? 0.55f : (sr - 0.94f) / 0.06f * 0.25f;
        if (inten > 0.55f) inten = 0.55f;
        px_t col = boost ? G->d->boost : sp_th.bright;
        for (int k = 0; k < 14; k++) {
            float ang = (float)k / 14.0f * SP_TAU + sp_sin(G->global_t * 2 + (float)k) * 0.08f;
            float r0 = 240.0f * (0.34f + fmodf(G->global_t * 2.4f + (float)k * 0.37f, 0.26f));
            float r1 = r0 + 37 + (boost ? 33.0f : 0.0f);
            float ca = sp_cos(ang), sa = sp_sin(ang);
            float al = inten * (0.4f + 0.6f * (float)((k * 37) % 10) / 10.0f);
            sp_line_add(CX + (int)(ca * r0), 140 + (int)(sa * r0), CX + (int)(ca * r1), 140 + (int)(sa * r1),
                        sp_scale(col, (int)(al * 256.0f)));
        }
    }
}

#define MAP_X 175
#define MAP_Y 211
static void draw_map(void)
{
    sp_dim_rect(MAP_X - 3, MAP_Y - 3, 54, 54, 72);
    sp_rrect_frame(MAP_X - 4, MAP_Y - 4, 56, 56, 3, sp_th.accent);
    sp_rrect_frame(MAP_X - 3, MAP_Y - 3, 54, 54, 2, sp_th.dim);
    float sc = G->map_scale;
#define MX(wx) (MAP_X + (int)((wx) * sc + G->map_ox))
#define MY(wz) (MAP_Y + 48 - (int)((wz) * sc + G->map_oz))
    for (int i = G->start_idx; i < G->n_node - 10; i++) {
        const node_t *n = &G->node[i];
        if (!(n->fl & GAP))
            sp_px(MX(n->x), MY(n->z), (n->fl & BOOST) ? G->d->boost : sp_th.bright);
    }
    for (int i = 0; i < G->n_cp; i++) {
        const node_t *n = &G->node[G->cps[i].node];
        if (G->cps[i].fin)
            sp_fill(MX(n->x) - 1, MY(n->z) - 1, 3, 3, C_OPEN);
        else
            sp_fill(MX(n->x) - 1, MY(n->z) - 1, 2, 2, i < G->car.cp_index ? sp_th.dim : G->d->rail);
    }
    pt_t p;
    sample(G->car.s, &p);
    int x = MX(p.x), y = MY(p.z);
    sp_disc_add(x, y, 4, RGB(70, 14, 46));
    sp_frame(x - 2, y - 2, 5, 5, C_WING);
    sp_fill(x - 1, y - 1, 3, 3, SP_WHITE);
#undef MX
#undef MY
}

static const char *const MEDAL[6] = { "BRONZE MEDAL", "SILVER MEDAL", "GOLD MEDAL", "SUN MEDAL", "FINISHED", "NOT FINISHED" };

static const char *commas(int32_t v)
{
    return v >= 1000 ? sp_fmt("%d,%03d", (int)(v / 1000), (int)(v % 1000)) : sp_fmt("%d", (int)v);
}

static void draw(void)
{
    if (!G) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    const diff_t *d = G->d;
    cam_basis();
    draw_sky();
    draw_track();
    draw_fx();
    draw_glider();
    draw_sparks();

    /* the head-up display */
    int ms = G->state == ST_FINISH ? G->last_ms : (int)(G->race_t * 1000.0f);
    sp_hud_row("TIME", sp_fmt("%02d.%03d", ms / 1000, ms % 1000),
               "GATE", sp_fmt("%d / %d", G->car.cp_index, G->n_cp),
               "CUP", commas(G->cup));
    if (G->over)
        return;
    draw_map();

    sp_dim_rect(14, 222, 98, 44, 72);
    sp_rrect_frame(13, 221, 100, 46, 3, sp_th.accent);
    sp_rrect_frame(14, 222, 98, 44, 2, sp_th.dim);
    int kmh = (int)(G->car.speed * SPEED_TO_KMH + 0.5f);
    int x = sp_text(SP_F_L, 19, 224, sp_fmt("%d", kmh), SP_WHITE);
    sp_text(SP_F_S, x + 4, 233, "KM/H", SP_MUTED);
    bool boosting = G->car.boosting > 0;
    sp_bar(19, 247, 86, 4, G->car.speed / d->boost_max, boosting ? d->boost : sp_th.accent);
    const char *st = G->state == ST_COUNT ? "ENGINE ON" : G->state == ST_FINISH ? "FINISHED"
                   : boosting ? "AFTERBURNER" : G->car.airborne ? "AIR TIME"
                   : G->car.drifting ? "POWER SLIDE" : "CRUISING";
    sp_text(SP_F_S, 19, 254, st, boosting ? d->boost : sp_th.bright);

    if (G->state == ST_COUNT) {
        sp_banner(CX, 50, sp_fmt("%d/3  %s", G->trk + 1, G->def->name), sp_th.bright);
        int g10 = G->def->medal[2] / 10;
        sp_panel(CX - 50, 76, 100, 50, sp_th.accent);
        sp_text_c(SP_F_S, CX + 3, 79, sp_fmt("GOLD  %d.%02ds", g10 / 100, g10 % 100), SP_GOLD);
        int num = sp_clampi((int)ceilf(G->count_t * 1.7f), 1, 3);
        sp_text_c(SP_F_N, CX, 93, sp_fmt("%d", num), SP_WHITE);
    } else if (G->go_t > 0)
        sp_banner(CX, 92, "GO!", SP_WHITE);
    else if (G->state == ST_RACE && G->split_t > 0)
        sp_banner(CX, 50, G->split, sp_th.bright);

    if (G->state == ST_FINISH && G->fin_t > 0.15f) {
        static const px_t mcol[6] = { RGB(205, 127, 50), RGB(200, 210, 225), SP_GOLD, RGB(255, 150, 60), SP_MUTED, SP_RED };
        sp_panel(22, 44, 184, 88, sp_th.accent);
        sp_text_c(SP_F_L, CX + 6, 47, G->medal == 5 ? "TIME UP" : "FINISH!", sp_th.bright);
        sp_text_c(SP_F_N, CX + 4, 66, sp_fmt("%d.%03ds", G->last_ms / 1000, G->last_ms % 1000), SP_WHITE);
        sp_text_c(SP_F_M, CX + 2, 97, MEDAL[G->medal], mcol[G->medal]);
        sp_text_c(SP_F_S, CX, 116, sp_fmt("%s   +%s PTS", G->def->name, commas(G->last_pts)), SP_TEXT);
    }
}

static int32_t score(void) { return G ? G->cup : 0; }
static const char *verdict(void) { return G && G->n_fin < 3 ? "SUN HAS SET" : "SUNSET CUP!"; }

static const sp_pal_t pal[3] = {            /* sunset, dusk, midnight */
    /* accent            bright             bg              bg2 */
    { { 255, 70, 170 },  { 255, 220, 180 }, { 20, 6, 36 },  { 60, 16, 72 } },
    { { 50, 226, 220 },  { 200, 250, 255 }, { 8, 8, 40 },   { 34, 22, 84 } },
    { { 170, 100, 255 }, { 226, 210, 255 }, { 2, 3, 18 },   { 20, 16, 60 } },
};

/* which of the three moods the frame has set: the card has no mode of its own */
static const world_t *mood(void)
{
    for (int m = 0; m < 3; m++)
        if (sp_th.accent == RGB(pal[m].accent[0], pal[m].accent[1], pal[m].accent[2]))
            return &WORLD[m];
    return &WORLD[0];
}

/* the card in the launcher: silky 80s OutRun sunset sky, sliced sun with bloom,
 * rim-lit mountains, curved palms, synthwave grid, and cyber-coupe interceptor */
static void icon(int cx, int cy, float t)
{
    const world_t *w = mood();
    int hy = cy + 4, by = cy + 50, top = cy - 50;
    int b1 = top + (hy - top) * 38 / 100;
    int b2 = top + (hy - top) * 74 / 100;
    sp_vgrad(cx - 100, top, 200, b1 - top, w->sky[0], w->sky[1]);
    sp_vgrad(cx - 100, b1, 200, b2 - b1, w->sky[1], w->sky[2]);
    sp_vgrad(cx - 100, b2, 200, hy - b2, w->sky[2], w->sky[3]);
    /* twinkling upper-sky stars */
    for (int i = 0; i < 12; i++) {
        uint32_t h = sp_hash((uint32_t)i * 7919u + 7u);
        int sx = cx - 94 + (int)(h % 188u);
        int sy = top + 3 + (int)((h >> 8) % 24u);
        int tw = (int)(110.0f + 130.0f * (0.5f + 0.5f * sp_sin(t * 2.5f + (float)i)));
        sp_px_add(sx, sy, sp_scale(SP_WHITE, tw));
    }
    draw_sun(cx, hy - 14, 32, hy, t, w);
    static const int8_t RG[11] = { 6, 20, 9, 26, 12, 4, 3, 18, 8, 24, 10 };
    px_t rim = sp_mix(w->ridge, w->rim, 185);
    for (int i = 0; i < 10; i++) {
        ridge_piece(cx - 100 + i * 20, RG[i], cx - 80 + i * 20, RG[i + 1], hy, w->ridge);
        sp_line(cx - 100 + i * 20, hy - RG[i], cx - 80 + i * 20, hy - RG[i + 1], rim);
    }
    sp_vgrad(cx - 100, hy, 200, by - hy, w->gnd[0], w->gnd[1]);
    sp_fill(cx - 100, hy, 200, 1, w->line);
    sp_fill_add(cx - 100, hy + 1, 200, 2, sp_scale(w->line, 70));

    /* subtle perspective synthwave grid beside the highway */
    int vx = cx + (int)(sp_sin(t * 0.7f) * 20);
    float run = fmodf(t * 1.6f, 1.0f);
    for (int k = -4; k <= 4; k++) {
        if (k == 0) continue;
        sp_line_add(vx + k * 4, hy + 1, cx + k * 42, by, sp_scale(w->grid, 130));
    }
    for (int k = 1; k <= 6; k++) {
        float p = ((float)k - 1.0f + run) / 6.0f;
        int gy = hy + 1 + (int)((float)(by - hy - 1) * p * p);
        sp_fill_add(cx - 100, gy, 200, 1, sp_scale(w->grid, 120));
    }

    /* the highway: shaded asphalt, neon kerbs, glowing center speed-stripes */
    int py = hy + 1, pl = vx - 2, pr = vx + 2, pm = vx;
    for (int k = 0; k <= 9; k++) {
        float p = ((float)k + run) / 9.0f;
        if (p > 1) p = 1;
        p *= p;
        int y = hy + 1 + (int)((float)(by - hy - 1) * p);
        int xm = vx + (int)((float)(cx - vx) * p), hw = 2 + (int)(64.0f * p);
        int alt = (k + (int)(t * 1.6f)) & 1;
        if (y > py) {
            int16_t q[8] = { (int16_t)pl, (int16_t)py, (int16_t)pr, (int16_t)py, (int16_t)(xm + hw), (int16_t)y, (int16_t)(xm - hw), (int16_t)y };
            sp_poly_fill(q, 4, w->kerb[alt]);
            int k0 = (pr - pl) / 9, k1 = hw * 2 / 9;
            int16_t r[8] = { (int16_t)(pl + k0), (int16_t)py, (int16_t)(pr - k0), (int16_t)py,
                             (int16_t)(xm + hw - k1), (int16_t)y, (int16_t)(xm - hw + k1), (int16_t)y };
            sp_poly_fill(r, 4, w->deck[alt]);
            if (!alt) {
                int16_t m[8] = { (int16_t)pm, (int16_t)py, (int16_t)(pm + 1), (int16_t)py,
                                 (int16_t)(xm + 1 + hw / 24), (int16_t)y, (int16_t)(xm - hw / 24), (int16_t)y };
                sp_poly_fill(m, 4, w->dash);
            }
        }
        py = y; pl = xm - hw; pr = xm + hw; pm = xm;
    }
    px_t palm_rim = sp_mix(w->strut, w->rim, 120);
    draw_palm(cx - 78, hy + 20, 44, 8, w->strut, palm_rim);
    draw_palm(cx + 82, hy + 14, 38, -7, w->strut, palm_rim);

    /* sleek OutRun cyber-coupe from behind: shadow, louvers, crimson tail-light bar + bloom */
    int gx = cx + (int)(sp_sin(t * 1.3f) * 9), gy = cy + 32 + (int)(sp_sin(t * 6.5f) * 1.2f);
    sp_shadow_ellipse(gx, gy + 10, 20, 3, 120);
    sp_ellipse_add(gx, gy + 9, 14, 2, RGB(34, 8, 42));
    sp_tri(gx - 5, gy + 1, gx - 24, gy + 4, gx - 6, gy + 6, C_WING);
    sp_tri(gx + 5, gy + 1, gx + 24, gy + 4, gx + 6, gy + 6, C_WING);
    sp_tri(gx - 24, gy + 4, gx - 26, gy - 5, gx - 19, gy + 4, C_FIN);
    sp_tri(gx + 24, gy + 4, gx + 26, gy - 5, gx + 19, gy + 4, C_FIN);
    sp_tri(gx, gy - 8, gx + 10, gy + 5, gx - 10, gy + 5, C_BODY);
    sp_tri(gx, gy - 6, gx + 5, gy, gx - 5, gy, C_GLASS);
    /* shaded rear deck louvers */
    sp_fill(gx - 6, gy + 1, 13, 1, C_INK);
    sp_fill(gx - 7, gy + 3, 15, 1, C_INK);
    sp_fill(gx - 10, gy + 5, 21, 3, C_INK);
    /* glowing crimson tail-light bar + additive bloom */
    sp_ellipse_add(gx, gy + 6, 13, 3, RGB(88, 12, 26));
    sp_fill(gx - 9, gy + 6, 19, 1, C_TAIL);
    sp_fill(gx - 5, gy + 6, 11, 1, SP_WHITE);
    int fl = 2 + (int)(sp_rndf() * 4);
    sp_fill(gx - 7, gy + 8, 4, fl, RGB(255, 170, 50));
    sp_fill(gx + 4, gy + 8, 4, fl, RGB(255, 170, 50));
}

/* Parade mascot: sleek low-slung OutRun cyber-coupe gliding right with neon
 * magenta/cyan underglow, rear spoiler, louvers, and crimson tail-light. No sp_th. */
static void mascot(int x, int y, float t)
{
    int gy = y - 10 + (int)(sp_sin(t * 7.0f) * 1.2f);
    /* neon underglow beneath chassis */
    sp_ellipse_add(x, y - 1, 19, 3, RGB(70, 14, 72));
    sp_ellipse_add(x, y - 1, 11, 2, RGB(18, 60, 74));
    /* trailing cyan/magenta exhaust streaks */
    for (int k = 0; k < 3; k++) {
        int ex = x - 18 - (int)fmodf(t * 28.0f + (float)k * 7.0f, 14.0f);
        sp_fill_add(ex, gy + 2 + (k - 1) * 2, 5, 1, (k & 1) ? C_FIN : C_WING);
    }
    /* low-slung wedge cyber-coupe profile facing right */
    int16_t body[12] = {
        (int16_t)(x - 16), (int16_t)(gy + 5),
        (int16_t)(x + 17), (int16_t)(gy + 5),
        (int16_t)(x + 19), (int16_t)(gy + 2),
        (int16_t)(x + 8),  (int16_t)(gy - 1),
        (int16_t)(x - 4),  (int16_t)(gy - 6),
        (int16_t)(x - 15), (int16_t)(gy - 2),
    };
    sp_poly_fill(body, 6, C_BODY);
    /* pink side skirt stripe */
    sp_fill(x - 15, gy + 3, 32, 2, C_WING);
    sp_line(x - 15, gy + 2, x + 17, gy + 2, C_SHADE);
    /* dark tinted cockpit canopy + cyan reflection */
    int16_t glass[8] = {
        (int16_t)(x - 4), (int16_t)(gy - 5),
        (int16_t)(x + 7), (int16_t)(gy - 1),
        (int16_t)(x - 3), (int16_t)(gy - 1),
        (int16_t)(x - 7), (int16_t)(gy - 4),
    };
    sp_poly_fill(glass, 4, C_GLASS);
    sp_line(x - 3, gy - 4, x + 5, gy - 1, C_FIN);
    /* rear fastback louvers & aero spoiler */
    sp_line(x - 8, gy - 3, x - 13, gy - 1, C_INK);
    sp_line(x - 10, gy - 2, x - 14, gy, C_INK);
    sp_tri(x - 15, gy - 2, x - 19, gy - 7, x - 13, gy - 6, C_FIN);
    sp_poly(body, 6, C_INK);
    /* glowing crimson tail-light & bright white headlight */
    sp_ellipse_add(x - 16, gy + 1, 4, 3, RGB(90, 14, 24));
    sp_fill(x - 17, gy, 2, 3, C_TAIL);
    sp_fill(x + 17, gy + 1, 2, 2, SP_WHITE);
    /* turbine wheels with cyan rims */
    for (int w = 0; w < 2; w++) {
        int wx = x + (w ? 10 : -10), wy = gy + 5;
        sp_disc(wx, wy, 4, C_INK);
        sp_circle(wx, wy, 2, C_FIN);
        sp_px(wx, wy, SP_WHITE);
    }
}

/* Synthwave: an arpeggio over a pumping bass, A minor - F - C - G. */
static const sp_song_t song = {
    .bpm = 116, .wave = { SP_WV_PULSE, SP_WV_SAW }, .vol = { 9, 6 },
    .ch = {
        "l16 o4 a >c e a e c< a >c e a e c< a >c e c< |"
        " f a >c f c< a f a >c f c< a f a >c< a |"
        " g >c e g e c< g >c e g e c< g >c e c< |"
        " g b >d g d< b g b >d g d< b g b >d< b |"
        " l8 o5 e4 a g e d c4 | f4 a g f e c4 | e4 g e d c <b4> | d4 <b> d g4 d4",
        "l8 o3 a a >a< a a a >a< a | f f >f< f f f >f< f | c c >c< c c c >c< c | g g >g< g g g >g< g |"
        " a a >a< a a a >a< a | f f >f< f f f >f< f | c c >c< c c c >c< c | g g >g< g g g >g< g",
    },
};

#ifdef SP_HOST
/* for the test that plays by itself */
void apexwire_probe(float *v);
void apexwire_probe(float *v)
{
    memset(v, 0, 16 * sizeof *v);
    if (!G)
        return;
    pt_t p, q;
    sample(G->car.s, &p);
    v[0] = G->car.lat; v[1] = G->car.v_lat; v[2] = G->car.speed; v[3] = p.hw; v[4] = p.kappa;
    v[5] = (float)G->state; v[6] = G->car.airborne; v[7] = p.wall; v[8] = (float)G->trk;
    v[9] = (float)G->last_ms; v[10] = p.bank;
    float worst = 0;                        /* the tightest curve in the next second */
    for (float a = -6; a < G->car.speed * 1.0f + 20; a += 12) {
        sample(G->car.s + a, &q);
        float k = fabsf(q.kappa) * (q.wall ? 0.6f : 1.0f);
        if (k > worst) { worst = k; v[13] = q.kappa; }
    }
    v[11] = worst;
    v[12] = G->car.s;
}
#endif

const sp_game_t game_apexwire = {
    .name = "SUNSET GLIDE", .sub = "EIGHTIES SKYWAY RACER",
    .pal = pal, .ui = SP_UI_NEON, .song = &song,
    .help = { "B OR UP: GAS   A: AIRBRAKE", "A + STEER AT SPEED: SLIDE", "PRESS STICK: BACK TO GATE" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
