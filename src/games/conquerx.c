/* conquerx.c -- GERM WARS: BIOLAB COLONY TAKEOVER.
 *
 * SPARKADE's CONQUERX under Dark-Field Fluorescence Microscopy. A turn game on
 * a dark glass Petri dish of 58 hex cells against a rival pathogen. Pick a
 * bioluminescent cell of your colony, then a target: one step away it divides,
 * two steps away it leaps; every adjacent pathogen converts. The rules are
 * CONQUERX's.
 */
#include "../sp.h"
#include <math.h>
#include <limits.h>
#include <string.h>
#include <stdlib.h>

#define RADIUS 4
#define NC     58                       /* 61 hexes minus 3 holes */
#define HEXR   12.5f
#define BCX    120
#define BCY    144
#define MAXMV  420                      /* 58 clones + 29 * 12 jumps at most */
#define MAXSP  64
#define MAXBOLT 8
#define NMOTE  26

#define C_AI     RGB(255, 64, 138)       /* rival bioluminescent pathogen: crimson-magenta */
#define C_CLONE  RGB(52, 224, 212)       /* split target: bioluminescent cyan-emerald */
#define C_JUMP   RGB(255, 192, 48)       /* leap target: luminous gold-amber */

enum { ST_PLAYER, ST_AI, ST_WON, ST_END };

typedef struct {
    int8_t q, r;
    uint8_t owner;                      /* 0 empty, 1 player, 2 AI */
    uint8_t n1n, n2n;
    uint8_t n1[6], n2[12];
    int16_t x, y;
    float flash, scale;
} cell_t;

typedef struct { uint8_t from, to, jump; int16_t s; } move_t;
typedef struct { float x, y, vx, vy, life; px_t col; uint8_t size; } spark_t;
typedef struct { int16_t x1, y1, x2, y2; float life, max; px_t col; uint8_t jag; } bolt_t;
typedef struct { float x, y, vx, vy, ph; uint8_t r; } mote_t;

static cell_t *cells;
static move_t *mv;
static spark_t *sparks;
static mote_t *motes;
static bolt_t bolts[MAXBOLT];
static int8_t cmap[2 * RADIUS + 1][2 * RADIUS + 1];

static int state, level, wins, matchno, result;     /* result: 0 lost, 1 draw */
static int cur, cur2, sel;
static int mp_role = -1, mp_winner;                 /* -1 solo, 0 host(P1), 1 join(P2) */
static int cnt_p, cnt_a;
static float gtime, timer, intro, shake, flash_a;
static px_t flash_col;
static int jagmul, boltrate, look_now;
/* the AI's thinking, spread over frames */
static int ai_phase, ai_n, ai_i, ai_alpha, ai_best;

/* ---- board ------------------------------------------------------------------ */
static int cell_at(int q, int r)
{
    if (q < -RADIUS || q > RADIUS || r < -RADIUS || r > RADIUS)
        return -1;
    return cmap[q + RADIUS][r + RADIUS];
}

static int hex_dist(const cell_t *a, const cell_t *b)
{
    int dq = a->q - b->q, dr = a->r - b->r;
    return (abs(dq) + abs(dq + dr) + abs(dr)) / 2;
}

static void set_owner(int q, int r, int o)
{
    int i = cell_at(q, r);
    if (i >= 0)
        cells[i].owner = (uint8_t)o;
}

static void build_board(void)
{
    int n = 0;
    memset(cmap, -1, sizeof cmap);
    for (int q = -RADIUS; q <= RADIUS; q++) {
        int r1 = -RADIUS > -q - RADIUS ? -RADIUS : -q - RADIUS;
        int r2 = RADIUS < -q + RADIUS ? RADIUS : -q + RADIUS;
        for (int r = r1; r <= r2; r++) {
            if ((q == 0 && r == -1) || (q == -1 && r == 1) || (q == 1 && r == 0))
                continue;               /* three dead holes near the centre */
            cell_t *c = &cells[n];
            memset(c, 0, sizeof *c);
            c->q = (int8_t)q;
            c->r = (int8_t)r;
            c->scale = 1;
            c->x = (int16_t)lroundf((float)BCX + HEXR * 1.5f * (float)q);
            c->y = (int16_t)lroundf((float)BCY + HEXR * 1.7320508f * ((float)r + (float)q * 0.5f));
            cmap[q + RADIUS][r + RADIUS] = (int8_t)n;
            n++;
        }
    }
    for (int i = 0; i < NC; i++) {
        cell_t *c = &cells[i];
        for (int j = 0; j < NC; j++) {
            if (j == i)
                continue;
            int d = hex_dist(c, &cells[j]);
            if (d == 1 && c->n1n < 6) c->n1[c->n1n++] = (uint8_t)j;
            else if (d == 2 && c->n2n < 12) c->n2[c->n2n++] = (uint8_t)j;
        }
    }
    set_owner(0, RADIUS, 1); set_owner(-RADIUS, 0, 1); set_owner(RADIUS, -RADIUS, 1);
    set_owner(0, -RADIUS, 2); set_owner(RADIUS, 0, 2); set_owner(-RADIUS, RADIUS, 2);
    sel = -1;
    cur = cell_at(0, RADIUS);
    cur2 = cell_at(0, -RADIUS);
    cnt_p = cnt_a = 3;
}

static void count_pieces(int *p, int *a, int *e)
{
    *p = *a = *e = 0;
    for (int i = 0; i < NC; i++) {
        if (cells[i].owner == 1) (*p)++;
        else if (cells[i].owner == 2) (*a)++;
        else (*e)++;
    }
    cnt_p = *p;
    cnt_a = *a;
}

static int nav(int idx, uint32_t dir)
{
    int q = cells[idx].q, r = cells[idx].r, i;
    if (dir == SP_UP || dir == SP_DOWN) {
        int d = dir == SP_UP ? -1 : 1;
        for (int k = 1; k <= 2; k++)
            if ((i = cell_at(q, r + d * k)) >= 0)
                return i;
        return idx;
    }
    int dq = dir == SP_LEFT ? -1 : 1;
    int row2 = 2 * r + q;
    int pref = (q & 1) ? row2 + 1 : row2 - 1;
    int alt = 2 * row2 - pref;
    int nq = q + dq;
    if ((i = cell_at(nq, (pref - nq) / 2)) >= 0) return i;
    if ((i = cell_at(nq, (alt - nq) / 2)) >= 0) return i;
    nq = q + 2 * dq;
    if ((i = cell_at(nq, (row2 - nq) / 2)) >= 0) return i;
    return idx;
}

