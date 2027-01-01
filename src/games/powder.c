/* powder.c -- POWDER KEEP: BLACKPOWDER VAULT DUEL.
 *
 * A 2-player USB-C Link & 1P-vs-CPU Bomberman dwarven vault duel for PICO PLAYGROUND.
 * Spacious 9x9 dungeon diorama with chunky handcrafted 22x22 tiles across 3 worlds
 * (KEEP, ALCHEM, BASALT), expressive sappers, smooth corner-sliding movement, sizzling
 * bombs with kick & chain reactions, glowing power-ups, and Sudden Death stone blocks.
 * Best of 3 rounds (first to 2).
 */
#include "../sp.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define GRID     9
#define TILE     22
#define OX       21                     /* 21..218 (198px wide, centered) */
#define OY       54                     /* 54..251 (198px tall, clear of 42px corners) */
#define MAX_BOMB 20
#define MAX_PART 112
#define MAX_MOTE 22
#define WIN_RNDS 2
#define SD_TIME  45.0f

enum { CELL_FLOOR = 0, CELL_PILLAR = 1, CELL_CRATE = 2, CELL_SUDDEN = 3 };
enum { PUP_NONE = 0, PUP_BOMB = 1, PUP_FLAME = 2, PUP_SPEED = 3 };
enum { ST_INTRO, ST_PLAY, ST_ROUND_END, ST_MATCH_END };

typedef struct {
    float x, y;                         /* tile units: cell (gx,gy) center = (gx+0.5, gy+0.5) */
    int8_t fx, fy;                      /* facing direction */
    uint8_t alive;
    uint8_t max_bombs;
    uint8_t flame;
    uint8_t speed_lv;
    float walk_t;
    float die_t;
    float kick_anim;
} sapper_t;

typedef struct {
    uint8_t active;
    uint8_t owner;                      /* 0 = P1, 1 = P2 */
    uint8_t flame;
    uint8_t pass_mask;                  /* bit 0 = P1 can walk through, bit 1 = P2 */
    int8_t gx, gy;                      /* snapped grid tile */
    float x, y;                         /* visual & sliding tile coords (center) */
    int8_t vx, vy;                      /* kick slide direction */
    float fuse;                         /* counts down from 2.25s to 0 */
    float age;
} bomb_t;

typedef struct {
    float x, y, vx, vy;
    float life, max_life;
    px_t col;
    uint8_t sz;
    uint8_t add;
} part_t;

typedef struct {
    float x, y, vx, vy, ph;
    uint8_t r;
} mote_t;

typedef struct {
    uint8_t cell[GRID][GRID];
    uint8_t pup[GRID][GRID];
    float pup_grace[GRID][GRID];        /* immune to blast right after spawning */
    float flame_t[GRID][GRID];          /* >0 active explosion */
    uint8_t flame_dir[GRID][GRID];      /* 0 center, 1 horiz, 2 vert */
    float crate_flash[GRID][GRID];      /* brief warm scorch pop when crate breaks */
    uint8_t danger[GRID][GRID];         /* AI danger map */
    int8_t bfs_dist[GRID][GRID];
    int8_t bfs_first[GRID][GRID];       /* 0..3 dir from start */
    bomb_t bombs[MAX_BOMB];
    part_t parts[MAX_PART];
    mote_t motes[MAX_MOTE];
    uint8_t sd_order[GRID * GRID][2];   /* clockwise inward spiral coordinates */
} state_t;

static state_t *S;
static sapper_t pl[2];

static int g_mode;
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host(P1), 1 Join(P2) */
static int g_state;
static int round_no;
static int wins[2];
static int round_winner;                /* 0 draw, 1 P1, 2 P2 */
static int match_winner;                /* 0 draw, 1 P1, 2 P2 */
static float g_time;
static float state_t_rem;
static float round_clock;               /* counts down from SD_TIME to 0 */
static float ko_timer;                  /* brief window to detect simultaneous double-KO */
static float shake_t;
static float flash_a;
static px_t flash_col;

/* sudden death spiral state */
static int sd_idx;
static float sd_timer;
static float sd_warn_t;
static int sd_wx, sd_wy;

/* AI persistent steering memory */
static float ai_bomb_cd;
static int ai_goal_dir;
static float ai_rethink_t;

/* ---- palettes & arena themes ------------------------------------------------ */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 248, 178,  52 }, { 255, 236, 184 }, { 16, 12, 10 }, { 36, 26, 20 } }, /* 0 KEEP: candlelit castle vault */
    { {  78, 214, 232 }, { 214, 248, 255 }, { 12,  9, 26 }, { 26, 20, 52 } }, /* 1 ALCHEM: arcane apothecary hall */
    { { 255, 108,  38 }, { 255, 228, 160 }, { 18,  9,  8 }, { 42, 18, 14 } }, /* 2 BASALT: dwarven magma forge */
};

typedef struct {
    px_t bg_top, bg_bot;
    px_t wall_dark, wall_mid, wall_hi, wall_seam;
    px_t floor_a, floor_b, floor_hi, mortar;
    px_t pil_top, pil_mid, pil_dark, pil_hi, pil_accent;
    px_t crate_a, crate_b, crate_hi, crate_trim, crate_dark;
    px_t glow_col, glow_core;
    px_t sudden_top, sudden_mid, sudden_dark;
} theme_t;

static const theme_t themes[3] = {
    /* 0: KEEP -- warm candlelit castle stone vault */
    { RGB(24, 16, 12), RGB(12,  9,  7),
      RGB(42, 34, 28), RGB(76, 65, 55), RGB(126, 110, 92), RGB(26, 20, 16),
      RGB(64, 56, 48), RGB(54, 47, 41), RGB(84, 74, 64), RGB(32, 26, 22),
      RGB(134, 124, 112), RGB(94, 84, 76), RGB(42, 36, 32), RGB(182, 170, 152), RGB(214, 156, 78),
      RGB(168, 112, 56), RGB(132, 82, 38), RGB(204, 148, 86), RGB(74, 76, 86), RGB(62, 36, 16),
      RGB(255, 148, 42), RGB(255, 226, 128),
      RGB(118, 122, 130), RGB(78, 82, 92), RGB(36, 38, 46) },
    /* 1: ALCHEM -- deep midnight-slate apothecary hall */
    { RGB(16, 11, 34), RGB( 9,  7, 22),
      RGB(30, 22, 56), RGB(60, 48, 98), RGB(114, 94, 168), RGB(18, 12, 36),
      RGB(34, 32, 60), RGB(26, 36, 64), RGB(50, 52, 86), RGB(16, 14, 34),
      RGB(62, 54, 96), RGB(38, 32, 66), RGB(18, 14, 36), RGB(104, 92, 146), RGB(68, 232, 212),
      RGB(138, 62, 46), RGB(102, 42, 32), RGB(178, 92, 64), RGB(216, 174, 66), RGB(46, 20, 18),
      RGB(54, 218, 210), RGB(196, 255, 248),
      RGB(102, 90, 138), RGB(66, 56, 94), RGB(30, 24, 50) },
    /* 2: BASALT -- glowing dwarven magma forge */
    { RGB(28, 11,  9), RGB(14,  6,  5),
      RGB(42, 22, 18), RGB(78, 44, 36), RGB(138, 76, 52), RGB(22, 10, 10),
      RGB(44, 36, 38), RGB(36, 29, 31), RGB(62, 52, 54), RGB(20, 14, 16),
      RGB(82, 70, 72), RGB(54, 46, 48), RGB(24, 18, 22), RGB(122, 104, 102), RGB(255, 118, 34),
      RGB(122, 74, 46), RGB(88, 50, 32), RGB(162, 104, 62), RGB(208, 134, 62), RGB(44, 24, 18),
      RGB(255, 96, 28), RGB(255, 212, 106),
      RGB(96, 78, 76), RGB(62, 50, 50), RGB(28, 20, 22) },
};

static const int8_t DX[4] = { 0, 1, 0, -1 };
static const int8_t DY[4] = { -1, 0, 1, 0 };

/* ---- sound effects ---------------------------------------------------------- */
static void sfx_plant(void)
{
    sp_voice(SP_WV_TRI);
    sp_sweep(240, 120, 55);
}

static void sfx_kick(void)
{
    sp_voice(SP_WV_PULSE);
    sp_sweep(180, 460, 50);
}

static void sfx_boom(void)
{
    sp_voice(SP_WV_SAW);
    sp_noise(95);
    sp_sweep(160, 48, 90);
}

static void sfx_pup(void)
{
    sp_voice(SP_WV_PULSE);
    sp_tone(523, 35);
    sp_tone(659, 35);
    sp_tone(880, 55);
}

static void sfx_ko(void)
{
    sp_voice(SP_WV_SAW);
    sp_sweep(420, 90, 200);
}

static void sfx_slam(void)
{
    sp_voice(SP_WV_SQUARE);
    sp_noise(40);
    sp_tone(95, 50);
}

/* ---- particles -------------------------------------------------------------- */
static void spawn_part(float x, float y, float vx, float vy, float life, px_t col, int sz, int add)
{
    for (int i = 0; i < MAX_PART; i++) {
        part_t *p = &S->parts[i];
        if (p->life <= 0.0f) {
            p->x = x; p->y = y; p->vx = vx; p->vy = vy;
            p->life = life; p->max_life = life;
            p->col = col; p->sz = (uint8_t)sz; p->add = (uint8_t)add;
            return;
        }
    }
}

static void burst_sparks(float px, float py, int n, px_t c1, px_t c2, float spd, int add)
{
    for (int i = 0; i < n; i++) {
        float a = sp_rndf() * SP_TAU;
        float v = spd * (0.35f + sp_rndf() * 0.75f);
        spawn_part(px, py, sp_cos(a) * v, sp_sin(a) * v,
                   0.18f + sp_rndf() * 0.30f, (i & 1) ? c1 : c2,
                   1 + (sp_rnd(3) == 0 ? 1 : 0), add);
    }
}

/* ---- helpers ---------------------------------------------------------------- */
static bool in_grid(int gx, int gy)
{
    return gx >= 0 && gx < GRID && gy >= 0 && gy < GRID;
}

static int bomb_at(int gx, int gy, int ignore_idx)
{
    for (int i = 0; i < MAX_BOMB; i++) {
        if (i == ignore_idx || !S->bombs[i].active)
            continue;
        if (S->bombs[i].gx == gx && S->bombs[i].gy == gy)
            return i;
    }
    return -1;
}

static bool cell_solid_for(int gx, int gy, int pid)
{
    if (!in_grid(gx, gy))
        return true;
    if (S->cell[gy][gx] != CELL_FLOOR)
        return true;
    for (int i = 0; i < MAX_BOMB; i++) {
        const bomb_t *b = &S->bombs[i];
        if (!b->active)
            continue;
        if (b->gx == gx && b->gy == gy) {
            if (pid >= 0 && (b->pass_mask & (1u << pid)))
                continue;
            return true;
        }
    }
    return false;
}

static int count_owner_bombs(int pid)
{
    int c = 0;
    for (int i = 0; i < MAX_BOMB; i++)
        if (S->bombs[i].active && S->bombs[i].owner == pid)
            c++;
    return c;
}

static void build_spiral(void)
{
    int left = 0, right = GRID - 1, top = 0, bot = GRID - 1, idx = 0;
    while (left <= right && top <= bot) {
        for (int x = left; x <= right; x++) { S->sd_order[idx][0] = (uint8_t)x; S->sd_order[idx][1] = (uint8_t)top; idx++; }
        top++;
        for (int y = top; y <= bot; y++) { S->sd_order[idx][0] = (uint8_t)right; S->sd_order[idx][1] = (uint8_t)y; idx++; }
        right--;
        if (top <= bot) {
            for (int x = right; x >= left; x--) { S->sd_order[idx][0] = (uint8_t)x; S->sd_order[idx][1] = (uint8_t)bot; idx++; }
            bot--;
        }
        if (left <= right) {
            for (int y = bot; y >= top; y--) { S->sd_order[idx][0] = (uint8_t)left; S->sd_order[idx][1] = (uint8_t)y; idx++; }
            left++;
        }
    }
}

static bool is_spawn_safe(int x, int y)
{
    /* 3-tile L-shaped clear spawn zones for P1 (0,0) and P2 (8,8) */
    if ((x == 0 && y == 0) || (x == 1 && y == 0) || (x == 0 && y == 1))
        return true;
    if ((x == GRID - 1 && y == GRID - 1) || (x == GRID - 2 && y == GRID - 1) || (x == GRID - 1 && y == GRID - 2))
        return true;
    return false;
}

