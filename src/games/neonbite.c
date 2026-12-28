/* neonbite.c -- CHEESE CHASE: MOUSE IN THE KITCHEN (SPARKADE's NEONBITE in a world of its own).
 *
 * A mouse clears a kitchen of crumbs, 19 x 21 tiles between the counters,
 * while four cats hunt it; a wedge of cheese lies in each corner, and for a
 * few seconds after eating one the cats run from the mouse. Three kitchens,
 * taken in turn; morning, evening and night are the three modes.
 *
 * In the code the names are still SPARKADE's: the phantoms are the cats, an
 * arc core is a cheese, overcharge is the mouse's courage, the relic is the
 * strawberry in the middle.
 *
 * The kitchen (floor tiles, counters, crumbs) is painted once per stage
 * into a buffer of one byte per pixel, a colour number each, and copied
 * through a palette every frame; an eaten crumb is erased from the buffer.
 */
#include "../sp.h"
#include <math.h>
#include <string.h>

#define COLS 19
#define ROWS 21
#define T    11                         /* pixels per tile */
#define BX   15                         /* screen pixel of wall line 0 */
#define BY   46
#define MG   2                          /* buffer margin: the frame around the kitchen */
#define BW   (COLS * T + 1 + 2 * MG)    /* 214 */
#define BH   (ROWS * T + 1 + 2 * MG)    /* 236 */
#define PXS  0.45f                      /* the original's pixel lengths (tile 24) in ours */
#define RAD  5.0f                       /* mouse and cat radius (0.44 tiles) */

#define C_OC     RGB(255, 206, 40)      /* cheese */
#define C_RELIC  RGB(236, 56, 70)       /* strawberry */
#define C_GREEN  RGB(120, 230, 120)
#define C_CRUMB  RGB(170, 100, 36)
#define C_FUR_DARK RGB(68, 72, 94)      /* high-contrast charcoal mouse on bright kitchen floors */
#define C_FUR    RGB(178, 182, 200)     /* moonlit silver mouse on dark night floor / HUD / boot */
static inline px_t mouse_coat(int w) { return w == 2 ? C_FUR : C_FUR_DARK; }
#define C_BRAVE  RGB(255, 214, 80)      /* the mouse full of cheese */
#define C_SCARED RGB(124, 184, 255)     /* a cat that has lost its nerve */

/* the colour numbers in the buffer */
enum {
    I_LINE, I_FLOOR_A, I_FLOOR_B, I_FLOOR_GLOSS, I_SHADOW, I_SHADOW2,
    I_TOP, I_TOP2, I_HL, I_FRONT, I_FRONT_DK,
    I_CRUMB, I_CRUMB_HI, I_CRUMB2, I_HOLE, I_HOLE2, I_CUSH, I_CUSH2, I_FLAP,
    I_PLATE, I_PLATE2, I_POT, I_LEAF, I_N
};

/* Warm Parisian bistro kitchen: morning sunlit cream & sage, evening terracotta, cozy midnight */
static const uint8_t WORLD[3][I_N][3] = {
    { { 36, 48, 52 },   { 252, 238, 206 }, { 242, 214, 164 }, { 255, 250, 232 },
      { 188, 156, 114 }, { 216, 188, 144 },
      { 108, 164, 146 }, { 96, 150, 134 }, { 190, 230, 212 }, { 64, 114, 104 }, { 44, 80, 76 },
      { 214, 142, 42 }, { 255, 216, 112 }, { 132, 76, 20 }, { 28, 18, 16 }, { 132, 98, 72 },
      { 218, 74, 82 },  { 246, 144, 142 }, { 198, 148, 88 },
      { 255, 255, 252 }, { 196, 216, 228 }, { 228, 76, 56 },  { 66, 164, 72 } },
    { { 64, 24, 28 },   { 254, 222, 174 }, { 242, 192, 134 }, { 255, 240, 206 },
      { 184, 126, 84 }, { 214, 160, 110 },
      { 196, 98, 68 },  { 178, 84, 58 },  { 246, 160, 118 }, { 136, 52, 44 },  { 94, 34, 32 },
      { 176, 98, 28 },  { 252, 192, 86 }, { 96, 44, 12 },    { 34, 14, 12 },   { 146, 88, 60 },
      { 86, 108, 184 }, { 148, 168, 226 }, { 226, 174, 102 },
      { 255, 246, 226 }, { 224, 196, 168 }, { 248, 196, 56 }, { 84, 154, 60 } },
    { { 18, 18, 42 },   { 86, 96, 142 },   { 70, 80, 124 },   { 114, 126, 172 },
      { 36, 42, 76 },   { 52, 60, 98 },
      { 116, 112, 172 }, { 102, 98, 156 }, { 174, 170, 226 }, { 68, 64, 118 },  { 44, 42, 84 },
      { 255, 224, 132 }, { 255, 248, 204 }, { 182, 142, 68 }, { 8, 8, 18 },     { 42, 46, 78 },
      { 152, 62, 92 },  { 200, 106, 136 }, { 126, 114, 138 },
      { 216, 224, 250 }, { 154, 164, 210 }, { 196, 74, 92 },  { 64, 138, 112 } },
};
static px_t wcol(int world, int i) { return RGB(WORLD[world][i][0], WORLD[world][i][1], WORLD[world][i][2]); }

/* tiles */
enum { E_EMPTY, E_WALL, E_DOT, E_CORE, E_GATE, E_HOUSE, E_TUNNEL };

static const char *const MAZES[3][ROWS] = {
    {
        "###################",
        "#........#........#",
        "#o##.###.#.###.##o#",
        "#.................#",
        "#.##.#.#####.#.##.#",
        "#....#...#...#....#",
        "####.### # ###.####",
        "####.#       #.####",
        "####.# ##-## #.####",
        "T   .  #GGG#  .   T",
        "####.# ##### #.####",
        "####.#       #.####",
        "####.# ##### #.####",
        "#........#........#",
        "#.##.###.#.###.##.#",
        "#o.#.....P.....#.o#",
        "##.#.#.#####.#.#.##",
        "#....#...#...#....#",
        "#.######.#.######.#",
        "#.................#",
        "###################",
    },
    {
        "###################",
        "#...#.........#...#",
        "#o#.#.###.###.#.#o#",
        "#.#.............#.#",
        "#.#.##.#####.##.#.#",
        "#......#...#......#",
        "####.#.# # #.#.####",
        "####.#       #.####",
        "####.# ##-## #.####",
        "T   .  #GGG#  .   T",
        "####.# ##### #.####",
        "####.#       #.####",
        "#....# ##### #....#",
        "#.##.....#.....##.#",
        "#o.#.###.#.###.#.o#",
        "##.#.....P.....#.##",
        "#..#.###.#.###.#..#",
        "#.##.....#.....##.#",
        "#....###.#.###....#",
        "#.................#",
        "###################",
    },
    {
        "###################",
        "#........#........#",
        "#o######.#.######o#",
        "#....#.......#....#",
        "###..#.##.##.#..###",
        "#....#.......#....#",
        "#.####.# # #.####.#",
        "#......     ......#",
        "####.# ##-## #.####",
        "T   .  #GGG#  .   T",
        "####.# ##### #.####",
        "#......     ......#",
        "#.####.#####.####.#",
        "#....#...#...#....#",
        "#.##.#.#.#.#.#.##.#",
        "#o.#...#.P.#...#.o#",
        "##.###.#.#.#.###.##",
        "#........#........#",
        "#.###.#######.###.#",
        "#.................#",
        "###################",
    },
};

/* directions: 0 up, 1 right, 2 down, 3 left */
static const int8_t DX[4] = { 0, 1, 0, -1 };
static const int8_t DY[4] = { -1, 0, 1, 0 };
static const int8_t OPP[4] = { 2, 3, 0, 1 };

typedef struct {
    float player, ghost, fright, eaten, fright_time, jagged;
    uint8_t bolt_rate;
} diff_t;
static const diff_t DIFFS[3] = {
    { 5.5f,  4.55f, 2.9f,  10.2f, 7.5f, 1.0f,  11 },
    { 6.45f, 5.55f, 3.35f, 11.4f, 5.6f, 1.38f, 15 },
    { 7.35f, 6.55f, 3.8f,  12.6f, 4.2f, 1.75f, 20 },
};

typedef struct {
    px_t color, trim, eye;              /* coat, markings/accent, eye colour */
    int8_t scatter_x, scatter_y, home_x, home_y;
    float release;
} pdef_t;
static const pdef_t PDEFS[4] = {
    /* 0: Ginger Tabby (orange + rust stripes, emerald eyes) */
    { RGB(238, 128, 34),  RGB(172, 68, 16),  RGB(96, 232, 110), 17, 1,  9,  7, 0.0f },
    /* 1: Tuxedo Black-and-White (charcoal + crisp white chest/paws, amber eyes) */
    { RGB(44, 46, 64),    RGB(246, 246, 252), RGB(255, 218, 72), 1,  1,  8,  9, 2.2f },
    /* 2: Cream Siamese (warm cream + chocolate points, sapphire-blue eyes) */
    { RGB(240, 218, 184), RGB(112, 72, 52),  RGB(86, 186, 255), 17, 19, 9,  9, 5.0f },
    /* 3: Smoky Blue (Russian blue-grey + silver-slate sheen, bright gold-lime eyes) */
    { RGB(104, 130, 166), RGB(178, 198, 224), RGB(224, 248, 92), 1,  19, 10, 9, 8.0f },
};

