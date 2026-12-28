/* sp_snd.c -- sound: a queue of tones and noise for effects, two voices of music.
 *
 * The games queue short pieces (a tone, a sweep, a hiss); sp_snd_render()
 * plays them one after the other while the game goes on. One voice: a new
 * effect waits for the one before it, so keep effects short (under 150 ms)
 * or call sp_snd_flush() first when the new one matters more.
 * (From the sound of TINY on the PicoBoy, without its robot voice.)
 */
#include "sp.h"

enum { K_QUIET, K_TONE, K_BUZZ, K_HISS };
typedef struct { uint8_t kind; uint16_t a, b, ms; } seg_t;

#define QN 512                              /* a power of two */
static seg_t q[QN];
static volatile uint32_t q_rd, q_wr;

static seg_t cur;
static int left, sub;                       /* samples left in the piece, in its 1 or 2 ms slice */
static bool playing, second;
static uint32_t phase, inc, lfsr = 0x1d872b41u;
static int level;                           /* smoothed, so pieces do not click */

#define AMP 44

static uint32_t hz_inc(unsigned hz) { return (uint32_t)(((uint64_t)hz << 32) / SP_SND_RATE); }

static void push(int kind, unsigned a, unsigned b, unsigned ms)
{
    if (!ms || ((q_wr - q_rd) & (QN - 1)) == QN - 1)
        return;
    seg_t *s = &q[q_wr & (QN - 1)];
    s->kind = (uint8_t)kind;
    s->a = (uint16_t)a;
    s->b = (uint16_t)b;
    s->ms = (uint16_t)ms;
    q_wr++;
}

static volatile int fx_wave;
void sp_voice(int wave) { fx_wave = wave; }

/* one sample of a wave at this phase, -amp .. amp */
static inline int wave_at(int wave, uint32_t ph, int amp)
{
    switch (wave) {
    default:
    case SP_WV_SQUARE: return ph & 0x80000000u ? amp : -amp;
    case SP_WV_PULSE:  return ph < 0x40000000u ? amp : -amp / 3;
    case SP_WV_THIN:   return ph < 0x20000000u ? amp : -amp / 7;
    case SP_WV_TRI: {
        int t = (int)(ph >> 23);                /* 0 .. 511 */
        if (t > 255) t = 511 - t;               /* 0 .. 255 .. 0 */
        return (t - 128) * amp * 5 / (128 * 4);
    }
    case SP_WV_SAW:    return ((int)(ph >> 24) - 128) * amp / 128;
    }
}

void sp_tone(unsigned hz, unsigned ms) { push(hz ? K_TONE : K_QUIET, hz, 0, ms); }
void sp_quiet(unsigned ms) { push(K_QUIET, 0, 0, ms); }
void sp_noise(unsigned ms) { push(K_HISS, 0, 0, ms); }

void sp_sweep(unsigned from, unsigned to, unsigned ms)
{
    for (unsigned t = 0; t < ms; t += 4)
        sp_tone((unsigned)((long)from + ((long)to - (long)from) * (long)t / (long)ms), 4);
}

void sp_snd_flush(void)
{
    q_rd = q_wr;
    playing = false;
}

void sp_sfx_zap(void)  { sp_sweep(1900, 900, 24); }
void sp_sfx_pick(void) { sp_tone(1320, 30); sp_tone(1980, 45); }
void sp_sfx_hit(void)  { sp_noise(18); sp_sweep(700, 220, 50); }
void sp_sfx_bad(void)  { sp_snd_flush(); sp_sweep(420, 110, 160); }
void sp_sfx_die(void)  { sp_snd_flush(); sp_noise(60); sp_sweep(520, 70, 380); }
void sp_sfx_win(void)  { sp_tone(880, 60); sp_tone(1175, 60); sp_tone(1760, 130); }
void sp_sfx_ui(void)   { sp_sweep(1500, 700, 20); }