/* ---- moves and the AI (as in the original) ---------------------------------- */
static bool has_moves(int player)
{
    for (int i = 0; i < NC; i++) {
        const cell_t *c = &cells[i];
        if (c->owner != player)
            continue;
        for (int k = 0; k < c->n1n; k++)
            if (cells[c->n1[k]].owner == 0) return true;
        for (int k = 0; k < c->n2n; k++)
            if (cells[c->n2[k]].owner == 0) return true;
    }
    return false;
}

static int conv_count(const uint8_t *b, int to, int opp)
{
    const cell_t *c = &cells[to];
    int n = 0;
    for (int k = 0; k < c->n1n; k++)
        if (b[c->n1[k]] == opp) n++;
    return n;
}

static int gen_ai_moves(const uint8_t *b)
{
    uint8_t seen[NC];
    int n = 0, base = 0;
    memset(seen, 0, sizeof seen);
    for (int i = 0; i < NC; i++)
        base += b[i] == 2 ? 10 : b[i] == 1 ? -10 : 0;
    for (int i = 0; i < NC; i++) {
        if (b[i] != 2)
            continue;
        const cell_t *c = &cells[i];
        for (int k = 0; k < c->n1n; k++) {
            int t = c->n1[k];
            if (b[t] == 0 && !seen[t] && n < MAXMV) {
                seen[t] = 1;
                mv[n++] = (move_t){ (uint8_t)i, (uint8_t)t, 0, (int16_t)(base + 10 + 20 * conv_count(b, t, 1)) };
            }
        }
        for (int k = 0; k < c->n2n; k++) {
            int t = c->n2[k];
            if (b[t] == 0 && n < MAXMV)
                mv[n++] = (move_t){ (uint8_t)i, (uint8_t)t, 1, (int16_t)(base + 20 * conv_count(b, t, 1)) };
        }
    }
    return n;
}

static void sort_moves(int n)
{
    for (int i = 1; i < n; i++) {
        move_t m = mv[i];
        int j = i;
        while (j > 0 && mv[j - 1].s < m.s) {
            mv[j] = mv[j - 1];
            j--;
        }
        mv[j] = m;
    }
}

static int worst_reply(const move_t *m, int alpha)
{
    uint8_t b[NC];
    for (int i = 0; i < NC; i++)
        b[i] = cells[i].owner;
    if (m->jump) b[m->from] = 0;
    b[m->to] = 2;
    const cell_t *tc = &cells[m->to];
    for (int k = 0; k < tc->n1n; k++)
        if (b[tc->n1[k]] == 1) b[tc->n1[k]] = 2;

    int worst = INT_MAX;
    bool any = false;
    for (int i = 0; i < NC; i++) {
        if (b[i] != 1)
            continue;
        const cell_t *c = &cells[i];
        for (int k = 0; k < c->n1n + c->n2n; k++) {
            bool jump = k >= c->n1n;
            int t = jump ? c->n2[k - c->n1n] : c->n1[k];
            if (b[t] != 0)
                continue;
            any = true;
            int val = m->s - (jump ? 0 : 10) - 20 * conv_count(b, t, 2);
            if (val < worst) worst = val;
            if (worst <= alpha)
                return worst;
        }
    }
    return any ? worst : m->s + 200;
}

static bool ai_think(void)
{
    if (ai_phase == 0) {
        uint8_t b[NC];
        for (int i = 0; i < NC; i++)
            b[i] = cells[i].owner;
        ai_n = gen_ai_moves(b);
        ai_best = -1;
        if (ai_n == 0) {
            ai_phase = 2;
        } else if (level == 1) {
            sort_moves(ai_n);
            ai_best = sp_rnd(ai_n < 4 ? ai_n : 4);
            ai_phase = 2;
        } else if (level == 2) {
            float bestv = -1e9f;
            for (int i = 0; i < ai_n; i++) {
                float v = (float)mv[i].s + (mv[i].jump ? -2.0f : 2.0f) + sp_rndf() * 1.5f;
                if (v > bestv) { bestv = v; ai_best = i; }
            }
            ai_phase = 2;
        } else {
            sort_moves(ai_n);
            if (ai_n > 26) ai_n = 26;
            ai_best = 0;
            ai_alpha = INT_MIN;
            ai_i = 0;
            ai_phase = 1;
        }
        return false;
    }
    if (ai_phase == 1) {
        for (int k = 0; k < 4 && ai_i < ai_n; k++, ai_i++) {
            int w = worst_reply(&mv[ai_i], ai_alpha);
            if (w > ai_alpha) { ai_alpha = w; ai_best = ai_i; }
        }
        if (ai_i >= ai_n)
            ai_phase = 2;
        return false;
    }
    return true;
}

/* ---- effects ---------------------------------------------------------------- */
static void snd_pick(void) { sp_sweep(400, 560, 25); sp_sweep(560, 800, 35); }

static void spawn_sparks(int x, int y, px_t col, int count, float speed)
{
    for (int i = 0; i < MAXSP && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU, v = speed * (0.3f + sp_rndf() * 0.85f);
        s->x = (float)x; s->y = (float)y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->col = col;
        s->size = (uint8_t)(1 + sp_rnd(2));
        count--;
    }
}

static void add_bolt(const cell_t *a, const cell_t *b, px_t col, float life, int jag)
{
    int best = 0;
    for (int i = 0; i < MAXBOLT; i++) {
        if (bolts[i].life <= 0) { best = i; break; }
        if (bolts[i].life < bolts[best].life) best = i;
    }
    bolts[best] = (bolt_t){ a->x, a->y, b->x, b->y, life, life, col, (uint8_t)jag };
}