enum { M_HOUSE, M_EXITING, M_ACTIVE, M_EATEN };
typedef struct {
    float x, y, wobble, release;
    int8_t dir, mode;
    int16_t last_key;
} phantom_t;

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t big; } spark_t;
typedef struct { float x1, y1, x2, y2, life, max, jag; px_t col; } arc_t;
typedef struct { float x, y, life; px_t col; char text[10]; } popup_t;

#define N_SPARK 128
#define N_ARC   6
#define N_POP   6
#define N_TRAIL 14

enum { S_READY, S_PLAY, S_DYING, S_CLEAR };

static const diff_t *df;
static uint8_t grid[ROWS][COLS];
static uint8_t *wallbuf;                /* BW x BH colour numbers */
static px_t *pal, *pal_white;           /* 256 each */
static spark_t *sparks;
static arc_t arcs[N_ARC];
static popup_t pops[N_POP];
static phantom_t ph[4];

static struct {
    float x, y, mouth;
    int8_t dir, next, spawn_x, spawn_y;
    int16_t trail[N_TRAIL][2];
    int n_trail;
} pl;

static struct { bool active; float timer; int count, points; } relic;

static int state;
static float state_t, ready_len;
static int32_t pts;
static int world, stage, lives, total_dots, dots_left, eat_combo;
static bool extra_given, scatter, chomp;
static float fright, fright_len, wave_t;
static float gtime, shake, flash, spot_t;
static px_t flash_col;
static uint32_t tick;
static int shx, shy;
#ifdef SP_HOST
#include <stdlib.h>
static bool test_god;
#endif

/* ---- small helpers ------------------------------------------------------------ */
static int fl(float v) { return (int)floorf(v); }
static int rnd0(float v) { return (int)floorf(v + 0.5f); }      /* JavaScript's Math.round */
static float hyp(float a, float b) { return sqrtf(a * a + b * b); }

/* centre of a tile on the screen (continuous: pixel k covers k .. k+1) */
static float wx(float tx) { return (float)(BX + shx) + (tx + 0.5f) * T + 0.5f; }
static float wy(float ty) { return (float)(BY + shy) + (ty + 0.5f) * T + 0.5f; }

static int tile_at(int c, int r)
{
    if (r < 0 || r >= ROWS) return E_WALL;
    if (c < 0 || c >= COLS) return r == 9 ? E_TUNNEL : E_WALL;
    return grid[r][c];
}
static bool player_can(int c, int r)
{
    int t = tile_at(c, r);
    return t != E_WALL && t != E_GATE && t != E_HOUSE;
}
static bool phantom_can(int c, int r)
{
    int t = tile_at(c, r);
    return t != E_WALL && t != E_GATE && t != E_HOUSE;
}

/* ---- effects ------------------------------------------------------------------ */
static void spawn_sparks(float x, float y, px_t col, int count, float speed)
{
    if (!sparks) return;
    int k = 0;
    for (int i = 0; i < count; i++) {
        while (k < N_SPARK && sparks[k].life > 0) k++;
        if (k >= N_SPARK) return;
        float a = sp_rndf() * SP_TAU;
        float s = speed * PXS * (0.35f + sp_rndf() * 0.85f);
        spark_t *p = &sparks[k];
        p->x = x - (float)shx; p->y = y - (float)shy;
        p->vx = sp_cos(a) * s; p->vy = sp_sin(a) * s;
        p->life = 0.25f + sp_rndf() * 0.35f;
        p->col = col;
        p->big = sp_rndf() < 0.45f;
    }
}

static void spawn_arc(float x1, float y1, float x2, float y2, px_t col, float life, float jag)
{
    arc_t *best = &arcs[0];
    for (int i = 0; i < N_ARC; i++)
        if (arcs[i].life < best->life) best = &arcs[i];
    best->x1 = x1 - (float)shx; best->y1 = y1 - (float)shy;
    best->x2 = x2 - (float)shx; best->y2 = y2 - (float)shy;
    best->col = col; best->life = best->max = life; best->jag = jag * PXS;
}

static void spawn_popup(float x, float y, const char *text, px_t col)
{
    popup_t *best = &pops[0];
    for (int i = 0; i < N_POP; i++)
        if (pops[i].life < best->life) best = &pops[i];
    best->x = x - (float)shx; best->y = y - (float)shy;
    best->col = col; best->life = 0.95f;
    strncpy(best->text, text, sizeof best->text - 1);
    best->text[sizeof best->text - 1] = 0;
}

/* ---- sounds: squeaks, nibbling, a cat's complaint ------------------------------ */
static void snd_ready(void) { sp_sweep(1200, 1900, 50); sp_quiet(30); sp_sweep(1300, 2200, 60); }
static void snd_nibble(bool hi) { sp_sweep(hi ? 980 : 760, hi ? 700 : 540, 16); }
static void snd_hole(void) { sp_sweep(820, 300, 44); }
static void snd_power(void)
{
    sp_snd_flush();
    sp_sweep(900, 2100, 60);
    sp_sweep(1400, 2700, 60);
}
static void snd_treat(void)
{
    sp_snd_flush();
    sp_tone(988, 40); sp_tone(1319, 40); sp_tone(1976, 70);
}
static void snd_meow(int combo)
{
    unsigned f = 640 + (unsigned)combo * 110;
    sp_snd_flush();
    sp_sweep(f, f * 2, 50);
    sp_sweep(f * 2, f * 3 / 4, 90);
}
static void snd_caught(void)
{
    sp_snd_flush();
    sp_noise(50);
    sp_sweep(1800, 600, 140);
    sp_sweep(900, 260, 140);
}
static void snd_clear(void)
{
    sp_snd_flush();
    sp_tone(1047, 70); sp_tone(1319, 70); sp_tone(1568, 70); sp_tone(2093, 130);
}

static void add_score(int n, float x, float y, bool pop, px_t col)
{
    pts += n;
    if (!extra_given && pts >= 10000) {
        extra_given = true;
        if (lives < 5) lives++;
        spawn_popup(wx(pl.x), wy(pl.y) - 12, "+1 MOUSE!", C_GREEN);
        snd_clear();
    }
    if (pop)
        spawn_popup(x, y, sp_fmt("+%d", n), col);
}

/* ---- the kitchen ---------------------------------------------------------------- */
static void buf_fill(int x, int y, int w, int h, int v)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > BW) w = BW - x;
    if (y + h > BH) h = BH - y;
    for (int j = 0; j < h && w > 0; j++)
        memset(&wallbuf[(y + j) * BW + x], v, (size_t)w);
}

static bool is_wall(int c, int r)
{
    if (r < 0 || r >= ROWS || c < 0 || c >= COLS) return true;
    return grid[r][c] == E_WALL;
}

static int floor_of(int c, int r) { return ((c + r) & 1) ? I_FLOOR_A : I_FLOOR_B; }

