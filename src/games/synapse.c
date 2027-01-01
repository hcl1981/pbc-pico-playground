/* synapse.c -- FROG CHOIR: MOONLIGHT SING-ALONG (SPARKADE's SYNAPSE at a pond).
 *
 * Four frogs sit on lily pads around the moon's reflection. They sing a
 * song, one note each; listen, then sing it back. Every round adds one note.
 * Every frog has its own note, so the song can be played by ear alone: the
 * music of the game itself is only a hush far below the frogs' voices.
 * Always 4 frogs here (the page's EXTREME has 6); the modes differ in pace
 * and are the pond at dusk, at midnight and in the mist before dawn.
 *
 * Buttons: with 4 sectors the joystick points at the sector (up, right,
 * down, left). With 6 the joystick gives the upper three (left, up, right)
 * and the top one's opposite (down); A and B are the lower left and the
 * lower right one. Every sector shows its button.
 */
#include <math.h>
#include <stdio.h>
#include "../sp.h"

/* ---- layout: the page's ring (radius 127 of 360) on 240 x 280 ---------------- */
#define CX      120
#define CY      143
#define R_OUT   85.0f
#define R_IN    37.0f                       /* 0.44 of the outer radius */
#define R_CORE  29                          /* 0.78 of the inner */
#define SCALE   0.68f                       /* lengths of the page -> here */
#define BANNER_Y 243

#define MAX_SEQ   400
#define MAX_SPARK 56
#define MAX_RING  2
#define MAX_AMB   2
#define N_MOTE    14

typedef struct {
    uint8_t pads;
    float step_on, step_gap, min_on, timeout, jag, bolt_rate;
} diff_t;

static const diff_t DIFFS[3] = {
    { 4, 0.44f, 0.16f, 0.24f, 5.5f, 1.0f, 13 },
    { 4, 0.29f, 0.11f, 0.16f, 3.4f, 1.5f, 19 },
    { 4, 0.22f, 0.08f, 0.12f, 2.6f, 2.0f, 26 },   /* the page has 6 here: too many for one stick */
};

typedef struct { px_t col, bright; uint16_t hz; uint8_t btn; } pad_t;

static const pad_t PADS4[4] = {
    { RGB(74, 214, 82),   RGB(212, 255, 196), 330, SP_UP },     /* vivid emerald frog, E4 */
    { RGB(252, 174, 38),  RGB(255, 240, 176), 440, SP_RIGHT },  /* warm amber-gold frog, A4 */
    { RGB(248, 96, 146),  RGB(255, 212, 232), 523, SP_DOWN },   /* coral-rose frog, C5 */
    { RGB(66, 174, 255),  RGB(204, 236, 255), 659, SP_LEFT },   /* cerulean-blue frog, E5 */
};
static const pad_t PADS6[6] = {
    { RGB(0, 216, 255),   RGB(201, 248, 255), 294, SP_UP },     /* cyan, D4 */
    { RGB(24, 240, 140),  RGB(196, 255, 228), 330, SP_RIGHT },  /* emerald, E4 */
    { RGB(255, 184, 0),   RGB(255, 240, 179), 392, SP_B },      /* amber, G4 */
    { RGB(255, 54, 88),   RGB(255, 194, 204), 440, SP_DOWN },   /* crimson, A4 */
    { RGB(232, 74, 255),  RGB(247, 201, 255), 523, SP_A },      /* magenta, C5 */
    { RGB(107, 124, 255), RGB(207, 214, 255), 587, SP_LEFT },   /* indigo, D5 */
};

#define COL_OK   RGB(120, 255, 150)
#define COL_TURN RGB(255, 240, 170)

enum { ST_WATCH, ST_INPUT, ST_SUCCESS, ST_FAIL, ST_MP_REPEAT, ST_MP_EXTEND, ST_MP_SWITCH, ST_MP_ROUND_END };

typedef struct { float x, y, vx, vy, life; px_t col; uint8_t size; } spark_t;
typedef struct { float r, max_r, life; px_t col; } ring_t;
typedef struct { int16_t x1, y1, x2, y2; float life; uint32_t seed; } amb_t;
typedef struct { float x, y, vx, vy, phase; uint8_t big; } mote_t;

static const diff_t *D;
static int mode_i;
static const pad_t *pads;
static int n_pads;

/* 2P USB Link duel state (mp_vs == false for 1P FROG CHOIR) */
static bool mp_vs;
static int mp_role = -1;            /* -1 = host test CPU, 0 = P1, 1 = P2 */
static int mp_active;               /* 0 = P1's turn, 1 = P2's turn */
static int mp_wins[2];              /* Best of 3 (first to 2 wins) */
static int mp_round;
static int mp_winner;               /* 0 = none, 1 = P1, 2 = P2 */
static float mp_ai_t;               /* deterministic CPU delay when mp_role < 0 */

static uint8_t seq[MAX_SEQ];
static int seq_len, completed;
static int32_t points;
static int state;
static int play_idx, input_idx;
static bool play_on;
static float phase_t, input_t, step_elapsed;
static int wrong_pad, expected_pad;

static float energy[6];
static int arc_pad;
static float arc_t;
static px_t tint_col;
static float tint_a;

static spark_t sparks[MAX_SPARK];
static ring_t rings[MAX_RING];
static amb_t ambs[MAX_AMB];
static mote_t motes[N_MOTE];
static float amb_timer, shake, flash_a, gtime;
static px_t flash_col;
static int shx, shy;
static uint32_t tick;

static char banner[32];
static px_t banner_col;

/* ---- geometry ---------------------------------------------------------------- */
static void pad_angles(int n, int i, float *a0, float *a1, float *mid)
{
    float step = SP_TAU / (float)n;
    float c = -SP_PI / 2 + (float)i * step;         /* pad 0 on top */
    float gap = n == 6 ? 0.075f : 0.095f;
    *a0 = c - step * 0.5f + gap;
    *a1 = c + step * 0.5f - gap;
    *mid = c;
}

static inline int rnd_i(float v) { return (int)floorf(v + 0.5f); }

static int scale_of(float f) { return sp_clampi((int)(f * 256.0f), 0, 256); }

/* part of a circle, clockwise from a0 over `sweep` radians */
static void arc(int ox, int oy, float r, float a0, float sweep, px_t c)
{
    int segs = (int)(sweep / 0.22f) + 1;
    int px = ox + rnd_i(sp_cos(a0) * r), py = oy + rnd_i(sp_sin(a0) * r);
    for (int i = 1; i <= segs; i++) {
        float a = a0 + sweep * (float)i / (float)segs;
        int x = ox + rnd_i(sp_cos(a) * r), y = oy + rnd_i(sp_sin(a) * r);
        sp_line(px, py, x, y, c);
        px = x; py = y;
    }
}

