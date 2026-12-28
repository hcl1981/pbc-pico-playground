/* neondrift.c -- TUMBLEWEED: DESERT TRAIL ROLLER (SPARKADE's NEONDRIFT in the Wild West).
 *
 * A tumbleweed rolls down an endless trail along a canyon rim. Steer left
 * and right, dodge the cacti and crates, take the plank ramps over the gaps,
 * pick up sheriff's stars for a boost, and stay on the trail. The score is
 * the distance.
 *
 * World units as on the web page (a segment is 8 long, the ball 0.62 in
 * radius); only the projection is fitted to 240 x 280.
 */
#include <math.h>
#include <string.h>
#include "../sp.h"

/* ---- world ------------------------------------------------------------------ */
#define SEG_LEN   8.0f
#define SLOPE     0.24f         /* drop per unit of z */
#define VIEW      190.0f
#define BALL_R    0.62f
#define THICK     0.75f
#define NSEG      40            /* ring of segments: 16 behind, VIEW + 40 ahead */
#define REBASE    100           /* segments; keeps z small enough for floats */

/* ---- camera ----------------------------------------------------------------- */
#define FOV       197.0f        /* 0.82 * 240, as min(w, h) * 0.82 on the page */
#define CX        120.0f
#define CY        118.0f        /* 0.42 * 280 */
#define COS_P     0.96377f      /* pitch 0.27 rad */
#define SIN_P     0.26673f
#define NEAR      0.5f

#define GOLD      RGB(255, 208, 48)

/* the same desert in three lights: late afternoon, sunset, a night with a moon */
static const sp_pal_t pal[3] = {
    /* accent             bright              bg              bg2 */
    { { 236, 150, 56 },   { 255, 228, 172 },  { 40, 18, 8 },  { 76, 38, 18 } },
    { { 255, 104, 60 },   { 255, 210, 160 },  { 44, 10, 18 }, { 86, 24, 30 } },
    { { 124, 152, 236 },  { 214, 226, 255 },  { 8, 10, 34 },  { 24, 30, 72 } },
};

/* a banjo over a galloping bass, in A minor */
static const sp_song_t song = {
    .bpm = 126, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 8, 8 },
    .ch = {
        "l8 o5 e4 a >c< b a e4 | g a g e d4 e4 | e4 a >c d c< a4 | g e d e a2 |"
        " >c4 c d e d c4< | b a g e g4 a4 | e a a >c< b g e d | c d e g a4 r4",
        "l16 o3 a8 a a >e8< a a a8 a a >e8< a a | g8 g g >d8< g g g8 g g >d8< g g |"
        " a8 a a >e8< a a a8 a a >e8< a a | a8 a a >e8< a a a8 a a >e8 e e |"
        " c8 c c g8 c c c8 c c g8 c c< | g8 g g >d8< g g g8 g g >d8< g g |"
        " a8 a a >e8< a a a8 a a >e8< a a | >c8 c c d8 d d< a8 a a a8 r8",
    },
};

/* the sounds: dry wood, dust and spurs */
static void snd_thud(void) { sp_noise(10); sp_sweep(170, 90, 45); }
static void snd_ramp(void) { sp_noise(14); sp_sweep(240, 720, 120); }
static void snd_star(void) { sp_tone(1568, 35); sp_tone(2093, 35); sp_tone(3136, 70); }
static void snd_start(void) { sp_tone(330, 55); sp_tone(440, 55); sp_tone(659, 90); }

enum { F_GAP = 1, F_RAMP = 2, F_BLOCK = 4, F_MOVING = 8, F_ORB = 16 };

typedef struct {
    float cx0, cx1, w;
    float brel, bw, bh;         /* block: offset from the middle, width, height */
    float bamp, bspd, bph;      /* a moving block */
    float orel;                 /* orb */
    uint8_t flags;
} seg_t;

typedef struct { float x, y, z; } v3;

typedef struct {
    float x, y, vx, vy, life, max;
    px_t col;
    uint8_t size;
} spark_t;

typedef struct {
    float base_spd, max_spd, accel, width, min_width, obs_rate, jagged, bolt_rate, bpm;
    uint8_t hr, hg, hb;         /* (SPARKADE's sky; the desert has its own in set_light) */
} diff_t;

static const diff_t DIFFS[3] = {
    { 28, 54, 0.42f, 8.6f, 5.4f, 0.42f, 1.0f, 13, 126, 11, 37, 74 },
    { 36, 68, 0.56f, 7.8f, 4.9f, 0.56f, 1.5f, 18, 146, 60, 11, 27 },
    { 44, 82, 0.72f, 7.2f, 4.5f, 0.68f, 2.0f, 24, 164, 43, 12, 77 },
};

#define NSPARK 64
#define NTRAIL 14

static seg_t segs[NSEG];
static spark_t sparks[NSPARK];
static v3 trail[NTRAIL];
static int n_trail;
static float trail_acc;

static const diff_t *df;
static int first_idx, next_idx, base_idx;
static float last_cx;

static struct { float x, y, z, vx, vy, vz, spin; bool grounded; } ball;
static struct { float x, y, z, roll; } cam;
static float roll_c, roll_s;
static float shx, shy;                      /* this frame's shake, pixels */

static float distance, boost_t, hint_t, dying_t, gtime, shake, flash_a;
static px_t flash_col;
static int bonus, end_kind;
static bool dying;

#define SEG(i) (&segs[(unsigned)(i) % NSEG])
static inline float seg_z(int idx) { return (float)(idx - base_idx) * SEG_LEN; }

/* ---- the track -------------------------------------------------------------- */
static void gen_segment(void)
{
    int idx = next_idx++;
    seg_t *s = SEG(idx);
    memset(s, 0, sizeof *s);

    float progress = sp_clampf((float)idx / 95.0f, 0, 1);
    s->w = df->width - (df->width - df->min_width) * progress;

    /* gentle S-curves after a straight runway */
    float shift = 0;
    if (idx > 7)
        shift = sp_sin((float)idx * 0.32f) * 1.45f + (sp_rndf() - 0.5f) * 1.1f;
    s->cx0 = last_cx;
    s->cx1 = sp_clampf(s->cx0 + shift, -14, 14);
    last_cx = s->cx1;

    /* a ramp is always followed by a gap */
    const seg_t *prev = idx > 0 ? SEG(idx - 1) : NULL;
    if (prev && (prev->flags & F_RAMP))
        s->flags |= F_GAP;
    else if (idx > 12 && prev && !(prev->flags & F_GAP) && sp_rndf() < 0.11f)
        s->flags |= F_RAMP;

    if (!(s->flags & (F_GAP | F_RAMP)) && idx > 5) {
        if (sp_rndf() < df->obs_rate + progress * 0.18f) {
            s->bw = 1.4f + sp_rndf();
            s->bh = 1.65f + sp_rndf() * 0.7f;
            float max_off = s->w * 0.5f - s->bw * 0.5f - 0.45f;
            if (max_off < 0.6f) max_off = 0.6f;
            s->brel = (sp_rndf() * 2 - 1) * max_off;
            s->flags |= F_BLOCK;
            if (idx > 16 && sp_rndf() < 0.34f) {
                s->flags |= F_MOVING;
                s->bamp = max_off * 0.78f;
            }
            s->bspd = 1.5f + sp_rndf() * 1.3f;
            s->bph = sp_rndf() * SP_TAU;
        }
        if (sp_rndf() < 0.28f) {
            s->orel = (sp_rndf() * 2 - 1) * (s->w * 0.34f);
            s->flags |= F_ORB;
        }
    }
}

static seg_t *seg_at(float z, int *idx_out)
{
    int idx = (int)floorf(z / SEG_LEN) + base_idx;
    if (idx < first_idx || idx >= next_idx)
        return NULL;
    if (idx_out) *idx_out = idx;
    return SEG(idx);
}

static inline float surface_y(float z) { return -z * SLOPE; }

static float center_x(const seg_t *s, int idx, float z)
{
    float f = sp_clampf((z - seg_z(idx)) / SEG_LEN, 0, 1);
    return s->cx0 + (s->cx1 - s->cx0) * f;
}

static void extend_track(void)
{
    while (first_idx < next_idx && seg_z(first_idx) + SEG_LEN < ball.z - 16)
        first_idx++;
    while (seg_z(next_idx) < ball.z + VIEW + 40 && next_idx - first_idx < NSEG)
        gen_segment();
}

/* ---- projection ------------------------------------------------------------- */
static void tocam(float wx, float wy, float wz, v3 *o)
{
    float dx = wx - cam.x, dy = wy - cam.y, dz = wz - cam.z;
    float ry = dy * COS_P + dz * SIN_P;
    o->z = -dy * SIN_P + dz * COS_P;
    o->x = dx * roll_c - ry * roll_s;
    o->y = dx * roll_s + ry * roll_c;
}

static void toscr(const v3 *c, int *x, int *y)
{
    float s = FOV / c->z;
    *x = (int)sp_clampf(CX + shx + c->x * s, -6000, 6000);
    *y = (int)sp_clampf(CY + shy - c->y * s, -6000, 6000);
}

/* a world point on the screen; false when it is behind the camera */
static bool project(float wx, float wy, float wz, int *x, int *y, float *scale)
{
    v3 c;
    tocam(wx, wy, wz, &c);
    if (c.z < NEAR)
        return false;
    toscr(&c, x, y);
    if (scale) *scale = FOV / c.z;
    return true;
}