static void init_round(void)
{
    memset(S->cell, 0, sizeof S->cell);
    memset(S->pup, 0, sizeof S->pup);
    memset(S->pup_grace, 0, sizeof S->pup_grace);
    memset(S->flame_t, 0, sizeof S->flame_t);
    memset(S->flame_dir, 0, sizeof S->flame_dir);
    memset(S->crate_flash, 0, sizeof S->crate_flash);
    memset(S->bombs, 0, sizeof S->bombs);
    memset(S->parts, 0, sizeof S->parts);

    /* 16 bold indestructible pillars on odd (x, y) intersections (1,3,5,7) */
    for (int y = 0; y < GRID; y++)
        for (int x = 0; x < GRID; x++)
            if ((x & 1) && (y & 1))
                S->cell[y][x] = CELL_PILLAR;

    /* guaranteed airy, readable symmetric crate layout (~54-56% of remaining floor tiles) */
    uint8_t pairs[40][2];
    int npairs = 0;
    for (int y = 0; y < GRID; y++) {
        for (int x = 0; x < GRID; x++) {
            int mx = GRID - 1 - x, my = GRID - 1 - y;
            if (y > my || (y == my && x >= mx))
                continue;
            if (S->cell[y][x] != CELL_FLOOR || is_spawn_safe(x, y))
                continue;
            pairs[npairs][0] = (uint8_t)x;
            pairs[npairs][1] = (uint8_t)y;
            npairs++;
        }
    }
    /* deterministic Fisher-Yates shuffle via sp_rnd */
    for (int i = npairs - 1; i > 0; i--) {
        int j = sp_rnd(i + 1);
        uint8_t tx = pairs[i][0], ty = pairs[i][1];
        pairs[i][0] = pairs[j][0]; pairs[i][1] = pairs[j][1];
        pairs[j][0] = tx;          pairs[j][1] = ty;
    }
    int want = (npairs * 55) / 100;     /* 15-16 pairs = 30-32 crates out of 59 floor cells */
    for (int i = 0; i < want && i < npairs; i++) {
        int x = pairs[i][0], y = pairs[i][1];
        S->cell[y][x] = CELL_CRATE;
        S->cell[GRID - 1 - y][GRID - 1 - x] = CELL_CRATE;
    }
    if (sp_rnd(100) < 45)
        S->cell[GRID / 2][GRID / 2] = CELL_CRATE;

    for (int i = 0; i < 2; i++) {
        memset(&pl[i], 0, sizeof pl[i]);
        pl[i].x = i == 0 ? 0.5f : (float)(GRID - 1) + 0.5f;
        pl[i].y = i == 0 ? 0.5f : (float)(GRID - 1) + 0.5f;
        pl[i].fx = i == 0 ? 1 : -1;
        pl[i].fy = 0;
        pl[i].alive = 1;
        pl[i].max_bombs = 1;
        pl[i].flame = 2;
        pl[i].speed_lv = 0;
    }

    round_clock = SD_TIME;
    ko_timer = -1.0f;
    round_winner = 0;
    sd_idx = 0;
    sd_timer = 0.0f;
    sd_warn_t = 0.0f;
    sd_wx = -1; sd_wy = -1;
    ai_bomb_cd = 0.35f;
    ai_goal_dir = -1;
    ai_rethink_t = 0.0f;

    g_state = ST_INTRO;
    state_t_rem = 1.15f;
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    g_mode = sp_clampi(mode, 0, 2);
    mp_role = role;
    S = (state_t *)sp_alloc(sizeof *S);
    if (!S)
        return;
    build_spiral();

    /* ambient motes / drifting forge embers */
    for (int i = 0; i < MAX_MOTE; i++) {
        S->motes[i].x = (float)OX + sp_rndf() * (float)(GRID * TILE);
        S->motes[i].y = (float)OY + sp_rndf() * (float)(GRID * TILE);
        S->motes[i].vx = sp_rnd_range(-6.0f, 6.0f);
        S->motes[i].vy = g_mode == 2 ? sp_rnd_range(-22.0f, -9.0f) : sp_rnd_range(-8.0f, -2.5f);
        S->motes[i].ph = sp_rndf() * SP_TAU;
        S->motes[i].r = (uint8_t)(1 + (sp_rnd(4) == 0 ? 1 : 0));
    }

    g_time = 0.0f;
    wins[0] = wins[1] = 0;
    round_no = 1;
    match_winner = 0;
    shake_t = 0.0f;
    flash_a = 0.0f;
    init_round();
}

static void start(int mode)
{
    start_mp(mode, -1, sp_rand() ^ 0x5A3C961Du);
}

/* ---- bombs & explosions ----------------------------------------------------- */
static void place_bomb(int pid)
{
    if (!pl[pid].alive)
        return;
    if (count_owner_bombs(pid) >= pl[pid].max_bombs)
        return;
    int gx = sp_clampi((int)floorf(pl[pid].x), 0, GRID - 1);
    int gy = sp_clampi((int)floorf(pl[pid].y), 0, GRID - 1);
    if (S->cell[gy][gx] != CELL_FLOOR || bomb_at(gx, gy, -1) >= 0)
        return;

    for (int i = 0; i < MAX_BOMB; i++) {
        if (!S->bombs[i].active) {
            bomb_t *b = &S->bombs[i];
            memset(b, 0, sizeof *b);
            b->active = 1;
            b->owner = (uint8_t)pid;
            b->flame = pl[pid].flame;
            b->gx = (int8_t)gx;
            b->gy = (int8_t)gy;
            b->x = (float)gx + 0.5f;
            b->y = (float)gy + 0.5f;
            b->fuse = 2.25f;
            b->pass_mask = 0;
            for (int p = 0; p < 2; p++) {
                if (pl[p].alive && fabsf(pl[p].x - b->x) < 0.85f && fabsf(pl[p].y - b->y) < 0.85f)
                    b->pass_mask |= (uint8_t)(1u << p);
            }
            sfx_plant();
            return;
        }
    }
}

static bool try_kick_bomb(int pid)
{
    if (!pl[pid].alive)
        return false;
    int gx = sp_clampi((int)floorf(pl[pid].x), 0, GRID - 1);
    int gy = sp_clampi((int)floorf(pl[pid].y), 0, GRID - 1);
    int fdx = pl[pid].fx, fdy = pl[pid].fy;
    if (fdx == 0 && fdy == 0)
        fdx = 1;

    int tx = gx + fdx, ty = gy + fdy;
    int bi = bomb_at(tx, ty, -1);
    if (bi < 0)
        bi = bomb_at(gx, gy, -1);
    if (bi < 0)
        return false;

    bomb_t *b = &S->bombs[bi];
    if (b->vx != 0 || b->vy != 0)
        return false;

    int nx = b->gx + fdx, ny = b->gy + fdy;
    if (!in_grid(nx, ny) || S->cell[ny][nx] != CELL_FLOOR || bomb_at(nx, ny, bi) >= 0)
        return false;

    b->vx = (int8_t)fdx;
    b->vy = (int8_t)fdy;
    b->pass_mask = 0;
    pl[pid].kick_anim = 0.24f;
    sfx_kick();
    burst_sparks((float)OX + b->x * (float)TILE, (float)OY + b->y * (float)TILE,
                 7, SP_GOLD, SP_WHITE, 64.0f, 1);
    return true;
}

static void detonate_bomb(int idx)
{
    bomb_t *b = &S->bombs[idx];
    if (!b->active)
        return;
    int bx = b->gx, by = b->gy;
    int range = b->flame;
    b->active = 0;

    S->flame_t[by][bx] = 0.46f;
    S->flame_dir[by][bx] = 0;

    float cx = (float)OX + ((float)bx + 0.5f) * (float)TILE;
    float cy = (float)OY + ((float)by + 0.5f) * (float)TILE;
    burst_sparks(cx, cy, 12, SP_GOLD, SP_ORANGE, 88.0f, 1);
    burst_sparks(cx, cy, 6, RGB(64, 52, 48), RGB(38, 32, 32), 52.0f, 0);
    shake_t = shake_t < 0.22f ? 0.22f : shake_t;
    flash_a = 0.16f;
    flash_col = RGB(255, 190, 80);
    sfx_boom();

    for (int d = 0; d < 4; d++) {
        for (int step = 1; step <= range; step++) {
            int nx = bx + DX[d] * step;
            int ny = by + DY[d] * step;
            if (!in_grid(nx, ny))
                break;
            uint8_t c = S->cell[ny][nx];
            if (c == CELL_PILLAR || c == CELL_SUDDEN)
                break;

            S->flame_t[ny][nx] = 0.46f;
            S->flame_dir[ny][nx] = (d == 1 || d == 3) ? 1 : 2;

            float fx = (float)OX + ((float)nx + 0.5f) * (float)TILE;
            float fy = (float)OY + ((float)ny + 0.5f) * (float)TILE;

            if (c == CELL_CRATE) {
                S->cell[ny][nx] = CELL_FLOOR;
                S->crate_flash[ny][nx] = 0.28f;
                const theme_t *th = &themes[g_mode];
                burst_sparks(fx, fy, 10, th->crate_hi, th->crate_trim, 76.0f, 0);
                burst_sparks(fx, fy, 4, SP_GOLD, SP_ORANGE, 58.0f, 1);
                /* ~44% chance to drop a power-up on the airier 9x9 board */
                if (sp_rnd(100) < 44) {
                    int r = sp_rnd(100);
                    S->pup[ny][nx] = (uint8_t)(r < 38 ? PUP_BOMB : r < 76 ? PUP_FLAME : PUP_SPEED);
                    S->pup_grace[ny][nx] = 0.65f;
                }
                break;
            }

            if (S->pup[ny][nx] != PUP_NONE && S->pup_grace[ny][nx] <= 0.0f) {
                S->pup[ny][nx] = PUP_NONE;
                burst_sparks(fx, fy, 6, SP_GOLD, SP_WHITE, 46.0f, 1);
            }

            /* chain-react any bomb in the blast path */
            int bi = bomb_at(nx, ny, -1);
            if (bi >= 0 && S->bombs[bi].fuse > 0.06f) {
                S->bombs[bi].fuse = 0.06f;
                S->bombs[bi].vx = 0;
                S->bombs[bi].vy = 0;
            }
        }
    }
}

/* ---- smooth movement with corner-sliding assist ----------------------------- */
static void move_player(int pid, int dx, int dy, float dt)
{
    sapper_t *p = &pl[pid];
    if (!p->alive)
        return;

    if (dx != 0 || dy != 0) {
        if (dx != 0 && dy != 0) {
            int gx = sp_clampi((int)floorf(p->x), 0, GRID - 1);
            int gy = sp_clampi((int)floorf(p->y), 0, GRID - 1);
            bool bx = cell_solid_for(gx + dx, gy, pid);
            bool by = cell_solid_for(gx, gy + dy, pid);
            if (bx && !by) dx = 0;
            else if (by && !bx) dy = 0;
            else {
                if (p->fx != 0) dx = 0;
                else dy = 0;
            }
        }
        p->fx = (int8_t)dx;
        p->fy = (int8_t)dy;
        p->walk_t += dt * 11.5f;
    } else {
        return;
    }

    float spd = 2.95f + 0.45f * (float)p->speed_lv;
    float step = spd * dt;
    const float rad = 0.34f;

    int gx = sp_clampi((int)floorf(p->x), 0, GRID - 1);
    int gy = sp_clampi((int)floorf(p->y), 0, GRID - 1);

    if (dx != 0) {
        float cy = (float)gy + 0.5f;
        float off = p->y - cy;
        float nx = p->x + (float)dx * step;
        int check_x = (int)floorf(nx + (float)dx * rad);
        bool blocked_mid = cell_solid_for(check_x, gy, pid);

        if (!blocked_mid) {
            if (fabsf(off) > 0.02f) {
                float pull = sp_clampf(off, -step * 1.15f, step * 1.15f);
                p->y -= pull;
            }
            p->x = nx;
        } else {
            float edge = dx > 0 ? ((float)gx + 1.0f - rad) : ((float)gx + rad);
            if ((dx > 0 && nx > edge) || (dx < 0 && nx < edge))
                p->x = edge;
            if (off < -0.04f && !cell_solid_for(check_x, gy - 1, pid) && !cell_solid_for(gx, gy - 1, pid))
                p->y -= step * 0.92f;
            else if (off > 0.04f && !cell_solid_for(check_x, gy + 1, pid) && !cell_solid_for(gx, gy + 1, pid))
                p->y += step * 0.92f;
        }
    } else if (dy != 0) {
        float cx = (float)gx + 0.5f;
        float off = p->x - cx;
        float ny = p->y + (float)dy * step;
        int check_y = (int)floorf(ny + (float)dy * rad);
        bool blocked_mid = cell_solid_for(gx, check_y, pid);

        if (!blocked_mid) {
            if (fabsf(off) > 0.02f) {
                float pull = sp_clampf(off, -step * 1.15f, step * 1.15f);
                p->x -= pull;
            }
            p->y = ny;
        } else {
            float edge = dy > 0 ? ((float)gy + 1.0f - rad) : ((float)gy + rad);
            if ((dy > 0 && ny > edge) || (dy < 0 && ny < edge))
                p->y = edge;
            if (off < -0.04f && !cell_solid_for(gx - 1, check_y, pid) && !cell_solid_for(gx - 1, gy, pid))
                p->x -= step * 0.92f;
            else if (off > 0.04f && !cell_solid_for(gx + 1, check_y, pid) && !cell_solid_for(gx + 1, gy, pid))
                p->x += step * 0.92f;
        }
    }

    p->x = sp_clampf(p->x, rad, (float)GRID - rad);
    p->y = sp_clampf(p->y, rad, (float)GRID - rad);

    /* collect power-up on current tile */
    int pgx = sp_clampi((int)floorf(p->x), 0, GRID - 1);
    int pgy = sp_clampi((int)floorf(p->y), 0, GRID - 1);
    uint8_t pu = S->pup[pgy][pgx];
    if (pu != PUP_NONE) {
        S->pup[pgy][pgx] = PUP_NONE;
        if (pu == PUP_BOMB && p->max_bombs < 5) p->max_bombs++;
        else if (pu == PUP_FLAME && p->flame < 6) p->flame++;
        else if (pu == PUP_SPEED && p->speed_lv < 3) p->speed_lv++;
        px_t pc = pu == PUP_BOMB ? SP_CYAN : pu == PUP_FLAME ? SP_GOLD : SP_GREEN;
        burst_sparks((float)OX + p->x * (float)TILE, (float)OY + p->y * (float)TILE, 12, pc, SP_WHITE, 72.0f, 1);
        sfx_pup();
    }
}