/* a tile is the 11 x 11 pixels from (x0, y0); its middle is (x0 + 5, y0 + 5) */
static void paint_tile(int c, int r)
{
    int x0 = c * T + MG + 1, y0 = r * T + MG + 1;
    int t = grid[r][c];
    if (t == E_WALL) {
        /* 3D-extruded Parisian bistro counter: crisp sunlit countertop bevel, deep front face */
        bool up = is_wall(c, r - 1), dn = is_wall(c, r + 1), lf = is_wall(c - 1, r), rt = is_wall(c + 1, r);
        buf_fill(x0, y0, T, T, ((c + r) & 1) ? I_TOP : I_TOP2);
        if (!up) buf_fill(x0, y0 + 1, T, 2, I_HL);
        if (!lf) buf_fill(x0 + 1, y0, 1, T, I_HL);
        if (!dn) {
            buf_fill(x0, y0 + T - 5, T, 1, I_LINE);
            buf_fill(x0, y0 + T - 4, T, 2, I_FRONT);
            buf_fill(x0, y0 + T - 2, T, 1, I_FRONT_DK);
        }
        if (!up) buf_fill(x0, y0, T, 1, I_LINE);
        if (!dn) buf_fill(x0, y0 + T - 1, T, 1, I_LINE);
        if (!lf) buf_fill(x0, y0, 1, T, I_LINE);
        if (!rt) buf_fill(x0 + T - 1, y0, 1, T, I_LINE);
        /* ceramic dishware & herbs standing on wide counters */
        bool inside = up && dn && lf && rt && c > 0 && c < COLS - 1 && r > 0 && r < ROWS - 1;
        if (inside) {
            uint32_t h = sp_hash((uint32_t)(c * 37 + r * 101 + stage * 7));
            if ((h & 3) == 0) {                         /* porcelain plate with gloss rim */
                buf_fill(x0 + 3, y0 + 2, 5, 7, I_PLATE);
                buf_fill(x0 + 2, y0 + 3, 7, 5, I_PLATE);
                buf_fill(x0 + 4, y0 + 4, 3, 3, I_PLATE2);
                wallbuf[(y0 + 3) * BW + x0 + 4] = I_FLOOR_GLOSS;
            } else if ((h & 3) == 1) {                  /* ripe heirloom tomato with basil leaf */
                buf_fill(x0 + 3, y0 + 4, 5, 4, I_POT);
                buf_fill(x0 + 4, y0 + 3, 3, 6, I_POT);
                wallbuf[(y0 + 4) * BW + x0 + 4] = I_PLATE;
                buf_fill(x0 + 4, y0 + 2, 3, 1, I_LEAF);
                buf_fill(x0 + 5, y0 + 1, 1, 2, I_LEAF);
            }
        }
        return;
    }
    if (t == E_GATE) {                  /* the cozy wooden cat flap */
        buf_fill(x0, y0, T, T, I_FRONT);
        buf_fill(x0, y0 + 2, T, 7, I_LINE);
        buf_fill(x0 + 1, y0 + 3, T - 2, 5, I_FLAP);
        buf_fill(x0 + 1, y0 + 4, T - 2, 1, I_HL);
        return;
    }
    if (t == E_HOUSE) {                 /* warm woven plaid cat blanket */
        for (int y = 0; y < T; y++)
            for (int x = 0; x < T; x++)
                wallbuf[(y0 + y) * BW + x0 + x] =
                    (uint8_t)((((c * T + x) & 3) == 0) != (((y + 1) & 3) == 0) ? I_CUSH2 : I_CUSH);
        buf_fill(x0, y0, T, 2, I_SHADOW);
        return;
    }
    /* warm cream-and-honey checkered kitchen tile with subtle ceramic gloss */
    buf_fill(x0, y0, T, T, floor_of(c, r));
    if (((c + r) & 1) == 1) {
        wallbuf[(y0 + 1) * BW + x0 + 1] = I_FLOOR_GLOSS;
        wallbuf[(y0 + 1) * BW + x0 + 2] = I_FLOOR_GLOSS;
        wallbuf[(y0 + 2) * BW + x0 + 1] = I_FLOOR_GLOSS;
    }
    /* unmistakable 3D counter drop shadow onto floor tiles below & right */
    if (is_wall(c, r - 1) || tile_at(c, r - 1) == E_GATE) {
        buf_fill(x0, y0, T, 2, I_SHADOW);
        buf_fill(x0, y0 + 2, T, 1, I_SHADOW2);
    }
    if (is_wall(c - 1, r))
        buf_fill(x0, y0, 1, T, I_SHADOW2);
    if (t == E_TUNNEL) {                /* a mouse hole in the skirting */
        bool left = c == 0;
        int xo = left ? 0 : x0 + 4;
        buf_fill(xo, y0, left ? x0 + 7 : BW - xo, T, I_HOLE);
        buf_fill(left ? x0 + 7 : x0 + 2, y0 + 1, 2, T - 2, I_HOLE2);
        buf_fill(left ? x0 + 5 : x0 + 4, y0, 2, 1, I_HOLE2);
        buf_fill(left ? x0 + 5 : x0 + 4, y0 + T - 1, 2, 1, I_HOLE2);
    } else if (t == E_DOT) {            /* crisp golden pastry crumb with warm glint */
        buf_fill(x0 + 4, y0 + 4, 3, 3, I_CRUMB);
        wallbuf[(y0 + 4) * BW + x0 + 4] = I_CRUMB_HI;
        wallbuf[(y0 + 6) * BW + x0 + 5] = I_CRUMB2;
        wallbuf[(y0 + 6) * BW + x0 + 6] = I_CRUMB2;
        wallbuf[(y0 + 5) * BW + x0 + 6] = I_CRUMB2;
    }
}

static void load_maze(int stage_num)
{
    const char *const *raw = MAZES[(stage_num - 1) % 3];
    total_dots = 0;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            char ch = raw[r][c];
            uint8_t t = E_EMPTY;
            if (ch == '#') t = E_WALL;
            else if (ch == '.') { t = E_DOT; total_dots++; }
            else if (ch == 'o') { t = E_CORE; total_dots++; }
            else if (ch == '-') t = E_GATE;
            else if (ch == 'G') t = E_HOUSE;
            else if (ch == 'T') t = E_TUNNEL;
            else if (ch == 'P') { pl.spawn_x = (int8_t)c; pl.spawn_y = (int8_t)r; }
            grid[r][c] = t;
        }
    dots_left = total_dots;
    if (!wallbuf) return;

    /* the picture */
    memset(wallbuf, I_LINE, BW * BH);
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
            paint_tile(c, r);
}

static void erase_dot(int c, int r)
{
    if (!wallbuf) return;
    buf_fill(c * T + MG + 5, r * T + MG + 5, 3, 3, floor_of(c, r));
}

static void make_palettes(void)
{
    memset(pal, 0, 2 * 256 * sizeof(px_t));
    for (int i = 0; i < I_N; i++)
        pal[i] = pal_white[i] = wcol(world, i);
    /* stage cleared: the counters flash */
    pal_white[I_TOP] = pal[I_HL];
    pal_white[I_HL] = SP_WHITE;
    pal_white[I_FRONT] = pal[I_TOP];
}

static void reset_actors(void)
{
    pl.x = pl.spawn_x; pl.y = pl.spawn_y;
    pl.dir = pl.next = 3;
    pl.mouth = 0;
    pl.n_trail = 0;
    fright = 0; eat_combo = 0; wave_t = 0; scatter = true;

    float boost = (float)(stage - 1) * 0.05f;
    if (boost > 0.28f) boost = 0.28f;
    for (int i = 0; i < 4; i++) {
        phantom_t *p = &ph[i];
        p->x = PDEFS[i].home_x; p->y = PDEFS[i].home_y;
        p->dir = i == 0 ? 3 : 0;
        p->mode = i == 0 ? M_ACTIVE : M_HOUSE;
        p->release = PDEFS[i].release * (1 - boost);
        if (p->release < 0.4f) p->release = 0.4f;
        p->wobble = sp_rndf() * SP_TAU;
        p->last_key = -1;
    }
}

/* ---- the game ------------------------------------------------------------------ */
static void start(int mode)
{
    df = &DIFFS[sp_clampi(mode, 0, 2)];
    world = sp_clampi(mode, 0, 2);
    sp_voice(SP_WV_PULSE);
#ifdef SP_HOST
    test_god = getenv("NB_GOD") != NULL;
#endif
    wallbuf = sp_alloc(BW * BH);
    pal = sp_alloc(2 * 256 * sizeof(px_t));
    sparks = sp_alloc(N_SPARK * sizeof(spark_t));
    if (!pal || !sparks) wallbuf = NULL;
    pal_white = pal ? pal + 256 : NULL;
    if (wallbuf) make_palettes();

    pts = 0; stage = 1; lives = 3;
    extra_given = false; chomp = false;
    relic.active = false; relic.count = 0;
    memset(arcs, 0, sizeof arcs);
    memset(pops, 0, sizeof pops);
    gtime = 0; shake = 0; flash = 0; shx = shy = 0; tick = 0;
    load_maze(stage);
    reset_actors();
    state = S_READY;
    state_t = ready_len = 1.35f;
    spot_t = 1.0f;
    snd_ready();
}

static void next_stage(void)
{
    stage++;
    relic.active = false; relic.count = 0;
    load_maze(stage);
    reset_actors();
    state = S_READY;
    state_t = ready_len = 1.35f;
    spot_t = 1.0f;
}

static void activate_overcharge(float px, float py)
{
    fright_len = df->fright_time - (float)(stage - 1) * 0.45f;
    if (fright_len < 2.6f) fright_len = 2.6f;
    fright = fright_len;
    eat_combo = 0;
    shake = 7;
    flash = 0.32f; flash_col = C_OC;
    spawn_sparks(px, py, C_OC, 24, 210);
    snd_power();
    for (int i = 0; i < 4; i++)
        if (ph[i].mode == M_ACTIVE) {
            ph[i].dir = OPP[ph[i].dir];
            ph[i].last_key = -1;
            spawn_arc(px, py, wx(ph[i].x), wy(ph[i].y), C_OC, 0.28f, 18);
        }
}