static void finish_match(void)
{
    int p, a, e;
    count_pieces(&p, &a, &e);
    sel = -1;
    if (mp_role >= 0) {
        mp_winner = p > a ? 1 : a > p ? 2 : 0;
        result = mp_winner == 0;
        state = ST_END;
        timer = 2.6f;
        bool i_won = (mp_winner == 1 && mp_role == 0) || (mp_winner == 2 && mp_role == 1);
        if (i_won) {
            static const uint16_t f[4] = { 392, 523, 659, 1047 };
            for (int i = 0; i < 4; i++) {
                sp_sweep(f[i] * 3u / 4u, f[i], 30);
                sp_tone(f[i], 50);
            }
        } else {
            for (unsigned i = 0; i < 9; i++)
                sp_sweep(330 - i * 24, 250 - i * 20, 45);
        }
        return;
    }
    if (p > a) {
        wins++;
        state = ST_WON;
        timer = 2.8f;
        static const uint16_t f[4] = { 392, 523, 659, 1047 };
        for (int i = 0; i < 4; i++) {
            sp_sweep(f[i] * 3u / 4u, f[i], 30);
            sp_tone(f[i], 50);
        }
    } else {
        result = p == a;
        state = ST_END;
        timer = 1.8f;
        for (unsigned i = 0; i < 11; i++)
            sp_sweep(330 - i * 24, 250 - i * 20, 50);
    }
}

static void check_end_or_advance(int just)
{
    int next = just == 1 ? 2 : 1;
    bool nm = has_moves(next), cm = has_moves(just);
    int p, a, e;
    count_pieces(&p, &a, &e);
    if (e == 0 || p == 0 || a == 0 || (!nm && !cm)) {
        finish_match();
        return;
    }
    if (!nm) {
        for (int i = 0; i < NC; i++)
            if (cells[i].owner == 0) {
                cells[i].owner = (uint8_t)just;
                cells[i].flash = 0.8f;
            }
        finish_match();
        return;
    }
    if (next == 2) {
        state = ST_AI;
        timer = 0.52f;
        ai_phase = 0;
    } else {
        state = ST_PLAYER;
    }
}

static void execute_move(int from, int to, bool jump, int player)
{
    int opp = player == 1 ? 2 : 1;
    cell_t *fc = &cells[from], *tc = &cells[to];
    px_t col = player == 1 ? sp_th.accent : C_AI;

    if (jump) fc->owner = 0;
    tc->owner = (uint8_t)player;
    tc->flash = 1.0f;
    tc->scale = 0.25f;
    add_bolt(fc, tc, col, 0.32f, 5 * jagmul / 2);
    spawn_sparks(tc->x, tc->y, col, 8, 84);

    int conv = 0;
    for (int k = 0; k < tc->n1n; k++) {
        cell_t *nb = &cells[tc->n1[k]];
        if (nb->owner != opp)
            continue;
        nb->owner = (uint8_t)player;
        nb->flash = 1.0f;
        nb->scale = 0.4f;
        add_bolt(tc, nb, col, 0.38f, 3 * jagmul);
        spawn_sparks(nb->x, nb->y, col, 6, 73);
        conv++;
    }
    if (conv >= 2) {
        float s = (4.0f + (float)conv * 1.8f) * 0.55f;
        if (s > shake) shake = s;
        if (flash_a < 0.14f) flash_a = 0.14f;
        flash_col = col;
    }
    if (jump) {
        sp_sweep(220, 880, 110);
    } else {
        sp_sweep(330, 520, 50);
        sp_quiet(10);
        sp_sweep(390, 620, 50);
    }
    for (int i = 0; i < conv && i < 4; i++) {
        sp_sweep((unsigned)(420 + i * 90), 240, 20);
        sp_sweep(240, (unsigned)(600 + i * 110), 25);
    }
    check_end_or_advance(player);
}

/* ---- the frame's calls ------------------------------------------------------ */
static void start(int mode)
{
    mp_role = -1;
    mp_winner = 0;
    level = mode + 1;
    look_now = sp_clampi(mode, 0, 2);
    jagmul = mode == SP_NORMAL ? 2 : mode == SP_FAST ? 3 : 4;
    boltrate = mode == SP_NORMAL ? 13 : mode == SP_FAST ? 18 : 24;
    cells = sp_alloc(NC * sizeof(cell_t));
    mv = sp_alloc(MAXMV * sizeof(move_t));
    sparks = sp_alloc(MAXSP * sizeof(spark_t));
    motes = sp_alloc(NMOTE * sizeof(mote_t));
    memset(bolts, 0, sizeof bolts);
    wins = 0;
    matchno = 1;
    result = 0;
    gtime = 0;
    shake = flash_a = 0;
    state = ST_PLAYER;
    intro = 1.6f;
    if (!cells || !mv || !sparks || !motes)
        return;
    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x = sp_rndf(); m->y = sp_rndf();
        m->vx = (sp_rndf() - 0.5f) * 0.018f;
        m->vy = -0.006f - sp_rndf() * 0.016f;
        m->r = (uint8_t)(1 + sp_rnd(2));
        m->ph = sp_rndf() * SP_TAU;
    }
    build_board();
    sp_voice(SP_WV_TRI);
    snd_pick();
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    start(mode);
    mp_role = role;
    mp_winner = 0;
}