/* the button of a frog, drawn on its leaf */
static void label(int x, int y, uint32_t btn, px_t c)
{
    switch (btn) {
    case SP_UP:    sp_tri(x, y - 4, x - 4, y + 3, x + 4, y + 3, c); break;
    case SP_DOWN:  sp_tri(x, y + 4, x - 4, y - 3, x + 4, y - 3, c); break;
    case SP_LEFT:  sp_tri(x - 4, y, x + 3, y - 4, x + 3, y + 4, c); break;
    case SP_RIGHT: sp_tri(x + 4, y, x - 3, y - 4, x - 3, y + 4, c); break;
    case SP_A:     sp_text_c(SP_F_M, x, y - 7, "A", c); break;
    case SP_B:     sp_text_c(SP_F_M, x, y - 7, "B", c); break;
    }
}

/* ---- effects ----------------------------------------------------------------- */
static void spawn_sparks(float x, float y, px_t col, int count, float speed)
{
    for (int i = 0; i < MAX_SPARK && count > 0; i++) {
        spark_t *s = &sparks[i];
        if (s->life > 0)
            continue;
        float a = sp_rndf() * SP_TAU;
        float v = speed * (0.3f + sp_rndf() * 0.85f);
        s->x = x; s->y = y;
        s->vx = sp_cos(a) * v; s->vy = sp_sin(a) * v;
        s->life = 0.24f + sp_rndf() * 0.34f;
        s->col = col;
        s->size = (uint8_t)(1 + sp_rnd(2));
        count--;
    }
}

static void spawn_ring(px_t col, float max_r)
{
    ring_t *r = &rings[rings[0].life <= rings[1].life ? 0 : 1];
    r->r = R_IN * 0.8f;
    r->max_r = max_r;
    r->life = 0.42f;
    r->col = col;
}

static void set_banner(const char *s, px_t col)
{
    snprintf(banner, sizeof banner, "%s", s);
    banner_col = col;
}

/* the frog's own note: it croaks up into it from below */
static void pad_tone(int idx, unsigned ms)
{
    unsigned hz = pads[idx].hz;
    sp_snd_flush();
    sp_sweep(hz * 2 / 3, hz, 12);
    sp_tone(hz, ms);
}

static void fire_pad(int idx, float dur, bool from_player, unsigned tone_ms)
{
    const pad_t *p = &pads[idx];
    float a0, a1, mid;
    pad_angles(n_pads, idx, &a0, &a1, &mid);
    energy[idx] = 1.0f;
    arc_pad = idx;
    arc_t = dur;
    tint_col = p->col;
    tint_a = 0.24f;
    float r = R_IN + (R_OUT - R_IN) * 0.55f;
    float x = CX + sp_cos(mid) * r, y = CY + sp_sin(mid) * r;
    spawn_sparks(x, y, p->col, from_player ? 16 : 10, (from_player ? 185.0f : 135.0f) * SCALE);
    spawn_sparks(x, y, SP_WHITE, 5, 110.0f * SCALE);
    if (from_player && shake < 4.5f * SCALE)
        shake = 4.5f * SCALE;
    pad_tone(idx, tone_ms);
}

/* While the game runs: two soft low voices that take turns, every note below
 * the lowest frog (330 Hz), so the song to be remembered stays clear. */
static const sp_song_t hush = {
    .bpm = 66, .wave = { SP_WV_TRI, SP_WV_TRI }, .vol = { 3, 3 },
    .ch = {
        "o3 a2 r2 | >c2< r2 | g2 r2 | e2 r2",
        "o3 r2 e2 | r2 a2 | r2 d2 | r2 <b2",
    },
};

/* ---- the rounds -------------------------------------------------------------- */
static void next_step_and_watch(void)
{
    if (seq_len < MAX_SEQ) {
        int next = sp_rnd(n_pads);
        /* never three of the same in a row */
        if (seq_len >= 2 && seq[seq_len - 1] == next && seq[seq_len - 2] == next)
            next = (next + 1 + sp_rnd(n_pads - 1)) % n_pads;
        seq[seq_len++] = (uint8_t)next;
    }
    state = ST_WATCH;
    play_idx = 0;
    play_on = false;
    phase_t = 0.55f;
    wrong_pad = expected_pad = -1;
    set_banner(sp_fmt("LISTEN - %d %s", seq_len, seq_len == 1 ? "NOTE" : "NOTES"), sp_th.accent);
}

static void fail(int picked, int expected, const char *reason)
{
    state = ST_FAIL;
    phase_t = 1.15f;
    wrong_pad = picked;
    expected_pad = expected;
    if (expected >= 0 && expected < n_pads)
        energy[expected] = 1.0f;
    shake = 14.0f * SCALE;
    flash_a = 0.45f;
    flash_col = SP_RED;
    spawn_ring(SP_RED, R_OUT * 1.3f);
    sp_snd_flush();                             /* a sour croak, and a splash */
    sp_sweep(196, 139, 90); sp_sweep(185, 104, 160);
    sp_noise(60); sp_sweep(120, 60, 120);
    set_banner(reason, SP_RED);
}

static void pad_input(int idx)
{
    int expected = seq[input_idx];
    if (idx != expected) {
        fail(idx, expected, "WRONG NOTE!");
        return;
    }
    float el = step_elapsed < 0.08f ? 0.08f : step_elapsed;
    float bonus = 80.0f - el * 20.0f;
    if (bonus < 10.0f) bonus = 10.0f;
    points += 50 + seq_len * 15 + rnd_i(bonus);
    bool last = input_idx + 1 >= seq_len;
    fire_pad(idx, 0.26f, true, last ? 110 : 220);
    input_idx++;
    input_t = D->timeout;
    step_elapsed = 0;
    if (last) {
        completed = seq_len;
        points += seq_len * 100;
        state = ST_SUCCESS;
        phase_t = 0.72f;
        spawn_ring(COL_OK, R_OUT * 1.38f);
        flash_a = 0.22f;
        flash_col = COL_OK;
        sp_tone(880, 55); sp_tone(1047, 55); sp_tone(1319, 140);    /* above the choir: applause */
        set_banner(sp_fmt("IN TUNE! - %d", completed), COL_OK);
    }
}

static void mp_update_banner(void)
{
    bool mine = (mp_role < 0) ? (mp_active == 0) : (mp_active == mp_role);
    const char *who = mp_active == 0 ? "P1" : (mp_role < 0 ? "CPU" : "P2");
    if (state == ST_MP_REPEAT) {
        if (mine) set_banner(sp_fmt("YOUR TURN - REPEAT %d", seq_len), COL_TURN);
        else      set_banner(sp_fmt("%s REPEATING %d...", who, seq_len), sp_th.accent);
    } else if (state == ST_MP_EXTEND) {
        if (mine) set_banner(seq_len == 0 ? "YOUR TURN - PICK 1ST FROG" : "NOW ADD +1 FROG!", COL_OK);
        else      set_banner(sp_fmt("%s ADDING +1 FROG...", who), sp_th.accent);
    }
}

