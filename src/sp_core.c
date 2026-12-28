/* sp_core.c -- the frame around the games: start picture, launcher, the
 * choice of mode, game over, best scores. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "sp.h"

void sp_seed(uint32_t s);

enum { S_BOOT, S_LAUNCHER, S_PLAY, S_OVER };
static int state;
static float t_state;                       /* seconds in this state */
static float t_all;

static int game, mode;                      /* chosen in the launcher */
static const sp_game_t *g;
static sp_in_t in;
static uint32_t before;
static float rep_t;
static float leave_t;                       /* A and B held, in a game */

static int32_t last_score;
static bool new_best;

/* ---- best scores ------------------------------------------------------------ */
#define MAX_GAMES 24
static struct {
    uint32_t magic;
    int32_t best[MAX_GAMES][3];
    uint8_t game, mode, pad[2];
} save;
#define SAVE_MAGIC 0x31575053u              /* "SPW1" */

static void save_load(void)
{
    if (!plat_load(&save, sizeof save) || save.magic != SAVE_MAGIC) {
        memset(&save, 0, sizeof save);
        save.magic = SAVE_MAGIC;
    }
    if (save.game >= sp_game_count) save.game = 0;
    if (save.mode > 2) save.mode = 0;
}

/* ---- memory for the game ---------------------------------------------------- */
static uint8_t arena[96 * 1024] __attribute__((aligned(8)));
static size_t arena_used;

void *sp_alloc(size_t bytes)
{
    bytes = (bytes + 7u) & ~(size_t)7u;
    if (bytes > sizeof arena - arena_used)
        return NULL;
    void *p = arena + arena_used;
    arena_used += bytes;
    memset(p, 0, bytes);
    return p;
}

/* ---- modes ------------------------------------------------------------------ */
static const char *const mode_name[3] = { "NORMAL", "FAST", "EXTREME" };

/* the colours and boxes of a game's world; gm < 0: the frame's own (start picture) */
static void set_world(int gm, int m)
{
    static const sp_pal_t neon[3] = {
        /* accent            bright             bg                 bg2 */
        { { 34, 184, 255 },  { 166, 236, 255 }, { 3, 6, 14 },      { 8, 22, 46 } },
        { { 255, 42, 70 },   { 255, 176, 188 }, { 8, 2, 5 },       { 36, 8, 18 } },
        { { 182, 61, 255 },  { 236, 194, 255 }, { 6, 2, 11 },      { 26, 8, 46 } },
    };
    static const sp_pal_t own = { { 255, 196, 64 }, { 255, 240, 200 }, { 10, 12, 22 }, { 26, 32, 54 } };
    const sp_game_t *w = gm >= 0 ? sp_games[gm] : NULL;
    const sp_pal_t *c = !w ? &own : w->pal ? &w->pal[m] : &neon[m];
    sp_ui = w ? w->ui : SP_UI_ROUND;
    sp_th.accent = RGB(c->accent[0], c->accent[1], c->accent[2]);
    sp_th.bright = RGB(c->bright[0], c->bright[1], c->bright[2]);
    sp_th.bg     = RGB(c->bg[0], c->bg[1], c->bg[2]);
    sp_th.bg2    = RGB(c->bg2[0], c->bg2[1], c->bg2[2]);
    sp_th.dim    = sp_scale(sp_th.accent, 86);
    sp_th.faint  = sp_scale(sp_th.accent, 22);
}
static void set_theme(int m) { set_world(game, m); }

/* the tune of the card that is shown, once one has stayed on it for a moment */
static const sp_song_t *card_song;
static void card_music(void)
{
    const sp_song_t *want = t_state > 0.45f ? sp_games[game]->song : NULL;
    if (want != card_song) {
        card_song = want;
        sp_music_tempo(100);
        sp_music(want);
    }
}