static void step_human_turn(const sp_in_t *in, int *cursor, int owner)
{
    static const uint32_t dirs[4] = { SP_UP, SP_DOWN, SP_LEFT, SP_RIGHT };
    for (int k = 0; k < 4; k++)
        if (in->repeat & dirs[k]) {
            int n = nav(*cursor, dirs[k]);
            if (n != *cursor) { *cursor = n; sp_sweep(900, 1300, 14); }
            intro = 0;
        }
    if (in->pressed & SP_A) {
        if (sel >= 0) sp_sweep(640, 400, 40);
        sel = -1;
        intro = 0;
    }
    if (in->pressed & (SP_B | SP_C)) {
        cell_t *c = &cells[*cursor];
        intro = 0;
        if (c->owner == owner) {
            sel = sel == *cursor ? -1 : *cursor;
            snd_pick();
        } else if (sel >= 0 && c->owner == 0) {
            int d = hex_dist(&cells[sel], c);
            if (d == 1 || d == 2) {
                int from = sel;
                sel = -1;
                execute_move(from, *cursor, d == 2, owner);
            } else {
                sp_sweep(190, 120, 50);
            }
        } else {
            sp_sweep(190, 120, 50);
        }
    }
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!cells || !mv || !sparks || !motes)
        return false;
    gtime += dt;
    if (intro > 0) intro -= dt;
    if (shake > 0) { shake -= dt * 28 * 0.55f; if (shake < 0) shake = 0; }
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }

    for (int i = 0; i < NMOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f; else if (m->x > 1.02f) m->x = -0.02f;
    }
    for (int i = 0; i < NC; i++) {
        cell_t *c = &cells[i];
        if (c->flash > 0) { c->flash -= dt * 2.2f; if (c->flash < 0) c->flash = 0; }
        if (c->scale < 1) { c->scale += dt * 4.5f; if (c->scale > 1) c->scale = 1; }
    }
    for (int i = 0; i < MAXBOLT; i++)
        if (bolts[i].life > 0) bolts[i].life -= dt;
    float fr = 1.0f - 0.07f * dt * 60.0f;
    if (fr < 0) fr = 0;
    for (int i = 0; i < MAXSP; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= fr; s->vy *= fr;
        s->life -= dt;
    }

    switch (state) {
    case ST_PLAYER:
        step_human_turn(p1, &cur, 1);
        break;
    case ST_AI:
        if (mp_role >= 0) {
            step_human_turn(p2, &cur2, 2);
        } else {
            timer -= dt;
            if (ai_think() && timer <= 0) {
                if (ai_best >= 0)
                    execute_move(mv[ai_best].from, mv[ai_best].to, mv[ai_best].jump, 2);
                else
                    check_end_or_advance(2);
            }
        }
        break;
    case ST_WON:
        timer -= dt;
        if (timer <= 0) {
            matchno++;
            build_board();
            memset(bolts, 0, sizeof bolts);
            state = ST_PLAYER;
            intro = 1.6f;
            snd_pick();
        }
        break;
    default:
        timer -= dt;
        if (timer <= 0)
            return false;
        break;
    }
    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    static const sp_in_t zero;
    return update_mp(in, &zero, dt);
}

/* ---- drawing: Dark-Field Fluorescence Microscopy ----------------------------- */
typedef struct {
    px_t stage_top, stage_bot;          /* microscope stage surround */
    px_t agar, agar_lit, rim, rim_hi;   /* dark glass Petri dish */
    px_t spot, line;                    /* recessed hex agar well & grid */
    px_t speck;                         /* fluorescent micro-particles */
    px_t cursor;                        /* optical reticle color */
    px_t body[2], core[2], halo[2], biofilm[2]; /* player colony vs rival pathogen */
} look_t;

static const look_t looks[3] = {
    /* Mode 0: Deep Teal-Lab Obsidian & Bioluminescent Emerald vs Crimson-Magenta */
    { RGB(4, 12, 16), RGB(8, 22, 26),
      RGB(8, 22, 26), RGB(14, 38, 44), RGB(46, 84, 92), RGB(132, 206, 214),
      RGB(11, 29, 34), RGB(26, 58, 66), RGB(34, 88, 94), RGB(220, 255, 246),
      { RGB(44, 226, 152), RGB(244, 62, 126) },
      { RGB(12, 82, 58),   RGB(96, 14, 48) },
      { RGB(26, 136, 92),  RGB(148, 26, 72) },
      { RGB(12, 46, 40),   RGB(44, 16, 32) } },
    /* Mode 1: Dark Indigo-Lab & Electric Cyan vs Violet-Crimson */
    { RGB(6, 9, 24), RGB(12, 18, 42),
      RGB(9, 14, 32), RGB(18, 28, 62), RGB(58, 76, 124), RGB(154, 198, 255),
      RGB(13, 20, 44), RGB(34, 52, 92), RGB(48, 84, 142), RGB(224, 244, 255),
      { RGB(56, 212, 255), RGB(236, 74, 212) },
      { RGB(14, 72, 110),  RGB(92, 18, 96) },
      { RGB(26, 120, 164), RGB(140, 32, 128) },
      { RGB(14, 36, 60),   RGB(44, 18, 52) } },
    /* Mode 2: Biohazard Dark Amber-Slate & Toxic Chartreuse vs Molten Crimson-Orange */
    { RGB(14, 13, 7), RGB(26, 22, 12),
      RGB(16, 16, 10), RGB(30, 30, 16), RGB(92, 84, 46), RGB(210, 196, 122),
      RGB(22, 22, 14), RGB(56, 52, 30), RGB(84, 82, 36), RGB(246, 255, 206),
      { RGB(176, 242, 56), RGB(255, 86, 52) },
      { RGB(58, 90, 14),   RGB(110, 24, 12) },
      { RGB(104, 152, 24), RGB(164, 44, 20) },
      { RGB(34, 44, 16),   RGB(48, 22, 14) } },
};

static const float HX[6] = { 1.0f, 0.5f, -0.5f, -1.0f, -0.5f, 0.5f };
static const float HY[6] = { 0.0f, 0.8660254f, 0.8660254f, 0.0f, -0.8660254f, -0.8660254f };

/* Bioluminescent microorganism (NO cartoon faces):
 * who == 0: smooth glowing bioluminescent cell with translucent outer halo,
 *           shaded cytoplasm, dark nucleus, and bright internal organelles.
 * who == 1: spiked/ciliated crimson pathogen with radiating cilia, dark
 *           capsid core, and pulsing luminous infectious nucleus. */
static void hex_pts(int16_t *xy, int x, int y, float r)
{
    for (int i = 0; i < 6; i++) {
        xy[2 * i] = (int16_t)(x + (int)lroundf(HX[i] * r));
        xy[2 * i + 1] = (int16_t)(y + (int)lroundf(HY[i] * r));
    }
}

