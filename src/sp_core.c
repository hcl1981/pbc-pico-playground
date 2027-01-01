/* sp_core.c -- the frame around the games: start picture, launcher, the
 * choice of mode, game over, best scores. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "sp.h"
#include "sp_link.h"

void sp_seed(uint32_t s);

enum { S_BOOT, S_LAUNCHER, S_MP_LAUNCHER, S_LOBBY, S_PLAY, S_OVER };
static int state;
static float t_state;                       /* seconds in this state */
static float t_all;

static int game, mode;                      /* chosen in main launcher (game == sp_game_count -> 2P USB HUB) */
static int mp_game, mp_mode;                /* chosen in 2P USB LINK sub-launcher */
static bool in_mp_cat;                      /* true while inside 2P USB LINK section */
static const sp_game_t *g;
typedef struct {
    sp_in_t st;
    uint32_t before;
    float rep_t;
} pad_t;
static pad_t pad_loc, pad_p1, pad_p2;
#define in (pad_loc.st)
static float leave_t;                       /* A and B held, in a game */
static float link_lost_t;                   /* brief notice if USB cable disconnected */
static int mp_role;                         /* -1 = solo/1P, 0 = HOST(P1), 1 = JOIN(P2) */

static int32_t last_score;
static bool new_best;

/* ---- best scores ------------------------------------------------------------ */
#define MAX_GAMES 32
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
static const char *mode_label(const sp_game_t *c, int m)
{
    return (c && c->modes[m]) ? c->modes[m] : mode_name[m];
}

static int main_count(void) { return sp_game_count + (sp_mp_game_count > 0 ? 1 : 0); }
static bool on_mp_hub(void) { return !in_mp_cat && sp_mp_game_count > 0 && game == sp_game_count; }
static const sp_game_t *active_card(void)
{
    if (in_mp_cat && sp_mp_game_count > 0)
        return sp_mp_games[mp_game % sp_mp_game_count];
    if (game < sp_game_count)
        return sp_games[game];
    return NULL;
}
static int active_mode(void) { return in_mp_cat ? mp_mode : mode; }

/* the colours and boxes of a game's world; w == NULL: frame's own / 2P hub */
static void set_world_game(const sp_game_t *w, int m)
{
    static const sp_pal_t neon[3] = {
        /* accent            bright             bg                 bg2 */
        { { 34, 184, 255 },  { 166, 236, 255 }, { 3, 6, 14 },      { 8, 22, 46 } },
        { { 255, 42, 70 },   { 255, 176, 188 }, { 8, 2, 5 },       { 36, 8, 18 } },
        { { 182, 61, 255 },  { 236, 194, 255 }, { 6, 2, 11 },      { 26, 8, 46 } },
    };
    static const sp_pal_t own = { { 255, 196, 64 }, { 255, 240, 200 }, { 10, 12, 26 }, { 26, 32, 62 } };
    const sp_pal_t *c = !w ? &own : w->pal ? &w->pal[m] : &neon[m];
    sp_ui = w ? w->ui : SP_UI_ROUND;
    sp_th.accent = RGB(c->accent[0], c->accent[1], c->accent[2]);
    sp_th.bright = RGB(c->bright[0], c->bright[1], c->bright[2]);
    sp_th.bg     = RGB(c->bg[0], c->bg[1], c->bg[2]);
    sp_th.bg2    = RGB(c->bg2[0], c->bg2[1], c->bg2[2]);
    sp_th.dim    = sp_scale(sp_th.accent, 86);
    sp_th.faint  = sp_scale(sp_th.accent, 22);
}
static void set_world(int gm, int m) { set_world_game(gm >= 0 && gm < sp_game_count ? sp_games[gm] : NULL, m); }
static void set_theme(int m) { set_world_game(active_card(), m); }