static void mp_begin_round(void)
{
    seq_len = 0;
    input_idx = 0;
    wrong_pad = expected_pad = -1;
    mp_active = (mp_round - 1) & 1;
    state = ST_MP_EXTEND;
    input_t = D->timeout;
    mp_ai_t = 0.55f;
    mp_update_banner();
}

static void mp_fail_turn(int picked, int expected, const char *reason)
{
    int scorer = 1 - mp_active;
    mp_wins[scorer]++;
    if (seq_len > completed) completed = seq_len;
    state = ST_MP_ROUND_END;
    phase_t = 1.45f;
    wrong_pad = picked;
    expected_pad = expected;
    if (expected >= 0 && expected < n_pads)
        energy[expected] = 1.0f;
    shake = 14.0f * SCALE;
    flash_a = 0.45f;
    flash_col = SP_RED;
    spawn_ring(SP_RED, R_OUT * 1.3f);
    sp_snd_flush();
    sp_sweep(196, 139, 90); sp_sweep(185, 104, 160);
    sp_noise(60); sp_sweep(120, 60, 120);
    bool i_scored = (mp_role < 0) ? (scorer == 0) : (scorer == mp_role);
    if (mp_wins[scorer] >= 2) {
        mp_winner = scorer + 1;
        set_banner(i_scored ? "YOU WIN!" : (scorer == 0 ? "P1 WINS!" : "P2 WINS!"),
                   i_scored ? COL_OK : SP_RED);
    } else {
        set_banner(sp_fmt("%s  %s SCORES!", reason, scorer == 0 ? "P1" : "P2"),
                   i_scored ? COL_OK : SP_RED);
    }
}

static void start_common(int mode)
{
    mode_i = sp_clampi(mode, 0, 2);
    D = &DIFFS[mode_i];
    n_pads = D->pads;
    sp_voice(SP_WV_PULSE);
    sp_music(&hush);                            /* the card's tune would get in the way of listening */
    pads = n_pads == 6 ? PADS6 : PADS4;
    seq_len = completed = 0;
    points = 0;
    for (int i = 0; i < 6; i++) energy[i] = 0;
    for (int i = 0; i < MAX_SPARK; i++) sparks[i].life = 0;
    for (int i = 0; i < MAX_RING; i++) rings[i].life = 0;
    for (int i = 0; i < MAX_AMB; i++) ambs[i].life = 0;
    for (int i = 0; i < N_MOTE; i++) {
        mote_t *m = &motes[i];
        m->x = sp_rndf(); m->y = sp_rndf();
        m->vx = (sp_rndf() - 0.5f) * 0.02f;
        m->vy = -0.007f - sp_rndf() * 0.016f;
        m->phase = sp_rndf() * SP_TAU;
        m->big = (uint8_t)(sp_rnd(3) == 0);
    }
    arc_pad = -1;
    arc_t = tint_a = shake = flash_a = gtime = 0;
    shx = shy = 0;
    amb_timer = 1.2f;
    tick = 0;
}

static void start(int mode)
{
    mp_vs = false;
    mp_role = -1;
    start_common(mode);
    next_step_and_watch();
}

static void start_mp(int mode, int role, uint32_t seed)
{
    (void)seed;
    mp_vs = true;
    mp_role = role;
    mp_wins[0] = mp_wins[1] = 0;
    mp_round = 1;
    mp_winner = 0;
    start_common(mode);
    mp_begin_round();
}