static void draw_cell_org(const look_t *lk, int x, int y, float r, int who, float ph, float lit, bool picked)
{
    px_t body = lk->body[who], core = lk->core[who], halo = lk->halo[who];
    if (lit > 0.02f)
        body = sp_mix(body, SP_WHITE, (int)(lit * 165));
    float pulse = sp_sin(ph) * 0.55f;
    int rx = (int)(r + pulse + 0.5f), ry = (int)(r - pulse * 0.7f + 0.5f);
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;

    /* translucent bioluminescent membrane halo */
    sp_disc_add(x, y, rx + (picked ? 4 : 3), sp_scale(halo, picked ? 110 : 62));

    if (who) {
        /* rival pathogen: spiked/ciliated membrane */
        if (r >= 3.8f) {
            for (int k = 0; k < 8; k++) {
                float a = (float)k * (SP_TAU / 8.0f) + ph * 0.14f;
                float c = sp_cos(a), s = sp_sin(a);
                int x0 = x + (int)(c * (float)(rx - 1)), y0 = y + (int)(s * (float)(ry - 1));
                int x1 = x + (int)(c * (float)(rx + 3)), y1 = y + (int)(s * (float)(ry + 3));
                sp_line(x0, y0, x1, y1, body);
                sp_px(x1, y1, sp_mix(body, SP_WHITE, 120));
            }
        }
        sp_ellipse(x, y, rx, ry, body);
        if (r >= 4.0f) {
            sp_ellipse(x, y, rx - 1, ry - 1, sp_mix(core, body, 110));
            sp_disc(x, y, rx / 2, core);
            /* pulsing bright infectious nucleus */
            int nr = rx >= 6 ? 2 : 1;
            sp_disc(x, y, nr, sp_mix(body, SP_WHITE, 175));
            sp_px(x, y, SP_WHITE);
        }
    } else {
        /* player bioluminescent colony cell */
        sp_ellipse(x, y, rx + 1, ry + 1, picked ? SP_WHITE : sp_mix(body, SP_WHITE, 70));
        sp_ellipse(x, y, rx, ry, core);
        if (r >= 4.0f) {
            /* rich translucent cytoplasm gradient shifted slightly up-left */
            sp_ellipse(x - 1, y - 1, rx - 1, ry - 1, sp_mix(core, body, 165));
            /* distinct dark nucleus & glowing internal organelles */
            int nx = x + (int)(sp_cos(ph * 0.35f) * 1.3f);
            int ny = y + (int)(sp_sin(ph * 0.35f) * 1.3f);
            sp_disc(nx, ny, rx >= 6 ? 3 : 2, sp_scale(core, 150));
            sp_px(nx, ny, body);
            /* glowing organelles */
            sp_px_add(x - rx / 2, y + ry / 3, sp_mix(body, SP_WHITE, 160));
            sp_px_add(x + rx / 3, y - ry / 2, sp_mix(body, SP_WHITE, 150));
            /* curved membrane specular sheen */
            sp_fill_add(x - rx / 2, y - ry + 1, 3, 1, SP_WHITE);
        }
    }
    if (picked)
        sp_circle_add(x, y, rx + 3, sp_scale(body, 190));
}

/* bioluminescent cytoplasmic transfer filament */
static void filament(int x1, int y1, int x2, int y2, int a, px_t c)
{
    px_t col = sp_scale(c, a < 70 ? 70 : a);
    sp_glow_line(x1, y1, x2, y2, col);
    int f = 256 - a;
    int px = x1 + (x2 - x1) * f / 256;
    int py = y1 + (y2 - y1) * f / 256;
    sp_glow_dot(px, py, a > 120 ? 2 : 1, sp_mix(c, SP_WHITE, 130));
}

static void pill(int y, const char *s, px_t c)
{
    int w = sp_text_w(SP_F_S, s) + 22;
    sp_box(SP_W / 2 - w / 2, y, w, 16, c);
    sp_text_c(SP_F_S, SP_W / 2, y + 3, s, SP_TEXT);
}

#define DISH_R 105

static void draw_dish_backdrop(const look_t *lk)
{
    sp_vgrad(0, 0, SP_W, SP_H, lk->stage_top, lk->stage_bot);
    /* subtle laboratory micrometer scale ticks along stage sides */
    px_t tick = sp_mix(lk->stage_bot, lk->rim, 90);
    for (int y = 52; y < 236; y += 12) {
        int len = (y % 24 == 4) ? 5 : 3;
        sp_fill(3, y, len, 1, tick);
        sp_fill(SP_W - 3 - len, y, len, 1, tick);
    }
    /* outer microscope optical ring & dark glass Petri rim */
    sp_circle(BCX, BCY, DISH_R + 6, sp_scale(lk->rim, 110));
    sp_disc(BCX, BCY, DISH_R + 3, lk->rim);
    sp_disc(BCX, BCY, DISH_R, lk->agar);
    /* subtle dark-field radial illumination in center of dish */
    sp_disc_add(BCX, BCY, DISH_R - 24, sp_scale(lk->agar_lit, 96));
    sp_disc_add(BCX, BCY, DISH_R - 54, sp_scale(lk->agar_lit, 70));
    /* silky-smooth curved glass rim specular highlight arcs (upper-left & lower-right) */
    for (int i = 0; i < 64; i++) {
        float a1 = 2.28f + (float)i * 0.015f;
        float a2 = -0.84f + (float)i * 0.013f;
        int x1 = BCX + (int)(sp_cos(a1) * (float)(DISH_R + 1));
        int y1 = BCY - (int)(sp_sin(a1) * (float)(DISH_R + 1));
        int x2 = BCX + (int)(sp_cos(a2) * (float)(DISH_R + 1));
        int y2 = BCY - (int)(sp_sin(a2) * (float)(DISH_R + 1));
        int dist = abs(i - 32);
        int str = 210 - dist * 6;
        if (str > 0) {
            sp_px_add(x1, y1, sp_scale(lk->rim_hi, str));
            sp_px_add(x1 + 1, y1, sp_scale(lk->rim_hi, str / 2));
            sp_px_add(x2, y2, sp_scale(lk->rim_hi, str * 2 / 3));
        }
    }
}