/* ---- smart CPU AI (drives P2 when role == -1) ------------------------------- */
static void compute_danger(int extra_bx, int extra_by, int extra_flame)
{
    memset(S->danger, 0, sizeof S->danger);
    for (int y = 0; y < GRID; y++)
        for (int x = 0; x < GRID; x++)
            if (S->flame_t[y][x] > 0.05f)
                S->danger[y][x] = 3;

    if (sd_warn_t > 0.0f && in_grid(sd_wx, sd_wy))
        S->danger[sd_wy][sd_wx] = 3;

    for (int i = 0; i < MAX_BOMB; i++) {
        const bomb_t *b = &S->bombs[i];
        if (!b->active)
            continue;
        int bx = b->gx, by = b->gy, fl = b->flame;
        if (in_grid(bx, by) && S->danger[by][bx] < 2)
            S->danger[by][bx] = 2;
        for (int d = 0; d < 4; d++) {
            for (int step = 1; step <= fl; step++) {
                int nx = bx + DX[d] * step, ny = by + DY[d] * step;
                if (!in_grid(nx, ny)) break;
                if (S->cell[ny][nx] == CELL_PILLAR || S->cell[ny][nx] == CELL_SUDDEN) break;
                if (S->danger[ny][nx] < 2) S->danger[ny][nx] = 2;
                if (S->cell[ny][nx] == CELL_CRATE) break;
            }
        }
        if (b->vx != 0 || b->vy != 0) {
            int sx = bx, sy = by;
            for (int step = 1; step <= GRID; step++) {
                sx += b->vx; sy += b->vy;
                if (!in_grid(sx, sy) || S->cell[sy][sx] != CELL_FLOOR) break;
                if (S->danger[sy][sx] < 2) S->danger[sy][sx] = 2;
            }
        }
    }

    if (extra_bx >= 0) {
        S->danger[extra_by][extra_bx] = 2;
        for (int d = 0; d < 4; d++) {
            for (int step = 1; step <= extra_flame; step++) {
                int nx = extra_bx + DX[d] * step, ny = extra_by + DY[d] * step;
                if (!in_grid(nx, ny)) break;
                if (S->cell[ny][nx] == CELL_PILLAR || S->cell[ny][nx] == CELL_SUDDEN) break;
                if (S->danger[ny][nx] < 2) S->danger[ny][nx] = 2;
                if (S->cell[ny][nx] == CELL_CRATE) break;
            }
        }
    }
}

static void ai_bfs(int sx, int sy, bool allow_danger)
{
    memset(S->bfs_dist, -1, sizeof S->bfs_dist);
    memset(S->bfs_first, -1, sizeof S->bfs_first);
    uint8_t qx[GRID * GRID], qy[GRID * GRID];
    int head = 0, tail = 0;
    S->bfs_dist[sy][sx] = 0;
    qx[tail] = (uint8_t)sx; qy[tail] = (uint8_t)sy; tail++;

    while (head < tail) {
        int x = qx[head], y = qy[head]; head++;
        int dist = S->bfs_dist[y][x];
        if (dist >= 14)
            continue;
        for (int d = 0; d < 4; d++) {
            int nx = x + DX[d], ny = y + DY[d];
            if (!in_grid(nx, ny) || S->bfs_dist[ny][nx] >= 0)
                continue;
            if (S->cell[ny][nx] != CELL_FLOOR)
                continue;
            if (bomb_at(nx, ny, -1) >= 0)
                continue;
            if (S->flame_t[ny][nx] > 0.05f)
                continue;
            if (!allow_danger && S->danger[ny][nx] > 0)
                continue;
            S->bfs_dist[ny][nx] = (int8_t)(dist + 1);
            S->bfs_first[ny][nx] = (dist == 0) ? (int8_t)d : S->bfs_first[y][x];
            qx[tail] = (uint8_t)nx; qy[tail] = (uint8_t)ny; tail++;
        }
    }
}

static bool ai_has_escape(int bx, int by, int fl)
{
    compute_danger(bx, by, fl);
    ai_bfs(bx, by, true);
    for (int y = 0; y < GRID; y++)
        for (int x = 0; x < GRID; x++)
            if (S->bfs_dist[y][x] > 0 && S->bfs_dist[y][x] <= 5 && S->danger[y][x] == 0)
                return true;
    return false;
}

static void ai_drive(sp_in_t *out, float dt)
{
    memset(out, 0, sizeof *out);
    if (!pl[1].alive)
        return;

    ai_bomb_cd -= dt;
    ai_rethink_t -= dt;

    int ax = sp_clampi((int)floorf(pl[1].x), 0, GRID - 1);
    int ay = sp_clampi((int)floorf(pl[1].y), 0, GRID - 1);
    int px = sp_clampi((int)floorf(pl[0].x), 0, GRID - 1);
    int py = sp_clampi((int)floorf(pl[0].y), 0, GRID - 1);

    compute_danger(-1, -1, 0);

    /* 1. Escape danger immediately */
    if (S->danger[ay][ax] > 0) {
        ai_bfs(ax, ay, true);
        int best_d = 99, best_dir = -1;
        for (int y = 0; y < GRID; y++) {
            for (int x = 0; x < GRID; x++) {
                int dist = S->bfs_dist[y][x];
                if (dist > 0 && dist < best_d && S->danger[y][x] == 0) {
                    best_d = dist;
                    best_dir = S->bfs_first[y][x];
                }
            }
        }
        if (best_dir >= 0) {
            out->dx = DX[best_dir];
            out->dy = DY[best_dir];
            ai_goal_dir = best_dir;
            return;
        }
    }

    /* 2. Kick a bomb toward P1 if lined up */
    for (int d = 0; d < 4; d++) {
        int bx = ax + DX[d], by = ay + DY[d];
        int bi = bomb_at(bx, by, -1);
        if (bi >= 0 && S->bombs[bi].vx == 0 && S->bombs[bi].vy == 0) {
            int p_along = (DX[d] != 0 && py == by && (px - bx) * DX[d] > 0) ||
                          (DY[d] != 0 && px == bx && (py - by) * DY[d] > 0);
            if (p_along && pl[1].fx == DX[d] && pl[1].fy == DY[d]) {
                out->pressed |= SP_A;
                return;
            }
        }
    }

    /* 3. Drop a bomb if near a crate or lined up with P1 */
    if (ai_bomb_cd <= 0.0f && count_owner_bombs(1) < pl[1].max_bombs && bomb_at(ax, ay, -1) < 0) {
        bool good_target = false;
        int fl = pl[1].flame;
        for (int d = 0; d < 4; d++) {
            for (int step = 1; step <= fl; step++) {
                int nx = ax + DX[d] * step, ny = ay + DY[d] * step;
                if (!in_grid(nx, ny) || S->cell[ny][nx] == CELL_PILLAR || S->cell[ny][nx] == CELL_SUDDEN)
                    break;
                if (S->cell[ny][nx] == CELL_CRATE) {
                    if (step <= 2) good_target = true;
                    break;
                }
                if (pl[0].alive && nx == px && ny == py)
                    good_target = true;
            }
        }
        if (good_target && ai_has_escape(ax, ay, pl[1].flame)) {
            out->pressed |= SP_B;
            ai_bomb_cd = 0.95f;
            return;
        }
        compute_danger(-1, -1, 0);
    }

    /* 4. Navigate along safe tiles: Power-up > Crate / Player attack spot */
    ai_bfs(ax, ay, false);
    int best_score = -9999;
    int best_dir = -1;
    const int mid = GRID / 2;

    for (int y = 0; y < GRID; y++) {
        for (int x = 0; x < GRID; x++) {
            int dist = S->bfs_dist[y][x];
            if (dist <= 0)
                continue;
            int sc = -dist * 9;
            if (S->pup[y][x] != PUP_NONE && dist <= 6)
                sc += 145;
            for (int d = 0; d < 4; d++) {
                int nx = x + DX[d], ny = y + DY[d];
                if (in_grid(nx, ny) && S->cell[ny][nx] == CELL_CRATE)
                    sc += 28;
            }
            if (pl[0].alive) {
                int md = abs(x - px) + abs(y - py);
                sc += (16 - md) * 4;
            }
            if (round_clock < 8.0f) {
                int cd = abs(x - mid) + abs(y - mid);
                sc -= cd * 7;
            }
            if (sc > best_score) {
                best_score = sc;
                best_dir = S->bfs_first[y][x];
            }
        }
    }

    if (best_dir >= 0) {
        float fx = pl[1].x - ((float)ax + 0.5f);
        float fy = pl[1].y - ((float)ay + 0.5f);
        if (ai_goal_dir >= 0 && ai_rethink_t > 0.0f && (fabsf(fx) > 0.14f || fabsf(fy) > 0.14f)) {
            int nx = ax + DX[ai_goal_dir], ny = ay + DY[ai_goal_dir];
            if (in_grid(nx, ny) && S->cell[ny][nx] == CELL_FLOOR && S->danger[ny][nx] == 0 && bomb_at(nx, ny, -1) < 0)
                best_dir = ai_goal_dir;
        }
        ai_goal_dir = best_dir;
        if (ai_rethink_t <= 0.0f)
            ai_rethink_t = 0.18f;
        out->dx = DX[best_dir];
        out->dy = DY[best_dir];
    }
}