static void update_player(float dt)
{
    float m = (float)(stage - 1) * 0.045f;
    if (m > 0.24f) m = 0.24f;
    float speed = df->player * (1 + m) * (fright > 0 ? 1.07f : 1.0f);
    float step = speed * dt;
    if (step > 0.45f) step = 0.45f;

    /* turning back is always allowed */
    if (pl.next == OPP[pl.dir]) pl.dir = pl.next;

    int cx = rnd0(pl.x), cy = rnd0(pl.y);
    int ddx = DX[pl.dir], ddy = DY[pl.dir];

    /* the remembered turn, taken at the centre of a tile */
    if (pl.next != pl.dir) {
        float dc = fabsf(pl.x - (float)cx) + fabsf(pl.y - (float)cy);
        float tx = pl.x + (float)ddx * step, ty = pl.y + (float)ddy * step;
        bool crosses =
            (ddx > 0 && pl.x <= (float)cx && tx >= (float)cx) ||
            (ddx < 0 && pl.x >= (float)cx && tx <= (float)cx) ||
            (ddy > 0 && pl.y <= (float)cy && ty >= (float)cy) ||
            (ddy < 0 && pl.y >= (float)cy && ty <= (float)cy);
        if ((crosses || dc <= 0.28f) && player_can(cx + DX[pl.next], cy + DY[pl.next])) {
            float used = step < dc ? step : dc;
            pl.x = (float)cx; pl.y = (float)cy;
            pl.dir = pl.next;
            step -= used;
            if (step < 0) step = 0;
        }
    }

    cx = rnd0(pl.x); cy = rnd0(pl.y);
    ddx = DX[pl.dir]; ddy = DY[pl.dir];
    float nx = pl.x + (float)ddx * step, ny = pl.y + (float)ddy * step;
    bool blocked = false;
    if (ddx > 0) {
        if (nx > (float)cx && !player_can(cx + 1, cy)) { nx = (float)cx; blocked = true; }
        ny = (float)cy;
    } else if (ddx < 0) {
        if (nx < (float)cx && !player_can(cx - 1, cy)) { nx = (float)cx; blocked = true; }
        ny = (float)cy;
    } else if (ddy > 0) {
        if (ny > (float)cy && !player_can(cx, cy + 1)) { ny = (float)cy; blocked = true; }
        nx = (float)cx;
    } else {
        if (ny < (float)cy && !player_can(cx, cy - 1)) { ny = (float)cy; blocked = true; }
        nx = (float)cx;
    }
    float moved = hyp(nx - pl.x, ny - pl.y);
    pl.x = nx; pl.y = ny;
    if (moved > 0.001f) pl.mouth += dt * 15;

    if (blocked && pl.next != pl.dir && player_can(cx + DX[pl.next], cy + DY[pl.next]))
        pl.dir = pl.next;

    /* through the mouse hole, out at the other side */
    if (pl.x < -0.5f) {
        pl.x = COLS - 0.51f;
        pl.n_trail = 0;
        spawn_sparks(wx(COLS - 1), wy(9), C_FUR, 10, 110);
        snd_hole();
    } else if (pl.x > COLS - 0.5f) {
        pl.x = -0.49f;
        pl.n_trail = 0;
        spawn_sparks(wx(0), wy(9), C_FUR, 10, 110);
        snd_hole();
    }

    /* where it has been (positions without the shake): for its footprints */
    float px = wx(pl.x), py = wy(pl.y);
    memmove(pl.trail[1], pl.trail[0], sizeof pl.trail[0] * (N_TRAIL - 1));
    pl.trail[0][0] = (int16_t)(fl(px) - shx);
    pl.trail[0][1] = (int16_t)(fl(py) - shy);
    if (pl.n_trail < N_TRAIL) pl.n_trail++;

    int tx = rnd0(pl.x), ty = rnd0(pl.y);
    if (ty >= 0 && ty < ROWS && tx >= 0 && tx < COLS) {
        int cell = grid[ty][tx];
        if (cell == E_DOT) {
            grid[ty][tx] = E_EMPTY;
            erase_dot(tx, ty);
            dots_left--;
            add_score(10, 0, 0, false, 0);
            chomp = !chomp;
            snd_nibble(chomp);
            spawn_sparks(px, py, C_CRUMB, 4, 75);
        } else if (cell == E_CORE) {
            grid[ty][tx] = E_EMPTY;
            dots_left--;
            add_score(50, px, py - 8, true, C_OC);
            activate_overcharge(px, py);
        }
    }

    /* the strawberry appears when 35 % and 72 % of the crumbs are eaten */
    int eaten = total_dots - dots_left;
    if (!relic.active && ((relic.count == 0 && eaten >= total_dots * 35 / 100) ||
                          (relic.count == 1 && eaten >= total_dots * 72 / 100))) {
        relic.active = true;
        relic.count++;
        relic.timer = 10.0f;
        relic.points = 500 + (stage - 1) * 350 + (relic.count - 1) * 250;
        if (relic.points > 3000) relic.points = 3000;
        spawn_sparks(wx(9), wy(11), C_RELIC, 14, 130);
    }
    if (relic.active) {
        relic.timer -= dt;
        if (relic.timer <= 0) {
            relic.active = false;
        } else if (hyp(pl.x - 9, pl.y - 11) < 0.65f) {
            relic.active = false;
            add_score(relic.points, wx(9), wy(11) - 10, true, C_RELIC);
            spawn_sparks(wx(9), wy(11), C_RELIC, 22, 180);
            snd_treat();
        }
    }

    if (dots_left <= 0) {
        state = S_CLEAR;
        state_t = 2.0f;
        flash = 0.55f; flash_col = sp_th.bright;
        shake = 10;
        snd_clear();
    }
}

static void phantom_target(const phantom_t *p, int id, float *tx, float *ty)
{
    if (p->mode == M_EATEN) { *tx = 9; *ty = 7; return; }
    if (fright > 0) {
        /* flee towards the corner farthest from the mouse */
        static const int8_t corner[4][2] = { { 1, 1 }, { 17, 1 }, { 1, 19 }, { 17, 19 } };
        float best = -1;
        *tx = 1; *ty = 1;
        for (int i = 0; i < 4; i++) {
            float d = hyp((float)corner[i][0] - pl.x, (float)corner[i][1] - pl.y) + sp_rndf() * 2;
            if (d > best) { best = d; *tx = corner[i][0]; *ty = corner[i][1]; }
        }
        return;
    }
    if (scatter) { *tx = PDEFS[id].scatter_x; *ty = PDEFS[id].scatter_y; return; }
    if (id == 0) {
        *tx = pl.x; *ty = pl.y;
    } else if (id == 1) {
        *tx = pl.x + (float)(DX[pl.dir] * 4); *ty = pl.y + (float)(DY[pl.dir] * 4);
    } else if (id == 2) {
        float ax = pl.x + (float)(DX[pl.dir] * 2), ay = pl.y + (float)(DY[pl.dir] * 2);
        *tx = ax + (ax - ph[0].x); *ty = ay + (ay - ph[0].y);
    } else {
        if (hyp(p->x - pl.x, p->y - pl.y) > 6.5f) { *tx = pl.x; *ty = pl.y; }
        else { *tx = PDEFS[id].scatter_x; *ty = PDEFS[id].scatter_y; }
    }
}