static void draw(void)
{
    int16_t xy[12];
    if (!cells || !mv || !sparks || !motes) {
        sp_clear(sp_th.bg);
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }
    const look_t *lk = &looks[look_now];

    draw_dish_backdrop(lk);

    /* fluorescent micro-specks adrift in the agar */
    for (int i = 0; i < NMOTE; i++) {
        const mote_t *m = &motes[i];
        int x = (int)(m->x * SP_W), y = (int)(m->y * SP_H);
        int dx = x - BCX, dy = y - BCY;
        if (dx * dx + dy * dy > (DISH_R - 4) * (DISH_R - 4))
            continue;
        int tw = 110 + (int)(sp_sin(gtime * 2.4f + m->ph) * 90.0f);
        sp_px_add(x, y, sp_scale(lk->speck, tw));
        if (m->r > 1)
            sp_px_add(x + 1, y, sp_scale(lk->speck, tw / 2));
    }

    int sx = 0, sy = 0;
    if (shake > 0.2f) {
        sx = (int)lroundf((sp_rndf() - 0.5f) * shake);
        sy = (int)lroundf((sp_rndf() - 0.5f) * shake);
    }
    const cell_t *sc = sel >= 0 ? &cells[sel] : NULL;

    /* dark refractive optical air bubbles where no cell can live */
    {
        static const int8_t hole[3][2] = { { 0, -1 }, { -1, 1 }, { 1, 0 } };
        for (int k = 0; k < 3; k++) {
            int x = BCX + sx + (int)lroundf(HEXR * 1.5f * (float)hole[k][0]);
            int y = BCY + sy + (int)lroundf(HEXR * 1.7320508f * ((float)hole[k][1] + (float)hole[k][0] * 0.5f));
            int bob = (int)lroundf(sp_sin(gtime * 1.3f + (float)k * 2.1f) * 0.8f);
            sp_disc(x, y + bob, 7, sp_scale(lk->agar, 120));
            sp_circle(x, y + bob, 7, lk->rim);
            sp_px_add(x - 3, y - 3 + bob, lk->rim_hi);
            sp_px_add(x - 2, y - 4 + bob, SP_WHITE);
        }
    }

    /* occupied biofilm hex glow */
    for (int i = 0; i < NC; i++) {
        const cell_t *c = &cells[i];
        if (c->owner == 0)
            continue;
        hex_pts(xy, c->x + sx, c->y + sy, HEXR * 0.96f);
        px_t fill = lk->biofilm[c->owner - 1];
        if (c->flash > 0.02f)
            fill = sp_mix(fill, lk->body[c->owner - 1], (int)(c->flash * 160));
        sp_poly_fill(xy, 6, fill);
        sp_poly(xy, 6, sp_scale(lk->body[c->owner - 1], 95));
    }

    /* empty agar hex wells and luminous valid-move highlights */
    for (int i = 0; i < NC; i++) {
        const cell_t *c = &cells[i];
        if (c->owner != 0)
            continue;
        int x = c->x + sx, y = c->y + sy;
        int d = sc ? hex_dist(sc, c) : 0;
        bool hover = i == cur && state == ST_PLAYER;
        if (d == 1 || d == 2) {
            px_t edge = d == 1 ? C_CLONE : C_JUMP;
            hex_pts(xy, x, y, HEXR * 0.92f);
            sp_poly_fill(xy, 6, sp_mix(lk->spot, edge, hover ? 118 : 52));
            sp_poly(xy, 6, edge);
            if (hover) {
                hex_pts(xy, x, y, HEXR * 0.82f);
                sp_poly(xy, 6, sp_mix(edge, SP_WHITE, 120));
            }
            if (d == 1) {                           /* mitosis split indicator */
                sp_disc(x - 3, y, 2, edge);
                sp_disc(x + 3, y, 2, edge);
                sp_px(x - 3, y, SP_WHITE);
                sp_px(x + 3, y, SP_WHITE);
            } else {                                /* leap chevron */
                sp_tri(x - 4, y + 2, x + 4, y + 2, x, y - 4, edge);
                sp_px(x, y - 1, SP_WHITE);
            }
        } else {
            hex_pts(xy, x, y, HEXR * 0.88f);
            px_t fill = lk->spot;
            if (c->flash > 0.02f)
                fill = sp_mix(fill, SP_WHITE, (int)(c->flash * 120));
            sp_poly_fill(xy, 6, fill);
            sp_poly(xy, 6, lk->line);
        }
    }

    /* bioluminescent cells & rival pathogens */
    for (int i = 0; i < NC; i++) {
        const cell_t *c = &cells[i];
        if (c->owner == 0)
            continue;
        bool issel = i == sel;
        float pr = HEXR * 0.54f * c->scale * (issel ? 1.08f + sp_sin(gtime * 9) * 0.06f : 1.0f);
        draw_cell_org(lk, c->x + sx, c->y + sy, pr, c->owner - 1,
                      gtime * (issel ? 8.0f : 2.8f) + (float)i * 1.9f, c->flash, issel);
    }

    /* luminous optical cursor reticle */
    if (state == ST_PLAYER || (mp_role >= 0 && state == ST_AI)) {
        const cell_t *c = &cells[state == ST_PLAYER ? cur : cur2];
        px_t ccol = state == ST_PLAYER ? lk->cursor : C_AI;
        float pr = HEXR * 1.06f + sp_sin(gtime * 7) * 0.8f;
        sp_circle_add(c->x + sx, c->y + sy, (int)pr, sp_scale(ccol, 52));
        hex_pts(xy, c->x + sx, c->y + sy, pr);
        for (int k = 0; k < 6; k++) {
            int x0 = xy[2 * k], y0 = xy[2 * k + 1];
            int x1 = xy[2 * ((k + 1) % 6)], y1 = xy[2 * ((k + 1) % 6) + 1];
            int ax = x0 + (x1 - x0) * 3 / 10, ay = y0 + (y1 - y0) * 3 / 10;
            int bx = x1 + (x0 - x1) * 3 / 10, by = y1 + (y0 - y1) * 3 / 10;
            sp_line(x0, y0, ax, ay, ccol);
            sp_line(x1, y1, bx, by, ccol);
        }
    }

    /* bioluminescent infection/division filaments */
    for (int i = 0; i < MAXBOLT; i++) {
        const bolt_t *b = &bolts[i];
        if (b->life <= 0)
            continue;
        int who = b->col == C_AI;
        filament(b->x1 + sx, b->y1 + sy, b->x2 + sx, b->y2 + sy,
                 (int)(b->life / b->max * 256), lk->body[who]);
    }

    /* bioluminescent spore sparks */
    for (int i = 0; i < MAXSP; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0)
            continue;
        px_t c = lk->body[s->col == C_AI];
        int sz = s->size > 1 && s->life > 0.15f ? 3 : 2;
        sp_fill_add((int)s->x + sx, (int)s->y + sy, sz, sz, c);
        if (sz > 2)
            sp_px((int)s->x + sx, (int)s->y + sy, SP_WHITE);
    }
    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, (int)(flash_a * 190)));

    /* HUD */
    char v1[8], v2[8];
    strcpy(v1, sp_fmt("%d", cnt_p));
    strcpy(v2, sp_fmt("%d", cnt_a));
    if (mp_role >= 0)
        sp_hud_row("P1", v1, "P2", v2, "TURN", state == ST_PLAYER ? "P1" : "P2");
    else
        sp_hud_row("YOU", v1, "RIVAL", v2, "WINS", sp_fmt("%d", wins));
    /* mini fluorescent icons inside P1 & P2 HUD boxes */
    sp_disc_add(70, 30, 6, sp_scale(lk->halo[0], 110));
    sp_disc(70, 30, 4, lk->body[0]); sp_disc(70, 30, 2, lk->core[0]); sp_px(69, 28, SP_WHITE);
    sp_disc_add(140, 30, 6, sp_scale(lk->halo[1], 110));
    sp_disc(140, 30, 4, lk->body[1]);
    sp_px(140 - 5, 30, lk->body[1]); sp_px(140 + 5, 30, lk->body[1]);
    sp_px(140, 25, lk->body[1]); sp_px(140, 35, lk->body[1]);
    sp_px(140, 30, SP_WHITE);

    if (mp_role >= 0 && (state == ST_PLAYER || state == ST_AI)) {
        bool mine = (state == ST_PLAYER && mp_role == 0) || (state == ST_AI && mp_role == 1);
        px_t tc = state == ST_PLAYER ? sp_th.accent : C_AI;
        if (mine) pill(248, sel >= 0 ? "CYAN = SPLIT - GOLD = LEAP" : "YOUR TURN - PICK A CELL", tc);
        else      pill(248, state == ST_PLAYER ? "P1 THINKING..." : "P2 THINKING...", tc);
    } else if (state == ST_PLAYER)
        pill(248, sel >= 0 ? "CYAN = SPLIT - GOLD = LEAP" : "YOUR TURN - PICK A CELL", sp_th.accent);
    else if (state == ST_AI)
        pill(248, "PATHOGEN EXPANDING...", C_AI);

    /* dominance bar */
    {
        int w = 140, x = (SP_W - w) / 2, tot = cnt_p + cnt_a;
        int f = tot > 0 ? (w * cnt_p + tot / 2) / tot : w / 2;
        sp_fill(x, 270, f, 3, lk->body[0]);
        sp_fill(x + f, 270, w - f, 3, lk->body[1]);
        sp_fill(x + f, 268, 1, 7, SP_WHITE);
    }

    if (state == ST_WON) {
        sp_banner(SP_W / 2, 122, "COLONY SECURED", SP_GREEN);
        sp_banner(SP_W / 2, 147, sp_fmt("VICTORY %d : %d", cnt_p, cnt_a), SP_TEXT);
    } else if (state == ST_END) {
        if (mp_role >= 0) {
            bool i_won = (mp_winner == 1 && mp_role == 0) || (mp_winner == 2 && mp_role == 1);
            sp_banner(SP_W / 2, 122, mp_winner == 0 ? "STALEMATE" : i_won ? "YOU WIN!" : (mp_winner == 1 ? "P1 WINS!" : "P2 WINS!"),
                      mp_winner == 0 ? SP_GOLD : i_won ? SP_GREEN : C_AI);
        } else {
            sp_banner(SP_W / 2, 122, result ? "STALEMATE" : "OVERRUN", result ? SP_GOLD : SP_RED);
        }
        sp_banner(SP_W / 2, 147, sp_fmt("%d : %d", cnt_p, cnt_a), SP_TEXT);
    } else if (intro > 0) {
        if (mp_role >= 0) {
            sp_banner(SP_W / 2, 122, "2P LINK DUEL", sp_th.bright);
            sp_banner(SP_W / 2, 147, mp_role == 0 ? "YOU ARE P1 (EMERALD)" : "YOU ARE P2 (CRIMSON)",
                      mp_role == 0 ? sp_th.accent : C_AI);
        } else {
            sp_banner(SP_W / 2, 122, sp_fmt("CULTURE %d", matchno), sp_th.bright);
            sp_banner(SP_W / 2, 147, level == 1 ? "PASSIVE STRAIN" : level == 2 ? "ADAPTIVE STRAIN" : "VIRULENT STRAIN", C_AI);
        }
    }
}