/* ---- music ------------------------------------------------------------------ */
typedef struct {
    const char *s, *p;          /* the notes, and where we are in them */
    uint32_t phase, inc;
    int left, len;              /* samples left of the note, its whole length */
    uint8_t oct, deflen, wave, vol;
    bool sounding;
} voice_t;
static voice_t mv[2];
static const sp_song_t *volatile song_want;
static volatile bool song_new;
static const sp_song_t *song_cur;
static volatile int tempo = 100;
static int whole;                           /* samples of a whole note */

void sp_music(const sp_song_t *s) { song_want = s; song_new = true; }
void sp_music_tempo(int percent) { tempo = percent < 40 ? 40 : percent > 250 ? 250 : percent; }

/* c0 .. b0 as phase steps: 16.3516 Hz * 2^(n/12) * 2^32 / 22050 */
static const uint32_t note_inc[12] = {
    3184975u, 3374363u, 3575013u, 3787594u, 4012816u, 4251430u,
    4504232u, 4772068u, 5055829u, 5356464u, 5674975u, 6012427u,
};

static int number(const char **p)
{
    int n = 0;
    while (**p >= '0' && **p <= '9')
        n = n * 10 + (*(*p)++ - '0');
    return n;
}

/* the next note or rest of a voice; false when its string has none */
static bool voice_next(voice_t *v)
{
    static const int8_t semi[7] = { 9, 11, 0, 2, 4, 5, 7 };     /* a b c d e f g */
    for (int guard = 0; guard < 400; guard++) {
        char c = *v->p;
        if (!c) {
            if (guard > 200)
                return false;
            v->p = v->s;
            v->oct = 4;
            v->deflen = 8;
            guard += 100;
            continue;
        }
        v->p++;
        if (c == 'o') { int o = number(&v->p); if (o >= 1 && o <= 8) v->oct = (uint8_t)o; continue; }
        if (c == 'l') { int l = number(&v->p); if (l >= 1 && l <= 64) v->deflen = (uint8_t)l; continue; }
        if (c == '>') { if (v->oct < 8) v->oct++; continue; }
        if (c == '<') { if (v->oct > 1) v->oct--; continue; }
        bool rest = c == 'r';
        if (!rest && (c < 'a' || c > 'g'))
            continue;
        int n = rest ? 0 : semi[c - 'a'];
        while (*v->p == '+' || *v->p == '#' || *v->p == '-')
            n += *v->p++ == '-' ? -1 : 1;
        int l = number(&v->p);
        if (l < 1 || l > 64) l = v->deflen;
        int len = whole / l, add = len;
        while (*v->p == '.') { add /= 2; len += add; v->p++; }
        v->len = v->left = len > 0 ? len : 1;
        v->sounding = !rest;
        if (!rest) {
            int o = v->oct;
            if (n < 0) { n += 12; o--; }
            if (n > 11) { n -= 12; o++; }
            if (o < 0) o = 0;
            v->inc = note_inc[n] << o;
        }
        return true;
    }
    return false;
}

static inline int music_sample(void)
{
    if (song_new) {
        song_new = false;
        song_cur = song_want;
        for (int i = 0; i < 2; i++) {
            voice_t *v = &mv[i];
            v->s = v->p = song_cur ? song_cur->ch[i] : NULL;
            v->left = 0;
            v->oct = 4;
            v->deflen = 8;
            v->sounding = false;
            if (song_cur) { v->wave = song_cur->wave[i]; v->vol = song_cur->vol[i] > 16 ? 16 : song_cur->vol[i]; }
        }
    }
    if (!song_cur)
        return 0;
    int out = 0;
    for (int i = 0; i < 2; i++) {
        voice_t *v = &mv[i];
        if (!v->s)
            continue;
        if (v->left <= 0) {
            int bpm = song_cur->bpm ? song_cur->bpm : 120;
            whole = (int)((int64_t)SP_SND_RATE * 240 * 100 / ((int64_t)bpm * tempo));
            if (!voice_next(v)) { v->s = NULL; continue; }
        }
        v->left--;
        if (!v->sounding)
            continue;
        int pos = v->len - v->left;             /* 0 .. len */
        int gate = v->len - (v->len >> 3);      /* the last eighth is silent: notes are told apart */
        if (pos >= gate)
            continue;
        v->phase += v->inc;
        int env = 256 - 120 * pos / gate;       /* a soft decay */
        if (pos < 32) env = env * pos / 32;     /* and no click at the start */
        out += wave_at(v->wave, v->phase, v->vol) * env >> 8;
    }
    return out;
}