static void update_phantoms(float dt)
{
    /* scatter for 6.5 s of every 27 */
    if (fright <= 0) {
        wave_t += dt;
        bool sc = fmodf(wave_t, 27.0f) < 6.5f;
        if (sc != scatter) {
            scatter = sc;
            for (int i = 0; i < 4; i++)
                if (ph[i].mode == M_ACTIVE) { ph[i].dir = OPP[ph[i].dir]; ph[i].last_key = -1; }
        }
    }
    float sm = (float)(stage - 1) * 0.055f;
    if (sm > 0.28f) sm = 0.28f;
    sm += 1;

    for (int id = 0; id < 4; id++) {
        phantom_t *p = &ph[id];
        p->wobble += dt * 7;
        if (p->wobble > 1000.0f) p->wobble -= 160 * SP_TAU;

        if (p->mode == M_HOUSE) {
            p->release -= dt;
            p->y = 9 + sp_sin(p->wobble) * 0.16f;
            if (p->release <= 0) p->mode = M_EXITING;
            continue;
        }
        if (p->mode == M_EXITING) {
            /* to the middle, then up through the gate */
            float es = 3.8f * dt;
            if (fabsf(p->x - 9) > 0.08f) {
                p->x += (9 - p->x > 0 ? 1.0f : -1.0f) * es;
            } else {
                p->x = 9;
                p->y -= es;
                if (p->y <= 7) {
                    p->y = 7;
                    p->mode = M_ACTIVE;
                    p->dir = sp_rndf() < 0.5f ? 3 : 1;
                    p->last_key = -1;
                }
            }
            continue;
        }

        float speed = df->ghost * sm;
        bool in_tunnel = rnd0(p->y) == 9 && (p->x < 3 || p->x > COLS - 4);
        if (p->mode == M_EATEN) speed = df->eaten;
        else if (fright > 0) speed = df->fright * sm;
        else if (in_tunnel) speed *= 0.65f;

        float step = speed * dt;
        if (step > 0.45f) step = 0.45f;
        int cx = rnd0(p->x), cy = rnd0(p->y);

        if (p->mode == M_EATEN && hyp(p->x - 9, p->y - 7) < 0.25f) {
            p->x = 9; p->y = 9;
            p->mode = M_EXITING;
            spawn_sparks(wx(9), wy(8), PDEFS[id].color, 10, 100);
            continue;
        }

        /* choose a way at the centre of each tile */
        int16_t key = (int16_t)((cx + 2) + cy * 32);
        int ddx = DX[p->dir], ddy = DY[p->dir];
        float tx = p->x + (float)ddx * step, ty = p->y + (float)ddy * step;
        bool crosses =
            (ddx > 0 && p->x <= (float)cx && tx >= (float)cx) ||
            (ddx < 0 && p->x >= (float)cx && tx <= (float)cx) ||
            (ddy > 0 && p->y <= (float)cy && ty >= (float)cy) ||
            (ddy < 0 && p->y >= (float)cy && ty <= (float)cy);
        if ((crosses || hyp(p->x - (float)cx, p->y - (float)cy) < 0.16f) && key != p->last_key) {
            p->last_key = key;
            float gx, gy;
            phantom_target(p, id, &gx, &gy);
            int best_dir = p->dir;
            float best = 1e30f;
            int cand[4], nc = 0;
            for (int d = 0; d < 4; d++)
                if (d != OPP[p->dir] && phantom_can(cx + DX[d], cy + DY[d])) cand[nc++] = d;
            if (!nc)
                for (int d = 0; d < 4; d++)
                    if (phantom_can(cx + DX[d], cy + DY[d])) cand[nc++] = d;
            for (int k = 0; k < nc; k++) {
                int d = cand[k];
                float ex = (float)(cx + DX[d]) - gx, ey = (float)(cy + DY[d]) - gy;
                float dist = ex * ex + ey * ey;
                if (fright > 0 && p->mode != M_EATEN) dist += sp_rndf() * 14;
                if (dist < best) { best = dist; best_dir = d; }
            }
            if (best_dir != p->dir) {
                p->x = (float)cx; p->y = (float)cy;
                p->dir = (int8_t)best_dir;
            }
        }

        cx = rnd0(p->x); cy = rnd0(p->y);
        ddx = DX[p->dir]; ddy = DY[p->dir];
        float nx = p->x + (float)ddx * step, ny = p->y + (float)ddy * step;
        bool blocked = false;
        if (ddx > 0) {
            if (nx > (float)cx && !phantom_can(cx + 1, cy)) { nx = (float)cx; blocked = true; }
            ny = (float)cy;
        } else if (ddx < 0) {
            if (nx < (float)cx && !phantom_can(cx - 1, cy)) { nx = (float)cx; blocked = true; }
            ny = (float)cy;
        } else if (ddy > 0) {
            if (ny > (float)cy && !phantom_can(cx, cy + 1)) { ny = (float)cy; blocked = true; }
            nx = (float)cx;
        } else {
            if (ny < (float)cy && !phantom_can(cx, cy - 1)) { ny = (float)cy; blocked = true; }
            nx = (float)cx;
        }
        p->x = nx; p->y = ny;
        if (blocked) p->last_key = -1;

        if (p->x < -0.5f) p->x = COLS - 0.51f;
        else if (p->x > COLS - 0.5f) p->x = -0.49f;

        if (p->mode == M_ACTIVE && hyp(p->x - pl.x, p->y - pl.y) < 0.62f) {
            float ax = wx(p->x), ay = wy(p->y), bx = wx(pl.x), by = wy(pl.y);
            if (fright > 0) {
                p->mode = M_EATEN;
                p->last_key = -1;
                eat_combo++;
                int n = 200 << (eat_combo > 4 ? 3 : eat_combo - 1);
                add_score(n, ax, ay - 10, true, C_OC);
                spawn_sparks(ax, ay, C_OC, 24, 210);
                spawn_arc(bx, by, ax, ay, SP_WHITE, 0.3f, 18);
                shake = 7;
                flash = 0.22f; flash_col = C_OC;
                snd_meow(eat_combo);
            } else {
#ifdef SP_HOST
                if (test_god) continue;         /* long test runs: cannot die */
#endif
                state = S_DYING;
                state_t = 1.25f;
                shake = 14;
                flash = 0.52f; flash_col = SP_RED;
                spawn_sparks(bx, by, C_FUR, 32, 230);
                spawn_arc(ax, ay, bx, by, PDEFS[id].color, 0.45f, 22);
                snd_caught();
                return;
            }
        }
    }
}

static void queue_dir(int d)
{
    pl.next = (int8_t)d;
    if (state == S_READY && state_t < 0.7f) pl.dir = (int8_t)d;
}

static void read_stick(const sp_in_t *in)
{
    int d = -1;
    uint32_t p = in->pressed;
    if (p & SP_UP) d = 0;
    else if (p & SP_RIGHT) d = 1;
    else if (p & SP_DOWN) d = 2;
    else if (p & SP_LEFT) d = 3;
    if (d < 0) {
        /* held: the stick's direction; on a diagonal the turn off the present axis */
        if (in->dx && in->dy) {
            if (DX[pl.dir]) d = in->dy < 0 ? 0 : 2;
            else d = in->dx > 0 ? 1 : 3;
        } else if (in->dx) d = in->dx > 0 ? 1 : 3;
        else if (in->dy) d = in->dy < 0 ? 0 : 2;
    }
    if (d >= 0) queue_dir(d);
}

static bool update(const sp_in_t *in, float dt)
{
    if (!wallbuf)
        return !(in->pressed & SP_B);
    if (dt > 0.05f) dt = 0.05f;
    gtime += dt;
    tick = (uint32_t)(gtime * (float)df->bolt_rate);

    if (shake > 0) { shake -= dt * 28; if (shake < 0) shake = 0; }
    if (flash > 0) { flash -= dt * 1.8f; if (flash < 0) flash = 0; }
    if (shake > 0.2f) {
        shx = rnd0((sp_rndf() - 0.5f) * shake * PXS * 1.4f);
        shy = rnd0((sp_rndf() - 0.5f) * shake * PXS * 1.4f);
    } else {
        shx = shy = 0;
    }

    float damp = powf(0.94f, dt * 60);
    for (int i = 0; i < N_SPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= damp; s->vy *= damp;
        s->life -= dt;
    }
    for (int i = 0; i < N_ARC; i++)
        if (arcs[i].life > 0) arcs[i].life -= dt;
    for (int i = 0; i < N_POP; i++)
        if (pops[i].life > 0) { pops[i].y -= dt * 32 * PXS; pops[i].life -= dt; }

    read_stick(in);

    if (state == S_READY) {
        spot_t = 1.0f;
        state_t -= dt;
        if (state_t <= 0) state = S_PLAY;
    } else if (state == S_PLAY) {
        if (spot_t > 0.0f) { spot_t -= dt * 2.4f; if (spot_t < 0.0f) spot_t = 0.0f; }
        if (fright > 0) {
            fright -= dt;
            if (fright <= 0) { fright = 0; eat_combo = 0; }
        }
        update_player(dt);
        if (state == S_PLAY) update_phantoms(dt);
    } else if (state == S_DYING) {
        if (state_t > 0) {
            state_t -= dt;
            if (state_t <= 0) {
                lives--;
                if (lives <= 0)
                    return false;
                reset_actors();
                state = S_READY;
                state_t = ready_len = 1.25f;
                spot_t = 1.0f;
            }
        } else {
            return false;
        }
    } else {
        state_t -= dt;
        if (state_t <= 0) next_stage();
    }
    return true;
}

/* ---- drawing ------------------------------------------------------------------- */
/* Small figures as pixel pictures: a letter per pixel, '.' is nothing.
 * `k` enlarges (the card), `flip` mirrors; `coat` is the animal's own colour
 * (letter c), `eye` the colour of a cat's eyes (letter y). */
static px_t ink(char ch, px_t coat, px_t trim, px_t eye)
{
    switch (ch) {
    case 'c': return coat;
    case 't': return trim;
    case 's': return sp_scale(coat, 168);           /* shaded fur underside */
    case 'b': return sp_mix(coat, SP_WHITE, 96);    /* glossy fur back highlight */
    case 'y': return eye;
    case 'w': return RGB(255, 255, 255);
    case 'l': return RGB(236, 236, 244);
    case 'p': return RGB(255, 138, 166);
    case 'n': return RGB(22, 20, 34);
    case 'o': return RGB(206, 132, 14);             /* Swiss cheese hole / rind */
    case 'd': return RGB(164, 92, 10);              /* deep cheese rind */
    case 'r': return RGB(236, 56, 70);
    case 'g': return RGB(70, 178, 74);
    case 'h': return RGB(255, 240, 146);
    }
    return RGB(255, 0, 255);
}