/* the tune of the card that is shown, once one has stayed on it for a moment */
static const sp_song_t *card_song;
static void card_music(void)
{
    const sp_game_t *c = active_card();
    const sp_song_t *want = (t_state > 0.45f && c) ? c->song : NULL;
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

static void start_game_with(int role, uint32_t seed)
{
    g = active_card();
    if (!g) return;
    int m = active_mode();
    mp_role = role;
    set_world_game(g, m);
    arena_used = 0;
    sp_snd_flush();
    sp_voice(SP_WV_SQUARE);
    static const int pace[3] = { 100, 108, 116 };
    sp_music_tempo(g->start_mp ? 100 : pace[m]);
    sp_music(g->song);
    card_song = NULL;
    sp_seed(seed);
    leave_t = 0;
    memset(&pad_p1, 0, sizeof pad_p1);
    memset(&pad_p2, 0, sizeof pad_p2);
    if (g->start_mp)
        g->start_mp(m, role, seed);
    else
        g->start(m);
    go(S_PLAY);
}

static void start_game(void)
{
    sp_link_bg_stop();
    int idx = in_mp_cat ? (sp_game_count + mp_game) : game;
    start_game_with(-1, plat_ms() * 2654435761u + (uint32_t)idx);
}

static void start_lobby(void)
{
    mp_role = -1;                           /* decided automatically during USB-C handshake */
    uint8_t idx = (uint8_t)(in_mp_cat ? mp_game : game);
    uint8_t md  = (uint8_t)active_mode();
    sp_link_cfg_t cfg = {
        .game = idx,
        .mode = md,
        .seed = (plat_ms() ^ (plat_ms() << 13) ^ ((uint32_t)idx * 2654435761u)) | 1u,
    };
    sp_music(NULL);
    card_song = NULL;
    sp_link_offer(&cfg);
    go(S_LOBBY);
}

static bool poll_bg_link_autolaunch(void)
{
    if (sp_mp_game_count <= 0)
        return false;
    /* Always listen in the background across main menu, 2P menu, lobby, and
     * game-over (NOT on S_BOOT so USB Autoflash / picotool works without BOOT
     * whenever the PicoBoy is plugged into a PC!). */
    if (!sp_link_bg_active())
        sp_link_bg_start();
    sp_link_cfg_t agreed;
    bool is_master = false;
    if (sp_link_take_ready(&agreed, &is_master)) {
        if (agreed.game < (uint8_t)sp_mp_game_count) {
            in_mp_cat = true;
            mp_game = agreed.game;
            mp_mode = agreed.mode % 3;
            sp_sfx_win();
            start_game_with(is_master ? 0 : 1, agreed.seed);
            return true;
        }
        sp_link_end();
        link_lost_t = 2.4f;
    }
    return false;
}

static void game_over(void)
{
    sp_music(NULL);
    if (mp_role >= 0)
        sp_link_end();
    last_score = g->score ? g->score() : 0;
    if (mp_role < 0 && !in_mp_cat && game < sp_game_count) {
        new_best = last_score > save.best[game][mode];
        if (new_best)
            save.best[game][mode] = last_score;
        if (new_best || save.game != game || save.mode != mode) {
            save.game = (uint8_t)game;
            save.mode = (uint8_t)mode;
            plat_save(&save, sizeof save);
        }
    } else {
        new_best = false;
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

static void read_pad(pad_t *p, uint32_t b, float dt)
{
    p->st.held = b;
    p->st.pressed = b & ~p->before;
    p->st.released = ~b & p->before;
    p->before = b;
    p->st.dx = (b & SP_RIGHT ? 1 : 0) - (b & SP_LEFT ? 1 : 0);
    p->st.dy = (b & SP_DOWN ? 1 : 0) - (b & SP_UP ? 1 : 0);
    const uint32_t dirs = SP_UP | SP_DOWN | SP_LEFT | SP_RIGHT;
    p->st.repeat = p->st.pressed & dirs;
    if (p->st.pressed & dirs)
        p->rep_t = 0.25f;
    else if (b & dirs) {
        p->rep_t -= dt;
        if (p->rep_t <= 0) {
            p->rep_t = 0.11f;
            p->st.repeat = b & dirs;
        }
    }
}

void sp_tick(uint32_t buttons, float dt)
{
    if (dt < 0.012f) dt = 0.012f;
    if (dt > 0.05f) dt = 0.05f;
    read_pad(&pad_loc, buttons, dt);
    t_state += dt;
    t_all += dt;
    if (link_lost_t > 0) link_lost_t -= dt;

    /* While outside the start screen and active gameplay, listen in background
     * for a linked PicoBoy launching a 2P game. Keeping S_BOOT free of usblink
     * guarantees USB Autoflash (picotool load -f) works without the BOOT button! */
    if (state != S_BOOT && state != S_PLAY && poll_bg_link_autolaunch())
        return;

    switch (state) {
    case S_BOOT:
        if (t_state > 0.4f && (in.pressed & (SP_B | SP_A | SP_C))) {
            sp_sfx_pick();
            set_theme(mode);
            go(S_LAUNCHER);
        }
        break;

    case S_LAUNCHER: {
        int mc = main_count();
        sp_voice(SP_WV_SQUARE);
        if (in.repeat & SP_RIGHT) { game = (game + 1) % mc; set_theme(mode); sp_sfx_ui(); t_state = 0; }
        if (in.repeat & SP_LEFT)  { game = (game + mc - 1) % mc; set_theme(mode); sp_sfx_ui(); t_state = 0; }
        card_music();
        if (!on_mp_hub()) {
            if (in.repeat & SP_DOWN)  { mode = (mode + 1) % 3; set_theme(mode); sp_sfx_ui(); }
            if (in.repeat & SP_UP)    { mode = (mode + 2) % 3; set_theme(mode); sp_sfx_ui(); }
            if (in.pressed & SP_A)    { mode = (mode + 1) % 3; set_theme(mode); sp_sfx_ui(); }
        }
        if (in.pressed & (SP_B | SP_C)) {
            sp_sfx_pick();
            if (on_mp_hub()) {
                in_mp_cat = true;
                set_theme(mp_mode);
                go(S_MP_LAUNCHER);
            } else {
                start_game();
            }
        }
        break;
    }

    case S_MP_LAUNCHER:
        sp_voice(SP_WV_SQUARE);
        if (in.repeat & SP_RIGHT) { mp_game = (mp_game + 1) % sp_mp_game_count; set_theme(mp_mode); sp_sfx_ui(); t_state = 0; }
        if (in.repeat & SP_LEFT)  { mp_game = (mp_game + sp_mp_game_count - 1) % sp_mp_game_count; set_theme(mp_mode); sp_sfx_ui(); t_state = 0; }
        card_music();
        if (in.repeat & SP_DOWN)  { mp_mode = (mp_mode + 1) % 3; set_theme(mp_mode); sp_sfx_ui(); }
        if (in.repeat & SP_UP)    { mp_mode = (mp_mode + 2) % 3; set_theme(mp_mode); sp_sfx_ui(); }
        if (in.pressed & SP_A) {
            in_mp_cat = false;
            sp_sfx_ui();
            set_theme(mode);
            go(S_LAUNCHER);
        } else if (in.pressed & (SP_B | SP_C)) {
            sp_sfx_pick();
            start_lobby();
        }
        break;

    case S_LOBBY:
        if (in.pressed & SP_A) {
            sp_link_offer_cancel();
            sp_sfx_ui();
            go(in_mp_cat ? S_MP_LAUNCHER : S_LAUNCHER);
        }
        break;

    case S_PLAY:
        /* A and B together for a second: back to the launcher */
        if ((in.held & (SP_A | SP_B)) == (SP_A | SP_B)) {
            leave_t += dt;
            if (leave_t > 1.0f) {
                sp_snd_flush();
                sp_music(NULL);
                if (mp_role >= 0) sp_link_end();
                sp_sfx_ui();
                go(in_mp_cat ? S_MP_LAUNCHER : S_LAUNCHER);
                break;
            }
        } else
            leave_t = 0;

        if (mp_role >= 0 && g->update_mp) {
            uint16_t rem = 0;
            if (!sp_link_step((uint16_t)(buttons & 0xFFFFu), &rem)) {
                sp_snd_flush();
                sp_music(NULL);
                sp_link_end();
                sp_sfx_bad();
                link_lost_t = 2.6f;
                go(in_mp_cat ? S_MP_LAUNCHER : S_LAUNCHER);
                break;
            }
            const float fdt = 1.0f / 60.0f;
            uint32_t b1 = mp_role == 0 ? buttons : (uint32_t)rem;
            uint32_t b2 = mp_role == 0 ? (uint32_t)rem : buttons;
            read_pad(&pad_p1, b1, fdt);
            read_pad(&pad_p2, b2, fdt);
            if (!g->update_mp(&pad_p1.st, &pad_p2.st, fdt))
                game_over();
        } else if (g->update_mp) {
            static const sp_in_t empty_in;
            if (!g->update_mp(&in, &empty_in, dt))
                game_over();
        } else {
            if (!g->update(&in, dt))
                game_over();
        }
        break;

    case S_OVER:
        if (t_state > 0.7f) {
            if (in.pressed & (SP_B | SP_C)) {
                if (mp_role >= 0) start_lobby();
                else start_game();
            } else if (in.pressed & SP_A) {
                sp_sfx_ui();
                set_theme(active_mode());
                go(in_mp_cat ? S_MP_LAUNCHER : S_LAUNCHER);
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
    for (int i = 0; i < sp_mp_game_count; i++)
        n += sp_mp_games[i] && sp_mp_games[i]->mascot != NULL;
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
    for (int pass = 0; pass < 2; pass++) {
        int cnt = pass == 0 ? sp_game_count : sp_mp_game_count;
        for (int i = 0; i < cnt; i++) {
            const sp_game_t *gm = pass == 0 ? sp_games[i] : sp_mp_games[i];
            if (!gm || !gm->mascot)
                continue;
            int x = (int)fmodf((float)(k * step % (n ? n : 1)) * (float)gap + t_all * 34, (float)total) - 40;
            k++;
            if (x > SP_W + 40)
                continue;
            sp_shadow_ellipse(x, ground + 2, 11, 2, 120);
            gm->mascot(x, ground, t_all + (float)k * 0.37f);
        }
    }
    int pulse = (int)(170 + 80 * sp_sin(t_all * 4.2f));
    sp_banner(SP_W / 2, 234, "PRESS A OR B", sp_scale(sp_th.bright, pulse));
}

/* animated preview for the dedicated "2P USB LINK" main-menu category card:
 * split emerald/sapphire vs crimson/gold duel crest with crossed blades & golden VS shield */
static void draw_mp_hub_icon(int cx, int cy, float t)
{
    const int x0 = cx - 100, y0 = cy - 50, w = 200, h = 100;

    /* Split diagonal arena backdrop: left sapphire/teal, right burgundy/crimson */
    sp_vgrad(x0, y0, w, h, RGB(10, 26, 48), RGB(8, 16, 32));
    int16_t rpoly[8] = {
        (int16_t)(cx + 16), (int16_t)y0,
        (int16_t)(x0 + w),  (int16_t)y0,
        (int16_t)(x0 + w),  (int16_t)(y0 + h),
        (int16_t)(cx - 16), (int16_t)(y0 + h),
    };
    sp_poly_fill(rpoly, 4, RGB(46, 12, 30));
    /* Warm lower glow on right half & cool teal glow on left half */
    sp_disc_add(cx - 56, cy + 4, 38, RGB(10, 48, 66));
    sp_disc_add(cx + 56, cy - 4, 38, RGB(68, 18, 34));

    /* Subtle expanding arena shockwave rings from center */
    for (int k = 0; k < 2; k++) {
        float u = fmodf(t * 0.45f + (float)k * 0.5f, 1.0f);
        int rr = 18 + (int)(u * 56.0f);
        int alpha = (int)((1.0f - u) * 115.0f);
        sp_circle_add(cx, cy, rr, sp_scale(SP_GOLD, alpha));
    }

    /* Glowing diagonal clash seam with flickering energy bolt */
    sp_line_add(cx + 16, y0, cx - 16, y0 + h - 1, RGB(96, 72, 24));
    sp_bolt(cx + 14, y0 + 2, cx - 14, y0 + h - 3, 5, (uint32_t)(t * 10.0f), sp_scale(SP_GOLD, 180));

    /* Left & right rival emblem medallions (P1 Cyan Crown & P2 Crimson Crown) */
    for (int s = 0; s < 2; s++) {
        int mx = s ? (cx + 62) : (cx - 62);
        int my = cy + (int)(sp_sin(t * 2.4f + (float)s * SP_PI) * 2.5f);
        px_t c_main = s ? RGB(246, 68, 108) : RGB(44, 218, 246);
        px_t c_dark = s ? RGB(92, 18, 38)   : RGB(14, 62, 86);
        px_t c_hi   = s ? RGB(255, 174, 194): RGB(166, 248, 255);

        /* Soft radial aura */
        sp_disc_add(mx, my, 21, sp_scale(c_main, 65));
        /* Ornate circular crest */
        sp_disc(mx, my + 2, 17, RGB(6, 8, 16));
        sp_disc(mx, my, 17, sp_scale(c_main, 165));
        sp_disc(mx, my, 15, c_dark);
        sp_circle(mx, my, 16, c_main);
        sp_circle(mx, my, 13, sp_scale(c_hi, 110));
        /* Tiny golden 3-point crown atop medallion */
        int16_t cr[10] = {
            (int16_t)(mx - 7), (int16_t)(my - 15),
            (int16_t)(mx - 8), (int16_t)(my - 21),
            (int16_t)(mx - 3), (int16_t)(my - 18),
            (int16_t)mx,       (int16_t)(my - 23),
            (int16_t)(mx + 3), (int16_t)(my - 18),
        };
        sp_tri(cr[0], cr[1], cr[2], cr[3], cr[4], cr[5], SP_GOLD);
        sp_tri(cr[4], cr[5], cr[6], cr[7], cr[8], cr[9], SP_GOLD);
        sp_tri(mx + 3, my - 18, mx + 8, my - 21, mx + 7, my - 15, SP_GOLD);
        sp_fill(mx - 7, my - 16, 15, 2, RGB(214, 154, 34));
        /* Crisp P1 / P2 label inside medallion */
        sp_text_c(SP_F_M, mx, my - 6, s ? "P2" : "P1", SP_WHITE);
    }

    /* Crossed golden duel blades behind center shield */
    for (int d = -1; d <= 1; d += 2) {
        int bx0 = cx - d * 32, by0 = cy + 28;
        int bx1 = cx + d * 34, by1 = cy - 30;
        /* Blade glow & steel edge */
        sp_line_add(bx0, by0, bx1, by1, sp_scale(SP_GOLD, 100));
        sp_line(bx0, by0, bx1, by1, RGB(224, 232, 246));
        sp_line(bx0 + d, by0, bx1 + d, by1, RGB(144, 158, 184));
        /* Golden crossguard & hilt */
        int gx = cx - d * 21, gy = cy + 18;
        sp_line(gx - 5, gy - d * 5, gx + 5, gy + d * 5, SP_GOLD);
        sp_line(gx - 4, gy - d * 4, gx + 4, gy + d * 4, RGB(255, 236, 156));
        sp_disc(bx0 - d * 2, by0 + 2, 3, SP_GOLD);
    }

    /* Center ornate golden hexagonal VS heraldic shield */
    int16_t sh_out[12] = {
        (int16_t)cx,        (int16_t)(cy - 26),
        (int16_t)(cx + 22), (int16_t)(cy - 17),
        (int16_t)(cx + 20), (int16_t)(cy + 8),
        (int16_t)cx,        (int16_t)(cy + 27),
        (int16_t)(cx - 20), (int16_t)(cy + 8),
        (int16_t)(cx - 22), (int16_t)(cy - 17),
    };
    int16_t sh_in[12] = {
        (int16_t)cx,        (int16_t)(cy - 22),
        (int16_t)(cx + 18), (int16_t)(cy - 14),
        (int16_t)(cx + 16), (int16_t)(cy + 6),
        (int16_t)cx,        (int16_t)(cy + 22),
        (int16_t)(cx - 16), (int16_t)(cy + 6),
        (int16_t)(cx - 18), (int16_t)(cy - 14),
    };
    /* Drop shadow & warm golden aura */
    sp_disc_add(cx, cy, 29, RGB(72, 48, 12));
    sp_poly_fill(sh_out, 6, RGB(218, 158, 34));
    sp_poly_fill(sh_in, 6, RGB(18, 22, 44));
    /* Left/right split sheen inside shield */
    sp_tri(cx, cy - 20, cx - 16, cy - 13, cx - 14, cy + 5, RGB(16, 44, 68));
    sp_tri(cx, cy - 20, cx + 16, cy - 13, cx + 14, cy + 5, RGB(64, 18, 38));
    sp_poly(sh_out, 6, RGB(255, 228, 126));
    sp_poly(sh_in, 6, RGB(168, 114, 24));

    /* Sculpted VS lettering inside shield */
    int gp = 210 + (int)(45.0f * sp_sin(t * 4.5f));
    sp_text_c(SP_F_L, cx + 1, cy - 10, "VS", RGB(10, 12, 22));
    sp_text_c(SP_F_L, cx, cy - 11, "VS", sp_scale(SP_GOLD, gp));

    /* Drifting golden sparkles */
    for (int i = 0; i < 8; i++) {
        float phase = fmodf(t * (0.42f + (float)(i % 3) * 0.14f) + (float)i * 0.37f, 1.0f);
        int sx = x0 + 14 + ((i * 29) % (w - 28)) + (int)(sp_sin(t * 2.0f + (float)i) * 4.0f);
        int sy = y0 + h - 8 - (int)(phase * (float)(h - 16));
        int br = (int)(sp_sin(phase * SP_PI) * 230.0f);
        px_t sc = (i & 1) ? SP_GOLD : (sx < cx ? RGB(100, 240, 255) : RGB(255, 130, 164));
        sp_px_add(sx, sy, sp_scale(sc, br));
        if (br > 150) {
            sp_px_add(sx - 1, sy, sp_scale(sc, br / 2));
            sp_px_add(sx + 1, sy, sp_scale(sc, br / 2));
            sp_px_add(sx, sy - 1, sp_scale(sc, br / 2));
            sp_px_add(sx, sy + 1, sp_scale(sc, br / 2));
        }
    }
}

static void draw_launcher(void)
{
    const bool hub = on_mp_hub();
    const sp_game_t *c = active_card();
    int cur_idx = in_mp_cat ? mp_game : game;
    int cur_tot = in_mp_cat ? sp_mp_game_count : main_count();
    int cur_md  = active_mode();
    sp_backdrop(0);

    /* the game's moving picture in its window */
    const int wx = 20, wy = 32, ww = 200, wh = 100;
    sp_fill(wx, wy, ww, wh, sp_scale(sp_th.bg, 150));
    if (hub)
        draw_mp_hub_icon(wx + ww / 2, wy + wh / 2, t_all);
    else if (c && c->icon)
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
    sp_text(SP_F_S, 34, 15, in_mp_cat ? "2P USB LINK" : "PICO PLAYGROUND",
            in_mp_cat ? SP_GOLD : sp_th.accent);
    sp_text_r(SP_F_S, SP_W - 34, 15, sp_fmt("%d / %d", cur_idx + 1, cur_tot), sp_mix(sp_th.bright, SP_MUTED, 140));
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
    /* subtle live link badge inside 2P sub-launcher (and on 2P HUB card when partner connected) */
    if ((!hub && c && c->start_mp) || (hub && sp_link_partner_seen())) {
        bool linked = sp_link_partner_seen();
        const char *tag = linked ? "LINKED" : "2P USB";
        px_t col = linked ? SP_GREEN : SP_GOLD;
        int bw = sp_text_w(SP_F_S, tag) + 10;
        int bx = wx + ww - bw - 4, by = wy + 4;
        sp_rrect(bx, by, bw, 13, 4, sp_scale(sp_th.bg, 195));
        sp_rrect_frame(bx, by, bw, 13, 4, col);
        sp_text(SP_F_S, bx + 5, by + 2, tag, col);
    }
    /* arrows: there are more games left and right */
    int ay = wy + wh / 2, k = (int)(1.5f + 1.5f * sp_sin(t_all * 5.0f));
    sp_tri(7 - k, ay + 1, 14 - k, ay - 5, 14 - k, ay + 7, sp_scale(sp_th.bg, 100));
    sp_tri(7 - k, ay, 14 - k, ay - 6, 14 - k, ay + 6, sp_th.bright);
    sp_tri(SP_W - 8 + k, ay + 1, SP_W - 15 + k, ay - 5, SP_W - 15 + k, ay + 7, sp_scale(sp_th.bg, 100));
    sp_tri(SP_W - 8 + k, ay, SP_W - 15 + k, ay - 6, SP_W - 15 + k, ay + 6, sp_th.bright);

    if (hub) {
        const char *nm = "2P USB LINK";
        int w = sp_text_w(SP_F_L, nm);
        sp_text_ink(SP_F_L, SP_W / 2 - w / 2 + 2, 139, nm, sp_scale(sp_th.bg, 120));
        sp_text(SP_F_L, SP_W / 2 - w / 2 + 1, 138, nm, sp_th.dim);
        sp_text(SP_F_L, SP_W / 2 - w / 2, 137, nm, sp_th.bright);
        sp_text_c(SP_F_S, SP_W / 2, 164, sp_fmt("%d HEAD-TO-HEAD DUEL GAMES", sp_mp_game_count),
                  sp_mix(sp_th.bright, SP_MUTED, 140));
        sp_box_full(SP_W / 2 - 74, 182, 148, 21, sp_th.accent);
        sp_text_ink(SP_F_S, SP_W / 2 - sp_text_w(SP_F_S, "B: ENTER 2P ARENA") / 2, 187, "B: ENTER 2P ARENA", sp_th.bg);
        sp_text_c(SP_F_S, SP_W / 2, 214,
                  sp_link_partner_seen() ? "2ND PICOBOY LINKED!" : "CONNECT 2 PICOBOYS VIA USB-C",
                  sp_link_partner_seen() ? SP_GREEN : SP_GOLD);
        sp_text_c(SP_F_S, SP_W / 2, 229, "TRON - STOMP - BOMBS - RALLY - TANKS", sp_scale(SP_TEXT, 195));
        sp_text_c(SP_F_S, SP_W / 2, 243, "CHESS - PUCK - DUEL - QUAD - MORE", SP_MUTED);
        if (link_lost_t > 0)
            sp_banner(SP_W / 2, 74, "USB LINK LOST", SP_RED);
        return;
    }

    /* name and what it is */
    int w = sp_text_w(SP_F_L, c->name);
    sp_text_ink(SP_F_L, SP_W / 2 - w / 2 + 2, 139, c->name, sp_scale(sp_th.bg, 120));
    sp_text(SP_F_L, SP_W / 2 - w / 2 + 1, 138, c->name, sp_th.dim);
    sp_text(SP_F_L, SP_W / 2 - w / 2, 137, c->name, sp_th.bright);
    sp_text_c(SP_F_S, SP_W / 2, 164, c->sub, sp_mix(sp_th.bright, SP_MUTED, 140));

    /* the three modes / arenas */
    int tw[3], sum = 12;
    for (int m = 0; m < 3; m++) {
        tw[m] = sp_text_w(SP_F_S, mode_label(c, m)) + 16;
        if (tw[m] < 46) tw[m] = 46;
        if (tw[m] > 68) tw[m] = 68;
        sum += tw[m];
    }
    int x = (SP_W - sum) / 2;
    for (int m = 0; m < 3; m++) {
        const char *ml = mode_label(c, m);
        int ox = sp_ui == SP_UI_NEON ? 2 : 0;
        if (m == cur_md) {
            sp_box_full(x, 182, tw[m], 19, sp_th.accent);
            sp_text_ink(SP_F_S, x + (tw[m] - sp_text_w(SP_F_S, ml)) / 2 + ox, 185, ml, sp_th.bg);
        } else {
            sp_box(x, 182, tw[m], 19, sp_th.dim);
            sp_text(SP_F_S, x + (tw[m] - sp_text_w(SP_F_S, ml)) / 2 + ox, 185, ml, SP_MUTED);
        }
        x += tw[m] + 6;
    }
    if (in_mp_cat) {
        sp_text_c(SP_F_S, SP_W / 2, 208, "B: START 2P DUEL   A: MAIN MENU", SP_GOLD);
    } else {
        int32_t best = save.best[game][mode];
        if (best > 0)
            sp_text_c(SP_F_M, SP_W / 2, 206, sp_fmt("BEST  %s%s", number(best, c->decimals), c->unit ? c->unit : ""),
                      SP_GOLD);
        else
            sp_text_c(SP_F_M, SP_W / 2, 206, "NO SCORE YET", SP_MUTED);
    }

    /* what the buttons do */
    for (int i = 0; i < 3; i++)
        if (c->help[i])
            sp_text_c(SP_F_S, SP_W / 2, 227 + i * 12, c->help[i], sp_scale(SP_TEXT, 195));

    if (link_lost_t > 0)
        sp_banner(SP_W / 2, 74, "USB LINK LOST", SP_RED);
}

static void draw_lobby(void)
{
    sp_backdrop(0);
    const sp_game_t *c = active_card();
    sp_text_c(SP_F_L, SP_W / 2, 34, "USB-C LINK", sp_th.bright);
    sp_text_c(SP_F_S, SP_W / 2, 62, sp_fmt("%s  -  %s", c->name, mode_label(c, active_mode())), SP_GOLD);

    /* animated symmetric P1 <-> P2 link nodes (auto-launches on paired PicoBoy) */
    int ly = 118;
    for (int s = 0; s < 2; s++) {
        int nx = s ? 174 : 66;
        int pr = 23 + (int)(3.0f * sp_sin(t_all * 4.2f + (float)s * SP_PI));
        sp_circle_add(nx, ly, pr, sp_scale(sp_th.accent, 95));
        sp_disc_add(nx, ly, 21, sp_scale(sp_th.accent, 55));
        sp_disc(nx, ly, 19, sp_th.bg2);
        sp_circle(nx, ly, 19, sp_th.accent);
        sp_circle(nx, ly, 16, sp_scale(sp_th.accent, 115));
        sp_text_c(SP_F_M, nx, ly - 6, s ? "P2" : "P1", SP_WHITE);
    }
    /* glowing link bar + bidirectional bouncing signal pulse */
    sp_fill(86, ly - 1, 68, 3, sp_th.dim);
    sp_fill_add(86, ly, 68, 1, sp_scale(sp_th.accent, 100));
    float wave = 0.5f - 0.5f * sp_cos(t_all * 3.8f);
    int px_ = 90 + (int)(wave * 60.0f);
    sp_disc_add(px_, ly, 6, sp_scale(SP_GOLD, 150));
    sp_disc(px_, ly, 2, SP_WHITE);

    const char *dots = ((int)(t_all * 3.0f) & 3) == 0 ? "" :
                       ((int)(t_all * 3.0f) & 3) == 1 ? "." :
                       ((int)(t_all * 3.0f) & 3) == 2 ? ".." : "...";
    sp_text_c(SP_F_M, SP_W / 2, 164, sp_fmt("CONNECTING%s", dots), SP_TEXT);
    sp_text_c(SP_F_S, SP_W / 2, 188, "CONNECT USB-C DATA CABLE", SP_MUTED);
    sp_text_c(SP_F_S, SP_W / 2, 202, "AUTO-STARTS ON 2ND PICOBOY", sp_scale(SP_GOLD, 210));
    sp_text_c(SP_F_S, SP_W / 2, 218,
              sp_fmt("LINE L%u  OK %u  F%u",
                     (unsigned)sp_link_line_state(),
                     (unsigned)(sp_link_ok_count() % 1000u),
                     (unsigned)sp_link_fail_code()),
              sp_scale(sp_th.bright, 145));
    sp_banner(SP_W / 2, 240, "A: CANCEL", sp_th.bright);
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

    if (mp_role >= 0) {
        sp_text_c(SP_F_M, MID(2), y + 84, mp_role == 0 ? "USB LINK  (P1)" : "USB LINK  (P2)", SP_GOLD);
    } else if (in_mp_cat) {
        sp_text_c(SP_F_M, MID(2), y + 84, "SOLO  VS  CPU", SP_GOLD);
    } else if (new_best) {
        int gp = (int)(180 + 75 * sp_sin(t_state * 7.0f));
        sp_text_c(SP_F_M, MID(2), y + 84, "NEW RECORD", sp_scale(SP_GOLD, gp));
    } else
        sp_text_c(SP_F_M, MID(2), y + 84,
                  sp_fmt("BEST  %s%s", number(save.best[game][mode], g->decimals), unit), SP_MUTED);
    sp_text_c(SP_F_S, MID(1), y + 104, sp_fmt("%s  -  %s", g->name, mode_label(g, active_mode())), sp_mix(sp_th.bright, SP_MUTED, 150));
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
    case S_BOOT:        draw_boot(); break;
    case S_LAUNCHER:
    case S_MP_LAUNCHER: draw_launcher(); break;
    case S_LOBBY:       draw_lobby(); break;
    case S_PLAY:
        g->draw();
        if (leave_t > 0.25f) {              /* leaving: say so, with a bar */
            sp_banner(SP_W / 2, 126, "HOLD TO LEAVE", SP_TEXT);
            sp_bar(70, 152, 100, 4, leave_t, sp_th.accent);
        }
        break;
    case S_OVER:        draw_over(); break;
    }
}

#ifdef SP_HOST
void sp_debug_start(int gm, int md)
{
    if (gm >= sp_game_count && sp_mp_game_count > 0) {
        in_mp_cat = true;
        mp_game = (gm - sp_game_count) % sp_mp_game_count;
        mp_mode = md % 3;
        void sp_song_check(const sp_song_t *s, const char *name);
        sp_song_check(sp_mp_games[mp_game]->song, sp_mp_games[mp_game]->name);
        start_game();
        return;
    }
    in_mp_cat = false;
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
