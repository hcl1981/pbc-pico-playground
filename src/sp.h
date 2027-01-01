/* sp.h -- SPARKADE WORLDS on the PicoBoy Color Plus: what the games and the frame share.
 *
 * The nineteen games of SPARKADE, each in a world of its own: its own
 * colours, figures, boxes, sounds and music (see WELTEN.md). The rules of
 * the games are SPARKADE's. A game is one file in src/games/ that fills an
 * sp_game_t; everything around it (launcher, choice of mode, game over, best
 * scores) is sp_core.c.
 *
 *   sp_gfx.c    drawing into the frame
 *   sp_font.c   three sizes of Lato Black (made by tools/font.py)
 *   sp_snd.c    a queue of tones for effects, two voices of music under it
 *   sp_core.c   launcher, modes, game over, best scores
 *   pbc/        the hardware; tools/host.c stands in for it on a PC
 */
#ifndef SPARKADE_H
#define SPARKADE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* ---- screen ---------------------------------------------------------------- */
#define SP_W 240
#define SP_H 280
/* The panel's corners are round (radius 42 pixels). Nothing that matters may
 * lie there: text, numbers, the playing field. sp_corner(x, y) tells whether
 * a pixel is hidden; SP_SAFE_* is the largest rectangle that is seen whole. */
#define SP_SAFE_X 13
#define SP_SAFE_Y 13
#define SP_SAFE_W (SP_W - 2 * SP_SAFE_X)
#define SP_SAFE_H (SP_H - 2 * SP_SAFE_Y)
bool sp_corner(int x, int y);

typedef uint16_t px_t;
/* the panel is set to BGR (MADCTL 0xC8): RGB() is the one place that knows */
#define RGB(r, g, b) ((px_t)((((unsigned)(b) & 0xf8u) << 8) | \
                             (((unsigned)(g) & 0xfcu) << 3) | ((unsigned)(r) >> 3)))
extern px_t *sp_fb;             /* the frame being drawn, SP_W x SP_H */

/* The colours of the world and mode being played: the frame sets them from
 * the game's `pal` before start() and for its card in the launcher. The
 * boxes, the HUD and the game-over panel are drawn with them; a game may
 * use any colours of its own besides. */
typedef struct {
    px_t accent;                /* the lines:     #22b8ff / #ff2a46 / #b63dff */
    px_t bright;                /* their core:    #a6ecff / #ffb0bc / #ecc2ff */
    px_t dim;                   /* a third of accent, for grids and halos */
    px_t faint;                 /* a seventh: the background grid */
    px_t bg;                    /* the frame is cleared to this */
    px_t bg2;                   /* a little lighter: panels, the middle of the field */
} sp_theme_t;
extern sp_theme_t sp_th;

#define SP_BLACK  RGB(0, 0, 0)
#define SP_WHITE  RGB(255, 255, 255)
#define SP_TEXT   RGB(234, 246, 255)
#define SP_MUTED  RGB(124, 151, 184)
#define SP_GOLD   RGB(255, 204, 51)
#define SP_GREEN  RGB(57, 255, 136)
#define SP_RED    RGB(255, 42, 70)
#define SP_ORANGE RGB(255, 140, 40)
#define SP_PINK   RGB(255, 80, 200)
#define SP_CYAN   RGB(34, 184, 255)
#define SP_VIOLET RGB(182, 61, 255)

px_t sp_mix(px_t a, px_t b, int t);         /* t = 0 .. 256: a .. b */
px_t sp_scale(px_t c, int t);               /* t = 0 .. 256: black .. c */
static inline px_t sp_add(px_t a, px_t b)   /* light on light: adds, stops at white */
{
    uint32_t rb = (uint32_t)(a & 0xF81Fu) + (b & 0xF81Fu);
    uint32_t g = (uint32_t)(a & 0x07E0u) + (b & 0x07E0u);
    if (rb & 0x10000u) rb |= 0xF800u;
    if (rb & 0x0020u) rb |= 0x001Fu;
    if (g & 0x0800u) g |= 0x07E0u;
    return (px_t)((rb & 0xF81Fu) | (g & 0x07E0u));
}