static int32_t score(void) { return mp_role >= 0 ? (mp_role == 0 ? cnt_p : cnt_a) : wins; }

static const char *verdict(void)
{
    if (mp_role >= 0) {
        if (mp_winner == 0) return "STALEMATE";
        bool i_won = (mp_winner == 1 && mp_role == 0) || (mp_winner == 2 && mp_role == 1);
        return i_won ? "YOU WIN!" : (mp_winner == 1 ? "P1 WINS!" : "P2 WINS!");
    }
    return result ? "STALEMATE" : "CULTURE LOST";
}

/* ---- the world ----------------------------------------------------------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 48, 232, 160 },  { 196, 255, 232 }, { 4, 14, 18 },  { 10, 30, 36 } },    /* teal-lab obsidian & emerald */
    { { 64, 216, 255 },  { 210, 244, 255 }, { 7, 10, 26 },  { 18, 24, 56 } },    /* indigo-lab & electric cyan */
    { { 184, 244, 52 },  { 240, 255, 186 }, { 16, 14, 8 },  { 38, 32, 16 } },    /* biohazard slate & chartreuse */
};

/* Dark-field Petri dish closeup for launcher card */
static void icon(int cx, int cy, float t)
{
    int16_t xy[12];
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const look_t *lk = &looks[m];
    int bx = 0, by = 0, ax = 0, ay = 0;
    bool hb = false, ha = false;
    sp_fill(cx - 99, cy - 48, 198, 96, lk->agar);
    sp_disc_add(cx, cy, 42, sp_scale(lk->agar_lit, 110));
    /* glass Petri dish side rim curves strictly clipped to [cy - 46 .. cy + 46] */
    for (int dy = -45; dy <= 45; dy++) {
        int dx = (int)sqrtf(94.0f * 94.0f - (float)(dy * dy));
        if (dx > 96) dx = 96;
        sp_px(cx - dx, cy + dy, lk->rim);
        sp_px(cx + dx, cy + dy, lk->rim);
        int str = 130 - abs(dy) * 2;
        if (str > 0) {
            sp_px_add(cx - dx + 1, cy + dy, sp_scale(lk->rim_hi, str));
            sp_px_add(cx + dx - 1, cy + dy, sp_scale(lk->rim_hi, str));
        }
    }

    for (int pass = 0; pass < 2; pass++)
        for (int q = -5; q <= 5; q++) {
            int r1 = (q & 1) ? -(q + 5) / 2 : -2 - q / 2, r2 = r1 + 4 + (q & 1);
            for (int r = r1; r <= r2; r++) {
                int x = cx + (int)lroundf(14.0f * (float)q);
                int y = cy + (int)lroundf(16.2f * ((float)r + (float)q * 0.5f));
                if (y < cy - 36 || y > cy + 36 || x < cx - 84 || x > cx + 84)
                    continue;
                float v = sp_sin(t * 0.9f + (float)q * 1.1f + (float)r * 0.6f);
                int who = v > 0.35f ? 0 : v < -0.35f ? 1 : -1;
                if (pass == 0) {
                    hex_pts(xy, x, y, who < 0 ? 7.8f : 8.8f);
                    sp_poly_fill(xy, 6, who < 0 ? lk->spot : lk->biofilm[who]);
                    sp_poly(xy, 6, who < 0 ? lk->line : sp_scale(lk->body[who], 90));
                    continue;
                }
                if (who < 0)
                    continue;
                float grow = sp_clampf((fabsf(v) - 0.35f) * 6.0f, 0.35f, 1.0f);
                draw_cell_org(lk, x, y, 5.4f * grow, who, t * 3.0f + (float)(q * 5 + r) * 1.9f, 1.0f - grow, false);
                if (who == 0) { if (!hb || v < 0.5f) { bx = x; by = y; hb = true; } }
                else          { if (!ha || v > -0.5f) { ax = x; ay = y; ha = true; } }
            }
        }
    if (hb && ha && sp_sin(t * 4.5f) > 0.15f)
        filament(bx, by, ax, ay, 110 + (int)(sp_sin(t * 4.5f) * 140), lk->body[0]);
}