/* a filled quad given in camera space, cut at the near plane */
static void quad3(const v3 *a, const v3 *b, const v3 *c, const v3 *d, px_t col)
{
    const v3 *in[4] = { a, b, c, d };
    int16_t xy[16];
    int n = 0;
    for (int i = 0; i < 4; i++) {
        const v3 *p = in[i], *q = in[(i + 1) & 3];
        bool pin = p->z >= NEAR, qin = q->z >= NEAR;
        int x, y;
        if (pin && n < 8) {
            toscr(p, &x, &y);
            xy[2 * n] = (int16_t)x; xy[2 * n + 1] = (int16_t)y; n++;
        }
        if (pin != qin && n < 8) {
            float t = (NEAR - p->z) / (q->z - p->z);
            v3 m = { p->x + (q->x - p->x) * t, p->y + (q->y - p->y) * t, NEAR };
            toscr(&m, &x, &y);
            xy[2 * n] = (int16_t)x; xy[2 * n + 1] = (int16_t)y; n++;
        }
    }
    if (n >= 3)
        sp_poly_fill(xy, n, col);
}

/* a line given in camera space, cut at the near plane */
static bool line3(const v3 *a, const v3 *b, int *x0, int *y0, int *x1, int *y1)
{
    v3 p = *a, q = *b;
    if (p.z < NEAR && q.z < NEAR)
        return false;
    if (p.z < NEAR || q.z < NEAR) {
        float t = (NEAR - p.z) / (q.z - p.z);
        v3 m = { p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, NEAR };
        if (p.z < NEAR) p = m; else q = m;
    }
    toscr(&p, x0, y0);
    toscr(&q, x1, y1);
    return true;
}

static inline void lerp3(const v3 *a, const v3 *b, float t, v3 *o)
{
    o->x = a->x + (b->x - a->x) * t;
    o->y = a->y + (b->y - a->y) * t;
    o->z = a->z + (b->z - a->z) * t;
}

/* ---- drawing ---------------------------------------------------------------- */
#define HY 112                              /* the horizon: where the trail runs to */

/* the colours of the world; set_light() gives them the light of the mode:
 * golden-hour afternoon, red-rock sunset, moonlit desert night */
enum {
    C_SKY_TOP, C_SKY_MID, C_SKY_LOW, C_HAZE, C_DEEP, C_SUN, C_HALO,
    C_MESA_FAR, C_MESA_NEAR, C_MESA_LIT, C_MESA_SHAD,
    C_SAND_A, C_SAND_B, C_RUT, C_EDGE, C_ROCK, C_ROCK_STR, C_LIP,
    C_SAGE, C_SAGE_LT,
    C_WOOD, C_WOOD_DK, C_WOOD_LT,
    C_CACTUS, C_CACTUS_DK, C_CACTUS_LT, C_BLOOM,
    C_CRATE, C_CRATE_TOP, C_CRATE_SIDE, C_IRON,
    C_WEED, C_WEED_DK, C_WEED_LT, C_DUST,
    C_STAR, C_STAR_DK, C_STAR_LT,
    C_N
};
static const uint8_t BASE[C_N][3] = {
    [C_SKY_TOP] = { 46, 94, 158 },     [C_SKY_MID] = { 214, 138, 108 },
    [C_SKY_LOW] = { 255, 186, 112 },   [C_HAZE] = { 246, 174, 120 },
    [C_DEEP] = { 104, 42, 34 },        [C_SUN] = { 255, 250, 214 },
    [C_HALO] = { 255, 214, 146 },
    [C_MESA_FAR] = { 196, 118, 96 },   [C_MESA_NEAR] = { 156, 66, 44 },
    [C_MESA_LIT] = { 232, 122, 68 },   [C_MESA_SHAD] = { 82, 34, 48 },
    [C_SAND_A] = { 236, 186, 120 },    [C_SAND_B] = { 222, 168, 102 },
    [C_RUT] = { 188, 132, 76 },        [C_EDGE] = { 142, 78, 42 },
    [C_ROCK] = { 166, 74, 44 },        [C_ROCK_STR] = { 126, 48, 34 },
    [C_LIP] = { 110, 44, 34 },
    [C_SAGE] = { 96, 124, 78 },        [C_SAGE_LT] = { 148, 168, 112 },
    [C_WOOD] = { 164, 104, 52 },       [C_WOOD_DK] = { 92, 52, 22 },
    [C_WOOD_LT] = { 216, 158, 90 },
    [C_CACTUS] = { 56, 146, 72 },      [C_CACTUS_DK] = { 26, 86, 46 },
    [C_CACTUS_LT] = { 134, 204, 100 }, [C_BLOOM] = { 255, 104, 148 },
    [C_CRATE] = { 186, 122, 60 },      [C_CRATE_TOP] = { 224, 168, 98 },
    [C_CRATE_SIDE] = { 126, 76, 36 },  [C_IRON] = { 54, 46, 48 },
    [C_WEED] = { 176, 128, 66 },       [C_WEED_DK] = { 98, 62, 28 },
    [C_WEED_LT] = { 244, 206, 128 },   [C_DUST] = { 252, 222, 168 },
    [C_STAR] = { 255, 208, 46 },       [C_STAR_DK] = { 126, 72, 10 },
    [C_STAR_LT] = { 255, 248, 198 },
};
static px_t col[C_N];
static int light;                           /* 0 golden hour, 1 red-rock sunset, 2 moonlit night */

static void set_light(int mode)
{
    static const uint8_t SKY[3][6][3] = {
        /* top              mid                 low                 haze                deep              sun */
        { { 46, 94, 158 },  { 214, 138, 108 },  { 255, 186, 112 },  { 246, 174, 120 },  { 104, 42, 34 },  { 255, 250, 214 } },
        { { 58, 28, 94 },   { 196, 62, 82 },    { 255, 148, 68 },   { 242, 124, 78 },   { 66, 20, 44 },   { 255, 232, 132 } },
        { { 6, 9, 34 },     { 22, 32, 82 },     { 48, 60, 126 },    { 54, 64, 122 },    { 8, 10, 32 },    { 238, 242, 255 } },
    };
    light = mode;
    for (int i = 0; i < C_N; i++) {
        px_t c = RGB(BASE[i][0], BASE[i][1], BASE[i][2]);
        if (i >= C_STAR)
            ;                               /* sheriff stars gleam in any light */
        else if (mode == 1)
            c = sp_mix(c, RGB(255, 86, 40), 56);
        else if (mode == 2)
            c = sp_mix(sp_scale(c, 176), RGB(48, 68, 168), 74);
        col[i] = c;
    }
    if (mode == 2) {
        /* moonlit pale desert sand so obstacles pop cleanly */
        col[C_SAND_A] = RGB(154, 166, 206); col[C_SAND_B] = RGB(138, 150, 194);
        col[C_RUT] = RGB(106, 118, 168);    col[C_EDGE] = RGB(52, 58, 108);
        col[C_ROCK] = RGB(68, 70, 122);     col[C_ROCK_STR] = RGB(46, 48, 92);
        col[C_LIP] = RGB(40, 42, 86);       col[C_DUST] = RGB(204, 214, 242);
        col[C_MESA_FAR] = RGB(58, 62, 118); col[C_MESA_NEAR] = RGB(28, 30, 74);
        col[C_MESA_LIT] = RGB(68, 76, 142); col[C_MESA_SHAD] = RGB(16, 18, 52);
        col[C_SAGE] = RGB(44, 72, 92);      col[C_SAGE_LT] = RGB(78, 108, 134);
    }
    col[C_SKY_TOP] = RGB(SKY[mode][0][0], SKY[mode][0][1], SKY[mode][0][2]);
    col[C_SKY_MID] = RGB(SKY[mode][1][0], SKY[mode][1][1], SKY[mode][1][2]);
    col[C_SKY_LOW] = RGB(SKY[mode][2][0], SKY[mode][2][1], SKY[mode][2][2]);
    col[C_HAZE]    = RGB(SKY[mode][3][0], SKY[mode][3][1], SKY[mode][3][2]);
    col[C_DEEP]    = RGB(SKY[mode][4][0], SKY[mode][4][1], SKY[mode][4][2]);
    col[C_SUN]     = RGB(SKY[mode][5][0], SKY[mode][5][1], SKY[mode][5][2]);
    col[C_HALO]    = sp_mix(col[C_SKY_LOW], col[C_SUN], 130);
}

static inline px_t fogc(px_t c, float a) { return sp_mix(col[C_HAZE], c, (int)(a * 256)); }

/* a point of the far background: u to the right, v up from the middle of the
 * view, turned as the camera banks */
static void bgpt(float u, float v, int16_t *xy)
{
    xy[0] = (int16_t)(CX + shx + u * roll_c - v * roll_s);
    xy[1] = (int16_t)(CY + shy - (u * roll_s + v * roll_c));
}

/* a table mountain / Monument Valley mesa standing on the horizon */
static void mesa(float u, float wb, float wt, float h, px_t c)
{
    float v0 = CY - HY - 2;
    int16_t p[8];
    bgpt(u - wb * 0.5f, v0, p);
    bgpt(u + wb * 0.5f, v0, p + 2);
    bgpt(u + wt * 0.5f, v0 + h, p + 4);
    bgpt(u - wt * 0.5f, v0 + h, p + 6);
    sp_poly_fill(p, 4, c);
}