/* ---- drawing: everything clips to the screen -------------------------------- */
/* Plain: the colour replaces what is there. */
void sp_clear(px_t c);
void sp_fill(int x, int y, int w, int h, px_t c);
void sp_frame(int x, int y, int w, int h, px_t c);          /* outline, 1 pixel */
void sp_px(int x, int y, px_t c);
void sp_line(int x0, int y0, int x1, int y1, px_t c);
void sp_circle(int cx, int cy, int r, px_t c);              /* outline */
void sp_disc(int cx, int cy, int r, px_t c);                /* filled */
void sp_tri(int x0, int y0, int x1, int y1, int x2, int y2, px_t c);   /* filled */
void sp_poly(const int16_t *xy, int n, px_t c);             /* closed outline, xy = x0,y0,x1,y1,... */
void sp_poly_fill(const int16_t *xy, int n, px_t c);        /* convex, filled */
/* Rich shading & shape helpers: fast scanline primitives. */
void sp_vgrad(int x, int y, int w, int h, px_t top, px_t bot);
void sp_rrect(int x, int y, int w, int h, int rad, px_t c);
void sp_rrect_frame(int x, int y, int w, int h, int rad, px_t c);
void sp_ellipse(int cx, int cy, int rx, int ry, px_t c);
void sp_ellipse_add(int cx, int cy, int rx, int ry, px_t c);
void sp_bevel(int x, int y, int w, int h, px_t c, int depth);
void sp_shadow_ellipse(int cx, int cy, int rx, int ry, int t);

/* Light: the colour is added to what is there (sp_add). Lines that cross get
 * brighter, as on the web page.
 *
 * Lines, circles and discs have soft edges: a slanted line shares its colour
 * between two pixels instead of stepping. Lines along an axis are exact. */
void sp_px_add(int x, int y, px_t c);
void sp_fill_add(int x, int y, int w, int h, px_t c);
void sp_line_add(int x0, int y0, int x1, int y1, px_t c);
void sp_circle_add(int cx, int cy, int r, px_t c);
void sp_disc_add(int cx, int cy, int r, px_t c);
void sp_poly_add(const int16_t *xy, int n, px_t c);

/* Glow: THE look of Sparkade. A bright core (the colour itself, drawn plain)
 * in a halo of its dimmed colour (added). Costs about four plain lines. */
void sp_glow_line(int x0, int y0, int x1, int y1, px_t c);
void sp_glow_circle(int cx, int cy, int r, px_t c);
void sp_glow_poly(const int16_t *xy, int n, px_t c);        /* closed outline */
void sp_glow_frame(int x, int y, int w, int h, px_t c);
void sp_glow_dot(int cx, int cy, int r, px_t c);            /* a filled light: core r, halo r + 3 */
/* A lightning bolt from a to b: `jag` pixels of zigzag, `seed` picks the
 * shape (change it every few frames and the bolt flickers). */
void sp_bolt(int x0, int y0, int x1, int y1, int jag, uint32_t seed, px_t c);

/* The whole frame darker (t = 0 .. 256 of its brightness): under a box that
 * lies over the game. */
void sp_dim(int t);
void sp_dim_rect(int x, int y, int w, int h, int t);

/* The background every game starts its frame with, instead of sp_clear:
 * the mode's dark colour, lighter towards the middle, and a faint grid.
 * `scroll` (pixels) moves the grid; 0 for a still one. */
void sp_backdrop(int scroll);

/* ---- text ------------------------------------------------------------------- */
/* Lato Black with soft edges. The glyphs are added to the frame, so text
 * on a filled box needs a dark colour and sp_text_ink() instead. */