/* ---- simulation update ------------------------------------------------------ */
static void kill_player(int pid)
{
    if (!pl[pid].alive)
        return;
    pl[pid].alive = 0;
    pl[pid].die_t = 0.01f;
    float cx = (float)OX + pl[pid].x * (float)TILE;
    float cy = (float)OY + pl[pid].y * (float)TILE;
    px_t col = pid == 0 ? RGB(64, 168, 255) : RGB(255, 64, 96);
    burst_sparks(cx, cy, 20, col, SP_GOLD, 92.0f, 1);
    shake_t = 0.28f;
    sfx_ko();
    if (ko_timer < 0.0f)
        ko_timer = 0.24f;
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!S)
        return false;
    g_time += dt;
    if (shake_t > 0.0f) shake_t = shake_t > dt ? shake_t - dt : 0.0f;
    if (flash_a > 0.0f) flash_a = flash_a > dt * 0.9f ? flash_a - dt * 0.9f : 0.0f;

    /* update ambient motes / forge embers */
    for (int i = 0; i < MAX_MOTE; i++) {
        mote_t *m = &S->motes[i];
        m->x += (m->vx + sp_sin(g_time * 1.6f + m->ph) * 4.5f) * dt;
        m->y += m->vy * dt;
        if (m->y < (float)OY) {
            m->y = (float)(OY + GRID * TILE);
            m->x = (float)OX + sp_rndf() * (float)(GRID * TILE);
        }
        if (m->x < (float)OX) m->x += (float)(GRID * TILE);
        if (m->x > (float)(OX + GRID * TILE)) m->x -= (float)(GRID * TILE);
    }

    /* update particles */
    for (int i = 0; i < MAX_PART; i++) {
        part_t *p = &S->parts[i];
        if (p->life <= 0.0f) continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->vx *= (1.0f - 2.6f * dt);
        p->vy *= (1.0f - 2.6f * dt);
        p->life -= dt;
    }

    if (g_state == ST_INTRO) {
        state_t_rem -= dt;
        if (state_t_rem <= 0.0f)
            g_state = ST_PLAY;
        return true;
    }

    if (g_state == ST_ROUND_END) {
        state_t_rem -= dt;
        if (state_t_rem <= 0.0f) {
            round_no++;
            init_round();
        }
        return true;
    }

    if (g_state == ST_MATCH_END) {
        state_t_rem -= dt;
        return state_t_rem > 0.0f;
    }

    /* ---- ST_PLAY ---- */
    sp_in_t ai_in;
    const sp_in_t *in2 = p2;
    if (mp_role < 0) {
        ai_drive(&ai_in, dt);
        in2 = &ai_in;
    }

    const sp_in_t *ins[2] = { p1, in2 };
    for (int i = 0; i < 2; i++) {
        if (pl[i].kick_anim > 0.0f) pl[i].kick_anim -= dt;
        if (!pl[i].alive) {
            pl[i].die_t += dt;
            continue;
        }
        move_player(i, ins[i]->dx, ins[i]->dy, dt);
        if (ins[i]->pressed & SP_B)
            place_bomb(i);
        if (ins[i]->pressed & SP_A)
            try_kick_bomb(i);
    }

    /* update bomb pass-through masks, sliding, fuses & sparks */
    for (int i = 0; i < MAX_BOMB; i++) {
        bomb_t *b = &S->bombs[i];
        if (!b->active)
            continue;
        b->age += dt;
        b->fuse -= dt;

        for (int p = 0; p < 2; p++) {
            if (b->pass_mask & (1u << p)) {
                if (!pl[p].alive || fabsf(pl[p].x - b->x) > 0.78f || fabsf(pl[p].y - b->y) > 0.78f)
                    b->pass_mask &= (uint8_t)~(1u << p);
            }
        }

        if (b->vx != 0 || b->vy != 0) {
            const float slide_spd = 7.2f;
            float nx = b->x + (float)b->vx * slide_spd * dt;
            float ny = b->y + (float)b->vy * slide_spd * dt;
            int ahead_x = (int)floorf(nx + (float)b->vx * 0.45f);
            int ahead_y = (int)floorf(ny + (float)b->vy * 0.45f);
            bool hit = !in_grid(ahead_x, ahead_y) || S->cell[ahead_y][ahead_x] != CELL_FLOOR ||
                       bomb_at(ahead_x, ahead_y, i) >= 0;
            if (!hit) {
                for (int p = 0; p < 2; p++) {
                    if (pl[p].alive && fabsf(pl[p].x - nx) < 0.62f && fabsf(pl[p].y - ny) < 0.62f) {
                        hit = true;
                        break;
                    }
                }
            }
            if (hit) {
                b->gx = (int8_t)sp_clampi((int)floorf(b->x), 0, GRID - 1);
                b->gy = (int8_t)sp_clampi((int)floorf(b->y), 0, GRID - 1);
                b->x = (float)b->gx + 0.5f;
                b->y = (float)b->gy + 0.5f;
                b->vx = 0; b->vy = 0;
            } else {
                b->x = nx; b->y = ny;
                b->gx = (int8_t)sp_clampi((int)floorf(b->x), 0, GRID - 1);
                b->gy = (int8_t)sp_clampi((int)floorf(b->y), 0, GRID - 1);
                if (S->flame_t[b->gy][b->gx] > 0.05f)
                    b->fuse = 0.0f;
            }
        }

        /* sizzling fuse sparks */
        if (sp_rnd(4) == 0) {
            float sx = (float)OX + b->x * (float)TILE + 4.0f;
            float sy = (float)OY + b->y * (float)TILE - 10.0f;
            spawn_part(sx, sy, sp_rnd_range(-28.0f, 28.0f), sp_rnd_range(-38.0f, -12.0f),
                       0.16f + sp_rndf() * 0.14f, (sp_rnd(2) ? SP_GOLD : SP_WHITE), 1, 1);
        }

        if (b->fuse <= 0.0f)
            detonate_bomb(i);
    }

    /* update flames, crate scorch flashes & power-up grace timers */
    for (int y = 0; y < GRID; y++) {
        for (int x = 0; x < GRID; x++) {
            if (S->flame_t[y][x] > 0.0f)
                S->flame_t[y][x] = S->flame_t[y][x] > dt ? S->flame_t[y][x] - dt : 0.0f;
            if (S->pup_grace[y][x] > 0.0f)
                S->pup_grace[y][x] = S->pup_grace[y][x] > dt ? S->pup_grace[y][x] - dt : 0.0f;
            if (S->crate_flash[y][x] > 0.0f)
                S->crate_flash[y][x] = S->crate_flash[y][x] > dt ? S->crate_flash[y][x] - dt : 0.0f;
        }
    }

    /* check player hit by lethal flame */
    for (int i = 0; i < 2; i++) {
        if (!pl[i].alive)
            continue;
        int gx = sp_clampi((int)floorf(pl[i].x), 0, GRID - 1);
        int gy = sp_clampi((int)floorf(pl[i].y), 0, GRID - 1);
        if (S->flame_t[gy][gx] > 0.09f)
            kill_player(i);
    }

    /* Sudden Death inward spiral (leaves center 3x3 open) */
    if (round_clock > 0.0f) {
        round_clock -= dt;
        if (round_clock <= 0.0f) {
            round_clock = 0.0f;
            sd_timer = 0.18f;
        }
    } else if (sd_idx < GRID * GRID - 9) {
        if (sd_warn_t > 0.0f) {
            sd_warn_t -= dt;
            if (sd_warn_t <= 0.0f && in_grid(sd_wx, sd_wy)) {
                S->cell[sd_wy][sd_wx] = CELL_SUDDEN;
                S->pup[sd_wy][sd_wx] = PUP_NONE;
                S->flame_t[sd_wy][sd_wx] = 0.0f;
                int bi = bomb_at(sd_wx, sd_wy, -1);
                if (bi >= 0) S->bombs[bi].active = 0;
                for (int p = 0; p < 2; p++) {
                    if (pl[p].alive && (int)floorf(pl[p].x) == sd_wx && (int)floorf(pl[p].y) == sd_wy)
                        kill_player(p);
                }
                float sx = (float)OX + ((float)sd_wx + 0.5f) * (float)TILE;
                float sy = (float)OY + ((float)sd_wy + 0.5f) * (float)TILE;
                burst_sparks(sx, sy, 8, SP_MUTED, SP_WHITE, 48.0f, 0);
                shake_t = shake_t < 0.14f ? 0.14f : shake_t;
                sfx_slam();
                sd_idx++;
                sd_wx = -1; sd_wy = -1;
                sd_timer = 0.30f;
            }
        } else {
            sd_timer -= dt;
            if (sd_timer <= 0.0f) {
                while (sd_idx < GRID * GRID - 9) {
                    int x = S->sd_order[sd_idx][0], y = S->sd_order[sd_idx][1];
                    if (S->cell[y][x] != CELL_PILLAR && S->cell[y][x] != CELL_SUDDEN) {
                        sd_wx = x; sd_wy = y;
                        sd_warn_t = 0.42f;
                        break;
                    }
                    sd_idx++;
                }
            }
        }
    }

    /* resolve round outcome after brief double-KO window */
    if (ko_timer >= 0.0f) {
        ko_timer -= dt;
        if (ko_timer <= 0.0f) {
            if (pl[0].alive && !pl[1].alive) {
                round_winner = 1;
                wins[0]++;
                sp_sfx_win();
            } else if (pl[1].alive && !pl[0].alive) {
                round_winner = 2;
                wins[1]++;
                sp_sfx_win();
            } else {
                round_winner = 0;
                sp_sfx_bad();
            }
            if (wins[0] >= WIN_RNDS || wins[1] >= WIN_RNDS) {
                match_winner = wins[0] >= WIN_RNDS ? 1 : 2;
                g_state = ST_MATCH_END;
                state_t_rem = 2.1f;
            } else {
                g_state = ST_ROUND_END;
                state_t_rem = 1.65f;
            }
        }
    }

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    static const sp_in_t zero;
    return update_mp(in, &zero, dt);
}

/* ---- soft radial light helper (quadratic falloff, strictly clipped) --------- */
static void draw_soft_glow(int cx, int cy, int r, px_t col, int peak,
                           int clip_x0, int clip_y0, int clip_x1, int clip_y1)
{
    int r2 = r * r;
    int y0 = cy - r < clip_y0 ? clip_y0 : cy - r;
    int y1 = cy + r > clip_y1 ? clip_y1 : cy + r;
    int x0 = cx - r < clip_x0 ? clip_x0 : cx - r;
    int x1 = cx + r > clip_x1 ? clip_x1 : cx + r;
    for (int py = y0; py <= y1; py++) {
        int dy = py - cy;
        int dy2 = dy * dy;
        for (int px = x0; px <= x1; px++) {
            int dx = px - cx;
            int d2 = dx * dx + dy2;
            if (d2 >= r2) continue;
            int u = ((r2 - d2) * 256) / r2;
            int a = (u * u * peak) >> 16;
            if (a > 2)
                sp_px_add(px, py, sp_scale(col, a));
        }
    }
}

/* ---- handcrafted 22x22 tile art (shared by arena & launcher icon) ----------- */
static void draw_floor_22(int tx, int ty, int gx, int gy, int mode, float t)
{
    const theme_t *th = &themes[mode];
    bool alt = ((gx + gy) & 1) != 0;
    px_t fl = alt ? th->floor_a : th->floor_b;
    uint32_t h = sp_hash((uint32_t)(gx * 37 + gy * 91 + mode * 131 + 7));

    /* base beveled stone slab */
    sp_fill(tx, ty, TILE, TILE, fl);
    sp_fill(tx, ty, TILE, 1, th->mortar);
    sp_fill(tx, ty, 1, TILE, th->mortar);
    sp_fill(tx + 1, ty + 1, TILE - 2, 1, sp_mix(fl, th->floor_hi, 78));
    sp_fill(tx + 1, ty + 1, 1, TILE - 2, sp_mix(fl, th->floor_hi, 52));
    sp_fill(tx + 1, ty + TILE - 1, TILE - 1, 1, sp_mix(fl, th->mortar, 110));
    sp_fill(tx + TILE - 1, ty + 1, 1, TILE - 1, sp_mix(fl, th->mortar, 95));

    if (mode == 0) {
        /* KEEP: warm weathered castle flagstones, subtle sub-seams, varied cracks & moss tufts */
        px_t hi = sp_mix(fl, th->floor_hi, 72);
        px_t sh = sp_mix(fl, th->mortar, 118);
        if ((h & 7u) == 0) {
            /* staggered stone sub-flagstone seam */
            sp_fill(tx + 3, ty + 4, 7, 3, hi);
            sp_fill(tx + 12, ty + 14, 6, 4, sp_mix(fl, sh, 65));
        } else if ((h & 7u) == 1) {
            /* delicate weathered hairline crack (variant A) */
            sp_line(tx + 4, ty + 6, tx + 9, ty + 10, sh);
            sp_line(tx + 9, ty + 10, tx + 13, ty + 9, sh);
            sp_px(tx + 9, ty + 11, hi);
        } else if ((h & 7u) == 2) {
            /* subtle corner crack (variant B) */
            sp_line(tx + 16, ty + 4, tx + 12, ty + 9, sh);
            sp_line(tx + 12, ty + 9, tx + 14, ty + 13, sh);
            sp_px(tx + 13, ty + 9, hi);
        } else if ((h & 7u) == 3 || (h & 7u) == 5) {
            /* warm worn stone patina */
            sp_fill(tx + 5, ty + 13, 6, 3, hi);
            sp_px(tx + 15, ty + 5, hi);
            sp_px(tx + 16, ty + 6, sh);
        } else {
            /* tiny scattered castle pebbles */
            sp_px(tx + 6, ty + 8, hi);
            sp_px(tx + 14, ty + 15, sh);
        }
        /* tiny cozy tufts of crevice moss on ~22% of flagstones */
        if (((h >> 3) & 3u) == 0) {
            int mx = tx + ((h & 16u) ? 2 : 16);
            int my = ty + ((h & 32u) ? 2 : 17);
            sp_px(mx, my, RGB(46, 86, 40));
            sp_px(mx + 1, my, RGB(84, 138, 56));
            sp_px(mx + 2, my + 1, RGB(56, 102, 44));
            sp_px(mx + 1, my - 1, RGB(106, 162, 72));
        }
    } else if (mode == 1) {
        /* ALCHEM: midnight-slate tiles with delicate carved brass astrological inlays */
        px_t brass = sp_mix(fl, RGB(214, 174, 74), 86);
        px_t cyan_f = sp_mix(fl, RGB(78, 224, 228), 68);
        if (!alt) {
            /* carved brass diamond & center arcane star */
            int cx = tx + 11, cy = ty + 11;
            sp_px(cx, cy - 4, brass);
            sp_px(cx, cy + 4, brass);
            sp_px(cx - 4, cy, brass);
            sp_px(cx + 4, cy, brass);
            sp_px(cx - 2, cy - 2, brass);
            sp_px(cx + 2, cy - 2, brass);
            sp_px(cx - 2, cy + 2, brass);
            sp_px(cx + 2, cy + 2, brass);
            sp_px(cx, cy, cyan_f);
        } else {
            /* tiny brass corner filigree dots */
            sp_px(tx + 4, ty + 4, brass);
            sp_px(tx + 17, ty + 4, brass);
            sp_px(tx + 4, ty + 17, brass);
            sp_px(tx + 17, ty + 17, brass);
            if ((h & 3u) == 0) {
                /* tiny inlaid crescent glyph */
                sp_px(tx + 10, ty + 9, brass);
                sp_px(tx + 9, ty + 10, brass);
                sp_px(tx + 9, ty + 11, brass);
                sp_px(tx + 10, ty + 12, brass);
                sp_px(tx + 11, ty + 12, brass);
            }
        }
    } else {
        /* BASALT: volcanic stone slabs with softly pulsing magma veins in floor cracks */
        px_t pit = sp_mix(fl, th->mortar, 140);
        sp_px(tx + 4 + (int)(h & 7u), ty + 4 + (int)((h >> 3) & 7u), pit);
        sp_px(tx + 12 + (int)((h >> 6) & 3u), ty + 13 + (int)((h >> 8) & 3u), pit);
        if ((h & 3u) == 0 || (h & 7u) == 3 || (h & 7u) == 5) {
            int pulse = 175 + (int)(sp_sin(t * 3.1f + (float)(h & 15u) * 0.6f) * 74.0f);
            px_t glow = sp_scale(RGB(142, 34, 8), pulse);
            px_t rim  = sp_scale(RGB(238, 86, 20), pulse);
            px_t core = sp_scale(RGB(255, 206, 72), pulse);
            if ((h & 1u) == 0) {
                sp_line(tx + 3, ty + 6, tx + 10, ty + 12, glow);
                sp_line(tx + 3, ty + 5, tx + 10, ty + 11, rim);
                sp_line(tx + 10, ty + 11, tx + 17, ty + 15, rim);
                sp_line(tx + 10, ty + 11, tx + 15, ty + 6, rim);
                sp_px(tx + 10, ty + 11, core);
                sp_px(tx + 7, ty + 8, core);
                sp_px(tx + 13, ty + 13, core);
                sp_px(tx + 13, ty + 8, core);
            } else {
                sp_line(tx + 5, ty + 17, tx + 11, ty + 11, glow);
                sp_line(tx + 5, ty + 16, tx + 11, ty + 10, rim);
                sp_line(tx + 11, ty + 10, tx + 18, ty + 7, rim);
                sp_line(tx + 11, ty + 10, tx + 8, ty + 5, rim);
                sp_px(tx + 11, ty + 10, core);
                sp_px(tx + 8, ty + 13, core);
                sp_px(tx + 15, ty + 8, core);
            }
        }
    }
}