static void sprite(int x, int y, const char *const *rows, int w, int h, int k, bool flip,
                   px_t coat, px_t trim, px_t eye)
{
    for (int r = 0; r < h; r++) {
        const char *s = rows[r];
        for (int c = 0; c < w; c++) {
            char ch = s[flip ? w - 1 - c : c];
            if (ch == '.')
                continue;
            if (k == 1) sp_px(x + c, y + r, ink(ch, coat, trim, eye));
            else sp_fill(x + c * k, y + r * k, k, k, ink(ch, coat, trim, eye));
        }
    }
}

/* crisp adorable shaded silver-grey mouse */
static const char *const MOUSE_SIDE[2][8] = {
    {
        "...ns......",
        "..cppn.....",
        "..cppbbcc..",
        "...cbcccnnc",
        "p.sccccccnp",
        ".pscccccccs",
        "..sllllss..",
        "..s.s..s.s.",
    }, {
        "...ns......",
        "..cppn.....",
        "..cppbbcc..",
        "p..cbcccnnc",
        ".psccccccnp",
        "..scccccccs",
        "..sllllss..",
        "...s.ss.s..",
    },
};
static const char *const MOUSE_FRONT[2][9] = {
    {
        ".ns.....sn.",
        "cppn...nppc",
        "cppbbbbbppc",
        ".scccccccs.",
        "..cncccnc..",
        "..cccpccc..",
        "..sllllls..",
        "...sllls...",
        "...p...s...",
    }, {
        ".ns.....sn.",
        "cppn...nppc",
        "cppbbbbbppc",
        ".scccccccs.",
        "..cncccnc..",
        "..cccpccc..",
        "..sllllls..",
        "...sllls...",
        "...s...p...",
    },
};
static const char *const MOUSE_BACK[2][10] = {
    {
        ".nn.....nn.",
        "nppn...nppn",
        "nppbbbbbppn",
        ".ncccccccn.",
        ".ncbbbbbbn.",
        ".nsccccccn.",
        ".nsccccccn.",
        "..nsspssn..",
        ".....p.....",
        "....p......",
    }, {
        ".nn.....nn.",
        "nppn...nppn",
        "nppbbbbbppn",
        ".ncccccccn.",
        ".ncbbbbbbn.",
        ".nsccccccn.",
        ".nsccccccn.",
        "..nsspssn..",
        ".....p.....",
        "......p....",
    },
};
static const char *const MOUSE_MINI[6] = {
    "ns...sn",
    "cpc.cpc",
    ".cbcbc.",
    ".cncnc.",
    ".cspcs.",
    "..sss..",
};
/* Expressive cat with distinct coat (`c`), markings/points (`t`), inner ears, bright eyes (`y`), animated tail */
static const char *const CAT[2][11] = {
    {
        ".t.....t...",
        ".tp...pt...",
        ".cbctcbc...",
        ".cyycyyc..t",
        ".cyycyyc..c",
        ".ctcpctc.cc",
        "..cwwwc..c.",
        ".ccwwwcccc.",
        ".scctcccs..",
        ".st.s.ts...",
        ".ww...ww...",
    }, {
        ".t.....t...",
        ".tp...pt...",
        ".cbctcbc...",
        ".cyycyyc...",
        ".cyycyyc.tc",
        ".ctcpctc.c.",
        "..cwwwc..c.",
        ".ccwwwcccc.",
        ".scctcccs..",
        ".s.t.s.t...",
        ".w.w.w.w...",
    },
};
/* Detailed triangular Swiss cheese wedge with holes & toasted rind */
static const char *const CHEESE[8] = {
    "......hh..",
    "....hhhyh.",
    "..hhyyyyyd",
    "hhyyyoyyyd",
    "yoyyyyyoyd",
    "yyyyoyyyyd",
    "yyoyyyyyyd",
    "dddddddddd",
};
static const char *const BERRY[8] = {
    "..g.g..",
    ".ggggg.",
    ".rrgrr.",
    "rrhrrrr",
    "rrrrhrr",
    ".rhrrr.",
    ".rrrrr.",
    "..rrr..",
};

static void draw_mouse(int cx, int cy, int k, int dir, int step, bool nibble, px_t coat)
{
    sp_shadow_ellipse(cx, cy + 4 * k, 4 * k, 2 * k, 145);
    if (dir == 0) {
        sprite(cx - 5 * k, cy - 5 * k, MOUSE_BACK[step], 11, 10, k, false, coat, coat, 0);
    } else if (dir == 2) {
        sprite(cx - 5 * k, cy - 5 * k, MOUSE_FRONT[step], 11, 9, k, false, coat, coat, 0);
        if (nibble)
            sp_fill(cx, cy + k, k, k, RGB(24, 22, 36));
    } else {
        bool flip = dir == 3;
        sprite(cx - 5 * k, cy - 4 * k, MOUSE_SIDE[step], 11, 8, k, flip, coat, coat, 0);
        if (nibble)
            sp_fill(cx + (flip ? -4 : 4) * k, cy + k, k, k, RGB(24, 22, 36));
    }
}

/* Expressive cat with coat + markings + distinct eye colour; startled icy-blue/white when scared */
static void draw_cat(int cx, int cy, int k, int dir, int step, px_t coat, px_t trim, px_t eye, bool scared)
{
    sp_shadow_ellipse(cx, cy + 5 * k, 4 * k, 2 * k, 185);
    bool flip = dir == 3;
    int x0 = flip ? cx - 6 * k : cx - 4 * k, y0 = cy - 5 * k;
    px_t t_use = scared ? SP_WHITE : trim;
    px_t e_use = scared ? SP_WHITE : eye;
    sprite(x0, y0, CAT[step & 1], 11, 11, k, flip, coat, t_use, e_use);
    int hx = x0 + (flip ? 4 : 2) * k;
    px_t dark = RGB(22, 20, 34);
    if (scared) {
        sp_fill(hx + k, y0 + 4 * k, k, k, dark);
        sp_fill(hx + 3 * k, y0 + 4 * k, k, k, dark);
        sp_fill(hx + 2 * k, y0 + 6 * k, k, k, dark);
        return;
    }
    int ex = DX[dir] > 0 ? 1 : 0, ey = DY[dir] < 0 ? 0 : 1;
    if (DX[dir] == 0) {
        sp_fill(hx + k, y0 + (3 + ey) * k, k, k, dark);
        sp_fill(hx + 3 * k, y0 + (3 + ey) * k, k, k, dark);
    } else {
        sp_fill(hx + ex * k, y0 + (3 + ey) * k, k, k, dark);
        sp_fill(hx + (3 + ex) * k, y0 + (3 + ey) * k, k, k, dark);
    }
}

static void draw_puff(int cx, int cy, uint32_t seed)
{
    px_t g = RGB(196, 200, 214);
    int j = (int)(seed & 1);
    sp_disc(cx - 2, cy + j, 3, g);
    sp_disc(cx + 3, cy + 1 - j, 2, g);
    sp_disc(cx, cy - 2, 2, g);
    sp_disc(cx - 2, cy + j, 2, SP_WHITE);
    sp_disc(cx + 3, cy + 1 - j, 1, SP_WHITE);
    sp_disc(cx, cy - 2, 1, SP_WHITE);
    sp_px(cx - 3, cy - 5, g);
    sp_px(cx + 3, cy - 4, g);
}

static void blit_walls(const px_t *p)
{
    int x0 = BX - MG + shx, y0 = BY - MG + shy;
    int xs = x0 < 0 ? -x0 : 0, xe = x0 + BW > SP_W ? SP_W - x0 : BW;
    for (int j = 0; j < BH; j++) {
        int y = y0 + j;
        if (y < 0 || y >= SP_H) continue;
        const uint8_t *src = wallbuf + j * BW;
        px_t *dst = sp_fb + y * SP_W + x0;
        for (int i = xs; i < xe; i++)
            dst[i] = p[src[i]];
    }
}

static void draw_lives(void)
{
    for (int i = 0; i < lives && i < 5; i++)
        sprite(165 + i * 10, 27, MOUSE_MINI, 7, 6, 1, false, C_FUR, C_FUR, 0);
}

static const char *score_text(int32_t v)
{
    if (v >= 1000 && v < 1000000) {
        const char *s = sp_fmt("%d,%03d", (int)(v / 1000), (int)(v % 1000));
        if (sp_text_w(SP_F_M, s) <= 52) return s;
    }
    return sp_fmt("%d", (int)v);
}

static void text_edge(int font, int x, int y, const char *s, px_t c)
{
    px_t d = RGB(40, 22, 14);
    sp_text_ink(font, x - 1, y, s, d);
    sp_text_ink(font, x + 1, y, s, d);
    sp_text_ink(font, x, y - 1, s, d);
    sp_text_ink(font, x, y + 1, s, d);
    sp_text_ink(font, x, y, s, c);
}