static bool update_common_fx(float dt)
{
    gtime += dt;
    tick = (uint32_t)(gtime * D->bolt_rate);

    if (shake > 0) { shake -= dt * 28.0f * SCALE; if (shake < 0) shake = 0; }
    if (shake > 0.2f) {
        shx = rnd_i((sp_rndf() - 0.5f) * shake);
        shy = rnd_i((sp_rndf() - 0.5f) * shake);
    } else
        shx = shy = 0;
    if (flash_a > 0) { flash_a -= dt * 1.9f; if (flash_a < 0) flash_a = 0; }
    if (tint_a > 0) { tint_a -= dt * 0.8f; if (tint_a < 0) tint_a = 0; }
    if (arc_t > 0) { arc_t -= dt; if (arc_t < 0) arc_t = 0; }
    for (int i = 0; i < n_pads; i++)
        if (energy[i] > 0) { energy[i] -= dt * 2.9f; if (energy[i] < 0) energy[i] = 0; }

    /* motes and the far storm */
    for (int i = 0; i < N_MOTE; i++) {
        mote_t *m = &motes[i];
        m->x += m->vx * dt; m->y += m->vy * dt;
        if (m->y < -0.02f) { m->y = 1.02f; m->x = sp_rndf(); }
        if (m->x < -0.02f) m->x = 1.02f; else if (m->x > 1.02f) m->x = -0.02f;
    }
    amb_timer -= dt;
    if (amb_timer <= 0) {
        amb_timer = 1.2f + sp_rndf() * 2.2f;
        amb_t *b = &ambs[ambs[0].life <= ambs[1].life ? 0 : 1];
        float a = sp_rndf() * SP_TAU, a2 = a + (sp_rndf() - 0.5f) * 0.4f;
        const float r1 = R_OUT * 1.22f, r2 = 200.0f;
        b->x1 = (int16_t)(CX + sp_cos(a) * r2);  b->y1 = (int16_t)(CY + sp_sin(a) * r2);
        b->x2 = (int16_t)(CX + sp_cos(a2) * r1); b->y2 = (int16_t)(CY + sp_sin(a2) * r1);
        b->life = 0.24f;
        b->seed = sp_rand() % 999u;
    }
    for (int i = 0; i < MAX_AMB; i++)
        if (ambs[i].life > 0) ambs[i].life -= dt;

    float drag = 1.0f - 4.35f * dt;
    if (drag < 0) drag = 0;
    for (int i = 0; i < MAX_SPARK; i++) {
        spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        s->x += s->vx * dt; s->y += s->vy * dt;
        s->vx *= drag; s->vy *= drag;
        s->life -= dt;
    }
    for (int i = 0; i < MAX_RING; i++) {
        ring_t *r = &rings[i];
        if (r->life <= 0) continue;
        r->life -= dt;
        float p = 1.0f - (r->life > 0 ? r->life / 0.42f : 0);
        r->r = R_IN * 0.8f + (r->max_r - R_IN * 0.8f) * p;
    }
    return true;
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    update_common_fx(dt);
    const sp_in_t *act = (mp_active == 0) ? p1 : p2;

    switch (state) {
    case ST_MP_REPEAT:
    case ST_MP_EXTEND: {
        input_t -= dt;
        int hit = -1;
        if (mp_role < 0 && mp_active == 1) {
            /* Deterministic fallback CPU for PC host testing */
            mp_ai_t -= dt;
            if (mp_ai_t <= 0.0f) {
                mp_ai_t = 0.42f;
                if (state == ST_MP_REPEAT) hit = seq[input_idx];
                else hit = sp_rnd(n_pads);
            }
        } else {
            for (int i = 0; i < n_pads; i++)
                if (act->pressed & pads[i].btn) { hit = i; break; }
        }

        if (hit >= 0) {
            if (state == ST_MP_REPEAT) {
                int expected = seq[input_idx];
                if (hit != expected) {
                    mp_fail_turn(hit, expected, "WRONG!");
                    break;
                }
                fire_pad(hit, 0.25f, true, 190);
                input_idx++;
                input_t = D->timeout;
                if (input_idx >= seq_len) {
                    state = ST_MP_EXTEND;
                    input_t = D->timeout;
                    mp_ai_t = 0.48f;
                    spawn_ring(COL_OK, R_OUT * 1.28f);
                    mp_update_banner();
                }
            } else {
                /* Extend sequence by 1 frog and hand turn to rival! */
                if (seq_len < MAX_SEQ)
                    seq[seq_len++] = (uint8_t)hit;
                if (seq_len > completed) completed = seq_len;
                fire_pad(hit, 0.30f, true, 240);
                spawn_ring(pads[hit].bright, R_OUT * 1.32f);
                flash_a = 0.16f;
                flash_col = pads[hit].col;
                state = ST_MP_SWITCH;
                phase_t = 0.55f;
                set_banner(sp_fmt("PASS TO %s!", mp_active == 0 ? "P2" : "P1"), COL_OK);
            }
        } else if (input_t <= 0.0f) {
            mp_fail_turn(-1, state == ST_MP_REPEAT ? seq[input_idx] : -1, "TIME UP!");
        }
        break;
    }

    case ST_MP_SWITCH:
        phase_t -= dt;
        if (phase_t <= 0.0f) {
            mp_active ^= 1;
            input_idx = 0;
            input_t = D->timeout;
            mp_ai_t = 0.55f;
            state = ST_MP_REPEAT;
            mp_update_banner();
        }
        break;

    case ST_MP_ROUND_END:
        phase_t -= dt;
        if (phase_t <= 0.0f) {
            if (mp_winner != 0)
                return false;
            mp_round++;
            mp_begin_round();
        }
        break;
    }
    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    update_common_fx(dt);

    switch (state) {
    case ST_WATCH:                              /* buttons are ignored here */
        phase_t -= dt;
        if (phase_t <= 0) {
            float sc = 1.0f - (float)(seq_len - 1) * 0.032f;
            if (sc < 0.55f) sc = 0.55f;
            float on = D->step_on * sc, gap = D->step_gap * sc;
            if (on < D->min_on) on = D->min_on;
            if (gap < 0.08f) gap = 0.08f;
            if (play_on) {
                play_on = false;
                phase_t = gap;
            } else if (play_idx < seq_len) {
                fire_pad(seq[play_idx], on, false, (unsigned)(on * 900.0f));
                play_idx++;
                play_on = true;
                phase_t = on;
            } else {
                state = ST_INPUT;
                input_idx = 0;
                input_t = D->timeout;
                step_elapsed = 0;
                set_banner(sp_fmt("YOUR TURN - SING %d", seq_len), COL_TURN);
            }
        }
        break;

    case ST_INPUT: {
        step_elapsed += dt;
        input_t -= dt;
        int hit = -1;
        for (int i = 0; i < n_pads; i++)
            if (in->pressed & pads[i].btn) { hit = i; break; }
        if (hit >= 0)
            pad_input(hit);
        else if (input_t <= 0)
            fail(-1, seq[input_idx], "TOO SLOW!");
        break;
    }

    case ST_SUCCESS:
        phase_t -= dt;
        if (phase_t <= 0)
            next_step_and_watch();
        break;

    case ST_FAIL:
        phase_t -= dt;
        if (phase_t <= 0)
            return false;
        break;
    }
    return true;
}

/* ---- the picture ------------------------------------------------------------- */
/* Magical Studio-Ghibli moonlit pond in three moods: twilight dusk, midnight, misty dawn. */
typedef struct {
    px_t water_top, water_bot, shimmer;
    px_t moon, moon_ink, stone;
    px_t pad, pad_hi, pad_dark, reed;
    px_t fly;
} look_t;

static const look_t looks[3] = {
    { RGB(72, 42, 102), RGB(18, 20, 62), RGB(166, 118, 172), RGB(255, 224, 162), RGB(58, 28, 46), RGB(126, 98, 118),
      RGB(48, 134, 84), RGB(104, 188, 118), RGB(24, 78, 56), RGB(18, 14, 34), RGB(255, 234, 108) },
    { RGB(16, 40, 94),  RGB(5, 12, 40),  RGB(84, 136, 208),  RGB(238, 244, 255), RGB(18, 28, 66), RGB(86, 112, 152),
      RGB(34, 122, 84), RGB(88, 178, 124), RGB(16, 70, 56),  RGB(4, 10, 26),  RGB(232, 255, 124) },
    { RGB(12, 62, 58),  RGB(4, 20, 28),  RGB(62, 148, 124),  RGB(214, 255, 198), RGB(10, 46, 38), RGB(68, 118, 102),
      RGB(50, 134, 62), RGB(114, 196, 98), RGB(26, 80, 38),  RGB(2, 14, 14),  RGB(186, 255, 144) },
};
static const look_t *L;

#define FROG_R   63
#define PAD_R    26

static void pad_pos(int i, int ox, int oy, int *x, int *y)
{
    float a0, a1, mid;
    pad_angles(n_pads, i, &a0, &a1, &mid);
    *x = ox + rnd_i(sp_cos(mid) * FROG_R);
    *y = oy + rnd_i(sp_sin(mid) * FROG_R);
}

/* delicate pink/ivory lotus blossom perched on a lily pad */
static void lotus(int x, int y, int r)
{
    const px_t p_out = RGB(246, 132, 176), p_in = RGB(255, 204, 224), gold = RGB(255, 224, 92);
    sp_ellipse(x - r, y, r, r / 2 + 1, p_out);
    sp_ellipse(x + r, y, r, r / 2 + 1, p_out);
    sp_ellipse(x, y - r / 2, r / 2 + 1, r, p_out);
    sp_ellipse(x, y + r / 2, r / 2 + 1, r - 1 > 1 ? r - 1 : 1, p_out);
    sp_disc(x, y, r - 1 > 1 ? r - 1 : 1, p_in);
    sp_disc(x, y, r / 2 > 1 ? r / 2 : 1, SP_WHITE);
    sp_px(x, y, gold);
}