static void draw_pillar_22(int tx, int ty, int mode, float t)
{
    const theme_t *th = &themes[mode];

    /* grounded shadow under pedestal */
    sp_fill(tx + 1, ty + TILE - 2, TILE - 1, 2, RGB(10, 8, 12));

    /* stepped chiseled pedestal base */
    sp_fill(tx, ty + 16, TILE, 5, th->pil_dark);
    sp_fill(tx + 1, ty + 16, TILE - 2, 4, th->pil_mid);
    sp_fill(tx + 1, ty + 16, TILE - 2, 1, th->pil_hi);
    sp_fill(tx + 1, ty + 19, TILE - 2, 1, th->pil_dark);

    /* sculpted column shaft with gentle shaded flutes (subtle 3D stone relief) */
    px_t flute_sh = sp_mix(th->pil_mid, th->pil_dark, 150);
    sp_fill(tx + 2, ty + 8, TILE - 4, 8, th->pil_dark);
    sp_fill(tx + 3, ty + 8, TILE - 6, 8, th->pil_mid);
    sp_fill(tx + 6, ty + 9, 1, 6, flute_sh);
    sp_fill(tx + 11, ty + 9, 1, 6, flute_sh);
    sp_fill(tx + 15, ty + 9, 1, 6, flute_sh);
    sp_fill(tx + 5, ty + 9, 1, 6, th->pil_top);
    sp_fill(tx + 10, ty + 9, 1, 6, th->pil_top);
    sp_fill(tx + 14, ty + 9, 1, 6, th->pil_top);

    /* bold carved overhanging top cap */
    sp_fill(tx, ty, TILE, 9, th->pil_dark);
    sp_bevel(tx + 1, ty + 1, TILE - 2, 8, th->pil_mid, 2);
    sp_fill(tx + 3, ty + 2, TILE - 6, 5, th->pil_top);
    sp_fill(tx + 2, ty + 1, TILE - 5, 1, th->pil_hi);
    sp_px(tx + 2, ty + 2, SP_WHITE);    /* top-left specular glint */

    if (mode == 0) {
        /* KEEP: chiseled stone masonry cap, warm torchlight bounce & riveted iron brackets */
        sp_fill(tx + 5, ty + 3, TILE - 10, 3, sp_mix(th->pil_top, th->pil_hi, 70));
        sp_frame(tx + 4, ty + 3, TILE - 8, 3, sp_mix(th->pil_mid, th->pil_dark, 90));
        sp_fill(tx + 1, ty + 1, 3, 2, RGB(52, 54, 62));
        sp_fill(tx + 18, ty + 1, 3, 2, RGB(52, 54, 62));
        sp_fill(tx + 1, ty + 17, 3, 2, RGB(52, 54, 62));
        sp_fill(tx + 18, ty + 17, 3, 2, RGB(52, 54, 62));
        sp_px(tx + 2, ty + 1, RGB(156, 162, 174));
        sp_px(tx + 19, ty + 1, RGB(156, 162, 174));
        sp_px(tx + 2, ty + 17, RGB(156, 162, 174));
        sp_px(tx + 19, ty + 17, RGB(156, 162, 174));
        /* subtle warm candle bounce on stone shaft edges */
        sp_fill(tx + 3, ty + 9, 1, 6, sp_mix(th->pil_top, th->pil_accent, 85));
        sp_fill(tx + 18, ty + 9, 1, 6, sp_mix(th->pil_mid, th->pil_accent, 65));
    } else if (mode == 1) {
        /* ALCHEM: brass trim & glowing emerald/cyan crystal orb */
        px_t brass = RGB(204, 164, 62);
        px_t brass_hi = RGB(250, 224, 128);
        sp_frame(tx + 1, ty + 1, TILE - 2, 8, brass);
        sp_fill(tx + 2, ty + 16, TILE - 4, 1, brass);
        sp_px(tx + 2, ty + 1, brass_hi);
        sp_px(tx + 19, ty + 1, brass_hi);
        /* glowing orb nestled in cap */
        int cx = tx + 11, cy = ty + 6;
        float gl = 0.78f + 0.22f * sp_sin(t * 4.2f + (float)(tx + ty) * 0.08f);
        sp_disc_add(cx, cy, 7, sp_scale(RGB(36, 186, 176), (int)(44.0f * gl)));
        sp_disc_add(cx, cy, 5, sp_scale(RGB(52, 226, 214), (int)(54.0f * gl)));
        sp_disc(cx, cy, 4, RGB(18, 92, 108));
        sp_disc(cx, cy, 3, th->pil_accent);
        sp_disc(cx - 1, cy - 1, 1, RGB(182, 255, 246));
        sp_px(cx - 1, cy - 1, SP_WHITE);
    } else {
        /* BASALT: riveted copper bands + glowing dwarven rune sigil */
        px_t cop = RGB(194, 112, 54);
        px_t cop_hi = RGB(248, 178, 106);
        sp_fill(tx + 1, ty + 6, TILE - 2, 2, cop);
        sp_fill(tx + 1, ty + 15, TILE - 2, 2, cop);
        sp_px(tx + 3, ty + 6, cop_hi);
        sp_px(tx + 11, ty + 6, cop_hi);
        sp_px(tx + 18, ty + 6, cop_hi);
        sp_px(tx + 3, ty + 15, cop_hi);
        sp_px(tx + 18, ty + 15, cop_hi);
        /* glowing carved rune diamond on column face */
        int cx = tx + 11, cy = ty + 11;
        int p = 185 + (int)(sp_sin(t * 3.8f + (float)(tx * 3 + ty)) * 64.0f);
        px_t rc = sp_scale(RGB(255, 116, 28), p);
        px_t rh = sp_scale(SP_GOLD, p);
        sp_px(cx, cy - 2, rc);
        sp_px(cx - 2, cy, rc);
        sp_px(cx + 2, cy, rc);
        sp_px(cx, cy + 2, rc);
        sp_px(cx - 1, cy - 1, rh);
        sp_px(cx + 1, cy - 1, rh);
        sp_px(cx - 1, cy + 1, rh);
        sp_px(cx + 1, cy + 1, rh);
        sp_px(cx, cy, SP_WHITE);
    }
}

static void draw_crate_22(int tx, int ty, int gx, int gy, int mode, float t)
{
    const theme_t *th = &themes[mode];
    uint32_t h = sp_hash((uint32_t)(gx * 73 + gy * 41 + 19));

    /* grounded drop shadow on flagstones */
    sp_fill(tx + 2, ty + TILE - 2, TILE - 3, 2, RGB(12, 9, 10));

    if (mode == 0) {
        /* KEEP: handcrafted oak supply crate with planks, diagonal brace & riveted iron straps */
        sp_fill(tx + 1, ty + 1, TILE - 2, TILE - 3, th->crate_dark);
        sp_fill(tx + 2, ty + 2, TILE - 4, TILE - 5, th->crate_a);

        /* horizontal wood planks with grain variation & dark joints */
        sp_fill(tx + 4, ty + 4, TILE - 8, 3, th->crate_a);
        sp_fill(tx + 4, ty + 8, TILE - 8, 3, sp_mix(th->crate_a, th->crate_b, 95));
        sp_fill(tx + 4, ty + 12, TILE - 8, 3, th->crate_a);
        sp_fill(tx + 4, ty + 16, TILE - 8, 2, th->crate_b);
        sp_fill(tx + 4, ty + 7, TILE - 8, 1, th->crate_dark);
        sp_fill(tx + 4, ty + 11, TILE - 8, 1, th->crate_dark);
        sp_fill(tx + 4, ty + 15, TILE - 8, 1, th->crate_dark);

        /* diagonal bracing plank with underside shadow */
        sp_line(tx + 5, ty + 4, tx + 16, ty + 15, th->crate_hi);
        sp_line(tx + 4, ty + 5, tx + 15, ty + 16, th->crate_b);
        sp_line(tx + 4, ty + 6, tx + 14, ty + 16, th->crate_dark);

        /* outer oak frame rails with warm top bevel */
        sp_frame(tx + 2, ty + 2, TILE - 4, TILE - 5, th->crate_b);
        sp_fill(tx + 2, ty + 2, TILE - 4, 2, th->crate_hi);
        sp_fill(tx + 2, ty + 17, TILE - 4, 1, th->crate_dark);

        /* riveted dark-iron L-shaped corner straps */
        px_t ir = th->crate_trim;
        px_t rv = RGB(186, 194, 206);
        sp_fill(tx + 1, ty + 1, 5, 2, ir); sp_fill(tx + 1, ty + 1, 2, 5, ir);
        sp_fill(tx + 16, ty + 1, 5, 2, ir); sp_fill(tx + 19, ty + 1, 2, 5, ir);
        sp_fill(tx + 1, ty + 17, 5, 2, ir); sp_fill(tx + 1, ty + 14, 2, 5, ir);
        sp_fill(tx + 16, ty + 17, 5, 2, ir); sp_fill(tx + 19, ty + 14, 2, 5, ir);
        sp_px(tx + 2, ty + 2, rv);
        sp_px(tx + 19, ty + 2, rv);
        sp_px(tx + 2, ty + 17, rv);
        sp_px(tx + 19, ty + 17, rv);
    } else if (mode == 1) {
        /* ALCHEM: warm mahogany apothecary chests & potion crates with glowing glass phials */
        px_t gold = th->crate_trim;
        px_t gold_hi = RGB(255, 232, 134);
        if ((h & 1u) == 0) {
            /* Variant A: ornate mahogany chest with gold bands & jeweled clasp */
            sp_rrect(tx + 1, ty + 2, TILE - 2, TILE - 4, 2, th->crate_dark);
            sp_rrect(tx + 2, ty + 3, TILE - 4, TILE - 6, 2, th->crate_a);
            /* domed lid highlight & recessed lid seam */
            sp_fill(tx + 3, ty + 4, TILE - 6, 2, th->crate_hi);
            sp_fill(tx + 2, ty + 9, TILE - 4, 2, th->crate_dark);
            sp_fill(tx + 3, ty + 11, TILE - 6, 6, th->crate_b);
            /* vertical gold-brass chest straps */
            sp_fill(tx + 4, ty + 3, 2, TILE - 6, gold);
            sp_fill(tx + 16, ty + 3, 2, TILE - 6, gold);
            sp_px(tx + 4, ty + 4, gold_hi);
            sp_px(tx + 16, ty + 4, gold_hi);
            /* ornate golden clasp + emerald gem */
            sp_fill(tx + 9, ty + 8, 4, 5, gold);
            sp_fill(tx + 10, ty + 9, 2, 2, RGB(78, 246, 210));
            sp_px(tx + 10, ty + 9, SP_WHITE);
            sp_frame(tx + 1, ty + 2, TILE - 2, TILE - 4, th->crate_dark);
        } else {
            /* Variant B: mahogany potion crate with glowing ruby & cyan phials peeking out */
            sp_fill(tx + 1, ty + 2, TILE - 2, TILE - 4, th->crate_dark);
            sp_fill(tx + 2, ty + 3, TILE - 4, 6, RGB(34, 18, 28)); /* dark interior pocket */
            /* glowing ruby phial (left) */
            sp_fill(tx + 5, ty + 3, 2, 2, RGB(184, 134, 82));      /* cork */
            sp_rrect(tx + 4, ty + 5, 4, 5, 1, RGB(238, 48, 92));
            sp_px(tx + 5, ty + 6, SP_WHITE);
            /* glowing cyan phial (middle) */
            sp_fill(tx + 10, ty + 2, 2, 2, RGB(184, 134, 82));     /* cork */
            sp_rrect(tx + 9, ty + 4, 4, 6, 1, RGB(58, 232, 248));
            sp_px(tx + 10, ty + 5, SP_WHITE);
            /* glowing amber phial (right) */
            sp_fill(tx + 15, ty + 3, 2, 2, RGB(184, 134, 82));
            sp_rrect(tx + 14, ty + 5, 4, 5, 1, RGB(255, 192, 46));
            sp_px(tx + 15, ty + 6, SP_WHITE);
            /* lower mahogany crate slats & brass trim */
            sp_fill(tx + 2, ty + 9, TILE - 4, 10, th->crate_a);
            sp_fill(tx + 2, ty + 13, TILE - 4, 1, th->crate_dark);
            sp_fill(tx + 2, ty + 16, TILE - 4, 2, th->crate_b);
            sp_fill(tx + 2, ty + 9, TILE - 4, 1, th->crate_hi);
            /* brass corner bands */
            sp_fill(tx + 1, ty + 9, 2, 10, gold);
            sp_fill(tx + 19, ty + 9, 2, 10, gold);
            sp_fill(tx + 1, ty + 18, TILE - 2, 1, gold);
            sp_px(tx + 1, ty + 10, gold_hi);
            sp_px(tx + 19, ty + 10, gold_hi);
        }
    } else {
        /* BASALT: heavy brass-bound dwarven ore barrels / glowing coal crates */
        px_t brass = th->crate_trim;
        px_t brass_hi = RGB(255, 206, 118);
        int gl = 178 + (int)(sp_sin(t * 5.0f + (float)(gx * 5 + gy * 3)) * 68.0f);
        px_t ember = sp_scale(RGB(255, 112, 26), gl);
        px_t ember_hi = sp_scale(SP_GOLD, gl);

        sp_rrect(tx + 2, ty + 1, TILE - 4, TILE - 3, 4, th->crate_dark);
        sp_rrect(tx + 3, ty + 2, TILE - 6, TILE - 5, 3, th->crate_a);
        /* vertical charred barrel staves */
        sp_fill(tx + 6, ty + 3, 1, TILE - 7, th->crate_dark);
        sp_fill(tx + 11, ty + 3, 1, TILE - 7, th->crate_dark);
        sp_fill(tx + 15, ty + 3, 1, TILE - 7, th->crate_dark);
        sp_fill(tx + 4, ty + 3, 2, TILE - 7, th->crate_hi);
        /* glowing coal/ember gaps peeking between staves & top rim */
        sp_fill(tx + 7, ty + 3, 4, 2, ember);
        sp_px(tx + 8, ty + 3, ember_hi);
        sp_fill(tx + 12, ty + 4, 3, 2, ember);
        sp_px(tx + 13, ty + 4, ember_hi);
        sp_fill(tx + 8, ty + 10, 3, 2, ember);
        sp_px(tx + 9, ty + 10, ember_hi);
        /* two heavy riveted brass hoops */
        sp_fill(tx + 2, ty + 6, TILE - 4, 2, brass);
        sp_fill(tx + 2, ty + 14, TILE - 4, 2, brass);
        sp_px(tx + 4, ty + 6, brass_hi);
        sp_px(tx + 11, ty + 6, brass_hi);
        sp_px(tx + 17, ty + 6, brass_hi);
        sp_px(tx + 4, ty + 14, brass_hi);
        sp_px(tx + 11, ty + 14, brass_hi);
        sp_px(tx + 17, ty + 14, brass_hi);
    }
}