/* 1250 -> "1,250"; with decimals 2: 1234 -> "12.34" */
static const char *number(int32_t v, int decimals)
{
    static char out[24];
    char digits[16];
    int32_t whole = v, frac = 0, div = 1;
    for (int i = 0; i < decimals; i++) div *= 10;
    if (decimals) { whole = v / div; frac = v % div; if (frac < 0) frac = -frac; }
    int n = snprintf(digits, sizeof digits, "%ld", (long)(whole < 0 ? -whole : whole));
    int o = 0;
    if (v < 0) out[o++] = '-';
    for (int i = 0; i < n; i++) {
        out[o++] = digits[i];
        if ((n - 1 - i) % 3 == 0 && i != n - 1)
            out[o++] = ',';
    }
    if (decimals)
        o += snprintf(out + o, sizeof out - (size_t)o, ".%0*ld", decimals, (long)frac);
    out[o] = 0;
    return out;
}

/* ---- going from one state to the next --------------------------------------- */
static void go(int s)
{
    state = s;
    t_state = 0;
}

static void start_game(void)
{
    g = sp_games[game];
    set_theme(mode);
    arena_used = 0;
    sp_snd_flush();
    sp_voice(SP_WV_SQUARE);
    static const int pace[3] = { 100, 108, 116 };
    sp_music_tempo(pace[mode]);
    sp_music(g->song);
    card_song = NULL;
    sp_seed(plat_ms() * 2654435761u + (uint32_t)game);
    leave_t = 0;
    g->start(mode);
    go(S_PLAY);
}

static void game_over(void)
{
    sp_music(NULL);
    last_score = g->score ? g->score() : 0;
    new_best = last_score > save.best[game][mode];
    if (new_best)
        save.best[game][mode] = last_score;
    if (new_best || save.game != game || save.mode != mode) {
        save.game = (uint8_t)game;
        save.mode = (uint8_t)mode;
        plat_save(&save, sizeof save);
    }
    go(S_OVER);
}

/* ---- once per frame --------------------------------------------------------- */
void sp_init(void)
{
    save_load();
    game = save.game;
    mode = save.mode;
    set_world(-1, 0);
    go(S_BOOT);
}

static void read_buttons(uint32_t b, float dt)
{
    in.held = b;
    in.pressed = b & ~before;
    in.released = ~b & before;
    before = b;
    in.dx = (b & SP_RIGHT ? 1 : 0) - (b & SP_LEFT ? 1 : 0);
    in.dy = (b & SP_DOWN ? 1 : 0) - (b & SP_UP ? 1 : 0);
    const uint32_t dirs = SP_UP | SP_DOWN | SP_LEFT | SP_RIGHT;
    in.repeat = in.pressed & dirs;
    if (in.pressed & dirs)
        rep_t = 0.25f;
    else if (b & dirs) {
        rep_t -= dt;
        if (rep_t <= 0) {
            rep_t = 0.11f;
            in.repeat = b & dirs;
        }
    }
}

void sp_tick(uint32_t buttons, float dt)
{
    if (dt < 0.012f) dt = 0.012f;
    if (dt > 0.05f) dt = 0.05f;
    read_buttons(buttons, dt);
    t_state += dt;
    t_all += dt;

    switch (state) {
    case S_BOOT:
        if (t_state > 0.4f && (in.pressed & (SP_B | SP_A | SP_C))) {
            sp_sfx_pick();
            set_theme(mode);
            go(S_LAUNCHER);
        }
        break;

    case S_LAUNCHER:
        sp_voice(SP_WV_SQUARE);
        if (in.repeat & SP_RIGHT) { game = (game + 1) % sp_game_count; set_theme(mode); sp_sfx_ui(); t_state = 0; }
        if (in.repeat & SP_LEFT)  { game = (game + sp_game_count - 1) % sp_game_count; set_theme(mode); sp_sfx_ui(); t_state = 0; }
        card_music();
        if (in.repeat & SP_DOWN)  { mode = (mode + 1) % 3; set_theme(mode); sp_sfx_ui(); }
        if (in.repeat & SP_UP)    { mode = (mode + 2) % 3; set_theme(mode); sp_sfx_ui(); }
        if (in.pressed & SP_A)    { mode = (mode + 1) % 3; set_theme(mode); sp_sfx_ui(); }
        if (in.pressed & (SP_B | SP_C)) {
            sp_sfx_pick();
            start_game();
        }
        break;

    case S_PLAY:
        /* A and B together for a second: back to the launcher */
        if ((in.held & (SP_A | SP_B)) == (SP_A | SP_B)) {
            leave_t += dt;
            if (leave_t > 1.0f) {
                sp_snd_flush();
                sp_music(NULL);
                sp_sfx_ui();
                go(S_LAUNCHER);
                break;
            }
        } else
            leave_t = 0;
        if (!g->update(&in, dt))
            game_over();
        break;

    case S_OVER:
        if (t_state > 0.7f) {
            if (in.pressed & (SP_B | SP_C))
                start_game();
            else if (in.pressed & SP_A) {
                sp_sfx_ui();
                go(S_LAUNCHER);
            }
        }
        break;
    }
}