static void draw_sky(void)
{
    /* silky multi-band desert sunset sky above the horizon, canyon haze below */
    const float v0 = CY - HY;
    bool flat = fabsf(roll_s) < 0.004f;
    int hy = sp_clampi((int)((float)HY + shy), 2, SP_H - 2);
    if (flat) {
        int mid = hy * 52 / 100;
        sp_vgrad(0, 0, SP_W, mid, col[C_SKY_TOP], col[C_SKY_MID]);
        sp_vgrad(0, mid, SP_W, hy - mid, col[C_SKY_MID], col[C_SKY_LOW]);
    } else {
        int mid = HY * 52 / 100;
        for (int y = 0; y < SP_H; y++) {
            px_t sky = y < mid ? sp_mix(col[C_SKY_TOP], col[C_SKY_MID], sp_clampi(y * 256 / mid, 0, 256))
                               : sp_mix(col[C_SKY_MID], col[C_SKY_LOW], sp_clampi((y - mid) * 256 / (HY - mid), 0, 256));
            px_t gnd = sp_mix(col[C_HAZE], col[C_DEEP], sp_clampi((y - HY) * 256 / (SP_H - HY), 0, 256));
            float u = (CY + shy - v0 * roll_c - (float)y) / roll_s;
            int xc = (int)sp_clampf(CX + shx + u * roll_c - v0 * roll_s, 0, SP_W);
            sp_fill(0, y, xc, 1, roll_s > 0 ? sky : gnd);
            sp_fill(xc, y, SP_W - xc, 1, roll_s > 0 ? gnd : sky);
        }
    }

    int16_t p[2];
    if (light == 2) {
        for (uint32_t i = 0; i < 38; i++) {
            uint32_t h = sp_hash(i * 977u + 11u);
            int x = (int)(h % SP_W), y = (int)((h >> 8) % 98);
            float tw = 0.4f + 0.6f * fabsf(sp_sin(gtime * 1.8f + (float)(h >> 20) * 0.01f));
            px_t c = sp_scale(RGB(230, 236, 255), (int)(tw * 256));
            sp_px_add(x, y, c);
            if ((h >> 16 & 7) == 0)
                sp_fill_add(x, y, 2, 2, sp_scale(c, 160));
        }
        bgpt(-58 - cam.x * 0.3f, v0 + 62, p);
        sp_ellipse_add(p[0], p[1], 22, 22, RGB(12, 18, 38));
        sp_disc(p[0], p[1], 13, col[C_SUN]);
        sp_disc(p[0] + 5, p[1] - 4, 11, sp_mix(col[C_SKY_TOP], col[C_SKY_MID], 130));
    } else {
        /* glowing sun disc with soft warm atmospheric aura & wispy sunlit desert clouds */
        bgpt(44 - cam.x * 0.3f, v0 + (light ? 16 : 34), p);
        sp_ellipse_add(p[0], p[1], light ? 48 : 38, light ? 36 : 28, light ? RGB(26, 11, 5) : RGB(20, 14, 5));
        sp_ellipse_add(p[0], p[1], light ? 30 : 24, light ? 24 : 18, light ? RGB(36, 18, 7) : RGB(26, 18, 7));
        sp_disc(p[0], p[1], light ? 20 : 16, col[C_SUN]);
        sp_disc(p[0] - 3, p[1] - 3, light ? 11 : 9, SP_WHITE);

        px_t cl = light ? RGB(255, 204, 134) : RGB(255, 244, 218);
        px_t cm = light ? RGB(236, 128, 102) : RGB(246, 198, 162);
        px_t cs = light ? RGB(150, 62, 86)   : RGB(188, 146, 142);
        static const int16_t CLOUD[5][3] = {
            { 24, 52, 56 }, { 138, 66, 68 }, { 236, 44, 48 }, { 324, 62, 60 }, { 408, 76, 52 }
        };
        int drift = (int)(gtime * 2.8f + cam.x * 1.4f);
        for (int i = 0; i < 5; i++) {
            int x = ((CLOUD[i][0] - drift) % 460 + 460) % 460 - 110, y = CLOUD[i][1], w = CLOUD[i][2];
            sp_fill(x - 6, y + 3, w + 10, 2, cs);
            sp_fill(x, y + 1, w, 3, cm);
            sp_fill(x + 6, y - 1, w - 16, 2, cl);
            sp_fill(x + w / 4, y - 3, w / 3, 2, cl);
        }
    }

    /* paint the canyon floor below the horizon cleanly over any lower sun halo */
    if (flat) {
        sp_vgrad(0, hy, SP_W, SP_H - hy, col[C_HAZE], col[C_DEEP]);
    } else {
        int16_t gpoly[8];
        bgpt(-240, v0, gpoly);
        bgpt(240, v0, gpoly + 2);
        bgpt(240, v0 - 200, gpoly + 4);
        bgpt(-240, v0 - 200, gpoly + 6);
        sp_poly_fill(gpoly, 4, col[C_HAZE]);
    }

    /* layered Monument Valley red-rock mesas & distant buttes */
    static const int16_t FAR[6][4] = {
        { -194, 84, 58, 22 }, { -114, 52, 34, 34 }, { -28, 86, 62, 18 },
        { 68, 44, 26, 36 }, { 142, 78, 56, 22 }, { 216, 60, 40, 30 },
    };
    static const int16_t NEARM[5][4] = {
        { -170, 74, 48, 20 }, { -66, 30, 14, 30 }, { 14, 44, 24, 14 }, { 106, 68, 46, 17 }, { 196, 34, 18, 27 },
    };
    px_t far_c = sp_mix(col[C_HAZE], col[C_MESA_FAR], 160);
    px_t far_lit = sp_mix(col[C_HAZE], col[C_MESA_LIT], 125);
    for (int i = 0; i < 6; i++) {
        float u = (float)FAR[i][0] - cam.x * 0.9f;
        mesa(u, FAR[i][1], FAR[i][2], FAR[i][3], far_c);
        mesa(u + (float)FAR[i][2] * 0.24f, (float)FAR[i][1] * 0.30f, (float)FAR[i][2] * 0.36f, FAR[i][3], far_lit);
    }
    for (int i = 0; i < 5; i++) {
        float u = (float)NEARM[i][0] - cam.x * 2.1f;
        float wb = NEARM[i][1], wt = NEARM[i][2], h = NEARM[i][3];
        /* 3-tone sculpted sandstone monolith: deep shadow left, warm terracotta mid, sunlit right rim */
        mesa(u, wb, wt, h, col[C_MESA_SHAD]);
        {
            float v_base = CY - HY - 2;
            int16_t q[8];
            bgpt(u - wb * 0.16f, v_base, q);
            bgpt(u + wb * 0.50f, v_base, q + 2);
            bgpt(u + wt * 0.50f, v_base + h, q + 4);
            bgpt(u - wt * 0.16f, v_base + h, q + 6);
            sp_poly_fill(q, 4, col[C_MESA_NEAR]);
            bgpt(u + wb * 0.18f, v_base, q);
            bgpt(u + wb * 0.50f, v_base, q + 2);
            bgpt(u + wt * 0.50f, v_base + h, q + 4);
            bgpt(u + wt * 0.20f, v_base + h, q + 6);
            sp_poly_fill(q, 4, col[C_MESA_LIT]);
        }
        /* Monument Valley thumb spire on tall buttes */
        if (h >= 26)
            mesa(u + wt * 0.58f, 8.0f, 4.0f, h * 0.65f, col[C_MESA_LIT]);
        /* scree apron at the foot of the mesa */
        mesa(u, wb * 1.55f, wb * 0.92f, h * 0.28f, col[C_MESA_NEAR]);
    }
}

/* an upright rectangle in the plane z */
static void wquad(float x0, float y0, float x1, float y1, float z, px_t c)
{
    v3 a, b, d, e;
    tocam(x0, y0, z, &a);
    tocam(x1, y0, z, &b);
    tocam(x1, y1, z, &d);
    tocam(x0, y1, z, &e);
    quad3(&a, &b, &d, &e, c);
}

/* detailed ribbed saguaro cactus with sunlit left edge, dark shadowed right
 * side, side arms, flower bloom, and cast ground shadow */
static void draw_cactus(const seg_t *s, int idx, float fog)
{
    float z = seg_z(idx) + SEG_LEN * 0.5f, y = surface_y(z);
    float x = (s->cx0 + s->cx1) * 0.5f + s->brel;
    float bw = s->bw, bh = s->bh, hw = bw * 0.5f, tw = bw * 0.18f, aw = bw * 0.21f;
    v3 t;
    tocam(x, y + bh, z, &t);
    if (t.z < NEAR)
        return;
    px_t g = fogc(col[C_CACTUS], 0.94f * fog), gd = fogc(col[C_CACTUS_DK], 0.94f * fog);
    px_t gl = fogc(col[C_CACTUS_LT], 0.94f * fog);

    /* cast shadow on the desert sand */
    {
        int sx, sy;
        float sc;
        if (project(x + hw * 0.22f, y + 0.03f, z, &sx, &sy, &sc)) {
            int rx = sp_clampi((int)(hw * 1.15f * sc), 3, 42);
            int ry = sp_clampi((int)(0.26f * sc), 1, 10);
            sp_shadow_ellipse(sx, sy, rx, ry, 155);
        }
    }

    /* arms with sunlit left edge & dark right shadow */
    wquad(x - hw, y + 0.38f * bh, x - tw, y + 0.52f * bh, z, gd);
    wquad(x - hw, y + 0.38f * bh, x - hw + aw, y + 0.78f * bh, z, g);
    wquad(x - hw + aw * 0.22f, y + 0.78f * bh, x - hw + aw * 0.78f, y + 0.83f * bh, z, g);
    wquad(x + tw, y + 0.52f * bh, x + hw, y + 0.66f * bh, z, gd);
    wquad(x + hw - aw, y + 0.52f * bh, x + hw, y + 0.90f * bh, z, g);
    wquad(x + hw - aw * 0.78f, y + 0.90f * bh, x + hw - aw * 0.22f, y + 0.95f * bh, z, g);
    /* main trunk with rounded crown */
    wquad(x - tw, y, x + tw, y + 0.93f * bh, z, g);
    wquad(x - tw * 0.65f, y + 0.93f * bh, x + tw * 0.65f, y + bh, z, g);
    if (fog > 0.28f) {
        /* sunlit left rim, fluted vertical ribs, and shadowed right flank */
        wquad(x - hw, y + 0.42f * bh, x - hw + aw * 0.38f, y + 0.77f * bh, z, gl);
        wquad(x - hw + aw * 0.72f, y + 0.42f * bh, x - hw + aw, y + 0.77f * bh, z, gd);
        wquad(x + hw - aw, y + 0.56f * bh, x + hw - aw * 0.62f, y + 0.89f * bh, z, gl);
        wquad(x + hw - aw * 0.32f, y + 0.56f * bh, x + hw, y + 0.89f * bh, z, gd);
        wquad(x - tw, y, x - tw * 0.45f, y + 0.92f * bh, z, gl);
        wquad(x - tw * 0.08f, y + 0.06f * bh, x + tw * 0.08f, y + 0.90f * bh, z, gd);
        wquad(x + tw * 0.45f, y, x + tw, y + 0.92f * bh, z, gd);
        /* desert blossom on crown */
        wquad(x - tw * 0.35f, y + bh, x + tw * 0.35f, y + bh + 0.14f, z, fogc(col[C_BLOOM], fog));
    }
}