/* richly shaded emerald lily pad with soft water shadow, radial veins & notch */
static void lily_pad(int x, int y, int r, px_t rim, px_t fill, px_t hi, px_t vein, px_t water)
{
    sp_shadow_ellipse(x + 2, y + 3, r + 1, r, 150);
    sp_disc(x, y, r, rim);
    sp_disc(x, y, r - 2, fill);
    /* sunlit upper-left emerald crescent highlight */
    sp_disc(x - r / 5, y - r / 5, r * 2 / 3, sp_mix(fill, hi, 110));
    sp_disc(x + 1, y + 1, r * 2 / 3 - 1, fill);
    /* crisp radial veins */
    sp_line(x, y, x - r * 3 / 4, y - r / 3, vein);
    sp_line(x, y, x - r / 3, y + r * 3 / 4, vein);
    sp_line(x, y, x + r * 3 / 4, y + r / 4, vein);
    sp_line(x, y, x - r / 4, y - r * 3 / 4, vein);
    sp_line(x, y, x + r / 3, y + r * 2 / 3, vein);
    sp_line(x - 1, y - 1, x - r * 2 / 3, y - r / 3, hi);
    /* clean notch exposing dark pond water */
    sp_tri(x + r / 5, y - r / 5, x + r * 5 / 8, y - r - 1, x + r + 1, y - r * 5 / 8, water);
}

/* Clean, charmingly shaded frog with glossy back highlight, catchlights & inflating throat sac */
static void frog(int x, int y, px_t col, px_t light, float sing, bool wrong, int lx, int ly, bool blink)
{
    px_t dark = sp_scale(col, 115), mid = sp_scale(col, 190), hi = sp_mix(col, SP_WHITE, 128);
    bool open = sing > 0.25f;
    if (open) y--;
    sp_shadow_ellipse(x, y + 8, 13, 6, 175);
    /* tucked hind legs */
    sp_ellipse(x - 12, y + 6, 5, 4, dark);
    sp_ellipse(x + 12, y + 6, 5, 4, dark);
    sp_ellipse(x - 12, y + 5, 4, 3, mid);
    sp_ellipse(x + 12, y + 5, 4, 3, mid);
    /* broad sculpted body */
    sp_ellipse(x, y + 2, 13, 10, dark);
    sp_ellipse(x, y + 1, 12, 9, col);
    sp_ellipse(x - 3, y - 2, 6, 3, hi);             /* glossy back highlight */
    /* eye domes */
    sp_disc(x - 7, y - 8, 6, dark);
    sp_disc(x + 7, y - 8, 6, dark);
    sp_disc(x - 7, y - 8, 5, col);
    sp_disc(x + 7, y - 8, 5, col);
    /* rosy cheeks */
    sp_fill(x - 10, y - 1, 3, 2, RGB(255, 146, 176));
    sp_fill(x + 8, y - 1, 3, 2, RGB(255, 146, 176));
    if (open) {
        int r = 5 + (int)(sing * 5.0f);
        sp_disc_add(x, y + 8, r + 3, sp_scale(light, 55));
        sp_disc(x, y + 8, r, dark);                 /* luminous inflated vocal sac */
        sp_disc(x, y + 8, r - 1, light);
        sp_ellipse(x - r / 3, y + 6 - r / 3, r / 2 > 1 ? r / 2 : 1, 2, SP_WHITE);
        sp_ellipse(x, y, 4, 3, RGB(58, 14, 30));    /* open singing mouth */
    } else {
        sp_ellipse(x, y + 6, 7, 5, light);          /* soft cream belly */
        sp_line(x - 7, y, x - 3, y + 2, dark);      /* warm smile */
        sp_line(x - 3, y + 2, x + 3, y + 2, dark);
        sp_line(x + 3, y + 2, x + 7, y, dark);
        sp_fill(x - 7, y + 10, 4, 2, mid);
        sp_fill(x + 4, y + 10, 4, 2, mid);
    }
    for (int s = -1; s <= 1; s += 2) {
        int ex = x + s * 7, ey = y - 9;
        if (wrong) {
            sp_disc(ex, ey, 3, SP_WHITE);
            sp_line(ex - 2, ey - 2, ex + 2, ey + 2, SP_BLACK);
            sp_line(ex - 2, ey + 2, ex + 2, ey - 2, SP_BLACK);
        } else if (blink || sing > 0.7f) {
            sp_disc(ex, ey, 3, mid);
            sp_fill(ex - 3, ey, 7, 1, dark);
        } else {
            sp_disc(ex, ey, 4, SP_WHITE);
            sp_disc(ex + lx, ey + ly, 2, SP_BLACK);
            sp_px(ex + lx - 1, ey + ly - 1, SP_WHITE);  /* crisp white eye catchlight */
        }
    }
}

/* glowing musical eighth-note floating off a singing frog */
static void note(int x, int y, px_t c)
{
    sp_disc_add(x + 1, y - 2, 5, sp_scale(c, 55));
    sp_fill(x, y, 3, 2, c);
    sp_fill(x + 2, y - 6, 1, 6, c);
    sp_fill(x + 3, y - 6, 2, 1, c);
    sp_px(x + 4, y - 5, c);
    sp_px(x, y, SP_WHITE);
}

static void text_ink_c(int font, int cx, int y, const char *s, px_t c)
{
    sp_text_ink(font, cx - sp_text_w(font, s) / 2, y, s, c);
}