#ifdef SP_HOST
/* For the PC build: the length of each voice in 64th notes, and whether its
 * string has anything the player does not know. Complains on stderr. */
#include <stdio.h>
void sp_song_check(const sp_song_t *s, const char *name);
void sp_song_check(const sp_song_t *s, const char *name)
{
    long len[2] = { 0, 0 };
    if (!s) { fprintf(stderr, "SONG %s: none\n", name); return; }
    for (int i = 0; i < 2; i++) {
        const char *p = s->ch[i];
        int deflen = 8;
        for (; p && *p; ) {
            char c = *p++;
            if (c == ' ' || c == '|' || c == '>' || c == '<') continue;
            if (c == 'o') { number(&p); continue; }
            if (c == 'l') { int l = number(&p); if (l) deflen = l; continue; }
            if (c == 'r' || (c >= 'a' && c <= 'g')) {
                while (*p == '+' || *p == '#' || *p == '-') p++;
                int l = number(&p);
                if (!l) l = deflen;
                long u = 64 * 64 / l, addu = u;
                while (*p == '.') { addu /= 2; u += addu; p++; }
                len[i] += u;
                continue;
            }
            fprintf(stderr, "SONG %s voice %d: unknown '%c'\n", name, i, c);
        }
    }
    float q0 = (float)len[0] / 1024.0f, q1 = (float)len[1] / 1024.0f;
    if (s->ch[0] && s->ch[1] && len[0] != len[1])
        fprintf(stderr, "SONG %s: voices differ in length: %.3f and %.3f quarter notes\n", name, (double)q0, (double)q1);
    else
        fprintf(stderr, "SONG %s: ok, %.2f quarter notes, %.1f s\n", name, (double)q0,
                (double)(q0 * 60.0f / (float)(s->bpm ? s->bpm : 120)));
}
#endif

void sp_snd_render(uint8_t *out, int n)
{
    for (int i = 0; i < n; i++) {
        int want = 0;
        if (!playing && q_rd != q_wr) {
            cur = q[q_rd & (QN - 1)];
            q_rd++;
            left = cur.ms * SP_SND_RATE / 1000;
            sub = 0;
            second = true;
            playing = true;
            if (cur.kind == K_TONE)
                inc = hz_inc(cur.a);
        }
        if (playing) {
            if (cur.kind == K_BUZZ && sub <= 0) {           /* 2 ms of one pitch, 2 ms of the other */
                second = !second;
                inc = hz_inc(second ? cur.b : cur.a);
                sub = SP_SND_RATE * 2 / 1000;
            } else if (cur.kind == K_HISS && sub <= 0) {    /* a new pitch every millisecond */
                lfsr ^= lfsr << 13;
                lfsr ^= lfsr >> 17;
                lfsr ^= lfsr << 5;
                inc = hz_inc(2500u + (lfsr >> 8) % 4500u);
                sub = SP_SND_RATE / 1000;
            }
            sub--;
            if (cur.kind != K_QUIET) {
                phase += inc;
                want = wave_at(cur.kind == K_HISS ? SP_WV_SQUARE : fx_wave, phase, AMP);
            }
            if (--left <= 0)
                playing = false;
        }
        int step = want - level;               /* halve the distance, but always arrive */
        level += (step > 1 || step < -1) ? step / 2 : step;
        out[i] = (uint8_t)(128 + level + music_sample());
    }
}