static void draw_sudden_22(int tx, int ty, int mode)
{
    const theme_t *th = &themes[mode];
    sp_fill(tx, ty, TILE, TILE, th->sudden_dark);
    sp_bevel(tx + 1, ty + 1, TILE - 2, TILE - 2, th->sudden_mid, 3);
    sp_fill(tx + 4, ty + 4, TILE - 8, TILE - 8, th->sudden_top);
    sp_line(tx + 4, ty + 4, tx + 17, ty + 17, th->sudden_dark);
    sp_line(tx + 17, ty + 4, tx + 4, ty + 17, th->sudden_dark);
    sp_px(tx + 3, ty + 3, SP_WHITE);
    sp_px(tx + 18, ty + 3, th->sudden_top);
    sp_px(tx + 3, ty + 18, th->sudden_top);
    sp_px(tx + 18, ty + 18, th->sudden_dark);
}

/* ---- adorable, expressive sappers (sized for 22x22 tiles) ------------------- */
static void draw_sapper(int cx, int cy, int pid, int fx, int fy, float walk_t, bool alive, float die_t, float kick_t)
{
    if (!alive) {
        if (die_t < 0.55f) {
            int r = (int)(die_t * 28.0f);
            sp_circle_add(cx, cy, r, pid == 0 ? RGB(80, 180, 255) : RGB(255, 90, 110));
            if (r > 3) sp_circle_add(cx, cy, r - 3, SP_GOLD);
        }
        return;
    }

    int bob = (int)(fabsf(sp_sin(walk_t)) * 2.4f);
    int step = (int)(sp_sin(walk_t) * 2.6f);
    int y = cy - bob;

    /* grounded shadow ellipse */
    sp_shadow_ellipse(cx, cy + 7, 7, 3, 138);

    px_t cloak   = pid == 0 ? RGB(38, 124, 246) : RGB(224, 42, 68);
    px_t cloak_d = pid == 0 ? RGB(16,  52, 138) : RGB(126, 16, 36);
    px_t cloak_h = pid == 0 ? RGB(124, 206, 255) : RGB(255, 126, 148);
    px_t trim    = pid == 0 ? RGB(236, 184, 64) : RGB(255, 214, 72);
    px_t leather = RGB(96, 54, 30);
    px_t boot    = RGB(54, 34, 24);
    px_t skin    = RGB(246, 202, 168);
    px_t cheek   = RGB(226, 146, 130);

    /* bouncing stubby boots (+ playful kick forward when kicking) */
    int lx = cx - 5 + (step > 0 ? 1 : 0);
    int rx = cx + 2 - (step > 0 ? 1 : 0);
    int ly = cy + 5 + (step > 0 ? 1 : 0);
    int ry = cy + 5 - (step > 0 ? 1 : 0);
    if (kick_t > 0.0f) {
        if (fx >= 0) { rx += 3; ry -= 1; }
        else { lx -= 3; ly -= 1; }
    }
    sp_rrect(lx, ly, 4, 3, 1, boot);
    sp_rrect(rx, ry, 4, 3, 1, boot);
    sp_px(lx + 1, ly, RGB(114, 78, 56));
    sp_px(rx + 1, ry, RGB(114, 78, 56));

    /* plump shaded cloak / tunic body */
    sp_rrect(cx - 7, y - 3, 14, 9, 3, cloak_d);
    sp_rrect(cx - 6, y - 3, 12, 8, 3, cloak);
    sp_fill(cx - 5, y - 2, 3, 4, cloak_h);             /* shoulder specular */
    /* leather/gold belt & gleaming brass buckle */
    sp_fill(cx - 6, y + 2, 12, 2, pid == 0 ? leather : RGB(154, 96, 24));
    sp_fill(cx - 2, y + 1, 4, 3, trim);
    sp_px(cx - 1, y + 2, SP_WHITE);

    /* tiny swinging hands */
    int hswing = step / 2;
    sp_disc(cx - 7, y + 1 - hswing, 2, cloak_d);
    sp_px(cx - 7, y + 1 - hswing, skin);
    sp_disc(cx + 7, y + 1 + hswing, 2, cloak_d);
    sp_px(cx + 7, y + 1 + hswing, skin);

    /* round expressive head */
    int ox = fx * 2;
    int oy = fy > 0 ? 1 : (fy < 0 ? -1 : 0);
    sp_disc(cx, y - 6, 6, cloak_d);
    sp_disc(cx, y - 6, 5, skin);

    if (pid == 0) {
        /* P1: Sapphire Royal Sapper -- blue hood + oversized brass alchemist goggles */
        sp_rrect(cx - 6, y - 12, 12, 5, 2, cloak_d);
        sp_rrect(cx - 5, y - 11, 10, 4, 2, cloak);
        sp_fill(cx - 4, y - 11, 6, 1, cloak_h);
        /* bright eyes + rosy cheeks */
        int ex = cx + ox / 2;
        int ey = y - 5 + (oy > 0 ? 1 : 0);
        sp_px(ex - 3, ey + 1, cheek);
        sp_px(ex + 3, ey + 1, cheek);
        sp_fill(ex - 2, ey - 1, 2, 2, RGB(26, 24, 38));
        sp_fill(ex + 1, ey - 1, 2, 2, RGB(26, 24, 38));
        sp_px(ex - 2, ey - 1, SP_WHITE);
        sp_px(ex + 1, ey - 1, SP_WHITE);
        /* oversized brass goggles resting on brow with glowing cyan lenses */
        int gx = cx + ox / 2;
        int gy = y - 9;
        sp_fill(gx - 5, gy, 10, 3, trim);
        sp_fill(gx - 4, gy + 1, 3, 2, RGB(44, 178, 224));
        sp_fill(gx + 1, gy + 1, 3, 2, RGB(44, 178, 224));
        sp_px(gx - 3, gy + 1, RGB(180, 252, 255));
        sp_px(gx + 2, gy + 1, RGB(180, 252, 255));
        sp_px(gx - 4, gy, SP_WHITE);
        sp_px(gx + 1, gy, SP_WHITE);
    } else {
        /* P2: Crimson Dwarven Sapper -- horned golden helmet + trim beard */
        int ex = cx + ox / 2;
        int ey = y - 5 + (oy > 0 ? 1 : 0);
        /* cute dwarven chestnut beard trim */
        sp_fill(ex - 4, y - 3, 8, 2, RGB(114, 58, 30));
        sp_fill(ex - 3, y - 2, 6, 1, RGB(152, 84, 42));
        /* expressive bright eyes */
        sp_fill(ex - 2, ey - 1, 2, 2, RGB(34, 18, 26));
        sp_fill(ex + 1, ey - 1, 2, 2, RGB(34, 18, 26));
        sp_px(ex - 2, ey - 1, SP_GOLD);
        sp_px(ex + 1, ey - 1, SP_GOLD);
        /* golden domed helmet with specular ridge */
        sp_rrect(cx - 6, y - 12, 12, 5, 2, RGB(158, 104, 24));
        sp_rrect(cx - 5, y - 12, 10, 4, 2, trim);
        sp_fill(cx - 3, y - 12, 6, 1, SP_WHITE);
        sp_fill(cx - 6, y - 8, 12, 1, RGB(248, 224, 124));
        /* curved ivory-white horns on both sides */
        sp_fill(cx - 8, y - 11, 2, 3, RGB(236, 226, 198));
        sp_px(cx - 8, y - 12, SP_WHITE);
        sp_fill(cx + 6, y - 11, 2, 3, RGB(236, 226, 198));
        sp_px(cx + 7, y - 12, SP_WHITE);
    }
}

/* ---- detailed iron bomb with coiled sizzling fuse --------------------------- */
static void draw_bomb_sprite(int cx, int cy, float fuse, float age, int owner)
{
    float pulse = sp_sin(age * (fuse < 0.65f ? 30.0f : 11.0f));
    bool urgent = fuse < 0.65f;
    int rad = (urgent && pulse > 0.15f) ? 8 : 7;

    /* grounded shadow */
    sp_shadow_ellipse(cx, cy + 7, 7, 3, 130);

    /* urgent pulsing red-orange danger aura right before detonation */
    if (urgent) {
        int gl = (int)(110.0f + 80.0f * (pulse * 0.5f + 0.5f));
        draw_soft_glow(cx, cy, rad + 6, RGB(255, 76, 20), gl,
                       cx - rad - 6, cy - rad - 6, cx + rad + 6, cy + rad + 6);
    }

    px_t body = (urgent && pulse > 0.25f) ? RGB(214, 58, 28) : RGB(36, 40, 52);
    px_t mid  = (urgent && pulse > 0.25f) ? RGB(248, 108, 44) : RGB(62, 68, 86);
    px_t hi   = owner == 0 ? RGB(114, 188, 255) : RGB(255, 118, 138);

    /* plump shaded cast-iron sphere */
    sp_disc(cx, cy, rad, RGB(14, 16, 22));
    sp_disc(cx, cy, rad - 1, body);
    sp_disc(cx - 1, cy - 1, rad - 3, mid);
    /* iron equatorial band with rivets */
    sp_fill(cx - rad + 2, cy + 1, (rad - 2) * 2 + 1, 1, RGB(24, 26, 36));
    sp_px(cx - 3, cy + 1, RGB(126, 134, 152));
    sp_px(cx + 3, cy + 1, RGB(126, 134, 152));
    /* glossy specular highlight */
    sp_fill(cx - 3, cy - 3, 2, 2, hi);
    sp_px(cx - 2, cy - 3, SP_WHITE);

    /* brass fuse collar */
    sp_fill(cx - 2, cy - rad - 2, 5, 3, RGB(166, 122, 46));
    sp_fill(cx - 1, cy - rad - 2, 3, 2, RGB(236, 192, 86));

    /* coiled sizzling rope fuse */
    int fx = cx + 1, fy = cy - rad - 3;
    sp_px(fx, fy, RGB(194, 154, 96));
    sp_px(fx + 1, fy - 1, RGB(174, 132, 78));
    sp_px(fx + 2, fy - 1, RGB(212, 168, 104));
    sp_px(fx + 3, fy - 2, SP_ORANGE);

    /* crisp animated sparking star at fuse tip */
    int sx = fx + 4, sy = fy - 2;
    int sp = (pulse > 0.0f) ? 3 : 2;
    sp_disc_add(sx, sy, 3, RGB(120, 56, 12));
    sp_line(sx - sp, sy, sx + sp, sy, SP_ORANGE);
    sp_line(sx, sy - sp, sx, sy + sp, SP_ORANGE);
    sp_px(sx - 1, sy, SP_GOLD); sp_px(sx + 1, sy, SP_GOLD);
    sp_px(sx, sy - 1, SP_GOLD); sp_px(sx, sy + 1, SP_GOLD);
    sp_px(sx - 1, sy - 1, SP_GOLD); sp_px(sx + 1, sy + 1, SP_GOLD);
    sp_px(sx, sy, SP_WHITE);
}

/* ---- iconic 22px power-up medallions ---------------------------------------- */
static void draw_powerup(int cx, int cy, uint8_t pu, float t)
{
    int bob = (int)(sp_sin(t * 5.0f + (float)(cx + cy) * 0.09f) * 1.8f);
    int y = cy + bob;
    px_t aura = pu == PUP_BOMB ? RGB(26, 104, 198) : pu == PUP_FLAME ? RGB(194, 102, 18) : RGB(22, 162, 80);
    px_t rim  = pu == PUP_BOMB ? SP_CYAN : pu == PUP_FLAME ? SP_GOLD : SP_GREEN;
    px_t bg   = pu == PUP_BOMB ? RGB(16, 26, 52) : pu == PUP_FLAME ? RGB(44, 22, 14) : RGB(14, 38, 26);

    sp_disc_add(cx, y, 10, sp_scale(aura, 150));
    sp_rrect(cx - 8, y - 8, 16, 16, 4, RGB(14, 12, 22));
    sp_rrect(cx - 7, y - 7, 14, 14, 3, bg);
    sp_rrect_frame(cx - 8, y - 8, 16, 16, 4, rim);
    sp_px(cx - 6, y - 6, SP_WHITE);
    sp_px(cx + 6, y - 6, SP_WHITE);

    if (pu == PUP_BOMB) {
        /* crisp mini bomb icon */
        sp_disc(cx, y + 1, 4, RGB(34, 114, 232));
        sp_disc(cx - 1, y, 2, RGB(110, 206, 255));
        sp_px(cx - 1, y - 1, SP_WHITE);
        sp_fill(cx - 1, y - 4, 3, 2, SP_GOLD);
        sp_px(cx + 2, y - 5, SP_ORANGE);
        sp_px(cx + 3, y - 5, SP_WHITE);
    } else if (pu == PUP_FLAME) {
        /* vibrant layered flame icon */
        sp_tri(cx, y - 6, cx - 5, y + 3, cx + 5, y + 3, RGB(248, 86, 22));
        sp_disc(cx, y + 2, 4, RGB(248, 86, 22));
        sp_tri(cx, y - 3, cx - 3, y + 3, cx + 3, y + 3, SP_GOLD);
        sp_disc(cx, y + 2, 2, SP_GOLD);
        sp_px(cx, y + 1, SP_WHITE);
        sp_px(cx, y, SP_WHITE);
    } else {
        /* emerald winged boot icon */
        sp_fill(cx - 3, y - 4, 4, 7, SP_GREEN);
        sp_fill(cx - 3, y + 1, 8, 3, SP_GREEN);
        sp_fill(cx - 3, y + 3, 8, 1, SP_GOLD);
        sp_px(cx + 3, y + 1, RGB(196, 255, 220));
        /* crisp fluttering white wing */
        sp_line(cx - 4, y - 2, cx - 6, y - 4, SP_WHITE);
        sp_line(cx - 4, y - 1, cx - 6, y - 2, SP_WHITE);
        sp_px(cx - 5, y, RGB(180, 255, 214));
    }
}