static void draw_pond(void)
{
    /* silky deep twilight-to-midnight reflective pond gradient */
    sp_vgrad(0, 0, SP_W, SP_H, L->water_top, L->water_bot);

    /* upper dark reflection: glowing full moon with multi-ring halo & twinkling stars */
    {
        int mx = 194, my = 56;
        sp_disc_add(mx, my, 24, sp_scale(L->moon, 22));
        sp_disc_add(mx, my, 15, sp_scale(L->moon, 40));
        sp_disc(mx, my, 8, sp_mix(L->water_top, L->moon, 195));
        /* twinkling reflected stars across upper pond */
        for (int i = 0; i < 16; i++) {
            uint32_t h = sp_hash((uint32_t)i * 613u + 29u);
            int sx = 14 + (int)(h % 212u), sy = 44 + (int)((h >> 8) % 90u);
            int tw = 70 + (int)(sp_sin(gtime * 2.3f + (float)i * 1.4f) * 65.0f);
            sp_px_add(sx, sy, sp_scale(L->moon, tw));
        }
        /* shimmering horizontal moonlight reflection ripples */
        for (int row = 0; row < 10; row++) {
            int ry = 70 + row * 11;
            int rw = 26 - row * 2 + (int)(sp_sin(gtime * 2.2f + (float)row * 0.9f) * 4.0f);
            int rx = mx - rw / 2 + (int)(sp_sin(gtime * 1.5f + (float)row * 1.3f) * 5.0f);
            if (rw > 4)
                sp_fill_add(rx, ry, rw, 1, sp_scale(L->moon, 64 - row * 4));
        }
    }

    /* subtle horizontal water ripples dancing across the pond */
    for (int i = 0; i < 24; i++) {
        uint32_t h = sp_hash((uint32_t)i * 7919u + 3u);
        if (sp_sin(gtime * (0.9f + (float)(h >> 28) * 0.08f) + (float)(h & 63)) < 0.05f)
            continue;
        int rx = (int)(h >> 8) % 218 + 6, ry = 46 + (int)(h >> 16) % 218;
        int rw = 7 + (int)(h >> 5 & 7);
        sp_fill_add(rx, ry, rw, 1, sp_scale(L->shimmer, 120));
    }

    /* swaying dark silhouettes of pond reeds & cattails framing both sides */
    for (int i = 0; i < 4; i++) {
        int x = 5 + i * 5, sway = (int)(sp_sin(gtime * 1.1f + (float)i * 0.8f) * 2.0f);
        int top = 198 - (i * 29) % 26;
        sp_line(x, SP_H, x + sway, top, L->reed);
        sp_line(x + 1, SP_H, x + sway + 1, top + 6, L->reed);
        if (i & 1) {
            sp_ellipse(x + sway, top - 3, 2, 5, RGB(78, 46, 30));
            sp_line(x + sway, top - 8, x + sway, top - 12, L->reed);
        }
    }
    for (int i = 0; i < 3; i++) {
        int x = SP_W - 6 - i * 5, sway = (int)(sp_sin(gtime * 1.0f + (float)i * 1.2f + 2.0f) * 2.0f);
        int top = 206 - (i * 23) % 24;
        sp_line(x, SP_H, x + sway, top, L->reed);
        if (i == 1) {
            sp_ellipse(x + sway, top - 3, 2, 5, RGB(78, 46, 30));
            sp_line(x + sway, top - 8, x + sway, top - 12, L->reed);
        }
    }

    /* accent corner lily pads with delicate pink/ivory lotus blossoms (keeping moon reflection clear) */
    lily_pad(212, 222, 12, L->pad_dark, L->pad, L->pad_hi, L->pad_dark, sp_mix(L->water_top, L->water_bot, 200));
    lotus(212, 220, 4);
    lily_pad(30, 68, 9, L->pad_dark, L->pad, L->pad_hi, L->pad_dark, sp_mix(L->water_top, L->water_bot, 60));
    lotus(29, 66, 3);
    lily_pad(34, 218, 9, L->pad_dark, L->pad, L->pad_hi, L->pad_dark, sp_mix(L->water_top, L->water_bot, 198));
    lotus(35, 216, 3);
}