static void draw_star(int x, int y, int r, px_t c)
{
    sp_tri(x - r, y, x + r, y, x, y - r, c);
    sp_tri(x - r, y, x + r, y, x, y + r, c);
    int d = r * 3 / 4;
    sp_tri(x - d, y - d, x + d, y + d, x + 1, y - 1, c);
    sp_tri(x - d, y - d, x + d, y + d, x - 1, y + 1, c);
    sp_tri(x + d, y - d, x - d, y + d, x + 1, y + 1, c);
    sp_tri(x + d, y - d, x - d, y + d, x - 1, y - 1, c);
}

static void draw(void)
{
    if (!wallbuf) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "NO MEMORY", SP_RED);
        return;
    }
    /* warm bistro striped wallpaper behind HUD */
    sp_vgrad(0, 0, SP_W, BY, sp_th.bg, sp_th.bg2);
    {
        px_t stripe = sp_mix(sp_th.bg, sp_th.bg2, 160);
        for (int x = 4; x < SP_W; x += 16)
            sp_fill(x, 0, 8, BY, stripe);
    }
    sp_fill(0, BY - MG, SP_W, SP_H - BY + MG, pal[I_LINE]);
    bool white = state == S_CLEAR && ((int)(gtime * 10) & 1) == 0;
    blit_walls(white ? pal_white : pal);

    /* richly detailed triangular Swiss cheese wedges with soft golden glow */
    {
        int bob = (int)(gtime * 4) & 1;
        int gl = 28 + (int)(sp_sin(gtime * 5.0f) * 14.0f);
        for (int r = 0; r < ROWS; r++)
            for (int c = 0; c < COLS; c++) {
                if (grid[r][c] != E_CORE) continue;
                int cx = fl(wx(c)), cy = fl(wy(r));
                sp_disc_add(cx, cy, 8, sp_scale(C_OC, gl));
                sp_shadow_ellipse(cx, cy + 4, 4, 1, 170);
                sprite(cx - 5, cy - 4 - bob, CHEESE, 10, 8, 1, ((c + r) & 1) != 0, C_OC, C_OC, C_OC);
            }
    }

    /* the strawberry */
    if (relic.active && (relic.timer > 2.0f || ((int)(gtime * 8) & 1))) {
        int cx = fl(wx(9)), cy = fl(wy(11));
        int hop = (int)(fabsf(sp_sin(gtime * 5)) * 2.5f);
        sp_shadow_ellipse(cx, cy + 4, 3, 1, 175);
        sprite(cx - 3, cy - 4 - hop, BERRY, 7, 8, 1, false, 0, 0, 0);
    }

    bool brave = fright > 0;
    px_t coat = mouse_coat(world);

    /* footprints behind the mouse */
    if (pl.n_trail > 3 && state != S_DYING) {
        px_t c = brave ? C_OC : pal[I_SHADOW];
        for (int i = 3; i < pl.n_trail; i += 3) {
            int ddx = pl.trail[i][0] - pl.trail[i - 1][0], ddy = pl.trail[i][1] - pl.trail[i - 1][1];
            if (ddx * ddx + ddy * ddy > 4 * T * T) continue;
            int side = (i / 3) & 1 ? 2 : -2;
            sp_fill(pl.trail[i][0] + shx + (ddx ? 0 : side), pl.trail[i][1] + shy + (ddx ? side : 0),
                    ddx ? 2 : 1, ddx ? 1 : 2, c);
        }
    }

    /* the mouse */
    if (state != S_DYING || state_t > 0.25f) {
        int cx = fl(wx(pl.x)), cy = fl(wy(pl.y));
        if (state == S_DYING) {
            draw_mouse(cx, cy, 1, (int)(state_t * 14) & 3, 0, true, coat);
        } else {
            int step = (int)(pl.mouth * 0.8f) & 1;
            draw_mouse(cx, cy, 1, pl.dir, step, sp_sin(pl.mouth) > 0.2f, coat);
            if (brave) {
                float a = gtime * 7;
                sp_disc_add(cx, cy, 7, sp_scale(C_OC, 34));
                sp_px(cx + (int)(sp_cos(a) * 8), cy + (int)(sp_sin(a) * 8), SP_WHITE);
                sp_px(cx - (int)(sp_cos(a) * 8), cy - (int)(sp_sin(a) * 8), C_OC);
            }
        }
    }

    /* the 4 distinct expressive cats */
    bool blink = fright > 0 && fright < 2.0f && ((int)(gtime * 11) & 1) == 0;
    for (int i = 0; i < 4; i++) {
        const phantom_t *p = &ph[i];
        int cx = fl(wx(p->x)), cy = fl(wy(p->y) + sp_sin(p->wobble * 1.4f) * 0.8f);
        int step = (int)(p->wobble * 0.9f) & 1;
        if (p->mode == M_EATEN)
            draw_puff(cx, cy, tick + (uint32_t)i);
        else if (fright > 0 && p->mode == M_ACTIVE)
            draw_cat(cx + ((int)(gtime * 22) & 1), cy, 1, p->dir, step,
                     blink ? PDEFS[i].color : C_SCARED, SP_WHITE, SP_WHITE, true);
        else
            draw_cat(cx, cy, 1, p->dir, step, PDEFS[i].color, PDEFS[i].trim, PDEFS[i].eye, false);
    }

    /* startled exclamation marks & catch stars */
    for (int i = 0; i < N_ARC; i++) {
        const arc_t *b = &arcs[i];
        if (b->life <= 0) continue;
        int x = (int)b->x2 + shx, y = (int)b->y2 + shy;
        if (b->max < 0.29f) {
            int up = (int)((1 - b->life / b->max) * 4);
            sp_fill(x - 1, y - 16 - up, 3, 5, RGB(40, 22, 14));
            sp_fill(x - 1, y - 10 - up, 3, 3, RGB(40, 22, 14));
            sp_fill(x, y - 15 - up, 1, 3, SP_WHITE);
            sp_px(x, y - 9 - up, SP_WHITE);
        } else {
            int r = 3 + (int)(b->life / b->max * 6);
            draw_star(x, y, r + 2, RGB(40, 22, 14));
            draw_star(x, y, r, b->max > 0.4f ? RGB(255, 96, 80) : C_OC);
            draw_star(x, y, r / 2, SP_WHITE);
        }
    }
    for (int i = 0; i < N_SPARK; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        int x = (int)s->x + shx, y = (int)s->y + shy;
        if (s->big && s->life > 0.12f) sp_fill(x, y, 2, 2, s->col);
        else sp_px(x, y, s->col);
    }
    for (int i = 0; i < N_POP; i++) {
        const popup_t *p = &pops[i];
        if (p->life <= 0) continue;
        if (p->life < 0.2f && ((int)(gtime * 20) & 1)) continue;
        int w = sp_text_w(SP_F_S, p->text);
        int x = sp_clampi((int)p->x + shx - w / 2, 15, SP_W - 15 - w);
        text_edge(SP_F_S, x, (int)p->y + shy - 4, p->text, p->col);
    }

    /* start/respawn spotlight centered on the mouse, smoothly opening when play begins */
    if (spot_t > 0.01f && state <= S_PLAY) {
        float e = spot_t * spot_t * (3.0f - 2.0f * spot_t);
        int mx = fl(wx(pl.x)), my = fl(wy(pl.y));
        int r_out = (int)(26.0f + (1.0f - e) * 148.0f);
        int r_in = r_out > 8 ? r_out - 8 : 0;
        int dim = 256 - (int)(e * 158.0f);
        int dim_mid = (dim + 256) / 2;
        int y_top = BY - MG;
        for (int y = y_top; y < SP_H; y++) {
            int dy = y - my;
            int ady = dy < 0 ? -dy : dy;
            if (ady >= r_out) {
                sp_dim_rect(0, y, SP_W, 1, dim);
                continue;
            }
            int dxo = (int)sqrtf((float)(r_out * r_out - dy * dy));
            int dxi = ady < r_in ? (int)sqrtf((float)(r_in * r_in - dy * dy)) : 0;
            int l0 = mx - dxo, l1 = mx - dxi, r0 = mx + dxi, r1 = mx + dxo;
            if (l0 > 0)      sp_dim_rect(0, y, l0 > SP_W ? SP_W : l0, 1, dim);
            if (l1 > l0)     sp_dim_rect(l0, y, l1 - l0, 1, dim_mid);
            if (r1 > r0)     sp_dim_rect(r0, y, r1 - r0, 1, dim_mid);
            if (r1 < SP_W)   sp_dim_rect(r1 < 0 ? 0 : r1, y, SP_W - (r1 < 0 ? 0 : r1), 1, dim);
        }
        if (r_in > 2 && r_in < 135)
            sp_circle_add(mx, my, r_in, sp_scale(C_OC, (int)(e * 90.0f)));
    }

    if (state == S_READY || state == S_CLEAR) {
        const char *msg = state == S_CLEAR ? "NOT A CRUMB LEFT!"
                        : stage == 1 ? "READY, STEADY, SQUEAK!" : sp_fmt("KITCHEN %d", stage);
        sp_banner(SP_W / 2, BY + 11 * T - 4 + shy, msg, SP_WHITE);
    }

    /* the head-up display */
    char st[8];
    {
        const char *s = sp_fmt("%d", stage);
        strncpy(st, s, sizeof st - 1);
        st[sizeof st - 1] = 0;
    }
    sp_hud_row("SCORE", score_text(pts), "KITCHEN", st, "MICE", "");
    draw_lives();
    if (fright > 0)
        sp_bar(24, 40, 192, 2, fright / fright_len, C_OC);

    if (flash > 0.03f) {
        int n = 1 + (int)(flash * 8);
        int x0 = BX - MG, y0 = BY - MG;
        sp_fill(x0, y0, BW, n, flash_col);
        sp_fill(x0, SP_H - n, BW, n, flash_col);
        sp_fill(x0, y0, n, BH, flash_col);
        sp_fill(x0 + BW - n, y0, n, BH, flash_col);
    }
}