/* ---- carved dungeon wall border & glowing sconces --------------------------- */
static void draw_vault_frame(int ox, int oy, int mode, float t)
{
    const theme_t *th = &themes[mode];
    const int fw = GRID * TILE;         /* 198 */
    const int fh = GRID * TILE;         /* 198 */

    /* thick beveled outer stone wall (5px top, 6px sides, 7px bottom 3D ledge) */
    sp_rrect(ox - 6, oy - 5, fw + 12, fh + 12, 4, th->wall_dark);
    sp_fill(ox - 5, oy - 4, fw + 10, fh + 9, th->wall_mid);
    sp_frame(ox - 5, oy - 4, fw + 10, fh + 9, th->wall_hi);
    sp_fill(ox - 5, oy + fh + 3, fw + 10, 3, th->wall_dark); /* 3D front lip */

    /* carved masonry mortar seams aligned with the 22px tile grid */
    for (int i = 1; i < GRID; i++) {
        int gx = ox + i * TILE;
        int gy = oy + i * TILE;
        sp_fill(gx, oy - 4, 1, 4, th->wall_seam);
        sp_fill(gx, oy + fh, 1, 6, th->wall_seam);
        sp_fill(ox - 5, gy, 5, 1, th->wall_seam);
        sp_fill(ox + fw, gy, 5, 1, th->wall_seam);
    }

    /* corner iron/brass capstones */
    px_t cap = mode == 1 ? RGB(204, 164, 62) : mode == 2 ? RGB(194, 112, 54) : RGB(84, 86, 98);
    px_t cap_hi = mode == 1 ? RGB(255, 232, 134) : mode == 2 ? RGB(248, 178, 106) : RGB(172, 178, 192);
    sp_fill(ox - 5, oy - 4, 5, 5, cap);       sp_px(ox - 4, oy - 3, cap_hi);
    sp_fill(ox + fw, oy - 4, 5, 5, cap);      sp_px(ox + fw + 3, oy - 3, cap_hi);
    sp_fill(ox - 5, oy + fh, 5, 5, cap);      sp_px(ox - 4, oy + fh + 1, cap_hi);
    sp_fill(ox + fw, oy + fh, 5, 5, cap);     sp_px(ox + fw + 3, oy + fh + 1, cap_hi);

    /* recessed inner shadow frame */
    sp_frame(ox - 1, oy - 1, fw + 2, fh + 2, th->wall_seam);
    (void)t;
}

static void draw_wall_sconces(int ox, int oy, int mode, float t)
{
    const theme_t *th = &themes[mode];
    const int fw = GRID * TILE;
    const int fh = GRID * TILE;
    static const int16_t spos[4][2] = {
        { -3, 2 * TILE }, { GRID * TILE + 2, 2 * TILE },
        { -3, 7 * TILE }, { GRID * TILE + 2, 7 * TILE }
    };
    for (int i = 0; i < 4; i++) {
        int tx = ox + spos[i][0];
        int ty = oy + spos[i][1];
        float flick = 0.80f + 0.20f * sp_sin(t * 11.5f + (float)i * 1.9f);

        /* velvety quadratic radial torchlight pool cast cleanly onto the arena flagstones */
        draw_soft_glow(tx, ty, 36, th->glow_col, (int)(118.0f * flick),
                       ox - 4, oy - 3, ox + fw + 3, oy + fh + 2);

        /* sconce iron bracket & flickering lantern/torch flame */
        sp_fill(tx - 2, ty + 1, 5, 2, RGB(46, 44, 50));
        sp_fill(tx - 1, ty + 2, 3, 2, RGB(154, 118, 52));
        sp_disc(tx, ty - 1, 2, th->glow_col);
        sp_px(tx, ty - 2, th->glow_core);
        sp_px(tx, ty - 1, SP_WHITE);
    }
}

/* ---- volumetric multi-layered explosions ------------------------------------ */
static void draw_explosions(int ox, int oy)
{
    for (int y = 0; y < GRID; y++) {
        for (int x = 0; x < GRID; x++) {
            float ft = S->flame_t[y][x];
            if (ft <= 0.0f) continue;
            float frac = sp_clampf(ft / 0.46f, 0.0f, 1.0f);
            int tx = ox + x * TILE, ty = oy + y * TILE;
            int cx = tx + TILE / 2, cy = ty + TILE / 2;
            int thick = (int)(frac * 8.5f) + 2;
            uint8_t fd = S->flame_dir[y][x];

            /* warm additive heat bloom */
            sp_disc_add(cx, cy, 15, sp_scale(RGB(255, 108, 22), (int)(118.0f * frac)));

            if (fd == 0) {
                /* center fireball billow */
                sp_disc(cx, cy, thick + 2, RGB(224, 62, 16));
                sp_disc(cx - 2, cy - 1, thick, RGB(255, 106, 26));
                sp_disc(cx + 2, cy + 1, thick, RGB(255, 106, 26));
                sp_disc(cx, cy, thick - 1, SP_GOLD);
                if (thick >= 4) sp_disc(cx, cy, thick - 4, SP_WHITE);
            } else if (fd == 1) {
                /* horizontal volumetric blast wave */
                sp_fill(tx, cy - thick, TILE, thick * 2, RGB(224, 62, 16));
                sp_disc(tx + 5, cy, thick + 1, RGB(255, 104, 24));
                sp_disc(tx + 16, cy, thick + 1, RGB(255, 104, 24));
                if (thick > 2) {
                    int mid = thick - 2;
                    sp_fill(tx, cy - mid, TILE, mid * 2, SP_GOLD);
                }
                if (thick > 5) {
                    sp_fill(tx + 1, cy - 2, TILE - 2, 4, SP_WHITE);
                }
            } else {
                /* vertical volumetric blast wave */
                sp_fill(cx - thick, ty, thick * 2, TILE, RGB(224, 62, 16));
                sp_disc(cx, ty + 5, thick + 1, RGB(255, 104, 24));
                sp_disc(cx, ty + 16, thick + 1, RGB(255, 104, 24));
                if (thick > 2) {
                    int mid = thick - 2;
                    sp_fill(cx - mid, ty, mid * 2, TILE, SP_GOLD);
                }
                if (thick > 5) {
                    sp_fill(cx - 2, ty + 1, 4, TILE - 2, SP_WHITE);
                }
            }
        }
    }
}

/* ---- main frame draw -------------------------------------------------------- */
static void draw(void)
{
    if (!S) {
        sp_clear(SP_BLACK);
        sp_text_c(SP_F_M, SP_W / 2, SP_H / 2, "OUT OF MEMORY", SP_RED);
        return;
    }

    const theme_t *th = &themes[g_mode];
    sp_vgrad(0, 0, SP_W, SP_H, th->bg_top, th->bg_bot);

    /* lockstep-safe deterministic screen shake (never consumes sp_rnd) */
    int sx = 0, sy = 0;
    if (shake_t > 0.0f) {
        int mag = (int)(shake_t * 14.0f) + 1;
        uint32_t sh = sp_hash((uint32_t)(g_time * 120.0f));
        sx = (int)(sh % (uint32_t)(mag * 2 + 1)) - mag;
        sy = (int)((sh >> 8) % (uint32_t)(mag * 2 + 1)) - mag;
    }

    int ox = OX + sx, oy = OY + sy;

    draw_vault_frame(ox, oy, g_mode, g_time);

    /* 1. Draw all floor slabs first */
    for (int y = 0; y < GRID; y++)
        for (int x = 0; x < GRID; x++)
            draw_floor_22(ox + x * TILE, oy + y * TILE, x, y, g_mode, g_time);

    /* soft ambient occlusion lip along top & left inside dungeon wall */
    sp_dim_rect(ox, oy, GRID * TILE, 2, 185);
    sp_dim_rect(ox, oy, 2, GRID * TILE, 200);

    /* 2. Crate-break scorch pops & sudden-death landing shadow warning */
    for (int y = 0; y < GRID; y++) {
        for (int x = 0; x < GRID; x++) {
            float cf = S->crate_flash[y][x];
            if (cf > 0.0f) {
                int cx = ox + x * TILE + TILE / 2;
                int cy = oy + y * TILE + TILE / 2;
                sp_disc_add(cx, cy, 10, sp_scale(SP_GOLD, (int)(cf * 380.0f)));
            }
        }
    }
    if (sd_warn_t > 0.0f && in_grid(sd_wx, sd_wy)) {
        int wx = ox + sd_wx * TILE, wy = oy + sd_wy * TILE;
        int shrink = (int)(sd_warn_t * 10.0f);
        sp_dim_rect(wx + 2, wy + 2, TILE - 4, TILE - 4, 115);
        sp_frame(wx + 1 + shrink / 2, wy + 1 + shrink / 2, TILE - 2 - shrink, TILE - 2 - shrink, SP_RED);
    }

    /* 3. Draw 3D pillars, crates & sudden-death blocks */
    for (int y = 0; y < GRID; y++) {
        for (int x = 0; x < GRID; x++) {
            int tx = ox + x * TILE, ty = oy + y * TILE;
            uint8_t c = S->cell[y][x];
            if (c == CELL_PILLAR) draw_pillar_22(tx, ty, g_mode, g_time);
            else if (c == CELL_CRATE) draw_crate_22(tx, ty, x, y, g_mode, g_time);
            else if (c == CELL_SUDDEN) draw_sudden_22(tx, ty, g_mode);
        }
    }

    /* 4. Glowing wall sconces & flickering torchlight pools */
    draw_wall_sconces(ox, oy, g_mode, g_time);

    /* 5. Power-ups */
    for (int y = 0; y < GRID; y++)
        for (int x = 0; x < GRID; x++)
            if (S->pup[y][x] != PUP_NONE)
                draw_powerup(ox + x * TILE + TILE / 2, oy + y * TILE + TILE / 2, S->pup[y][x], g_time);

    /* 6. Bombs */
    for (int i = 0; i < MAX_BOMB; i++) {
        const bomb_t *b = &S->bombs[i];
        if (!b->active) continue;
        draw_bomb_sprite(ox + (int)(b->x * (float)TILE), oy + (int)(b->y * (float)TILE),
                         b->fuse, b->age, b->owner);
    }

    /* 7. Volumetric explosions */
    draw_explosions(ox, oy);

    /* 8. Players sorted by y for clean depth overlap */
    int order[2] = { 0, 1 };
    if (pl[1].y < pl[0].y) { order[0] = 1; order[1] = 0; }
    for (int k = 0; k < 2; k++) {
        int i = order[k];
        draw_sapper(ox + (int)(pl[i].x * (float)TILE), oy + (int)(pl[i].y * (float)TILE),
                    i, pl[i].fx, pl[i].fy, pl[i].walk_t, pl[i].alive != 0, pl[i].die_t, pl[i].kick_anim);
    }

    /* 9. Ambient drifting embers & impact particles */
    for (int i = 0; i < MAX_MOTE; i++) {
        const mote_t *m = &S->motes[i];
        px_t mc = sp_scale(th->glow_col, g_mode == 2 ? 145 : 95);
        sp_disc_add((int)m->x + sx, (int)m->y + sy, m->r, mc);
    }
    for (int i = 0; i < MAX_PART; i++) {
        const part_t *p = &S->parts[i];
        if (p->life <= 0.0f) continue;
        int a = (int)(255.0f * (p->life / p->max_life));
        px_t c = sp_scale(p->col, a);
        int px = (int)p->x + sx, py = (int)p->y + sy;
        if (p->add) sp_fill_add(px, py, p->sz, p->sz, c);
        else sp_fill(px, py, p->sz, p->sz, c);
    }

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 210.0f)));

    /* HUD */
    char v1[8], v2[8], vt[8];
    strcpy(v1, sp_fmt("%d", wins[0]));
    strcpy(v2, sp_fmt("%d", wins[1]));
    if (round_clock > 0.0f) strcpy(vt, sp_fmt("%d", (int)ceilf(round_clock)));
    else strcpy(vt, "SD!");
    sp_hud_row(mp_role == 0 ? "P1*" : "P1", v1,
               mp_role == 1 ? "P2*" : (mp_role < 0 ? "CPU" : "P2"), v2,
               "TIME", vt);

    /* jeweled team color pips inside P1 & P2 HUD boxes */
    sp_disc(70, 30, 5, RGB(14, 24, 48));
    sp_disc(70, 30, 4, RGB(38, 124, 246));
    sp_px(69, 29, SP_WHITE);
    sp_disc(140, 30, 5, RGB(52, 14, 22));
    sp_disc(140, 30, 4, RGB(224, 42, 68));
    sp_px(139, 29, SP_GOLD);

    /* compact stat strip cleanly above the wall rim (y = 39..47) */
    int sy_bar = 39;
    sp_text(SP_F_S, 20, sy_bar, sp_fmt("B%d F%d", pl[0].max_bombs, pl[0].flame), RGB(124, 206, 255));
    sp_text_c(SP_F_S, SP_W / 2, sy_bar, round_clock <= 0.0f ? "SUDDEN DEATH!" : sp_fmt("ROUND %d", round_no),
              round_clock <= 0.0f ? SP_RED : sp_th.bright);
    sp_text_r(SP_F_S, SP_W - 20, sy_bar, sp_fmt("B%d F%d", pl[1].max_bombs, pl[1].flame), RGB(255, 128, 148));

    /* banners */
    if (g_state == ST_INTRO) {
        sp_banner(SP_W / 2, 134, sp_fmt("ROUND %d", round_no), sp_th.bright);
        if (mp_role >= 0)
            sp_banner(SP_W / 2, 158, mp_role == 0 ? "YOU ARE P1 (BLUE)" : "YOU ARE P2 (RED)",
                      mp_role == 0 ? RGB(92, 184, 255) : RGB(255, 96, 120));
        else
            sp_banner(SP_W / 2, 158, "BLAST THE RIVAL!", SP_GOLD);
    } else if (g_state == ST_ROUND_END) {
        const char *msg = round_winner == 0 ? "DOUBLE KO!" :
                          round_winner == 1 ? (mp_role == 0 ? "YOU TAKE ROUND!" : "P1 TAKES ROUND!") :
                                              (mp_role == 1 ? "YOU TAKE ROUND!" : (mp_role < 0 ? "CPU TAKES ROUND!" : "P2 TAKES ROUND!"));
        px_t col = round_winner == 0 ? SP_GOLD : round_winner == 1 ? RGB(92, 184, 255) : RGB(255, 96, 120);
        sp_banner(SP_W / 2, 142, msg, col);
    } else if (g_state == ST_MATCH_END) {
        bool i_won = (match_winner == 1 && mp_role <= 0) || (match_winner == 2 && mp_role == 1);
        const char *msg = i_won ? "YOU WIN!" : (match_winner == 1 ? "P1 WINS!" : (mp_role < 0 ? "CPU WINS!" : "P2 WINS!"));
        sp_banner(SP_W / 2, 134, msg, i_won ? SP_GREEN : SP_RED);
        sp_banner(SP_W / 2, 158, sp_fmt("%d - %d", wins[0], wins[1]), SP_TEXT);
    }
}