static void draw(void)
{
    const int ox = CX + shx, oy = CY + shy;
    L = &looks[mode_i];
    draw_pond();

    /* occasional water-drop rings */
    for (int i = 0; i < MAX_AMB; i++) {
        const amb_t *b = &ambs[i];
        if (b->life <= 0) continue;
        int r = 2 + (int)((1.0f - b->life / 0.24f) * 9.0f);
        sp_circle_add(b->x2, b->y2, r, sp_scale(L->shimmer, 130));
        if (r > 5) sp_circle_add(b->x2, b->y2, r - 4, sp_scale(L->shimmer, 90));
    }

    /* expanding luminous water ripples radiating outward from the singing frog */
    if (arc_t > 0 && arc_pad >= 0) {
        float a = sp_clampf(arc_t / 0.24f, 0, 1);
        int x, y;
        pad_pos(arc_pad, ox, oy, &x, &y);
        px_t c1 = sp_scale(pads[arc_pad].bright, scale_of(0.35f + a * 0.55f));
        px_t c2 = sp_scale(pads[arc_pad].col, scale_of(0.25f + a * 0.45f));
        sp_circle_add(x, y, PAD_R + 3 + (int)((1.0f - a) * 8.0f), c1);
        sp_circle_add(x, y, PAD_R + 9 + (int)((1.0f - a) * 12.0f), c2);
        sp_circle_add(x, y, PAD_R + 15 + (int)((1.0f - a) * 15.0f), sp_scale(c2, 128));
    }

    /* celebration / mistake rings from the center medallion */
    for (int i = 0; i < MAX_RING; i++) {
        const ring_t *r = &rings[i];
        if (r->life <= 0) continue;
        sp_circle_add(ox, oy, (int)r->r, r->col);
        sp_circle_add(ox, oy, (int)r->r + 1, sp_scale(r->col, 160));
    }

    /* the four singers on their shaded emerald lily pads */
    for (int i = 0; i < n_pads; i++) {
        const pad_t *p = &pads[i];
        bool is_fail = (state == ST_FAIL || state == ST_MP_ROUND_END);
        bool wrong = is_fail && wrong_pad == i;
        bool blinking = is_fail && expected_pad == i && ((int)(gtime * 10) & 1) == 0;
        float lit = energy[i];
        if (blinking && lit < 0.95f) lit = 0.95f;
        int x, y;
        pad_pos(i, ox, oy, &x, &y);
        if (lit > 0.05f)
            sp_disc_add(x, y, PAD_R + 5, sp_scale(p->col, scale_of(lit * 0.35f)));
        px_t rim = wrong ? SP_RED : lit > 0.05f ? sp_mix(L->pad_dark, p->bright, scale_of(lit)) : L->pad_dark;
        px_t fill = sp_mix(L->pad, wrong ? SP_RED : p->col, scale_of(wrong ? 0.35f : lit * 0.28f));
        lily_pad(x, y, PAD_R, rim, fill, L->pad_hi, sp_mix(fill, L->pad_dark, 155),
                 sp_mix(L->water_top, L->water_bot, sp_clampi(y, 0, SP_H - 1) * 256 / SP_H));
        uint32_t bl = sp_hash(((uint32_t)(gtime * 5.0f) + 11u) * 2654435761u + (uint32_t)i * 977u) >> 9;
        int lx = x < ox - 9 ? 1 : x > ox + 9 ? -1 : 0, ly = y < oy - 9 ? 1 : y > oy + 9 ? -1 : 0;
        frog(x, y - 3, wrong ? RGB(236, 70, 60) : p->col, wrong ? RGB(255, 190, 180) : p->bright,
             lit, wrong, lx, ly, bl % 23u == 0);
        label(x, y + 19, p->btn, lit > 0.3f ? SP_WHITE : RGB(214, 240, 200));
    }

    /* refined carved stone/cedar center medallion reflecting the moon */
    px_t moon = tint_a > 0.005f ? sp_mix(L->moon, tint_col, scale_of(tint_a * 1.4f)) : L->moon;
    sp_shadow_ellipse(ox + 1, oy + 3, R_CORE + 4, R_CORE + 3, 155);
    sp_disc_add(ox, oy, R_CORE + 7, sp_scale(moon, 32));
    sp_disc(ox, oy, R_CORE + 3, sp_scale(L->stone, 140));
    sp_disc(ox, oy, R_CORE + 2, L->stone);
    sp_circle(ox, oy, R_CORE + 2, sp_mix(L->stone, SP_WHITE, 72));
    sp_disc(ox, oy, R_CORE - 1, moon);
    sp_disc(ox + 11, oy - 14, 3, sp_mix(moon, L->moon_ink, 36));
    sp_disc(ox - 16, oy + 3, 2, sp_mix(moon, L->moon_ink, 36));
    for (int k = 0; k < 2; k++) {
        int w = 9 + k * 5, wy = oy + 19 + k * 4;
        int wx = ox - 12 + k * 9 + (int)(sp_sin(gtime * 1.6f + (float)k * 2.0f) * 4.0f);
        sp_fill(wx, wy, w, 1, sp_mix(moon, L->water_bot, 75));
    }
    if ((state == ST_INPUT && seq_len > 0) || state == ST_MP_REPEAT || state == ST_MP_EXTEND) {
        float tf = sp_clampf(input_t / D->timeout, 0, 1);
        px_t c = tf < 0.3f ? SP_RED : sp_mix(moon, L->moon_ink, 145);
        if (tf > 0.01f) {
            arc(ox, oy, R_CORE - 4, -SP_PI / 2, SP_TAU * tf, c);
            arc(ox, oy, R_CORE - 5, -SP_PI / 2, SP_TAU * tf, c);
        }
        if ((state == ST_INPUT || state == ST_MP_REPEAT) && seq_len > 0) {
            float sf = (float)input_idx / (float)seq_len;
            if (sf > 0) {
                arc(ox, oy, R_CORE + 4, -SP_PI / 2, SP_TAU * sf, COL_OK);
                arc(ox, oy, R_CORE + 5, -SP_PI / 2, SP_TAU * sf, COL_OK);
            }
        }
    }
    const char *main_s, *sub_s;
    px_t mc = L->moon_ink;
    switch (state) {
    case ST_WATCH:   main_s = sp_fmt("%d/%d", play_idx, seq_len); sub_s = "LISTEN"; break;
    case ST_INPUT:   main_s = sp_fmt("%d/%d", input_idx, seq_len); sub_s = "SING"; break;
    case ST_SUCCESS: main_s = "YES!"; sub_s = "IN TUNE"; mc = RGB(16, 110, 50); break;
    case ST_MP_REPEAT: {
        bool mine = (mp_role < 0) ? (mp_active == 0) : (mp_active == mp_role);
        main_s = sp_fmt("%d/%d", input_idx, seq_len);
        sub_s = mine ? "REPEAT" : (mp_active == 0 ? "P1" : "P2");
        break;
    }
    case ST_MP_EXTEND: {
        bool mine = (mp_role < 0) ? (mp_active == 0) : (mp_active == mp_role);
        main_s = "+1";
        sub_s = mine ? "ADD!" : (mp_active == 0 ? "P1" : "P2");
        mc = RGB(16, 110, 50);
        break;
    }
    case ST_MP_SWITCH:
        main_s = mp_active == 0 ? "P2" : "P1";
        sub_s = "NEXT";
        mc = RGB(16, 110, 50);
        break;
    case ST_MP_ROUND_END:
        main_s = mp_active == 0 ? "P2!" : "P1!";
        sub_s = "POINT";
        mc = RGB(190, 20, 40);
        break;
    default:         main_s = "OOPS"; sub_s = "OFF KEY"; mc = RGB(190, 20, 40); break;
    }
    text_ink_c(SP_F_M, ox, oy - 13, main_s, mc);
    text_ink_c(SP_F_S, ox, oy + 4, sub_s, L->moon_ink);

    /* glowing musical notes and droplets radiating off the singer */
    int fx[6], fy[6];
    for (int i = 0; i < n_pads; i++)
        pad_pos(i, ox, oy, &fx[i], &fy[i]);
    for (int i = 0; i < MAX_SPARK; i++) {
        const spark_t *s = &sparks[i];
        if (s->life <= 0) continue;
        int x = ox - CX + (int)s->x, y = oy - CY + (int)s->y;
        bool hidden = false;
        for (int k = 0; k < n_pads; k++)
            if ((x - fx[k]) * (x - fx[k]) + (y - fy[k]) * (y - fy[k]) < 17 * 17)
                hidden = true;
        if (hidden)
            continue;
        if (s->size > 1 && s->life > 0.1f) note(x, y, s->col);
        else sp_fill(x, y, 2, 2, s->col);
    }

    /* golden fireflies with soft additive halos */
    for (int i = 0; i < N_MOTE; i++) {
        const mote_t *m = &motes[i];
        float tw = 0.25f + 0.75f * fabsf(sp_sin(gtime * 2.1f + m->phase));
        int x = (int)(m->x * SP_W), y = (int)(m->y * SP_H);
        sp_disc_add(x, y, m->big ? 5 : 3, sp_scale(L->fly, scale_of(tw * 0.26f)));
        sp_disc_add(x, y, 2, sp_scale(L->fly, scale_of(tw * 0.55f)));
        sp_px(x, y, tw > 0.65f ? SP_WHITE : L->fly);
    }

    if (flash_a > 0.01f)
        sp_fill_add(0, 0, SP_W, SP_H, sp_scale(flash_col, scale_of(flash_a)));

    if (mp_vs) {
        char v1[8], v2[8], v3[8];
        snprintf(v1, sizeof v1, "%d", mp_wins[0]);
        snprintf(v2, sizeof v2, "%d", mp_wins[1]);
        snprintf(v3, sizeof v3, "%d", seq_len);
        sp_hud_row(mp_role == 0 ? "P1*" : "P1", v1,
                   mp_role == 1 ? "P2*" : (mp_role < 0 ? "CPU" : "P2"), v2,
                   "SEQ", v3);
    } else {
        char v1[12], v2[16];
        snprintf(v1, sizeof v1, "%d", completed);
        if (points >= 1000) snprintf(v2, sizeof v2, "%d,%03d", (int)(points / 1000), (int)(points % 1000));
        else snprintf(v2, sizeof v2, "%d", (int)points);
        sp_hud_row("SONG", v1, "SCORE", v2, NULL, NULL);
    }
    sp_banner(SP_W / 2, BANNER_Y, banner, banner_col);
}

static int32_t score(void)
{
    if (mp_vs)
        return mp_role == 1 ? mp_wins[1] : mp_wins[0];
    return completed;
}
static const char *verdict(void)
{
    if (mp_vs) {
        if (mp_role == 0) return mp_winner == 1 ? "YOU WIN!" : "P2 WINS!";
        if (mp_role == 1) return mp_winner == 2 ? "YOU WIN!" : "P1 WINS!";
        return mp_winner == 1 ? "YOU WIN!" : "RIVAL WINS!";
    }
    return "OUT OF TUNE";
}