static int32_t score(void) { return pts; }

static const char *verdict(void) { return "CAUGHT!"; }

/* a lively pizzicato on tiptoe, A minor */
static const sp_song_t song = {
    .bpm = 138, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 8, 8 },
    .ch = {
        "l8 o4 a r o5 c r e r c r | o4 b r o5 d r f r d r | o4 a r o5 c r e r a r | g+ r e r o4 b r r4 |"
        "o5 a r g r f r e r | d r f r e r c r | o4 b r o5 d r c r o4 b r | a r o5 e r o4 a4 r4",
        "l4 o3 a r e r | g+ r e r | a r e r | e r e g+ |"
        "f r a r | d r a r | e r g+ r | a e a r",
    },
};

static const sp_pal_t pal3[3] = {           /* morning, evening, night */
    { { 255, 190, 60 },  { 255, 240, 200 }, { 40, 22, 10 }, { 76, 46, 22 } },
    { { 255, 130, 80 },  { 255, 226, 200 }, { 44, 14, 14 }, { 86, 32, 28 } },
    { { 150, 160, 255 }, { 226, 230, 255 }, { 10, 10, 30 }, { 26, 28, 64 } },
};

/* the card: Warm Parisian Bistro kitchen corridor with 3D counters, Swiss cheese, cats & mouse */
static void icon(int cx, int cy, float t)
{
    int m = sp_th.accent == RGB(pal3[2].accent[0], pal3[2].accent[1], pal3[2].accent[2]) ? 2
          : sp_th.accent == RGB(pal3[1].accent[0], pal3[1].accent[1], pal3[1].accent[2]) ? 1 : 0;
    const int half = 88;
    int x0 = cx - half, top = cy - 40;
    sp_fill(x0, top, 2 * half, 80, wcol(m, I_LINE));
    /* top 3D beveled bistro counter */
    sp_bevel(x0 + 1, top + 1, 2 * half - 2, 14, wcol(m, I_TOP), 90);
    sp_fill(x0 + 1, top + 15, 2 * half - 2, 4, wcol(m, I_FRONT));
    sp_fill(x0 + 1, top + 19, 2 * half - 2, 1, wcol(m, I_FRONT_DK));
    /* bottom counter */
    sp_bevel(x0 + 1, top + 65, 2 * half - 2, 14, wcol(m, I_TOP), 90);
    /* glossy warm checkered kitchen tiles */
    for (int i = 0; i < 11; i++)
        for (int j = 0; j < 3; j++) {
            int w = i == 10 ? 2 * half - 2 - 160 : 16, h = j == 2 ? 11 : 16;
            int tx = x0 + 1 + i * 16, ty = top + 21 + j * 16;
            sp_fill(tx, ty, w, h, wcol(m, ((i + j) & 1) ? I_FLOOR_A : I_FLOOR_B));
            if (((i + j) & 1) == 1)
                sp_fill(tx + 2, ty + 2, 4, 2, wcol(m, I_FLOOR_GLOSS));
        }
    /* deep drop shadow under upper counter */
    sp_fill(x0 + 1, top + 21, 2 * half - 2, 3, wcol(m, I_SHADOW));
    sp_fill(x0 + 1, top + 24, 2 * half - 2, 1, wcol(m, I_SHADOW2));
    /* porcelain plate & ripe tomato on counter */
    sp_disc(x0 + 30, top + 8, 5, wcol(m, I_PLATE));
    sp_disc(x0 + 30, top + 8, 2, wcol(m, I_PLATE2));
    sp_px(x0 + 28, top + 6, SP_WHITE);
    sp_disc(x0 + 140, top + 9, 4, wcol(m, I_POT));
    sp_px(x0 + 139, top + 8, SP_WHITE);
    sp_fill(x0 + 139, top + 4, 3, 2, wcol(m, I_LEAF));

    /* lively ping-pong chase: mouse runs right to grab the cheese, then chases frightened blue cats back left! */
    int fy = cy + 3;
    float cyc = fmodf(t * 0.38f, 2.0f);
    bool fright_phase = cyc >= 1.0f;
    float u = fright_phase ? (cyc - 1.0f) : cyc;
    float mx = fright_phase ? sp_lerp((float)(cx + 72), (float)(cx - 72), u)
                            : sp_lerp((float)(cx - 64), (float)(cx + 72), u);
    /* crumbs & glowing Swiss cheese wedge */
    if (!fright_phase) {
        for (int i = -3; i <= 4; i++) {
            int dx = cx + i * 18;
            if ((float)dx < mx + 6.0f) continue;
            if (i == 4) {
                sp_disc_add(dx, fy, 12, sp_scale(C_OC, 44));
                sprite(dx - 10, fy - 9, CHEESE, 10, 8, 2, false, C_OC, C_OC, C_OC);
            } else {
                sp_fill(dx - 2, fy - 1, 4, 4, wcol(m, I_CRUMB));
                sp_px(dx - 2, fy - 1, wcol(m, I_CRUMB_HI));
                sp_fill(dx, fy + 1, 3, 2, wcol(m, I_CRUMB2));
            }
        }
    } else {
        /* fresh crumbs appear behind as the frightened cats flee left */
        for (int i = -3; i <= 3; i++) {
            int dx = cx + i * 18;
            if ((float)dx < mx + 14.0f) continue;
            sp_fill(dx - 2, fy - 1, 4, 4, wcol(m, I_CRUMB));
            sp_px(dx - 2, fy - 1, wcol(m, I_CRUMB_HI));
        }
    }
    int mdir = fright_phase ? 3 : 1;
    for (int k = 1; k >= 0; k--) {
        float sx = fright_phase ? (mx - 26.0f - (float)k * 24.0f)
                                : (mx - 28.0f - (float)k * 24.0f);
        if (sx > (float)(x0 + 10) && sx < (float)(x0 + 2 * half - 14))
            draw_cat((int)sx, fy - 2 + (int)(sp_sin(t * 9.0f + (float)k) * 1.5f), 2, mdir,
                     (int)(t * 7.0f) + k, PDEFS[k].color, PDEFS[k].trim, PDEFS[k].eye, fright_phase);
    }
    draw_mouse((int)mx, fy, 2, mdir, (int)(t * 10.0f) & 1, sp_sin(t * 15.0f) > 0, mouse_coat(m));
}

#ifdef SP_HOST
/* for the test that plays by itself */
typedef struct {
    const uint8_t *grid;
    float px, py, gx[4], gy[4], fright;
    int pdir, gmode[4], state, stage, lives, dots_left;
} neonbite_peek_t;
void neonbite_peek(neonbite_peek_t *o);
void neonbite_peek(neonbite_peek_t *o)
{
    o->grid = &grid[0][0];
    o->px = pl.x; o->py = pl.y; o->pdir = pl.dir;
    for (int i = 0; i < 4; i++) { o->gx[i] = ph[i].x; o->gy[i] = ph[i].y; o->gmode[i] = ph[i].mode; }
    o->fright = fright; o->state = state; o->stage = stage; o->lives = lives; o->dots_left = dots_left;
}
#endif

/* for the start picture: zippy shaded mouse carrying a tiny Swiss cheese wedge (no sp_th) */
static void mascot(int x, int y, float t)
{
    int step = (int)(t * 10.0f) & 1;
    draw_mouse(x, y - 8, 2, 1, step, false, C_FUR);
    /* tiny golden Swiss cheese wedge held right above its back/paws */
    sprite(x + 6, y - 16 - step, CHEESE, 10, 8, 1, false, C_OC, C_OC, C_OC);
}

const sp_game_t game_neonbite = {
    .name = "CHEESE CHASE", .sub = "A MOUSE IN THE KITCHEN",
    .pal = pal3, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: STEER, TURNS ARE KEPT", "EAT ALL CRUMBS, DODGE THE CATS", "CHEESE: THE CATS RUN FROM YOU" },
    .unit = "", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};