enum {
    SP_F_S,                     /*  9 pixels: labels in capitals ("SCORE", "BEST") */
    SP_F_M,                     /* 13 pixels: values, messages */
    SP_F_L,                     /* 20 pixels, italic: titles */
    SP_F_N,                     /* 26 pixels, digits and " .:-+x%smRINGSTEPWAV" only: the big number */
};
int  sp_text(int font, int x, int y, const char *s, px_t c);     /* y = top; returns the x after it */
int  sp_text_w(int font, const char *s);
int  sp_text_h(int font);
void sp_text_c(int font, int cx, int y, const char *s, px_t c);  /* centred on cx */
void sp_text_r(int font, int xr, int y, const char *s, px_t c);  /* ends at xr */
int  sp_text_ink(int font, int x, int y, const char *s, px_t c); /* replaces instead of adding */
/* printf into a buffer of the frame's own; valid until the next call */
const char *sp_fmt(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- the boxes of the HUD ---------------------------------------------------- */
/* How boxes look is the world's choice (sp_game_t.ui):
 *   SP_UI_NEON    parallelograms leaning right, see-through dark, glowing edge
 *   SP_UI_ROUND   rounded, filled with bg2, a plain edge: soft and friendly
 *   SP_UI_BLOCK   plain rectangles, filled, a double edge: retro, technical
 * ROUND and BLOCK are opaque, so the light text of the HUD can be read on
 * any background, a bright one too. Text of your own on a bright background
 * needs a dark colour and sp_text_ink(). */
enum { SP_UI_NEON, SP_UI_ROUND, SP_UI_BLOCK };
extern int sp_ui;
/* A box: dark with an edge. */
void sp_box(int x, int y, int w, int h, px_t edge);
/* The same, but nearly opaque: for a box that lies over the running game
 * and must be read (a message, a choice). */
void sp_panel(int x, int y, int w, int h, px_t edge);
/* The same filled with the edge's colour (the page's "primary" button). */
void sp_box_full(int x, int y, int w, int h, px_t c);
/* A box with a small label over a value, as "SCORE / 1,250" on the page.
 * Height 24. Give the width; the value is cut to fit. */
void sp_hud(int x, int y, int w, const char *label, const char *value);
/* The usual row at the top: up to three of them from the left edge of the
 * safe area. Pass NULL for a label to leave a box out. Returns the y under
 * the row (the field can begin there). */
int  sp_hud_row(const char *l1, const char *v1, const char *l2, const char *v2,
                const char *l3, const char *v3);
/* A bar, as a charge or a time limit: frac 0 .. 1. */
void sp_bar(int x, int y, int w, int h, float frac, px_t c);
/* A line of text in a dark slanted strip, centred on cx: hints and banners
 * ("TAP B TO LAUNCH", "WAVE 3"). */
void sp_banner(int cx, int y, const char *s, px_t c);

/* ---- numbers ---------------------------------------------------------------- */
/* Single precision floats are fine and fast (the chip has an FPU). No
 * doubles: write 0.5f, sinf, sqrtf. sp_sin/sp_cos are tables (radians),
 * about five times as fast as sinf and good to 1/1000. */
float sp_sin(float rad);
float sp_cos(float rad);
#define SP_PI  3.14159265f
#define SP_TAU 6.28318531f
uint32_t sp_rand(void);
int   sp_rnd(int n);                        /* 0 .. n-1 */
float sp_rndf(void);                        /* 0 .. 1 */
float sp_rnd_range(float a, float b);
static inline float sp_clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static inline int   sp_clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }
static inline float sp_lerp(float a, float b, float t) { return a + (b - a) * t; }
uint32_t sp_hash(uint32_t x);               /* the same number in, the same out */