/* ---- pictures --------------------------------------------------------------- */
static void logo(int cx, int y)
{
    const char *s = "PLAYGROUND";
    int w = sp_text_w(SP_F_L, s);
    /* smooth feathered atmospheric halo */
    for (int k = 0; k < 6; k++)
        sp_ellipse_add(cx, y + 26, 114 - k * 14, 32 - k * 4, RGB(4 + k, 3 + k / 2, 10));
    sp_text_c(SP_F_M, cx, y - 5, "P I C O", sp_th.accent);
    /* golden horizon bar with diamond center */
    sp_fill(cx - 64, y + 14, 55, 1, sp_scale(sp_th.accent, 110));
    sp_fill(cx + 10, y + 14, 55, 1, sp_scale(sp_th.accent, 110));
    sp_fill(cx - 34, y + 14, 25, 1, sp_th.accent);
    sp_fill(cx + 10, y + 14, 25, 1, sp_th.accent);
    sp_fill(cx - 2, y + 13, 5, 3, sp_th.bright);
    sp_px(cx, y + 12, SP_WHITE);
    sp_px(cx, y + 16, SP_WHITE);
    /* hero wordmark */
    sp_text_ink(SP_F_L, cx - w / 2 + 2, y + 23, s, RGB(10, 8, 22));
    sp_text(SP_F_L, cx - w / 2 + 1, y + 22, s, sp_th.accent);
    sp_text(SP_F_L, cx - w / 2, y + 21, s, sp_th.bright);
}

/* The start picture: the name, and under it the figures of the games in a
 * parade from left to right, every one moving in its own way. */