/* the card in the launcher: magical moonlit lotus pond, choir singing in turn */
static void icon(int cx, int cy, float t)
{
    int m = sp_th.accent == RGB(132, 236, 150) ? 2 : sp_th.accent == RGB(120, 180, 255) ? 1 : 0;
    const look_t *K = &looks[m];
    float beat = t * 2.2f;
    int step = (int)beat;
    float fr = beat - (float)step;
    int singer = (int)(sp_hash((uint32_t)step) & 3);

    int x0 = cx - 94, y0 = cy - 46;
    for (int r = 0; r < 92; r++) {
        int e = r < 5 ? 5 - r : r > 86 ? r - 86 : 0;
        e = e * e / 4;
        sp_fill(x0 + e, y0 + r, 188 - 2 * e, 1, sp_mix(K->water_top, K->water_bot, r * 256 / 91));
    }
    /* glowing full moon + moonlight reflection ripples */
    int mx = cx + 62, my = cy - 28;
    sp_disc_add(mx, my, 20, sp_scale(K->moon, 26));
    sp_disc_add(mx, my, 14, sp_scale(K->moon, 46));
    sp_disc(mx, my, 10, K->moon);
    sp_disc(mx + 4, my - 3, 2, sp_mix(K->moon, K->moon_ink, 40));
    for (int k = 0; k < 4; k++) {
        int rw = 16 - k * 3;
        sp_fill_add(mx - rw / 2 + (int)(sp_sin(t * 2.0f + (float)k) * 2.0f), cy - 12 + k * 5, rw, 1,
                    sp_scale(K->moon, 70 - k * 12));
    }
    /* swaying edge reeds on both sides */
    for (int i = 0; i < 3; i++) {
        int rx = x0 + 5 + i * 4, sw = (int)(sp_sin(t * 1.4f + (float)i) * 1.5f);
        sp_line(rx, y0 + 91, rx + sw, y0 + 56 + i * 6, K->reed);
        int rx2 = x0 + 183 - i * 4;
        sp_line(rx2, y0 + 91, rx2 - sw, y0 + 58 + i * 6, K->reed);
    }
    /* golden fireflies with soft halos */
    for (int i = 0; i < 8; i++) {
        uint32_t h = sp_hash((uint32_t)i * 131u + 7u);
        float tw = 0.3f + 0.7f * fabsf(sp_sin(t * 2.1f + (float)i * 1.7f));
        int fx = cx - 84 + (int)(h % 132u), fy = cy - 40 + (int)((h >> 8) % 34u);
        sp_disc_add(fx, fy, 3, sp_scale(K->fly, scale_of(tw * 0.35f)));
        sp_px(fx, fy, K->fly);
    }
    for (int i = 0; i < 4; i++) {
        float lit = i == singer ? 1.0f - fr : 0;
        int x = cx - 69 + i * 46, y = cy + 20;
        if (lit > 0.1f)
            sp_circle_add(x, y, 22 + (int)(fr * 7.0f), sp_scale(PADS4[i].bright, scale_of(lit * 0.7f)));
        px_t rim = lit > 0.05f ? sp_mix(K->pad_dark, PADS4[i].bright, scale_of(lit)) : K->pad_dark;
        lily_pad(x, y, 20, rim, K->pad, K->pad_hi, K->pad_dark, sp_mix(K->water_top, K->water_bot, 180));
        if (i == 0 || i == 3)
            lotus(x + (i ? 13 : -13), y + 9, 3);
        frog(x, y - 4, PADS4[i].col, PADS4[i].bright, lit, false, 0, 0, false);
        if (lit > 0.15f) {
            int up = (int)(fr * 16.0f);
            note(x + 12, y - 22 - up, PADS4[i].bright);
            if (fr > 0.25f) note(x - 14, y - 16 - up, PADS4[i].col);
        }
    }
}

/* for the start picture: charming shaded emerald frog hopping right with musical note (no sp_th) */
static void mascot(int x, int y, float t)
{
    float hop = fabsf(sp_sin(t * 5.2f));
    int fy = y - 10 - (int)(hop * 12.0f);
    sp_shadow_ellipse(x, y - 1, (int)(12.0f - hop * 3.0f), 3, 165);
    frog(x, fy, RGB(74, 214, 82), RGB(212, 255, 196), hop > 0.65f ? (hop - 0.65f) * 2.5f : 0.0f,
         false, 1, 0, false);
    int ny = fy - 16 - (int)(fmodf(t * 14.0f, 10.0f));
    note(x + 10, ny, RGB(255, 232, 110));
}

#ifdef SP_HOST
/* for the self-playing test: the button to press now, 0 while watching */
uint32_t synapse_bot_button(void);
uint32_t synapse_bot_button(void) { return state == ST_INPUT ? pads[seq[input_idx]].btn : 0; }
int synapse_bot_len(void);
int synapse_bot_len(void) { return seq_len; }
int synapse_bot_pads(void);
int synapse_bot_pads(void) { return n_pads; }
#endif

/* ---- the world -------------------------------------------------------------- */
static const sp_pal_t pal[3] = {    /* dusk, midnight, the green mist before dawn */
    /* accent            bright             bg               bg2 */
    { { 255, 168, 120 }, { 255, 228, 204 }, { 22, 12, 36 },  { 52, 32, 74 } },
    { { 120, 180, 255 }, { 220, 236, 255 }, { 4, 10, 28 },   { 14, 30, 66 } },
    { { 132, 236, 150 }, { 222, 255, 212 }, { 4, 18, 14 },   { 12, 46, 38 } },
};

/* The card's tune: a slow night song in A minor that begins with the four
 * frogs' own notes (e a c e). */
static const sp_song_t song = {
    .bpm = 84, .wave = { SP_WV_TRI, SP_WV_TRI }, .vol = { 9, 7 },
    .ch = {
        "o4 e4 a4 >c4 e4 | d4 c4 <b2 | a4 >c4 e4 a4 | g2 e2 |"
        "f4 e4 d4 c4 | <b4 >c4 d4 <b4 | a4 >c4< b4 g+4 | a2. r4",
        "l4 o3 a >e< a >e< | g >d< g >d< | a >e< a >e< | c g >c< g |"
        "f >c< f >c< | g >d< g >d< | a >c< e g+ | a2. r4",
    },
};

const sp_game_t game_synapse = {
    .name = "FROG CHOIR", .sub = "MOONLIGHT SING-ALONG",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "LISTEN, THEN SING IT BACK", "STICK: POINT AT THE FROG", "EVERY ROUND ADDS ONE NOTE" },
    .unit = " NOTES", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = mascot,
};

const sp_game_t game_synapse_vs = {
    .name = "FROG CHOIR VS", .sub = "2P MEMORY CHORUS DUEL",
    .pal = pal, .ui = SP_UI_ROUND, .song = &song,
    .help = { "REPEAT THE SONG, ADD +1 FROG", "STICK: POINT AT THE FROG", "FIRST TO 2 ROUNDS WINS!" },
    .unit = " WINS", .decimals = 0,
    .start = start, .update = update, .draw = draw, .score = score,
    .verdict = verdict, .icon = icon, .mascot = NULL,
    .modes = { "DUSK", "MIDNIGHT", "DAWN" },
    .start_mp = start_mp, .update_mp = update_mp,
    .mp_only = true,
};