/* ---- buttons ---------------------------------------------------------------- */
enum {
    SP_UP = 1, SP_DOWN = 2, SP_LEFT = 4, SP_RIGHT = 8,
    SP_A = 16, SP_B = 32, SP_C = 64,        /* C: the joystick pressed */
};
typedef struct {
    uint32_t held;              /* down now */
    uint32_t pressed;           /* went down in this frame */
    uint32_t released;          /* went up in this frame */
    /* The joystick as a direction: -1, 0, 1 each. */
    int dx, dy;
    /* `pressed` of a direction, and again every 110 ms once it has been
     * held for 250 ms: for menus and for moving on a grid. */
    uint32_t repeat;
} sp_in_t;
/* B is the main button in every game (start, fire, confirm), A the second.
 * Holding A and B together for a second leaves a game for the launcher:
 * the frame does that, a game never sees it. */

/* ---- sound ------------------------------------------------------------------ */
/* Effects: one voice, a queue of short pieces. sp_voice() picks its timbre
 * (the frame sets SP_WV_SQUARE before start()). */
enum {
    SP_WV_SQUARE,               /* hollow, the classic beep */
    SP_WV_PULSE,                /* 25 %: brighter, nasal */
    SP_WV_THIN,                 /* 12 %: thin, reedy, buzzing */
    SP_WV_TRI,                  /* soft and round, like a flute; quieter */
    SP_WV_SAW,                  /* harsh, brassy */
};
void sp_voice(int wave);
void sp_tone(unsigned hz, unsigned ms);
void sp_sweep(unsigned from, unsigned to, unsigned ms);
void sp_noise(unsigned ms);
void sp_quiet(unsigned ms);
void sp_snd_flush(void);                    /* drop what is still queued */
/* ready-made, so the games sound alike */
void sp_sfx_zap(void);          /* the small electric tick: a point, a step */
void sp_sfx_pick(void);         /* something good collected */
void sp_sfx_hit(void);          /* something destroyed */
void sp_sfx_bad(void);          /* a life lost, a mistake */
void sp_sfx_die(void);          /* game over */
void sp_sfx_win(void);          /* level or wave done */
void sp_sfx_ui(void);           /* a step in a menu */

/* Music: two voices under the effects, each a string of notes that repeats.
 * The frame starts the game's `song` with the game and stops it at game
 * over; a game may call sp_music() itself (another tune for a boss, NULL
 * for silence).
 *
 * The notes, as in MML:
 *   c d e f g a b   a note; + or # after it makes it sharp, - flat
 *   r               a rest
 *   a number after a note or rest is its length: 1 whole, 2 half, 4 quarter,
 *   8, 16, 32; a dot adds half. Without a number the default length (l).
 *   l8              default length from here on
 *   o4              octave (2 .. 7; o4 has the a of 440 Hz)   > one up   < one down
 *   spaces and | are for the reader
 * Example: "l8 o4 c e g >c< g e c4 r4".
 * Both voices loop on their own: make them equally long (count the beats).
 * A voice may be NULL. */
typedef struct {
    uint16_t bpm;               /* quarter notes per minute */
    uint8_t wave[2];            /* SP_WV_* of each voice */
    uint8_t vol[2];             /* 0 .. 16; 10 is a good lead, 8 a good bass */
    const char *ch[2];          /* the notes of each voice */
} sp_song_t;
void sp_music(const sp_song_t *song);       /* starts from its beginning; NULL: silence */
void sp_music_tempo(int percent);           /* 100 = as written */

/* ---- memory ----------------------------------------------------------------- */
/* All the games are in one firmware, and only one runs: keep a game's
 * static variables small (a few KB) and take anything bigger from here.
 * 96 KB in all, handed out from the start, given back as a whole when the
 * next game starts. Zeroed. NULL when it does not fit: say so in the draw. */
void *sp_alloc(size_t bytes);

/* ---- a game ----------------------------------------------------------------- */
enum { SP_NORMAL, SP_FAST, SP_EXTREME };

/* The colours of a world in one mode, each as r, g, b. */
typedef struct {
    uint8_t accent[3];          /* the edges of boxes, bars, the chosen mode */
    uint8_t bright[3];          /* titles, banners: must read on bg and on bg2 */
    uint8_t bg[3];              /* dark: behind the launcher card, sp_backdrop's rim */
    uint8_t bg2[3];             /* dark too, a little lighter: the fill of boxes */
} sp_pal_t;