static void draw_boot(void)
{
    const int ground = 196;
    /* deep starry night sky into warm twilight horizon */
    sp_vgrad(0, 0, SP_W, 132, RGB(6, 7, 20), RGB(18, 16, 46));
    sp_vgrad(0, 132, SP_W, ground - 132, RGB(18, 16, 46), RGB(44, 28, 72));
    /* subtle twinkling starfield */
    for (int i = 0; i < 34; i++) {
        uint32_t h = sp_hash((uint32_t)i * 2654435761u + 17u);
        int sx = 12 + (int)(h % (SP_W - 24));
        int sy = 14 + (int)((h >> 9) % (ground - 36));
        int tw = (int)(120 + 115 * sp_sin(t_all * (1.8f + (float)(h & 7) * 0.35f) + (float)i));
        px_t sc = (h & 8) ? RGB(255, 232, 180) : (h & 16) ? RGB(170, 220, 255) : SP_WHITE;
        sp_px_add(sx, sy, sp_scale(sc, tw));
        if ((h & 31) == 0) {
            sp_px_add(sx - 1, sy, sp_scale(sc, tw / 3));
            sp_px_add(sx + 1, sy, sp_scale(sc, tw / 3));
            sp_px_add(sx, sy - 1, sp_scale(sc, tw / 3));
            sp_px_add(sx, sy + 1, sp_scale(sc, tw / 3));
        }
    }
    /* distant skyline silhouettes for depth */
    for (int i = 0; i < 16; i++) {
        uint32_t h = sp_hash((uint32_t)i * 7919u + 3u);
        int bw = 14 + (int)(h % 14u), bh = 10 + (int)((h >> 5) % 24u);
        int bx = i * 16 - (int)fmodf(t_all * 5.0f, 16.0f);
        sp_fill(bx, ground - bh, bw, bh, RGB(18, 18, 42));
    }
    logo(SP_W / 2, 58);

    /* polished promenade stage */
    sp_vgrad(0, ground, SP_W, SP_H - ground, RGB(28, 30, 66), RGB(10, 12, 28));
    sp_fill_add(0, ground - 2, SP_W, 2, RGB(34, 28, 60));
    sp_fill(0, ground, SP_W, 1, RGB(124, 136, 210));
    sp_fill(0, ground + 1, SP_W, 1, RGB(50, 56, 108));
    /* scrolling promenade dashes + subtle depth strip */
    sp_fill(0, ground + 15, SP_W, 1, RGB(32, 36, 74));
    for (int x = -(int)(t_all * 34) % 24; x < SP_W; x += 24)
        sp_fill(x, ground + 7, 10, 2, RGB(64, 72, 130));

    int n = 0, k = 0;
    for (int i = 0; i < sp_game_count; i++)
        n += sp_games[i]->mascot != NULL;
    int step = 5;
    if (n > 1) {
        for (;;) {
            int a = step, b = n;
            while (b) { int r = a % b; a = b; b = r; }
            if (a == 1) break;
            step++;
        }
    }
    const int gap = 64, total = n * gap < SP_W + 80 ? SP_W + 80 : n * gap;
    for (int i = 0; i < sp_game_count; i++) {
        if (!sp_games[i]->mascot)
            continue;
        int x = (int)fmodf((float)(k * step % (n ? n : 1)) * (float)gap + t_all * 34, (float)total) - 40;
        k++;
        if (x > SP_W + 40)
            continue;
        sp_shadow_ellipse(x, ground + 2, 11, 2, 120);
        sp_games[i]->mascot(x, ground, t_all + (float)k * 0.37f);
    }
    int pulse = (int)(170 + 80 * sp_sin(t_all * 4.2f));
    sp_banner(SP_W / 2, 234, "PRESS A OR B", sp_scale(sp_th.bright, pulse));
}