/* parade mascot: luminous emerald bio-cell drifting with organelles (own colors only, no sp_th) */
static void mascot(int x, int y, float t)
{
    int cy = y - 20 + (int)(sp_sin(t * 3.6f) * 4.0f);
    int rx = 12 + (int)(sp_sin(t * 5.0f) * 1.5f);
    int ry = 10 - (int)(sp_sin(t * 5.0f) * 1.2f);
    const px_t em = RGB(48, 232, 160), core = RGB(12, 84, 62), hi = RGB(180, 255, 224);
    sp_disc_add(x, cy, 17, RGB(14, 72, 52));
    sp_ellipse(x, cy, rx + 1, ry + 1, hi);
    sp_ellipse(x, cy, rx, ry, core);
    sp_ellipse(x - 1, cy - 1, rx - 2, ry - 2, RGB(24, 154, 108));
    /* dark nucleus */
    int nx = x + (int)(sp_cos(t * 1.8f) * 2.5f), ny = cy + (int)(sp_sin(t * 1.8f) * 2.0f);
    sp_disc(nx, ny, 4, RGB(8, 52, 42));
    sp_disc(nx, ny, 2, em);
    /* orbiting glowing organelles */
    for (int k = 0; k < 3; k++) {
        float a = t * 2.4f + (float)k * (SP_TAU / 3.0f);
        int ox = x + (int)(sp_cos(a) * 6.5f), oy = cy + (int)(sp_sin(a) * 4.5f);
        sp_disc_add(ox, oy, 2, RGB(40, 140, 100));
        sp_px(ox, oy, SP_WHITE);
    }
    sp_fill_add(x - 6, cy - ry + 2, 5, 1, SP_WHITE);
}

/* bubbling and a little off: sixteen bars */
static const sp_song_t song = {
    .bpm = 112, .wave = { SP_WV_SQUARE, SP_WV_TRI }, .vol = { 7, 8 },
    .ch = {
        "l8 o5 c r e- r g r f+ r | g r e- c r4 <b-> c | c r e- r g r a- r | g f+ f e e- r d r |"
        " f r a- r >c< r b r | >c< r a- f r4 e f | g r b- r >d-< r >c< r | g f+ g a- g4 r4 |"
        " e- r g r >c< r b r | >c< r g e- r4 d e- | f r a- r >c< r >d< r | >e- r d r c r< b r |"
        " a- r f r a- r >c< r | g r e- r g r b- r | a- g f+ g a- b- >c d | e-4 c4< g4 r4",
        "l8 o3 c r >c< r c r >c< r | c r >c< r c r >c< r | c r >c< r c r >c< r | g r >g< r g r >d< r |"
        " f r >f< r f r >f< r | f r >f< r f r >f< r | g r >g< r g r >g< r | g r >g< r g g a b |"
        " c r >c< r c r >c< r | c r >c< r c r >c< r | f r >f< r f r >f< r | g r >g< r g r >g< r |"
        " f r >f< r f r >f< r | c r >c< r c r >c< r | g r >g< r g g a b | c r >c< r c4 r4",
    },
};

const sp_game_t game_conquerx = {
    .name = "GERM WARS", .sub = "BIOLAB COLONY TAKEOVER",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: CURSOR  A: CANCEL", "B: PICK CELL, THEN TARGET", "1 HEX: SPLIT   2 HEX: LEAP" },
    .unit = " WINS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};

const sp_game_t game_conquerx_vs = {
    .name = "GERM WARS VS", .sub = "2P BIOLAB COLONY DUEL",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "STICK: CURSOR  A: CANCEL", "B: PICK CELL, THEN TARGET", "1 HEX: SPLIT   2 HEX: LEAP" },
    .unit = " CELLS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = NULL,
    .modes = { "TEAL", "INDIGO", "HAZARD" },
    .start_mp = start_mp, .update_mp = update_mp,
    .mp_only = true,
};

#ifdef SP_HOST
/* for the test that plays by itself */
int conquerx_dbg(int what, int a, int b);
int conquerx_dbg(int what, int a, int b)
{
    switch (what) {
    case 0: return state;
    case 1: return cur;
    case 2: return sel;
    case 3: return cells[a].owner;
    case 4: return hex_dist(&cells[a], &cells[b]);
    case 5: return nav(a, (uint32_t)b);
    case 6: return wins;
    default: return 0;
    }
}
#endif