typedef struct {
    const char *name;           /* "BUNNY HOP" */
    const char *sub;            /* "CARROT FIELD CROSSING" */
    /* The world: colours for NORMAL, FAST and EXTREME (an array of three;
     * NULL for SPARKADE's blue, red, violet), the kind of boxes, the tune. */
    const sp_pal_t *pal;
    uint8_t ui;                 /* SP_UI_* */
    const sp_song_t *song;      /* NULL: no music */
    const char *help[3];        /* three short lines on the card: what the buttons do (max 30 letters each) */
    const char *unit;           /* behind the score: "", "s", "m", " RINGS" */
    uint8_t decimals;           /* of the score: 0, or 2 for ZYKLO's seconds */

    /* A new game in this mode (SP_NORMAL, SP_FAST, SP_EXTREME). sp_th is set,
     * sp_alloc is empty. */
    void (*start)(int mode);
    /* One frame of time: dt in seconds (0.012 .. 0.05). Return false when
     * the game is over; the frame then shows the result and the best score.
     * Draw nothing here. */
    bool (*update)(const sp_in_t *in, float dt);
    /* Paint the whole frame, beginning with sp_backdrop() or sp_clear().
     * Called once after every update, and again (without update) while the
     * game-over box lies over it. */
    void (*draw)(void);
    /* The score so far, in units of 10^-decimals. */
    int32_t (*score)(void);
    /* What the game-over box says on top ("CRASHED", "SHORT CIRCUIT"); NULL
     * for "GAME OVER". May depend on how the game ended. */
    const char *(*verdict)(void);
    /* A moving picture for the game's card in the launcher: draw around
     * (cx, cy) within 200 x 96 pixels, t = seconds. Keep it cheap. NULL
     * for none. */
    void (*icon)(int cx, int cy, float t);
    /* The game's figure for the parade of the start picture: it moves to the
     * right, its feet on the ground at (x, y) (one that flies: above it),
     * within about 40 x 60 pixels, t = seconds. Its own colours only, no
     * use of sp_th. NULL: not in the parade. */
    void (*mascot)(int x, int y, float t);
    /* Optional 2-player USB-C link support (all zero/NULL for 1P-only games).
     * `modes` overrides NORMAL/FAST/EXTREME labels in the launcher.
     * `start_mp(mode, role, seed)`: role = -1 (1P vs CPU), 0 (2P Host/P1), 1 (2P Join/P2).
     * `update_mp(p1, p2, dt)`: deterministic lockstep step receiving both players' inputs. */
    const char *modes[3];
    void (*start_mp)(int mode, int role, uint32_t seed);
    bool (*update_mp)(const sp_in_t *p1, const sp_in_t *p2, float dt);
    bool mp_only;               /* true: 2P USB Link only (no 1P vs CPU option in picker) */
} sp_game_t;

extern const sp_game_t *const sp_games[];
extern const int sp_game_count;
extern const sp_game_t *const sp_mp_games[];
extern const int sp_mp_game_count;

/* ---- the frame (pbc/main.c and tools/host.c call these) --------------------- */
void sp_init(void);
void sp_tick(uint32_t buttons, float dt);   /* once per frame, then: */
void sp_draw(void);
void sp_snd_render(uint8_t *out, int n);    /* 22050 Hz, unsigned 8 bit */
#define SP_SND_RATE 22050

/* ---- from the platform ------------------------------------------------------ */
uint32_t plat_ms(void);
/* The best scores: one block of at most 512 bytes that outlives power off. */
bool plat_load(void *data, size_t size);
void plat_save(const void *data, size_t size);

#ifdef SP_HOST
/* for tools/host.c: go straight into a game, as if chosen in the launcher */
void sp_debug_start(int game, int mode);
int  sp_debug_state(void);                  /* 0 boot, 1 launcher, 2 playing, 3 game over */
#endif

#endif