static void draw_launcher(void)
{
    const sp_game_t *c = sp_games[game];
    sp_backdrop(0);

    /* the game's moving picture in its window */
    const int wx = 20, wy = 32, ww = 200, wh = 100;
    sp_fill(wx, wy, ww, wh, sp_scale(sp_th.bg, 150));
    if (c->icon)
        c->icon(wx + ww / 2, wy + wh / 2, t_all);
    /* restore the smooth backdrop outside the window so no flat bars appear */
    for (int y = wy - 4; y < wy + wh + 6; y++) {
        if (y < 0 || y >= SP_H)
            continue;
        int d = y - SP_H / 2;
        if (d < 0) d = -d;
        int t = 256 - d * 256 / (SP_H / 2);
        px_t bgc = sp_mix(sp_th.bg, sp_th.bg2, t * t >> 8);
        if (y < wy || y >= wy + wh) {
            sp_fill(0, y, SP_W, 1, bgc);
        } else {
            sp_fill(0, y, wx, 1, bgc);
            sp_fill(wx + ww, y, SP_W - wx - ww, 1, bgc);
        }
    }
    /* the top line (drawn after clip restore so it is never cut) */
    sp_text(SP_F_S, 34, 15, "PICO PLAYGROUND", sp_th.accent);
    sp_text_r(SP_F_S, SP_W - 34, 15, sp_fmt("%d / %d", game + 1, sp_game_count), sp_mix(sp_th.bright, SP_MUTED, 140));
    sp_fill(34, 27, SP_W - 68, 1, sp_scale(sp_th.accent, 65));
    /* subtle drop shadow under preview frame */
    sp_dim_rect(wx + 3, wy + wh + 2, ww - 2, 3, 130);
    if (sp_ui == SP_UI_NEON) {
        sp_glow_frame(wx, wy, ww, wh, sp_th.accent);
    } else if (sp_ui == SP_UI_ROUND) {
        sp_rrect_frame(wx - 1, wy - 1, ww + 2, wh + 2, 4, sp_th.accent);
        sp_rrect_frame(wx - 2, wy - 2, ww + 4, wh + 4, 5, sp_scale(sp_th.accent, 140));
    } else {
        sp_frame(wx - 1, wy - 1, ww + 2, wh + 2, sp_th.accent);
        sp_frame(wx - 2, wy - 2, ww + 4, wh + 4, sp_scale(sp_th.accent, 110));
        sp_fill(wx - 1, wy - 1, ww + 2, 1, sp_mix(sp_th.accent, SP_WHITE, 70));
    }
    /* arrows: there are more games left and right */
    int ay = wy + wh / 2, k = (int)(1.5f + 1.5f * sp_sin(t_all * 5.0f));
    sp_tri(7 - k, ay + 1, 14 - k, ay - 5, 14 - k, ay + 7, sp_scale(sp_th.bg, 100));
    sp_tri(7 - k, ay, 14 - k, ay - 6, 14 - k, ay + 6, sp_th.bright);
    sp_tri(SP_W - 8 + k, ay + 1, SP_W - 15 + k, ay - 5, SP_W - 15 + k, ay + 7, sp_scale(sp_th.bg, 100));
    sp_tri(SP_W - 8 + k, ay, SP_W - 15 + k, ay - 6, SP_W - 15 + k, ay + 6, sp_th.bright);

    /* name and what it is */
    int w = sp_text_w(SP_F_L, c->name);
    sp_text_ink(SP_F_L, SP_W / 2 - w / 2 + 2, 139, c->name, sp_scale(sp_th.bg, 120));
    sp_text(SP_F_L, SP_W / 2 - w / 2 + 1, 138, c->name, sp_th.dim);
    sp_text(SP_F_L, SP_W / 2 - w / 2, 137, c->name, sp_th.bright);
    sp_text_c(SP_F_S, SP_W / 2, 164, c->sub, sp_mix(sp_th.bright, SP_MUTED, 140));

    /* the three modes */
    static const int tw[3] = { 62, 46, 68 };
    int x = (SP_W - (tw[0] + tw[1] + tw[2] + 12)) / 2;
    for (int m = 0; m < 3; m++) {
        if (m == mode) {
            sp_box_full(x, 182, tw[m], 19, sp_th.accent);
            sp_text_ink(SP_F_S, x + (tw[m] - sp_text_w(SP_F_S, mode_name[m])) / 2 + 2, 185, mode_name[m], sp_th.bg);
        } else {
            sp_box(x, 182, tw[m], 19, sp_th.dim);
            sp_text(SP_F_S, x + (tw[m] - sp_text_w(SP_F_S, mode_name[m])) / 2 + 2, 185, mode_name[m], SP_MUTED);
        }
        x += tw[m] + 6;
    }
    int32_t best = save.best[game][mode];
    if (best > 0)
        sp_text_c(SP_F_M, SP_W / 2, 206, sp_fmt("BEST  %s%s", number(best, c->decimals), c->unit ? c->unit : ""),
                  SP_GOLD);
    else
        sp_text_c(SP_F_M, SP_W / 2, 206, "NO SCORE YET", SP_MUTED);

    /* what the buttons do */
    for (int i = 0; i < 3; i++)
        if (c->help[i])
            sp_text_c(SP_F_S, SP_W / 2, 227 + i * 12, c->help[i], sp_scale(SP_TEXT, 195));
}