/* beveled timber crate with diagonal cross-bracing, iron rivets, and ground shadow */
static void draw_crate(const seg_t *s, int idx, float fog)
{
    float z0 = seg_z(idx), mid_z = z0 + SEG_LEN * 0.5f;
    float mid_y = surface_y(mid_z);
    float cxw = (s->cx0 + s->cx1) * 0.5f + s->brel;
    float hx = s->bw * 0.5f, hz = 0.9f;
    float yf = mid_y + hz * SLOPE, yb = mid_y - hz * SLOPE;
    v3 flb, frb, flt, frt, blb, brb, blt, brt;
    tocam(cxw - hx, yf, mid_z - hz, &flb);
    tocam(cxw + hx, yf, mid_z - hz, &frb);
    tocam(cxw - hx, yf + s->bh, mid_z - hz, &flt);
    tocam(cxw + hx, yf + s->bh, mid_z - hz, &frt);
    tocam(cxw - hx, yb, mid_z + hz, &blb);
    tocam(cxw + hx, yb, mid_z + hz, &brb);
    tocam(cxw - hx, yb + s->bh, mid_z + hz, &blt);
    tocam(cxw + hx, yb + s->bh, mid_z + hz, &brt);
    if (blt.z < NEAR)
        return;

    /* cast ground shadow beside crate */
    {
        int sx, sy;
        float sc;
        if (project(cxw + hx * 0.18f, mid_y + 0.03f, mid_z, &sx, &sy, &sc)) {
            int rx = sp_clampi((int)(hx * 1.25f * sc), 4, 48);
            int ry = sp_clampi((int)(0.45f * sc), 2, 14);
            sp_shadow_ellipse(sx, sy + 1, rx, ry, 150);
        }
    }

    int x0, y0, x1, y1;
    px_t edge = fogc(col[C_WOOD_DK], 0.92f * fog);
    if (cam.x < cxw - hx) {
        quad3(&blb, &flb, &flt, &blt, fogc(col[C_CRATE_SIDE], 0.92f * fog));
        if (line3(&flb, &blb, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    } else if (cam.x > cxw + hx) {
        quad3(&frb, &brb, &brt, &frt, fogc(col[C_CRATE_SIDE], 0.92f * fog));
        if (line3(&frb, &brb, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    }
    quad3(&flt, &frt, &brt, &blt, fogc(col[C_CRATE_TOP], 0.94f * fog));
    if (line3(&blt, &brt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    if (line3(&flt, &blt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    if (line3(&frt, &brt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    quad3(&flb, &frb, &frt, &flt, fogc(col[C_CRATE], 0.94f * fog));

    if (flb.z < NEAR)
        return;
    /* beveled timber frame boards, diagonal cross-bracing & iron nails */
    if (fog > 0.28f) {
        v3 a, b, c, d, m0, m1;
        px_t lt = fogc(col[C_WOOD_LT], 0.94f * fog);
        px_t nail = fogc(col[C_IRON], fog);
        lerp3(&flb, &flt, 0.16f, &a); lerp3(&frb, &frt, 0.16f, &b);
        lerp3(&flb, &flt, 0.84f, &d); lerp3(&frb, &frt, 0.84f, &c);
        quad3(&flb, &frb, &b, &a, lt);
        quad3(&d, &c, &frt, &flt, lt);
        /* wood plank seam across center */
        lerp3(&flb, &flt, 0.50f, &m0); lerp3(&frb, &frt, 0.50f, &m1);
        if (line3(&m0, &m1, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
        /* sturdy cross-braces with highlight edge */
        if (line3(&a, &c, &x0, &y0, &x1, &y1)) {
            sp_line(x0, y0 - 1, x1, y1 - 1, lt);
            sp_line(x0, y0, x1, y1, edge);
            sp_line(x0, y0 + 1, x1, y1 + 1, edge);
        }
        if (line3(&b, &d, &x0, &y0, &x1, &y1)) {
            sp_line(x0, y0 - 1, x1, y1 - 1, lt);
            sp_line(x0, y0, x1, y1, edge);
            sp_line(x0, y0 + 1, x1, y1 + 1, edge);
        }
        if (line3(&a, &b, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
        if (line3(&d, &c, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
        /* iron corner nail dots when close */
        if (fog > 0.55f) {
            v3 cn;
            lerp3(&flt, &frb, 0.08f, &cn); toscr(&cn, &x0, &y0); sp_fill(x0, y0, 2, 2, nail);
            lerp3(&frt, &flb, 0.08f, &cn); toscr(&cn, &x0, &y0); sp_fill(x0 - 1, y0, 2, 2, nail);
            lerp3(&flb, &frt, 0.08f, &cn); toscr(&cn, &x0, &y0); sp_fill(x0, y0 - 1, 2, 2, nail);
            lerp3(&frb, &flt, 0.08f, &cn); toscr(&cn, &x0, &y0); sp_fill(x0 - 1, y0 - 1, 2, 2, nail);
        }
    }
    if (line3(&flt, &frt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    if (line3(&flb, &flt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    if (line3(&frb, &frt, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);
    if (line3(&flb, &frb, &x0, &y0, &x1, &y1)) sp_line(x0, y0, x1, y1, edge);

    if (s->flags & F_MOVING) {
        float sc = FOV / flb.z;
        int r = (int)(0.36f * sc);
        if (r > 30) r = 30;
        if (r >= 2) {
            v3 w;
            px_t iron = fogc(col[C_IRON], fog), hub = fogc(col[C_WOOD_LT], fog);
            for (int k = 0; k < 2; k++) {
                lerp3(&flb, &frb, k ? 0.8f : 0.2f, &w);
                toscr(&w, &x0, &y0);
                sp_disc(x0, y0, r, iron);
                if (r > 3) sp_disc(x0, y0, r * 4 / 10, hub);
            }
        }
    }
}

/* gleaming faceted metallic gold sheriff star badge */
static void draw_star(int cx, int cy, int r, float xs, px_t c)
{
    static const float CS[10][2] = {
        { 0.0f, -1.0f }, { 0.264f, -0.364f }, { 0.951f, -0.309f }, { 0.428f, 0.139f }, { 0.588f, 0.809f },
        { 0.0f, 0.45f }, { -0.588f, 0.809f }, { -0.428f, 0.139f }, { -0.951f, -0.309f }, { -0.264f, -0.364f },
    };
    int16_t p[8];
    for (int k = 0; k < 5; k++) {
        int o = 2 * k, i0 = (o + 9) % 10, i1 = o + 1;
        p[0] = (int16_t)cx; p[1] = (int16_t)cy;
        p[2] = (int16_t)(cx + (int)(CS[i0][0] * xs * (float)r)); p[3] = (int16_t)(cy + (int)(CS[i0][1] * (float)r));
        p[4] = (int16_t)(cx + (int)(CS[o][0] * xs * (float)r));  p[5] = (int16_t)(cy + (int)(CS[o][1] * (float)r));
        p[6] = (int16_t)(cx + (int)(CS[i1][0] * xs * (float)r)); p[7] = (int16_t)(cy + (int)(CS[i1][1] * (float)r));
        sp_poly_fill(p, 4, c);
    }
}

/* faceted sheriff star badge with warm halo, bright metallic facet & sparkle glint */
static void draw_sheriff_badge(int cx, int cy, int r, float xs, float fog)
{
    if (r < 4) {
        sp_fill(cx - 1, cy - 1, 3, 3, fogc(col[C_STAR], fog));
        return;
    }
    sp_ellipse_add(cx, cy, r + 4, r + 4, sp_scale(RGB(44, 30, 5), (int)(fog * 190.0f)));
    draw_star(cx, cy, r + 2, xs, fogc(col[C_STAR_DK], fog));
    draw_star(cx, cy, r, xs, fogc(col[C_STAR], fog));
    if (r >= 6) {
        /* inner metallic highlight facet + center emblem + white star glint */
        draw_star(cx - 1, cy - 1, r * 58 / 100, xs, fogc(col[C_STAR_LT], fog));
        sp_disc(cx, cy, r * 26 / 100, fogc(col[C_STAR], fog));
        sp_circle(cx, cy, r * 26 / 100 + 1, fogc(col[C_STAR_DK], fog));
        int gx = cx - (int)((float)r * 0.25f * xs), gy = cy - r * 35 / 100;
        sp_fill(gx - 2, gy, 5, 1, SP_WHITE);
        sp_fill(gx, gy - 2, 1, 5, SP_WHITE);
    }
}

static void draw_segment(int idx)
{
    const seg_t *s = SEG(idx);
    float z0 = seg_z(idx), z1 = z0 + SEG_LEN;
    float dz = z0 - cam.z;
    if (dz > VIEW || z1 < cam.z - 1.0f || (s->flags & F_GAP))
        return;
    float fog = sp_clampf(1.0f - dz / VIEW, 0.06f, 1.0f);
    float y0 = surface_y(z0), y1 = surface_y(z1), hw = s->w * 0.5f;
    bool ramp = (s->flags & F_RAMP) != 0;

    v3 l0, r0, l1, r1;
    tocam(s->cx0 - hw, y0, z0, &l0);
    tocam(s->cx0 + hw, y0, z0, &r0);
    tocam(s->cx1 - hw, y1, z1, &l1);
    tocam(s->cx1 + hw, y1, z1, &r1);
    if (l1.z < NEAR && r1.z < NEAR)
        return;

    /* terracotta canyon rock embankment & sedimentary strata on exposed sides */
    if (fog > 0.30f) {
        float mid = (s->cx0 + s->cx1) * 0.5f;
        px_t wc = fogc(col[ramp ? C_WOOD_DK : C_ROCK], 0.88f * fog);
        px_t str = fogc(col[ramp ? C_WOOD : C_ROCK_STR], 0.88f * fog);
        v3 b0, b1, m0, m1;
        if (cam.x < mid - hw) {
            tocam(s->cx0 - hw, y0 - THICK, z0, &b0);
            tocam(s->cx1 - hw, y1 - THICK, z1, &b1);
            quad3(&l0, &l1, &b1, &b0, wc);
            tocam(s->cx0 - hw, y0 - THICK * 0.45f, z0, &m0);
            tocam(s->cx1 - hw, y1 - THICK * 0.45f, z1, &m1);
            int xa, ya, xb, yb;
            if (line3(&m0, &m1, &xa, &ya, &xb, &yb)) sp_line(xa, ya, xb, yb, str);
        } else if (cam.x > mid + hw) {
            tocam(s->cx0 + hw, y0 - THICK, z0, &b0);
            tocam(s->cx1 + hw, y1 - THICK, z1, &b1);
            quad3(&r0, &r1, &b1, &b0, wc);
            tocam(s->cx0 + hw, y0 - THICK * 0.45f, z0, &m0);
            tocam(s->cx1 + hw, y1 - THICK * 0.45f, z1, &m1);
            int xa, ya, xb, yb;
            if (line3(&m0, &m1, &xa, &ya, &xb, &yb)) sp_line(xa, ya, xb, yb, str);
        }
        if (idx <= first_idx || (SEG(idx - 1)->flags & F_GAP)) {
            tocam(s->cx0 - hw, y0 - THICK, z0, &b0);
            tocam(s->cx0 + hw, y0 - THICK, z0, &b1);
            quad3(&l0, &r0, &b1, &b0, fogc(col[C_LIP], 0.88f * fog));
        }
    }

    /* trail surface: warm shaded desert sand or beveled timber jump ramp */
    px_t fill = fogc(col[ramp ? C_WOOD : (idx & 1) ? C_SAND_A : C_SAND_B], fog);
    quad3(&l0, &r0, &r1, &l1, fill);

    int xa, ya, xb, yb;
    v3 a, b;
    if (ramp) {
        /* 3D beveled timber planks with grain highlight, iron nail dots & launch chevron */
        px_t gapc = fogc(col[C_WOOD_DK], fog), lt = fogc(col[C_WOOD_LT], fog);
        px_t nail = fogc(col[C_IRON], fog);
        for (int k = 0; k < 4; k++) {
            float f = (float)k * 0.25f;
            lerp3(&l0, &l1, f, &a);
            lerp3(&r0, &r1, f, &b);
            if (line3(&a, &b, &xa, &ya, &xb, &yb)) {
                sp_line(xa, ya, xb, yb, gapc);
                if (fog > 0.45f) sp_line(xa, ya - 1, xb, yb - 1, lt);
            }
            if (fog > 0.55f) {
                v3 nl, nr;
                lerp3(&a, &b, 0.08f, &nl);
                lerp3(&a, &b, 0.92f, &nr);
                if (nl.z >= NEAR) { toscr(&nl, &xa, &ya); sp_fill(xa, ya - 1, 2, 2, nail); }
                if (nr.z >= NEAR) { toscr(&nr, &xb, &yb); sp_fill(xb - 1, yb - 1, 2, 2, nail); }
            }
        }
        /* sturdy side timber guard rails & support posts along the ramp */
        if (fog > 0.30f) {
            for (int side = 0; side < 2; side++) {
                float px0 = side ? s->cx0 + hw : s->cx0 - hw;
                float px1 = side ? s->cx1 + hw : s->cx1 - hw;
                wquad(px0 - 0.12f, y0, px0 + 0.12f, y0 + 0.65f, z0, gapc);
                wquad(px1 - 0.12f, y1, px1 + 0.12f, y1 + 0.65f, z1, gapc);
                v3 p0, p1;
                tocam(px0, y0 + 0.52f, z0, &p0);
                tocam(px1, y1 + 0.52f, z1, &p1);
                if (line3(&p0, &p1, &xa, &ya, &xb, &yb)) {
                    sp_line(xa, ya, xb, yb, lt);
                    sp_line(xa, ya + 1, xb, yb + 1, gapc);
                }
            }
        }
        if (fog > 0.25f) {
            px_t paint = fogc(RGB(255, 240, 196), fog);
            float mx0 = s->cx0 + (s->cx1 - s->cx0) * 0.28f, mx1 = s->cx0 + (s->cx1 - s->cx0) * 0.74f;
            float za = z0 + SEG_LEN * 0.28f, zb = z0 + SEG_LEN * 0.74f;
            v3 tip, wl, wr;
            tocam(mx1, surface_y(zb) + 0.05f, zb, &tip);
            tocam(mx0 - hw * 0.45f, surface_y(za) + 0.05f, za, &wl);
            tocam(mx0 + hw * 0.45f, surface_y(za) + 0.05f, za, &wr);
            for (int k = 0; k < 2; k++) {
                if (line3(k ? &wr : &wl, &tip, &xa, &ya, &xb, &yb)) {
                    sp_line(xa, ya, xb, yb, paint);
                    sp_line(xa, ya + 1, xb, yb + 1, paint);
                    if (fog > 0.65f) sp_line(xa, ya + 2, xb, yb + 2, paint);
                }
            }
        }
    } else if (fog > 0.15f) {
        /* wagon wheel-track ruts with subtle sunlit inner highlight */
        px_t rut = fogc(col[C_RUT], fog);
        px_t ridge = fogc(col[C_SAND_A], fog);
        for (int k = 0; k < 2; k++) {
            float f = k ? 0.70f : 0.30f;
            lerp3(&l0, &r0, f, &a);
            lerp3(&l1, &r1, f, &b);
            if (line3(&a, &b, &xa, &ya, &xb, &yb)) {
                sp_line(xa, ya, xb, yb, rut);
                if (fog > 0.65f) {
                    sp_line(xa + 1, ya, xb + 1, yb, rut);
                    sp_line(xa - 1, ya, xb - 1, yb, ridge);
                }
            }
        }
    }

    /* terracotta canyon trail rims */
    px_t rim = fogc(col[ramp ? C_WOOD_DK : C_EDGE], fog);
    if (line3(&l0, &l1, &xa, &ya, &xb, &yb)) {
        sp_line(xa, ya, xb, yb, rim);
        if (fog > 0.55f) sp_line(xa + 1, ya, xb + 1, yb, rim);
    }
    if (line3(&r0, &r1, &xa, &ya, &xb, &yb)) {
        sp_line(xa, ya, xb, yb, rim);
        if (fog > 0.55f) sp_line(xa - 1, ya, xb - 1, yb, rim);
    }

    /* roadside marker posts, scattered terracotta rocks & sagebrush tufts */
    if (!ramp && fog > 0.28f) {
        if (!(idx & 1)) {
            px_t pc = fogc(col[C_WOOD_DK], fog), pt = fogc(col[C_WOOD_LT], fog);
            for (int k = 0; k < 2; k++) {
                float px = k ? s->cx0 + hw : s->cx0 - hw;
                wquad(px - 0.09f, y0, px + 0.09f, y0 + 0.85f, z0, pc);
                wquad(px - 0.09f, y0 + 0.68f, px + 0.09f, y0 + 0.85f, z0, pt);
            }
        } else {
            uint32_t h = sp_hash((uint32_t)idx * 91u + 13u);
            int side = (h & 1u) ? 1 : -1;
            float rx = s->cx0 + (float)side * (hw - 0.18f);
            if ((h & 2u)) {
                /* sagebrush tuft */
                px_t sg = fogc(col[C_SAGE], fog), sgl = fogc(col[C_SAGE_LT], fog);
                wquad(rx - 0.26f, y0, rx + 0.26f, y0 + 0.34f, z0 + 1.2f, sg);
                wquad(rx - 0.16f, y0 + 0.22f, rx + 0.12f, y0 + 0.44f, z0 + 1.2f, sgl);
            } else {
                /* roadside canyon rock */
                px_t rk = fogc(col[C_ROCK], fog), rkl = fogc(col[C_MESA_LIT], fog);
                wquad(rx - 0.24f, y0, rx + 0.24f, y0 + 0.28f, z0 + 1.4f, rk);
                wquad(rx - 0.18f, y0 + 0.14f, rx + 0.04f, y0 + 0.30f, z0 + 1.4f, rkl);
            }
        }
    }

    if (s->flags & F_BLOCK) {
        if (!(s->flags & F_MOVING) && sp_hash((uint32_t)idx * 31u + 5u) % 3u)
            draw_cactus(s, idx, fog);
        else
            draw_crate(s, idx, fog);
    }

    if (s->flags & F_ORB) {
        float mid_z = z0 + SEG_LEN * 0.5f;
        float bob = sp_sin(gtime * 6 + (float)(idx & 63)) * 0.25f;
        int ox, oy;
        float sc;
        if (project((s->cx0 + s->cx1) * 0.5f + s->orel, surface_y(mid_z) + 1.15f + bob, mid_z, &ox, &oy, &sc)
            && sc < 90) {
            int r = (int)(0.82f * sc);
            float xs = sp_cos(gtime * 3.2f + (float)(idx & 7));
            if (xs > -0.18f && xs < 0.18f) xs = xs < 0 ? -0.18f : 0.18f;
            draw_sheriff_badge(ox, oy, r, xs, fog);
        }
    }
}

/* richly tangled, shaded organic desert tumbleweed brush sphere */
static void draw_weed_cols(int x, int y, int br, float spin, float yaw, bool gold, px_t dk, px_t md, px_t lt)
{
    if (gold) {
        md = sp_mix(md, RGB(255, 208, 48), 150);
        lt = sp_mix(lt, RGB(255, 248, 198), 185);
        sp_ellipse_add(x, y, br + 5, br + 5, RGB(52, 34, 6));
    }
    float r = (float)br;
    /* organic protruding dry twigs spinning with the roll */
    for (int i = 0; i < 12; i++) {
        float a = (float)i * (SP_TAU / 12.0f) + spin * SP_TAU * ((i & 1) ? 0.55f : -0.35f) + yaw;
        float c = sp_cos(a), s = sp_sin(a), k = 1.15f + 0.12f * (float)(i % 3);
        px_t tc = (i % 3 == 0) ? lt : (i & 1) ? dk : md;
        sp_line(x + (int)(c * r * 0.78f), y + (int)(s * r * 0.78f),
                x + (int)(c * r * k - s * r * 0.22f), y + (int)(s * r * k + c * r * 0.22f), tc);
    }
    /* layered shaded brush core: dark core -> mid tan -> sunlit upper-left ochre rim */
    sp_disc(x, y, br, dk);
    sp_disc(x - br * 10 / 100, y - br * 12 / 100, br * 84 / 100, md);
    if (br >= 7)
        sp_disc(x - br * 22 / 100, y - br * 24 / 100, br * 52 / 100, sp_mix(md, lt, 110));
    /* criss-crossing tangled twigs */
    for (int i = 0; i < 12; i++) {
        float a = yaw + (float)i * 1.142f + spin * ((i & 1) ? 1.35f : -0.95f), b = a + 1.45f + 0.48f * (float)(i % 4);
        sp_line(x + (int)(sp_cos(a) * r * 0.92f), y + (int)(sp_sin(a) * r * 0.92f),
                x + (int)(sp_cos(b) * r * 0.92f), y + (int)(sp_sin(b) * r * 0.92f),
                (i % 3 == 0) ? lt : (i & 1) ? dk : md);
    }
    /* rolling concentric brush hoops */
    int lim = (br - 1) * (br - 1);
    for (int k = 0; k < 3; k++) {
        float ph = spin + (float)k * 0.3333f;
        ph -= floorf(ph);
        float ring_y = (ph * 2 - 1) * r;
        float ex = r * 0.97f, ey = r * 0.22f;
        int px = 0, py = 0;
        bool pin = false;
        for (int i = 0; i <= 14; i++) {
            float a = (float)i * (SP_TAU / 14);
            int dx = (int)(ex * sp_cos(a)), dy = (int)(ring_y + ey * sp_sin(a));
            bool in = dx * dx + dy * dy <= lim;
            if (in && pin) {
                sp_line(x + px, y + py, x + dx, y + dy, k == 1 ? dk : lt);
            }
            px = dx; py = dy; pin = in;
        }
    }
}

static void draw_weed(int x, int y, int br, float spin, float yaw, bool gold)
{
    draw_weed_cols(x, y, br, spin, yaw, gold, col[C_WEED_DK], col[C_WEED], col[C_WEED_LT]);
}

static void draw_ball(bool with_trail)
{
    int x, y;
    float sc;

    if (with_trail) {
        /* dynamic golden desert dust puffs kicking up behind */
        for (int i = 1; i < n_trail - 1; i += 2) {
            float t = (float)i / (float)n_trail;
            float sy = surface_y(trail[i].z);
            if (trail[i].y - BALL_R > sy + 0.30f)
                continue;
            float side = (i & 2) ? 0.38f : -0.38f;
            if (!project(trail[i].x + side, sy + 0.12f + (1.0f - t) * 0.42f, trail[i].z, &x, &y, &sc))
                continue;
            int rx = (int)(sc * (0.42f - 0.18f * t));
            if (rx < 2) rx = 2;
            if (rx > 11) rx = 11;
            int ry = rx / 2 + 1;
            px_t dc = sp_mix(col[C_SAND_A], boost_t > 0 ? sp_mix(col[C_DUST], col[C_STAR], 140) : col[C_DUST],
                             110 + (int)(140 * t));
            sp_ellipse(x, y, rx, ry, dc);
            if (rx >= 4)
                sp_ellipse(x - 1, y - 1, rx * 6 / 10, ry * 6 / 10 > 1 ? ry * 6 / 10 : 1, sp_mix(dc, SP_WHITE, 70));
        }
        /* soft elliptical ground shadow directly via sp_shadow_ellipse */
        int idx;
        const seg_t *s = seg_at(ball.z, &idx);
        if (s && !(s->flags & F_GAP) && fabsf(ball.x - center_x(s, idx, ball.z)) <= s->w * 0.5f) {
            float sy = surface_y(ball.z);
            if (project(ball.x, sy + 0.04f, ball.z, &x, &y, &sc)) {
                float above = ball.y - BALL_R - sy;
                if (above < 0) above = 0;
                float k = 1.0f - above * 0.14f;
                if (k < 0.35f) k = 0.35f;
                float sr = BALL_R * sc * k;
                if (sr < 3) sr = 3;
                sp_shadow_ellipse(x, y, (int)(sr * 1.18f), (int)(sr * 0.46f) + 1, 138);
            }
        }
    }

    if (!project(ball.x, ball.y, ball.z, &x, &y, &sc))
        return;
    int br = (int)(BALL_R * sc);
    if (br < 5) br = 5;
    if (br > 40) br = 40;
    draw_weed(x, y, br, ball.spin, ball.x * 0.9f, boost_t > 0);
}

static void draw(void)
{
    draw_sky();

    /* when the weed has dropped under the trail, what is nearer hides it */
    int ball_idx = -1;
    bool sunk = !dying && ball.y + BALL_R < surface_y(ball.z) - 0.2f;
    if (sunk)
        ball_idx = (int)floorf(ball.z / SEG_LEN) + base_idx;
    for (int idx = next_idx - 1; idx >= first_idx; idx--) {
        if (idx == ball_idx)
            draw_ball(false);
        draw_segment(idx);
    }
    if (!dying && !sunk)
        draw_ball(true);

    /* twigs, dust, splinters: they shrink as they fade */
    for (int i = 0; i < NSPARK; i++) {
        const spark_t *p = &sparks[i];
        if (p->life <= 0)
            continue;
        int sz = p->life > p->max * 0.4f ? p->size : p->size - 1;
        if (sz > 0)
            sp_fill((int)p->x + (int)shx, (int)p->y + (int)shy, sz, sz, p->col);
    }

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 256)));

    int d = (int)distance;
    char dist[16];
    strncpy(dist, sp_fmt("%dm", d), sizeof dist - 1);
    dist[sizeof dist - 1] = 0;
    sp_hud_row("TRAIL", dist, "BOUNTY", sp_fmt("%d", d * 10 + bonus), NULL, NULL);
    if (boost_t > 0 && !dying)
        sp_bar(166, 22, 52, 6, boost_t / 1.6f, GOLD);
    if (hint_t > 0 && !dying)
        sp_banner(SP_W / 2, 244, "HOLD LEFT / RIGHT", sp_th.bright);
}

/* ---- the game --------------------------------------------------------------- */
static void spark(float x, float y, float spd, float life, float max, px_t col, int size)
{
    for (int i = 0; i < NSPARK; i++) {
        spark_t *p = &sparks[i];
        if (p->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        p->x = x; p->y = y;
        p->vx = sp_cos(a) * spd; p->vy = sp_sin(a) * spd;
        p->life = life; p->max = max;
        p->col = col; p->size = (uint8_t)size;
        return;
    }
}

static void set_roll(void)
{
    roll_c = sp_cos(cam.roll);
    roll_s = sp_sin(cam.roll);
}

static void start(int mode)
{
    df = &DIFFS[sp_clampi(mode, 0, 2)];
    memset(segs, 0, sizeof segs);
    memset(sparks, 0, sizeof sparks);
    first_idx = next_idx = base_idx = 0;
    last_cx = 0;
    ball.x = 0; ball.y = BALL_R; ball.z = 4.0f;
    ball.vx = 0; ball.vy = 0; ball.vz = df->base_spd;
    ball.grounded = true; ball.spin = 0;
    extend_track();
    cam.x = 0; cam.y = 4.8f; cam.z = -2.6f; cam.roll = 0;
    set_roll();
    n_trail = 0; trail_acc = 0;
    distance = 0; bonus = 0; boost_t = 0;
    hint_t = 3.2f; dying = false; dying_t = 0; end_kind = 0;
    gtime = 0; shake = 0; shx = shy = 0; flash_a = 0; flash_col = SP_RED;
    set_light(sp_clampi(mode, 0, 2));
    sp_voice(SP_WV_PULSE);
    snd_start();
}

#ifdef SP_HOST
int neondrift_immortal;                     /* for long test runs: crashes do not end the game */
#endif

static void crash(int kind)
{
    if (dying)
        return;
#ifdef SP_HOST
    if (neondrift_immortal) {
        int idx;
        const seg_t *s = seg_at(ball.z, &idx);
        if (kind == 0 && s) {               /* back onto the track */
            ball.x = center_x(s, idx, ball.z);
            ball.y = surface_y(ball.z) + BALL_R + 3;
            ball.vy = 0;
        }
        neondrift_immortal++;
        return;
    }
#endif
    dying = true;
    dying_t = 0.95f;
    end_kind = kind;
    shake = 10;
    flash_a = 0.5f;
    flash_col = RGB(255, 110, 50);
    sp_snd_flush();
    sp_noise(70);
    sp_sweep(300, 70, 260);
    int x, y;
    if (project(ball.x, ball.y, ball.z, &x, &y, NULL)) {
        x = sp_clampi(x, -40, SP_W + 40);
        y = sp_clampi(y, -40, SP_H + 40);
        for (int i = 0; i < 36; i++)
            spark((float)x, (float)y, 60 + sp_rndf() * 160, 0.35f + sp_rndf() * 0.45f, 0.8f,
                  (i & 1) ? col[C_WEED_DK] : col[C_WEED_LT], 1 + sp_rnd(3));
    }
}

/* keep the numbers small: move everything REBASE segments back */
static void rebase(void)
{
    float dz = REBASE * SEG_LEN, dy = dz * SLOPE;
    base_idx += REBASE;
    ball.z -= dz; ball.y += dy;
    cam.z -= dz; cam.y += dy;
    for (int i = 0; i < n_trail; i++) { trail[i].z -= dz; trail[i].y += dy; }
}

static bool update(const sp_in_t *in, float dt)
{
    gtime += dt;
    if (gtime > 3600.0f) gtime -= 3600.0f;
    if (shake > 0) { shake -= dt * 18; if (shake < 0) shake = 0; }
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }
    shx = shake > 0.2f ? (sp_rndf() - 0.5f) * shake : 0;
    shy = shake > 0.2f ? (sp_rndf() - 0.5f) * shake : 0;

    float damp = expf(-3.71f * dt);         /* 0.94 per frame at 60 Hz */
    for (int i = 0; i < NSPARK; i++) {
        spark_t *p = &sparks[i];
        if (p->life <= 0)
            continue;
        p->x += p->vx * dt; p->y += p->vy * dt;
        p->vx *= damp; p->vy *= damp;
        p->life -= dt;
    }

    if (dying) {
        dying_t -= dt;
        return dying_t > 0;
    }

    if (hint_t > 0) hint_t -= dt;
    if (boost_t > 0) { boost_t -= dt; if (boost_t < 0) boost_t = 0; }

    /* speed grows with the distance */
    float target = df->base_spd + distance * df->accel * 0.08f;
    if (target > df->max_spd) target = df->max_spd;
    if (boost_t > 0) target *= 1.24f;
    ball.vz += (target - ball.vz) * sp_clampf(dt * 3.5f, 0, 1);

    /* steering: holding accelerates sideways, letting go brakes */
    if (in->dx)
        ball.vx += (float)in->dx * 44.0f * dt;
    else
        ball.vx *= expf(-4.2f * dt);        /* 0.015 ^ dt */
    ball.vx = sp_clampf(ball.vx, -18, 18);

    ball.x += ball.vx * dt;
    ball.z += ball.vz * dt;
    ball.spin += ball.vz * dt * 0.25f;
    if (ball.spin > 64.0f) ball.spin -= 64.0f;
    if (ball.z > 2 * REBASE * SEG_LEN)
        rebase();
    extend_track();
    float dist = (ball.z - 4.0f) * 0.5f + (float)base_idx * (SEG_LEN * 0.5f);
    if (dist > distance) distance = dist;

    /* moving blocks */
    for (int idx = first_idx; idx < next_idx; idx++) {
        seg_t *s = SEG(idx);
        if (s->flags & F_MOVING)
            s->brel = sp_sin(gtime * s->bspd + s->bph) * s->bamp;
    }

    /* gravity and the track */
    int idx = 0;
    seg_t *seg = seg_at(ball.z, &idx);
    float surf = surface_y(ball.z);
    bool on_track = seg && !(seg->flags & F_GAP)
                    && fabsf(ball.x - center_x(seg, idx, ball.z)) <= seg->w * 0.5f + 0.18f;
    if (on_track) {
        /* (a rolling ball stays down: the page's test alone would let it
         * lift off every frame once the slope drops more than 0.15 per frame) */
        if ((ball.grounded || ball.y - BALL_R <= surf + 0.15f) && ball.vy <= 1.5f) {
            if (!ball.grounded) {
                int x, y;
                if (project(ball.x, surf, ball.z, &x, &y, NULL))
                    for (int k = 0; k < 8; k++)
                        spark((float)x, (float)y, 73, 0.25f, 0.25f, col[C_DUST], 2);
                snd_thud();
            }
            ball.y = surf + BALL_R;
            ball.vy = -ball.vz * SLOPE;
            ball.grounded = true;
            /* a ramp throws the ball up and gives a boost */
            if ((seg->flags & F_RAMP) && ball.z > seg_z(idx) + SEG_LEN * 0.45f) {
                ball.vy = 11.5f;
                ball.grounded = false;
                if (boost_t < 1.4f) boost_t = 1.4f;
                snd_ramp();
                shake = 3;
            }
        } else {
            ball.vy -= 36 * dt;
            ball.y += ball.vy * dt;
            ball.grounded = false;
        }
    } else {
        ball.vy -= 38 * dt;
        ball.y += ball.vy * dt;
        ball.grounded = false;
    }

    if (ball.y < surf - 9.5f)
        crash(0);

    if (seg && !dying) {
        float mid_z = seg_z(idx) + SEG_LEN * 0.5f;
        float mid_y = surface_y(mid_z);
        float mid_cx = (seg->cx0 + seg->cx1) * 0.5f;
        if (seg->flags & F_BLOCK) {
            float bx = mid_cx + seg->brel;
            if (fabsf(ball.x - bx) < seg->bw * 0.5f + BALL_R * 0.72f
                && fabsf(ball.z - mid_z) < 0.9f + BALL_R * 0.72f
                && ball.y - BALL_R < mid_y + seg->bh - 0.15f)
                crash(1);
        }
        if ((seg->flags & F_ORB) && !dying) {
            float ox = mid_cx + seg->orel;
            float ddx = ball.x - ox, ddz = ball.z - mid_z;
            if (ddx * ddx + ddz * ddz < 1.35f * 1.35f && fabsf(ball.y - (mid_y + 1.15f)) < 1.8f) {
                seg->flags &= (uint8_t)~F_ORB;
                bonus += 250;
                if (boost_t < 1.6f) boost_t = 1.6f;
                flash_a = 0.16f;
                flash_col = GOLD;
                snd_star();
                int x, y;
                if (project(ox, mid_y + 1.15f, mid_z, &x, &y, NULL))
                    for (int k = 0; k < 14; k++)
                        spark((float)x, (float)y, 107, 0.3f, 0.3f, (k & 1) ? GOLD : col[C_STAR_LT], 2);
            }
        }
    }

    /* the trail: a point every 1/60 s */
    trail_acc += dt;
    if (trail_acc >= 1.0f / 60) {
        trail_acc -= 1.0f / 60;
        if (trail_acc > 1.0f / 60) trail_acc = 0;
        if (n_trail == NTRAIL) {
            memmove(&trail[0], &trail[1], sizeof(v3) * (NTRAIL - 1));
            n_trail--;
        }
        trail[n_trail].x = ball.x; trail[n_trail].y = ball.y; trail[n_trail].z = ball.z;
        n_trail++;
    }

    /* the camera follows and banks into the turn */
    cam.x += (ball.x - cam.x) * sp_clampf(dt * 8.5f, 0, 1);
    float cy = surf + 4.3f;
    if (ball.y + 3.6f > cy) cy = ball.y + 3.6f;
    cam.y += (cy - cam.y) * sp_clampf(dt * 7.5f, 0, 1);
    cam.z = ball.z - 6.6f;
    cam.roll += (-ball.vx * 0.014f - cam.roll) * sp_clampf(dt * 8, 0, 1);
    set_roll();
    return true;
}

static int32_t score(void) { return (int32_t)distance; }

static const char *verdict(void) { return end_kind ? "BUSTED" : "OFF TRAIL"; }

/* ---- the card in the launcher ----------------------------------------------- */
static void icon(int cx, int cy, float t)
{
    int mode = 0;
    for (int m = 1; m < 3; m++)
        if (sp_th.accent == RGB(pal[m].accent[0], pal[m].accent[1], pal[m].accent[2]))
            mode = m;
    set_light(mode);

    int top = cy - 50, hy = cy - 14, by = cy + 50, x0 = cx - 100;
    int mid = top + (hy - top) * 52 / 100;
    sp_vgrad(x0, top, 200, mid - top, col[C_SKY_TOP], col[C_SKY_MID]);
    sp_vgrad(x0, mid, 200, hy - mid, col[C_SKY_MID], col[C_SKY_LOW]);
    if (mode == 2) {
        sp_ellipse_add(cx - 58, top + 16, 14, 14, RGB(12, 18, 38));
        sp_disc(cx - 58, top + 16, 8, col[C_SUN]);
        sp_disc(cx - 55, top + 14, 7, sp_mix(col[C_SKY_TOP], col[C_SKY_MID], 120));
    } else {
        sp_ellipse_add(cx + 50, hy - 10, 26, 18, mode == 1 ? RGB(26, 11, 5) : RGB(20, 14, 5));
        sp_ellipse_add(cx + 50, hy - 10, 17, 13, mode == 1 ? RGB(36, 18, 7) : RGB(26, 18, 7));
        sp_disc(cx + 50, hy - 10, 11, col[C_SUN]);
        sp_disc(cx + 48, hy - 12, 6, SP_WHITE);
        /* wispy sunlit clouds */
        px_t cl = mode == 1 ? RGB(255, 204, 134) : RGB(255, 244, 218);
        px_t cm = mode == 1 ? RGB(236, 128, 102) : RGB(246, 198, 162);
        sp_fill(cx - 80, top + 12, 42, 2, cm); sp_fill(cx - 72, top + 10, 26, 2, cl);
        sp_fill(cx - 10, top + 8, 36, 2, cm);  sp_fill(cx - 2, top + 6, 22, 2, cl);
    }
    sp_vgrad(x0, hy, 200, by - hy, col[C_HAZE], col[C_DEEP]);
    /* layered Monument Valley mesas & buttes with sunlit rims & deep shadows */
    static const int16_t M[5][4] = {
        { -82, 46, 30, 16 }, { -34, 28, 14, 24 }, { 22, 44, 28, 12 }, { 66, 24, 12, 21 }, { 96, 32, 20, 14 }
    };
    for (int i = 0; i < 5; i++) {
        int mx = cx + M[i][0], wb = M[i][1] / 2, wt = M[i][2] / 2, h = M[i][3];
        int16_t p[8] = { (int16_t)(mx - wb), (int16_t)hy, (int16_t)(mx + wb), (int16_t)hy,
                         (int16_t)(mx + wt), (int16_t)(hy - h), (int16_t)(mx - wt), (int16_t)(hy - h) };
        if (i & 1) {
            sp_poly_fill(p, 4, col[C_MESA_NEAR]);
            int16_t lit[8] = { (int16_t)(mx + wb / 5), (int16_t)hy, (int16_t)(mx + wb), (int16_t)hy,
                               (int16_t)(mx + wt), (int16_t)(hy - h), (int16_t)(mx + wt / 4), (int16_t)(hy - h) };
            sp_poly_fill(lit, 4, col[C_MESA_LIT]);
        } else {
            sp_poly_fill(p, 4, sp_mix(col[C_HAZE], col[C_MESA_FAR], 155));
        }
    }

    int vx = cx + (int)(18 * sp_sin(t * 0.7f));
    int16_t rock[8] = { (int16_t)(vx - 5), (int16_t)hy, (int16_t)(vx + 5), (int16_t)hy,
                        (int16_t)(cx + 86), (int16_t)by, (int16_t)(cx - 86), (int16_t)by };
    int16_t road[8] = { (int16_t)(vx - 5), (int16_t)hy, (int16_t)(vx + 5), (int16_t)hy,
                        (int16_t)(cx + 74), (int16_t)by, (int16_t)(cx - 74), (int16_t)by };
    sp_poly_fill(rock, 4, col[C_ROCK]);
    sp_poly_fill(road, 4, col[C_SAND_A]);
    /* wheel-track ruts */
    sp_line(vx - 2, hy, cx - 26, by, col[C_RUT]);
    sp_line(vx + 2, hy, cx + 26, by, col[C_RUT]);
    /* canyon trail rushing forward with cacti & gleaming sheriff stars */
    float ph = t * 2.2f;
    ph -= floorf(ph);
    int lap = (int)floorf(t * 2.2f);
    for (int k = 6; k >= 0; k--) {
        float z = (float)k + 1.0f - ph;
        float p = 1.0f / (0.35f + z * 0.55f);
        float f = p / 2.86f;
        if (f > 1) f = 1;
        int y = hy + (int)((float)(by - hy) * f);
        int xm = vx + (int)((float)(cx - vx) * f);
        int hw = 5 + (int)(69 * f);
        sp_line(xm - hw, y, xm + hw, y, col[C_SAND_B]);
        if (((lap + k) % 5) == 0 && f < 0.8f && f > 0.12f) {
            int side = ((lap + k) / 5 & 1) ? 1 : -1;
            int bh = 4 + (int)(30 * f), tw = 1 + (int)(4 * f), aw = 2 + (int)(9 * f);
            int bx = xm + side * hw / 2;
            sp_shadow_ellipse(bx + 1, y, aw + tw, 2, 155);
            sp_fill(bx - tw, y - bh, 2 * tw, bh, col[C_CACTUS]);
            sp_fill(bx - tw, y - bh, tw / 2 + 1, bh, col[C_CACTUS_LT]);
            sp_fill(bx + tw / 2, y - bh, tw / 2 + 1, bh, col[C_CACTUS_DK]);
            sp_fill(bx - aw, y - bh * 6 / 10, aw, tw, col[C_CACTUS_DK]);
            sp_fill(bx - aw, y - bh * 8 / 10, tw, bh * 2 / 10 + tw, col[C_CACTUS]);
            sp_fill(bx, y - bh * 5 / 10, aw, tw, col[C_CACTUS_DK]);
            sp_fill(bx + aw - tw, y - bh * 9 / 10, tw, bh * 4 / 10 + tw, col[C_CACTUS]);
        } else if (((lap + k) % 5) == 2 && f < 0.7f && f > 0.15f) {
            int side = ((lap + k) / 5 & 1) ? -1 : 1;
            int r = 2 + (int)(9 * f);
            float xs = sp_cos(t * 3.2f);
            if (xs > -0.2f && xs < 0.2f) xs = 0.2f;
            draw_sheriff_badge(xm + side * hw / 3, y - r - 3, r, xs, 1.0f);
        }
    }
    sp_line(vx - 5, hy, cx - 74, by, col[C_EDGE]);
    sp_line(vx + 5, hy, cx + 74, by, col[C_EDGE]);
    int bx = cx + (int)(28 * sp_sin(t * 1.6f));
    /* golden dust puff + soft shadow + detailed rolling tumbleweed */
    sp_ellipse(bx - 11, cy + 33, 6, 3, col[C_DUST]);
    sp_shadow_ellipse(bx, cy + 36, 13, 4, 135);
    draw_weed(bx, cy + 25, 11, t * 1.4f, (float)bx * 0.1f, false);
}

/* Parade mascot: rolling detailed tumbleweed kicking up golden desert dust.
 * Own colours only (no sp_th). */
static void mascot(int x, int y, float t)
{
    int r = 12;
    int bounce = (int)(fabsf(sp_sin(t * 6.0f)) * 4.0f);
    int cy = y - r - bounce;
    /* golden desert dust puffs kicking up behind */
    for (int k = 0; k < 4; k++) {
        float f = fmodf(t * 2.1f + (float)k * 0.25f, 1.0f);
        int dx = x - 11 - (int)(f * 18.0f);
        int dy = y - 3 - (int)(f * 8.0f) + (k & 1) * 2;
        int rx = 5 - (int)(f * 3.0f);
        if (rx < 1) rx = 1;
        px_t dc = (k & 1) ? RGB(252, 224, 168) : RGB(236, 186, 116);
        sp_ellipse(dx, dy, rx, rx / 2 + 1, dc);
    }
    draw_weed_cols(x, cy, r, t * 1.6f, t * 2.4f, false,
                   RGB(98, 62, 28), RGB(176, 128, 66), RGB(246, 210, 132));
}

const sp_game_t game_neondrift = {
    .name = "TUMBLEWEED", .sub = "DESERT TRAIL ROLLER",
    .pal = pal, .ui = SP_UI_BLOCK, .song = &song,
    .help = { "STICK LEFT/RIGHT: STEER", "PLANK RAMPS JUMP THE GAPS", "STARS: BOOST AND +250" },
    .unit = "m", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};

#ifdef SP_HOST
/* for the test's own player */
void neondrift_probe(float *st);
void neondrift_probe(float *st)
{
    st[0] = ball.x; st[1] = ball.z; st[2] = ball.vx; st[3] = ball.vz;
    st[4] = ball.y - surface_y(ball.z); st[5] = ball.vy; st[6] = ball.grounded; st[7] = dying;
}
/* the segment `ahead` of the ball's: its middle, width, flags, block */
int neondrift_seg(int ahead, float *z0, float *cx0, float *cx1, float *w, float *blk_x, float *blk_w);
int neondrift_seg(int ahead, float *z0, float *cx0, float *cx1, float *w, float *blk_x, float *blk_w)
{
    int idx = (int)floorf(ball.z / SEG_LEN) + base_idx + ahead;
    if (idx < first_idx || idx >= next_idx)
        return -1;
    const seg_t *s = SEG(idx);
    *z0 = seg_z(idx); *cx0 = s->cx0; *cx1 = s->cx1; *w = s->w;
    *blk_x = (s->cx0 + s->cx1) * 0.5f + s->brel; *blk_w = s->bw;
    return s->flags;
}
#endif