static int32_t score(void)
{
    return mp_role == 1 ? wins[1] : wins[0];
}

static const char *verdict(void)
{
    if (match_winner == 0) return "DRAW MATCH";
    if (mp_role < 0) return match_winner == 1 ? "YOU WIN!" : "VAULT FALLEN";
    bool i_won = (match_winner == 1 && mp_role == 0) || (match_winner == 2 && mp_role == 1);
    return i_won ? "YOU WIN!" : (match_winner == 1 ? "P1 WINS!" : "P2 WINS!");
}

/* ---- launcher icon: chunky 22x22 diorama strictly inside [cx-99..cx+99, cy-49..cy+49] */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const theme_t *th = &themes[m];

    /* 9 x 4 chunky 22x22 tile slice (198 x 88) framed by 4px stone dungeon walls */
    const int gx0 = cx - 99, gy0 = cy - 44;
    sp_fill(cx - 99, cy - 48, 198, 96, th->wall_dark);
    sp_fill(cx - 98, cy - 47, 196, 3, th->wall_mid);
    sp_fill(cx - 98, cy + 44, 196, 3, th->wall_mid);
    sp_fill(cx - 98, cy - 47, 196, 1, th->wall_hi);
    for (int i = 1; i < 9; i++) {
        sp_fill(gx0 + i * TILE, cy - 47, 1, 3, th->wall_seam);
        sp_fill(gx0 + i * TILE, cy + 44, 1, 3, th->wall_seam);
    }

    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 9; c++) {
            int tx = gx0 + c * TILE, ty = gy0 + r * TILE;
            draw_floor_22(tx, ty, c + 1, r + 1, m, t);
            if ((r == 1 && c == 1) || (r == 2 && c == 7)) {
                /* sculpted 22x22 pillars framing the central arena corridor */
                draw_pillar_22(tx, ty, m, t);
            } else if ((r == 0 && (c == 3 || c == 6)) || (r == 3 && (c == 2 || c == 5)) ||
                       (r == 1 && c == 7) || (r == 2 && c == 1)) {
                /* handcrafted destructible crates / chests / ore barrels */
                draw_crate_22(tx, ty, c + 2, r + 2, m, t);
            }
        }
    }

    /* velvety radial torchlight pools strictly clipped inside the card bounds */
    float flk = 0.80f + 0.20f * sp_sin(t * 11.0f);
    draw_soft_glow(cx - 88, cy - 18, 30, th->glow_col, (int)(110.0f * flk),
                   cx - 98, cy - 44, cx + 97, cy + 43);
    draw_soft_glow(cx + 88, cy + 18, 30, th->glow_col, (int)(110.0f * flk),
                   cx - 98, cy - 44, cx + 97, cy + 43);

    /* gleaming power-up medallion in upper-right corridor */
    draw_powerup(gx0 + 5 * TILE + 11, gy0 + 1 * TILE + 11, PUP_FLAME, t);

    /* animated sizzling bomb & volumetric cross-blast in center */
    float cyc = fmodf(t * 0.85f, 2.0f);
    int bx = gx0 + 4 * TILE + 11;
    int by = gy0 + 2 * TILE + 11;
    if (cyc > 1.35f) {
        float k = 1.0f - (cyc - 1.35f) / 0.65f;
        int thk = (int)(k * 7.5f) + 2;
        draw_soft_glow(bx, by, 24, RGB(255, 108, 22), (int)(145.0f * k),
                       cx - 98, cy - 44, cx + 97, cy + 43);
        sp_fill(bx - 30, by - thk, 60, thk * 2, RGB(224, 62, 16));
        sp_fill(bx - thk, by - 22, thk * 2, 44, RGB(224, 62, 16));
        sp_disc(bx - 30, by, thk, RGB(224, 62, 16));
        sp_disc(bx + 30, by, thk, RGB(224, 62, 16));
        sp_disc(bx, by - 22, thk, RGB(224, 62, 16));
        sp_disc(bx, by + 22, thk, RGB(224, 62, 16));
        sp_disc(bx, by, thk + 2, RGB(255, 104, 24));
        if (thk > 2) {
            int mid = thk - 2;
            sp_fill(bx - 28, by - mid, 56, mid * 2, SP_GOLD);
            sp_fill(bx - mid, by - 20, mid * 2, 40, SP_GOLD);
            sp_disc(bx - 28, by, mid, SP_GOLD);
            sp_disc(bx + 28, by, mid, SP_GOLD);
            sp_disc(bx, by - 20, mid, SP_GOLD);
            sp_disc(bx, by + 20, mid, SP_GOLD);
        }
        if (thk > 4)
            sp_disc(bx, by, thk - 3, SP_WHITE);
    } else {
        draw_bomb_sprite(bx, by, 1.35f - cyc, t * 2.5f, 0);
    }

    /* expressive P1 & P2 sappers synced to the bomb: step up the open stone corridor to take cover!
     * c=2 (cx-44) & c=6 (cx+44) have open floor at r=1 (cy-11) & r=2 (cy+11) — zero crate clipping! */
    float retreat = 0.0f;
    if (cyc < 1.35f) {
        retreat = sp_clampf((cyc - 0.20f) / 0.65f, 0.0f, 1.0f);
    } else {
        retreat = 1.0f - sp_clampf((cyc - 1.72f) / 0.28f, 0.0f, 1.0f);
    }
    int p1x = cx - 44 - (int)lroundf(retreat * 2.0f);
    int p1y = cy + 10 - (int)lroundf(retreat * 20.0f);
    int p2x = cx + 44 + (int)lroundf(retreat * 2.0f);
    int p2y = cy + 10 - (int)lroundf(retreat * 20.0f);
    bool moving = (cyc > 0.20f && cyc < 0.88f) || (cyc > 1.72f);
    int dy_face = (cyc > 0.20f && cyc < 0.90f) ? -1 : (cyc > 1.72f ? 1 : 0);
    float wt = moving ? t * 10.0f : 0.0f;
    draw_sapper(p1x, p1y, 0, dy_face ? 0 : 1, dy_face, wt, true, 0.0f, 0.0f);
    draw_sapper(p2x, p2y, 1, dy_face ? 0 : -1, dy_face, moving ? t * 10.0f + 1.5f : 0.0f, true, 0.0f, 0.0f);
}

/* ---- boot parade mascot: sapphire royal sapper scurrying right with bomb ---- */
static void mascot(int x, int y, float t)
{
    /* own fixed RGB colors only (never sp_th) */
    int bob = (int)(fabsf(sp_sin(t * 10.0f)) * 2.6f);
    int step = (int)(sp_sin(t * 10.0f) * 3.0f);
    int cy = y - 10 - bob;

    /* stubby boots */
    sp_rrect(x - 6 + step, y - 3, 5, 3, 1, RGB(58, 36, 24));
    sp_rrect(x + 1 - step, y - 3, 5, 3, 1, RGB(58, 36, 24));

    /* sapphire cloak body & leather belt */
    sp_rrect(x - 7, cy - 2, 14, 9, 3, RGB(16, 52, 138));
    sp_rrect(x - 6, cy - 2, 12, 8, 3, RGB(38, 124, 246));
    sp_fill(x - 5, cy - 1, 3, 4, RGB(124, 206, 255));
    sp_fill(x - 6, cy + 3, 12, 2, RGB(96, 54, 30));
    sp_fill(x - 1, cy + 2, 4, 3, RGB(236, 184, 64));
    sp_px(x + 1, cy + 3, SP_WHITE);

    /* warm face, sapphire hood & brass goggles looking right */
    sp_disc(x, cy - 6, 6, RGB(16, 52, 138));
    sp_disc(x, cy - 6, 5, RGB(246, 202, 168));
    sp_rrect(x - 6, cy - 12, 12, 5, 2, RGB(16, 52, 138));
    sp_rrect(x - 5, cy - 11, 10, 4, 2, RGB(38, 124, 246));
    sp_fill(x - 1, cy - 9, 7, 3, RGB(236, 184, 64));
    sp_fill(x, cy - 8, 2, 2, RGB(110, 244, 255));
    sp_fill(x + 3, cy - 8, 2, 2, RGB(110, 244, 255));
    sp_px(x, cy - 9, SP_WHITE);
    sp_px(x + 3, cy - 9, SP_WHITE);
    sp_fill(x + 1, cy - 5, 2, 2, RGB(26, 24, 38));
    sp_px(x + 1, cy - 5, SP_WHITE);

    /* raised arms holding glossy iron bomb overhead */
    sp_fill(x - 6, cy - 13, 2, 8, RGB(38, 124, 246));
    sp_fill(x + 5, cy - 13, 2, 8, RGB(38, 124, 246));
    int by = cy - 18;
    sp_disc(x, by, 6, RGB(14, 16, 22));
    sp_disc(x, by, 5, RGB(40, 44, 58));
    sp_disc(x - 1, by - 1, 3, RGB(64, 70, 88));
    sp_px(x - 2, by - 2, RGB(120, 198, 255));
    sp_px(x - 1, by - 2, SP_WHITE);
    sp_fill(x - 2, by - 8, 4, 2, RGB(214, 168, 66));
    sp_px(x + 2, by - 9, RGB(255, 140, 40));
    if (sp_sin(t * 24.0f) > -0.2f) {
        sp_disc_add(x + 3, by - 10, 3, RGB(196, 108, 18));
        sp_px(x + 3, by - 10, SP_WHITE);
    }
}

/* ---- original dwarven vault march (16 bars = 64.0 quarter notes per voice) -- */
static const sp_song_t song = {
    .bpm = 132, .wave = { SP_WV_PULSE, SP_WV_TRI }, .vol = { 9, 9 },
    .ch = {
        "l8 o4 d r a f g f e d | c r g e f e d c | d r f a >d c <b- a | g f e d a4 r4 |"
        " d r a f g f e d | b- r >d c <b- a g f | e g b- a g f e c+ | d4 a4 d4 r4 |"
        " f r >c <a b- a g f | e r b- g a g f e | d r a f g f e d | c+ e g b- a4 r4 |"
        " b- r >d c <b- a g f | a r >c <b- a g f e | d f a g f e c+ e | d4 <a4> d4 r4",
        "l8 o3 d r a r d r a r | c r g r c r g r | d r a r f r a r | g r a r a4 r4 |"
        " d r a r d r a r | b- r f r b- r f r | a r e r a r e r | d r a r d4 r4 |"
        " f r c r f r c r | c r g r c r g r | d r a r d r a r | a r e r a4 r4 |"
        " b- r f r b- r f r | a r e r a r e r | d r f r a r e r | d r a r d4 r4",
    },
};

const sp_game_t game_powder = {
    .name = "POWDER KEEP", .sub = "BLACKPOWDER VAULT DUEL",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: MOVE   B: DROP BOMB", "A: KICK BOMB DOWN CORRIDOR", "FIRST TO 2 ROUNDS WINS!" },
    .unit = " WINS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
    .modes = { "KEEP", "ALCHEM", "BASALT" },
    .start_mp = start_mp, .update_mp = update_mp,
};