static void draw_over(void)
{
    g->draw();
    int fade = (int)(t_state * 500);
    sp_dim(fade > 150 ? 106 : 256 - fade);
    if (t_state < 0.25f)
        return;
    /* NEON leans 34 px (top edge ends at 232), so its text sits right of the box's middle */
    const bool neon = sp_ui == SP_UI_NEON;
    const int w = 190, h = 164, y = 62, x = neon ? 8 : (SP_W - w) / 2;
#define MID(k) (neon ? SP_W / 2 + (k) : SP_W / 2)
    if (!neon)
        sp_dim_rect(x + 4, y + 4, w, h, 110);
    sp_panel(x, y, w, h, sp_th.accent);
    const char *v = g->verdict ? g->verdict() : NULL;
    if (!v) v = "GAME OVER";
    int vw = sp_text_w(SP_F_L, v);
    int font = vw > w - 16 ? SP_F_M : SP_F_L;
    sp_text_c(font, MID(8), y + (font == SP_F_L ? 8 : 14), v, sp_th.bright);
    sp_fill(MID(6) - 66, y + 35, 132, 1, sp_scale(sp_th.accent, 110));

    const char *num = number(last_score, g->decimals);
    const char *unit = g->unit ? g->unit : "";
    int nw = sp_text_w(SP_F_N, num), uw = sp_text_w(SP_F_M, unit);
    int nf = SP_F_N;
    if (nw + uw > w - 20) { nf = SP_F_L; nw = sp_text_w(nf, num); }
    int nx = MID(4) - (nw + uw) / 2;
    sp_text(nf, nx, y + (nf == SP_F_N ? 40 : 46), num, SP_WHITE);
    sp_text(SP_F_M, nx + nw + 1, y + 56, unit, SP_TEXT);

    if (new_best) {
        int gp = (int)(180 + 75 * sp_sin(t_state * 7.0f));
        sp_text_c(SP_F_M, MID(2), y + 84, "NEW RECORD", sp_scale(SP_GOLD, gp));
    } else
        sp_text_c(SP_F_M, MID(2), y + 84,
                  sp_fmt("BEST  %s%s", number(save.best[game][mode], g->decimals), unit), SP_MUTED);
    sp_text_c(SP_F_S, MID(1), y + 104, sp_fmt("%s  -  %s", g->name, mode_name[mode]), sp_mix(sp_th.bright, SP_MUTED, 150));
    sp_fill(MID(0) - 72, y + 118, 144, 1, sp_scale(sp_th.accent, 75));

    int bx = neon ? x : x + 2;
    /* A on the left, B on the right: as the buttons sit on the device */
    sp_box(bx + 12, y + 126, 70, 24, sp_th.dim);
    sp_text(SP_F_M, bx + (neon ? 20 : 18), y + 129, "A  MENU", SP_TEXT);
    sp_box_full(bx + 92, y + 126, 84, 24, sp_th.accent);
    sp_text_ink(SP_F_M, bx + (neon ? 101 : 98), y + 129, "B  RETRY", sp_th.bg);
#undef MID
}

void sp_draw(void)
{
    switch (state) {
    case S_BOOT:     draw_boot(); break;
    case S_LAUNCHER: draw_launcher(); break;
    case S_PLAY:
        g->draw();
        if (leave_t > 0.25f) {              /* leaving: say so, with a bar */
            sp_banner(SP_W / 2, 126, "HOLD TO LEAVE", SP_TEXT);
            sp_bar(70, 152, 100, 4, leave_t, sp_th.accent);
        }
        break;
    case S_OVER:     draw_over(); break;
    }
}

#ifdef SP_HOST
void sp_debug_start(int gm, int md)
{
    game = gm % sp_game_count;
    mode = md % 3;
    void sp_song_check(const sp_song_t *s, const char *name);
    sp_song_check(sp_games[game]->song, sp_games[game]->name);
    start_game();
}
int sp_debug_state(void) { return state; }
int32_t sp_debug_score(void);
int32_t sp_debug_score(void) { return state == S_OVER ? last_score : g && g->score ? g->score() : 0; }
#endif
