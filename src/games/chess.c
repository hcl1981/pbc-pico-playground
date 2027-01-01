/* chess.c -- TOURNAMENT CHESS: STAUNTON 2P CHESS.
 *
 * Classic 2-player USB-C Link Staunton Tournament Chess with personal board
 * orientation (White at bottom for P1, Black at bottom for P2), 100% legal
 * FIDE chess rules (castling, en passant, auto-Queen promotion, check,
 * checkmate, stalemate, insufficient material, 50-move rule), three classic
 * tournament surfaces (CLUB, WOOD, SLATE), and a tactical 2-ply CPU fallback
 * for solo play.
 */
#include "../sp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- board geometry --------------------------------------------------------- */
#define SQ_SZ  24
#define OX     24                       /* x = 24 .. 215 (192 px) */
#define OY     52                       /* y = 52 .. 243 (192 px) */
#define MAXMV  256
#define MAXSP  48

enum {
    P_EMPTY = 0,
    P_PAWN = 1, P_KNIGHT = 2, P_BISHOP = 3, P_ROOK = 4, P_QUEEN = 5, P_KING = 6
};

enum {
    MF_NONE     = 0,
    MF_CAPTURE  = 1,
    MF_EP       = 2,
    MF_CASTLE_K = 4,
    MF_CASTLE_Q = 8,
    MF_PROMO_Q  = 16,
    MF_PAWN2    = 32,
};

enum {
    END_NONE = 0,
    END_W_MATE = 1,                     /* White checkmated Black */
    END_B_MATE = 2,                     /* Black checkmated White */
    END_STALE  = 3,
    END_INSUFF = 4,
    END_50MOVE = 5,
};

typedef struct {
    int8_t bd[64];                      /* >0 White, <0 Black; sq = rank*8 + file, rank 0 = rank 8 */
    uint8_t castle;                     /* 1=WK, 2=WQ, 4=BK, 8=BQ */
    int8_t ep_sq;                       /* -1 or 0..63 */
    uint8_t turn;                       /* 0=White, 1=Black */
    uint16_t halfmove;
    uint16_t fullmove;
} pos_t;

typedef struct {
    uint8_t from, to, flags;
} cmove_t;

typedef struct {
    float x, y, vx, vy, life, max;
    px_t col;
    uint8_t sz;
} spark_t;

typedef struct {
    pos_t pos;
    cmove_t legal[MAXMV];
    int legal_n;
    int sel_sq;                         /* -1 if no piece selected */
    int cur_f[2], cur_r[2];             /* each player's cursor (file 0..7, rank 0..7) */
    int last_from, last_to;
    int8_t anim_piece;
    int anim_from, anim_to;
    float anim_t;
    bool in_check;
    int check_sq;
    int game_end;
    float end_t;
    float ai_delay;
    int cap_w[6], cap_b[6];             /* captured counts by piece type (1..5): cap_w = pieces White captured */
    int mat_w, mat_b;                   /* total captured material points */
    spark_t sparks[MAXSP];
    char last_note[16];
} chess_t;

static chess_t *S;
static int cur_mode;
static int mp_role = -1;                /* -1 solo vs CPU, 0 Host/White, 1 Join/Black */
static float gtime, intro_t, flash_t;
static px_t flash_col;
static uint32_t rng_st;

static uint32_t c_rand(void)
{
    rng_st = rng_st * 1664525u + 1013904223u;
    return rng_st;
}

/* ---- themes ----------------------------------------------------------------- */
typedef struct {
    px_t bg_top, bg_bot;
    px_t sq_light, sq_dark;
    px_t grain_l, grain_d;
    px_t frame, frame_hi, frame_lo, inlay;
    px_t coord;
    px_t last_tint, sel_col, cur_col;
} board_look_t;

static const board_look_t looks[3] = {
    { /* 0: CLUB — Classic USCF/FIDE Forest Green & Warm Cream */
        .bg_top    = RGB(16, 26, 20),   .bg_bot   = RGB(10, 17, 13),
        .sq_light  = RGB(238, 232, 212),.sq_dark  = RGB(86, 134, 92),
        .grain_l   = RGB(231, 224, 202),.grain_d  = RGB(78, 124, 84),
        .frame     = RGB(44, 58, 44),   .frame_hi = RGB(76, 98, 72),
        .frame_lo  = RGB(20, 28, 20),   .inlay    = RGB(198, 170, 94),
        .coord     = RGB(214, 222, 198),
        .last_tint = RGB(238, 206, 68), .sel_col  = RGB(255, 212, 64),
        .cur_col   = RGB(72, 232, 255),
    },
    { /* 1: WOOD — Walnut & Maple with subtle woodgrain */
        .bg_top    = RGB(28, 18, 12),   .bg_bot   = RGB(16, 10, 7),
        .sq_light  = RGB(236, 206, 162),.sq_dark  = RGB(154, 102, 62),
        .grain_l   = RGB(224, 191, 144),.grain_d  = RGB(138, 88, 50),
        .frame     = RGB(76, 44, 24),   .frame_hi = RGB(122, 76, 44),
        .frame_lo  = RGB(38, 22, 12),   .inlay    = RGB(216, 178, 114),
        .coord     = RGB(238, 212, 172),
        .last_tint = RGB(246, 204, 62), .sel_col  = RGB(255, 216, 72),
        .cur_col   = RGB(86, 224, 255),
    },
    { /* 2: SLATE — Modern Charcoal-Slate & Silver-Ivory */
        .bg_top    = RGB(18, 22, 28),   .bg_bot   = RGB(11, 14, 19),
        .sq_light  = RGB(224, 230, 238),.sq_dark  = RGB(98, 110, 128),
        .grain_l   = RGB(215, 222, 232),.grain_d  = RGB(88, 100, 118),
        .frame     = RGB(52, 60, 72),   .frame_hi = RGB(96, 110, 128),
        .frame_lo  = RGB(24, 28, 36),   .inlay    = RGB(172, 190, 214),
        .coord     = RGB(204, 216, 232),
        .last_tint = RGB(104, 190, 255),.sel_col  = RGB(255, 212, 72),
        .cur_col   = RGB(74, 228, 255),
    },
};

/* ---- handcrafted 18x20 4-tone Staunton piece sprites ------------------------ */
/* '.' transparent, '#' outline, 's' shadow, 'm' main body, 'h' specular highlight */
static const char piece_art[6][20][19] = {
    { /* 0: PAWN */
        "..................",
        "..................",
        ".......####.......",
        "......#hmms#......",
        ".....#hhmmms#.....",
        ".....#hmmsss#.....",
        "......#mmss#......",
        ".....########.....",
        ".....#hhmmss#.....",
        "......######......",
        "......#hmms#......",
        "......#hmms#......",
        ".....#hhmmms#.....",
        ".....#hmmmss#.....",
        "....#hhmmmmss#....",
        "....#mmmmssss#....",
        "...############...",
        "..#hhmmmmmmmmss#..",
        "..##############..",
        "..................",
    },
    { /* 1: KNIGHT */
        "..................",
        ".......##..##.....",
        "......#hm##h#.....",
        ".....#hhmmhm#.....",
        "....#hhmmmmms#....",
        "...#hh#mmmmmms#...",
        "..#hhmmmmmmmms#...",
        ".#hhmmmmmmmmmms#..",
        ".#h#m##mmmmmmms#..",
        "..####.#hhmmmms#..",
        ".......#hhmmmms#..",
        "......#hhmmmmms#..",
        ".....#hhmmmmmms#..",
        "....#hhmmmmmmss#..",
        "....#mmmmmmssss#..",
        "...############...",
        "..#hhmmmmmmmmss#..",
        "..#mmmmmmssssss#..",
        "..##############..",
        "..................",
    },
    { /* 2: BISHOP */
        ".......####.......",
        ".......#hm#.......",
        "......######......",
        ".....#hhmmms#.....",
        "....#hhmmmm#s#....",
        "....#hhmmm#ms#....",
        "....#hhmm#mms#....",
        "....#hhmmmmss#....",
        ".....#hhmmss#.....",
        ".....########.....",
        "......#hmms#......",
        "......#hmms#......",
        ".....#hhmmms#.....",
        ".....#hmmmss#.....",
        "....#hhmmmmss#....",
        "...############...",
        "..#hhmmmmmmmmss#..",
        "..#mmmmmmssssss#..",
        "..##############..",
        "..................",
    },
    { /* 3: ROOK */
        "..................",
        "..................",
        "..###..####..###..",
        "..#h#..#hm#..#m#..",
        "..#h####hm####m#..",
        "..#hhmmmmmmmmss#..",
        "...#hhmmmmmmss#...",
        "....##########....",
        "....#hhmmmmss#....",
        ".....#hhmmms#.....",
        ".....#hhmmms#.....",
        ".....#hhmmms#.....",
        ".....#hmmmss#.....",
        "....#hhmmmmss#....",
        "....#hmmmmsss#....",
        "...############...",
        "..#hhmmmmmmmmss#..",
        "..#mmmmmmssssss#..",
        "..##############..",
        "..................",
    },
    { /* 4: QUEEN */
        "........##........",
        "...##..#hm#..##...",
        ".#.#h#.#hm#.#m#.#.",
        ".#h#hh##hm##ms#m#.",
        "..#hhmmhmmmmmss#..",
        "..#hhmmmmmmmmss#..",
        "...#hhmmmmmmss#...",
        "....##########....",
        "....#hhmmmmss#....",
        ".....#hhmmms#.....",
        ".....#hhmmms#.....",
        ".....#hmmmss#.....",
        "....#hhmmmmss#....",
        "....#hmmmmsss#....",
        "...#hhmmmmmmss#...",
        "...############...",
        "..#hhmmmmmmmmss#..",
        "..#mmmmmmssssss#..",
        "..##############..",
        "..................",
    },
    { /* 5: KING */
        "........##........",
        "......######......",
        "......#hhms#......",
        ".......####.......",
        "....###.##.###....",
        "...#hh##hm##ms#...",
        "..#hhmm#hm#mmss#..",
        "..#hhmmmmmmmmss#..",
        "...#hhmmmmmmss#...",
        "....##########....",
        "....#hhmmmmss#....",
        ".....#hhmmms#.....",
        "....#hhmmmmss#....",
        "....#hmmmmsss#....",
        "...#hhmmmmmmss#...",
        "...############...",
        "..#hhmmmmmmmmss#..",
        "..#mmmmmmssssss#..",
        "..##############..",
        "..................",
    },
};

/* ---- 3x5 miniature coordinate glyphs ('A'..'H', '1'..'8') ------------------- */
static const uint8_t mini_letters[8][5] = {
    { 2, 5, 7, 5, 5 }, /* A */
    { 6, 5, 6, 5, 6 }, /* B */
    { 3, 4, 4, 4, 3 }, /* C */
    { 6, 5, 5, 5, 6 }, /* D */
    { 7, 4, 6, 4, 7 }, /* E */
    { 7, 4, 6, 4, 4 }, /* F */
    { 3, 4, 5, 5, 3 }, /* G */
    { 5, 5, 7, 5, 5 }, /* H */
};

static const uint8_t mini_digits[8][5] = {
    { 2, 6, 2, 2, 7 }, /* 1 */
    { 6, 1, 2, 4, 7 }, /* 2 */
    { 6, 1, 2, 1, 6 }, /* 3 */
    { 5, 5, 7, 1, 1 }, /* 4 */
    { 7, 4, 6, 1, 6 }, /* 5 */
    { 3, 4, 6, 5, 2 }, /* 6 */
    { 7, 1, 2, 2, 2 }, /* 7 */
    { 2, 5, 2, 5, 2 }, /* 8 */
};

static void draw_mini_glyph(int x, int y, const uint8_t rows[5], px_t col)
{
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 3; c++)
            if (rows[r] & (4 >> c))
                sp_px(x + c, y + r, col);
}

/* ---- chess engine: rules & legal move generation ---------------------------- */
static inline int sq_of(int f, int r) { return r * 8 + f; }
static inline int sq_file(int sq) { return sq & 7; }
static inline int sq_rank(int sq) { return sq >> 3; }

static void init_pos(pos_t *p)
{
    static const int8_t back[8] = { P_ROOK, P_KNIGHT, P_BISHOP, P_QUEEN, P_KING, P_BISHOP, P_KNIGHT, P_ROOK };
    memset(p, 0, sizeof *p);
    for (int f = 0; f < 8; f++) {
        p->bd[sq_of(f, 0)] = (int8_t)-back[f];
        p->bd[sq_of(f, 1)] = (int8_t)-P_PAWN;
        p->bd[sq_of(f, 6)] = (int8_t)P_PAWN;
        p->bd[sq_of(f, 7)] = back[f];
    }
    p->castle = 15;
    p->ep_sq = -1;
    p->turn = 0;
    p->halfmove = 0;
    p->fullmove = 1;
}

static int find_king(const pos_t *p, int side)
{
    int8_t k = side == 0 ? P_KING : -P_KING;
    for (int sq = 0; sq < 64; sq++)
        if (p->bd[sq] == k)
            return sq;
    return -1;
}

static bool is_sq_attacked(const pos_t *p, int sq, int by_side)
{
    int f = sq_file(sq), r = sq_rank(sq);
    int sgn = by_side == 0 ? 1 : -1;

    /* Pawns */
    int pr = r + (by_side == 0 ? 1 : -1);
    if (pr >= 0 && pr < 8) {
        if (f > 0 && p->bd[sq_of(f - 1, pr)] == sgn * P_PAWN) return true;
        if (f < 7 && p->bd[sq_of(f + 1, pr)] == sgn * P_PAWN) return true;
    }

    /* Knights */
    static const int8_t kd[8][2] = { {-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1} };
    for (int i = 0; i < 8; i++) {
        int nf = f + kd[i][0], nr = r + kd[i][1];
        if ((unsigned)nf < 8u && (unsigned)nr < 8u && p->bd[sq_of(nf, nr)] == sgn * P_KNIGHT)
            return true;
    }

    /* King */
    for (int dr = -1; dr <= 1; dr++) {
        for (int df = -1; df <= 1; df++) {
            if (!df && !dr) continue;
            int nf = f + df, nr = r + dr;
            if ((unsigned)nf < 8u && (unsigned)nr < 8u && p->bd[sq_of(nf, nr)] == sgn * P_KING)
                return true;
        }
    }

    /* Orthogonal sliders (Rook / Queen) */
    static const int8_t od[4][2] = { {1,0},{-1,0},{0,1},{0,-1} };
    for (int i = 0; i < 4; i++) {
        int nf = f + od[i][0], nr = r + od[i][1];
        while ((unsigned)nf < 8u && (unsigned)nr < 8u) {
            int8_t pc = p->bd[sq_of(nf, nr)];
            if (pc != 0) {
                if (pc == sgn * P_ROOK || pc == sgn * P_QUEEN) return true;
                break;
            }
            nf += od[i][0];
            nr += od[i][1];
        }
    }

    /* Diagonal sliders (Bishop / Queen) */
    static const int8_t dd[4][2] = { {1,1},{1,-1},{-1,1},{-1,-1} };
    for (int i = 0; i < 4; i++) {
        int nf = f + dd[i][0], nr = r + dd[i][1];
        while ((unsigned)nf < 8u && (unsigned)nr < 8u) {
            int8_t pc = p->bd[sq_of(nf, nr)];
            if (pc != 0) {
                if (pc == sgn * P_BISHOP || pc == sgn * P_QUEEN) return true;
                break;
            }
            nf += dd[i][0];
            nr += dd[i][1];
        }
    }

    return false;
}

static void apply_move(pos_t *p, cmove_t m)
{
    int8_t pc = p->bd[m.from];
    int8_t cap = p->bd[m.to];
    int side = p->turn;
    int sgn = side == 0 ? 1 : -1;

    if (abs(pc) == P_PAWN || cap != 0 || (m.flags & MF_EP))
        p->halfmove = 0;
    else
        p->halfmove++;

    p->bd[m.from] = 0;
    p->bd[m.to] = (m.flags & MF_PROMO_Q) ? (int8_t)(sgn * P_QUEEN) : pc;

    if (m.flags & MF_EP) {
        int cap_r = side == 0 ? sq_rank(m.to) + 1 : sq_rank(m.to) - 1;
        p->bd[sq_of(sq_file(m.to), cap_r)] = 0;
    } else if (m.flags & MF_CASTLE_K) {
        int r = side == 0 ? 7 : 0;
        p->bd[sq_of(7, r)] = 0;
        p->bd[sq_of(5, r)] = (int8_t)(sgn * P_ROOK);
    } else if (m.flags & MF_CASTLE_Q) {
        int r = side == 0 ? 7 : 0;
        p->bd[sq_of(0, r)] = 0;
        p->bd[sq_of(3, r)] = (int8_t)(sgn * P_ROOK);
    }

    /* Update castling rights when King or Rooks move or get captured */
    if (m.from == sq_of(4, 7) || m.to == sq_of(4, 7)) p->castle &= (uint8_t)~3u;
    if (m.from == sq_of(4, 0) || m.to == sq_of(4, 0)) p->castle &= (uint8_t)~12u;
    if (m.from == sq_of(7, 7) || m.to == sq_of(7, 7)) p->castle &= (uint8_t)~1u;
    if (m.from == sq_of(0, 7) || m.to == sq_of(0, 7)) p->castle &= (uint8_t)~2u;
    if (m.from == sq_of(7, 0) || m.to == sq_of(7, 0)) p->castle &= (uint8_t)~4u;
    if (m.from == sq_of(0, 0) || m.to == sq_of(0, 0)) p->castle &= (uint8_t)~8u;

    /* En passant square */
    if (m.flags & MF_PAWN2)
        p->ep_sq = (int8_t)((m.from + m.to) / 2);
    else
        p->ep_sq = -1;

    if (side == 1) p->fullmove++;
    p->turn = (uint8_t)(1 - side);
}

static void add_if_legal(const pos_t *p, cmove_t m, cmove_t *out, int *n)
{
    if (*n >= MAXMV) return;
    pos_t tmp = *p;
    apply_move(&tmp, m);
    int ksq = find_king(&tmp, p->turn);
    if (ksq >= 0 && !is_sq_attacked(&tmp, ksq, 1 - p->turn))
        out[(*n)++] = m;
}

static int gen_legal_moves(const pos_t *p, cmove_t *out)
{
    int n = 0;
    int side = p->turn;
    int sgn = side == 0 ? 1 : -1;

    for (int sq = 0; sq < 64; sq++) {
        int8_t pc = p->bd[sq];
        if (pc == 0 || (pc > 0) != (side == 0))
            continue;
        int f = sq_file(sq), r = sq_rank(sq);
        int type = abs(pc);

        if (type == P_PAWN) {
            int dr = side == 0 ? -1 : 1;
            int start_r = side == 0 ? 6 : 1;
            int promo_r = side == 0 ? 0 : 7;
            int nr = r + dr;
            if ((unsigned)nr < 8u) {
                int to = sq_of(f, nr);
                if (p->bd[to] == 0) {
                    uint8_t fl = (nr == promo_r) ? MF_PROMO_Q : MF_NONE;
                    add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)to, fl }, out, &n);
                    if (r == start_r) {
                        int to2 = sq_of(f, r + 2 * dr);
                        if (p->bd[to2] == 0)
                            add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)to2, MF_PAWN2 }, out, &n);
                    }
                }
                for (int df = -1; df <= 1; df += 2) {
                    int nf = f + df;
                    if ((unsigned)nf >= 8u) continue;
                    int cto = sq_of(nf, nr);
                    if (p->bd[cto] * sgn < 0) {
                        uint8_t fl = (uint8_t)(MF_CAPTURE | (nr == promo_r ? MF_PROMO_Q : 0));
                        add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)cto, fl }, out, &n);
                    } else if (cto == p->ep_sq) {
                        add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)cto, MF_CAPTURE | MF_EP }, out, &n);
                    }
                }
            }
        } else if (type == P_KNIGHT) {
            static const int8_t kd[8][2] = { {-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1} };
            for (int i = 0; i < 8; i++) {
                int nf = f + kd[i][0], nr = r + kd[i][1];
                if ((unsigned)nf >= 8u || (unsigned)nr >= 8u) continue;
                int to = sq_of(nf, nr);
                if (p->bd[to] * sgn > 0) continue;
                add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)to, p->bd[to] ? MF_CAPTURE : MF_NONE }, out, &n);
            }
        } else if (type == P_KING) {
            for (int dr = -1; dr <= 1; dr++) {
                for (int df = -1; df <= 1; df++) {
                    if (!df && !dr) continue;
                    int nf = f + df, nr = r + dr;
                    if ((unsigned)nf >= 8u || (unsigned)nr >= 8u) continue;
                    int to = sq_of(nf, nr);
                    if (p->bd[to] * sgn > 0) continue;
                    add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)to, p->bd[to] ? MF_CAPTURE : MF_NONE }, out, &n);
                }
            }
            /* Castling */
            int home_r = side == 0 ? 7 : 0;
            if (sq == sq_of(4, home_r) && !is_sq_attacked(p, sq, 1 - side)) {
                uint8_t kmask = side == 0 ? 1u : 4u;
                uint8_t qmask = side == 0 ? 2u : 8u;
                if ((p->castle & kmask) &&
                    p->bd[sq_of(5, home_r)] == 0 && p->bd[sq_of(6, home_r)] == 0 &&
                    p->bd[sq_of(7, home_r)] == sgn * P_ROOK &&
                    !is_sq_attacked(p, sq_of(5, home_r), 1 - side) &&
                    !is_sq_attacked(p, sq_of(6, home_r), 1 - side)) {
                    add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)sq_of(6, home_r), MF_CASTLE_K }, out, &n);
                }
                if ((p->castle & qmask) &&
                    p->bd[sq_of(3, home_r)] == 0 && p->bd[sq_of(2, home_r)] == 0 && p->bd[sq_of(1, home_r)] == 0 &&
                    p->bd[sq_of(0, home_r)] == sgn * P_ROOK &&
                    !is_sq_attacked(p, sq_of(3, home_r), 1 - side) &&
                    !is_sq_attacked(p, sq_of(2, home_r), 1 - side)) {
                    add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)sq_of(2, home_r), MF_CASTLE_Q }, out, &n);
                }
            }
        } else {
            static const int8_t dirs[8][2] = {
                {1,0},{-1,0},{0,1},{0,-1}, {1,1},{1,-1},{-1,1},{-1,-1}
            };
            int d0 = (type == P_BISHOP) ? 4 : 0;
            int d1 = (type == P_ROOK)   ? 4 : 8;
            for (int i = d0; i < d1; i++) {
                int nf = f + dirs[i][0], nr = r + dirs[i][1];
                while ((unsigned)nf < 8u && (unsigned)nr < 8u) {
                    int to = sq_of(nf, nr);
                    int8_t dst = p->bd[to];
                    if (dst * sgn > 0) break;
                    add_if_legal(p, (cmove_t){ (uint8_t)sq, (uint8_t)to, dst ? MF_CAPTURE : MF_NONE }, out, &n);
                    if (dst != 0) break;
                    nf += dirs[i][0];
                    nr += dirs[i][1];
                }
            }
        }
    }
    return n;
}

static bool is_insufficient_material(const pos_t *p)
{
    int wn = 0, bn = 0, wb = 0, bb = 0, wb_col = -1, bb_col = -1;
    for (int sq = 0; sq < 64; sq++) {
        int8_t pc = p->bd[sq];
        int t = abs(pc);
        if (t == P_EMPTY || t == P_KING) continue;
        if (t == P_PAWN || t == P_ROOK || t == P_QUEEN) return false;
        if (pc == P_KNIGHT) wn++;
        else if (pc == -P_KNIGHT) bn++;
        else if (pc == P_BISHOP) { wb++; wb_col = (sq_file(sq) + sq_rank(sq)) & 1; }
        else if (pc == -P_BISHOP) { bb++; bb_col = (sq_file(sq) + sq_rank(sq)) & 1; }
    }
    int tot = wn + bn + wb + bb;
    if (tot <= 1) return true;
    if (tot == 2 && wb == 1 && bb == 1 && wb_col == bb_col) return true;
    return false;
}

/* ---- tactical 2-ply CPU evaluator (solo mode vs Black) ---------------------- */
static const int pval[7] = { 0, 100, 320, 330, 500, 900, 20000 };

static const int8_t pst_pawn[64] = {
     0,  0,  0,  0,  0,  0,  0,  0,
    45, 45, 45, 45, 45, 45, 45, 45,
    12, 12, 20, 28, 28, 20, 12, 12,
     5,  6, 12, 24, 24, 12,  6,  5,
     0,  0,  4, 20, 20,  4,  0,  0,
     4, -4, -6,  4,  4, -6, -4,  4,
     4, 10, 10,-16,-16, 10, 10,  4,
     0,  0,  0,  0,  0,  0,  0,  0,
};

static const int8_t pst_knight[64] = {
   -36,-24,-18,-18,-18,-18,-24,-36,
   -24,-10,  0,  4,  4,  0,-10,-24,
   -18,  4, 12, 16, 16, 12,  4,-18,
   -18,  6, 16, 22, 22, 16,  6,-18,
   -18,  4, 16, 22, 22, 16,  4,-18,
   -18,  6, 12, 16, 16, 12,  6,-18,
   -24,-10,  0,  4,  4,  0,-10,-24,
   -36,-24,-18,-18,-18,-18,-24,-36,
};

static const int8_t pst_center[64] = {
   -12, -8, -6, -6, -6, -6, -8,-12,
    -8,  2,  4,  4,  4,  4,  2, -8,
    -6,  4,  8, 10, 10,  8,  4, -6,
    -6,  4, 10, 12, 12, 10,  4, -6,
    -6,  4, 10, 12, 12, 10,  4, -6,
    -6,  4,  8, 10, 10,  8,  4, -6,
    -8,  2,  4,  4,  4,  4,  2, -8,
   -12, -8, -6, -6, -6, -6, -8,-12,
};

static int eval_black(const pos_t *p)
{
    int sc = 0;
    for (int sq = 0; sq < 64; sq++) {
        int8_t pc = p->bd[sq];
        if (!pc) continue;
        int t = abs(pc);
        int wsq = pc > 0 ? sq : sq_of(sq_file(sq), 7 - sq_rank(sq));
        int v = pval[t];
        if (t == P_PAWN) v += pst_pawn[wsq];
        else if (t == P_KNIGHT) v += pst_knight[wsq];
        else if (t == P_BISHOP || t == P_QUEEN) v += pst_center[wsq];
        sc += pc < 0 ? v : -v;
    }
    return sc;
}

static cmove_t pick_cpu_move(void)
{
    int best_i = 0;
    int best_v = -999999;
    cmove_t reply[MAXMV];

    for (int i = 0; i < S->legal_n; i++) {
        pos_t p1 = S->pos;
        apply_move(&p1, S->legal[i]);
        int rn = gen_legal_moves(&p1, reply);
        int val;
        if (rn == 0) {
            int wk = find_king(&p1, 0);
            val = (wk >= 0 && is_sq_attacked(&p1, wk, 1)) ? 500000 : 0;
        } else {
            int worst = 999999;
            for (int j = 0; j < rn; j++) {
                pos_t p2 = p1;
                apply_move(&p2, reply[j]);
                int ev = eval_black(&p2);
                if (ev < worst) worst = ev;
                if (worst <= best_v - 12) break;
            }
            val = worst;
        }
        val += (int)(c_rand() % 9u) - 4;
        if (val > best_v) {
            best_v = val;
            best_i = i;
        }
    }
    return S->legal[best_i];
}

/* ---- visual/audio feedback -------------------------------------------------- */
static void sq_to_screen(int sq, int *sx, int *sy)
{
    int f = sq_file(sq), r = sq_rank(sq);
    if (mp_role == 1) { f = 7 - f; r = 7 - r; }
    *sx = OX + f * SQ_SZ;
    *sy = OY + r * SQ_SZ;
}

static void spawn_burst(int sq, px_t col, int count)
{
    int sx, sy;
    sq_to_screen(sq, &sx, &sy);
    int cx = sx + SQ_SZ / 2, cy = sy + SQ_SZ / 2;
    for (int i = 0; i < MAXSP && count > 0; i++) {
        if (S->sparks[i].life > 0) continue;
        float a = (float)(c_rand() & 255u) * (SP_TAU / 256.0f);
        float spd = 28.0f + (float)(c_rand() % 54u);
        S->sparks[i] = (spark_t){
            (float)cx, (float)cy, sp_cos(a) * spd, sp_sin(a) * spd,
            0.22f + (float)(c_rand() % 20u) * 0.01f, 0.42f, col,
            (uint8_t)(1 + (c_rand() & 1u)),
        };
        count--;
    }
}

static void snd_move(uint8_t flags, bool check, int end)
{
    sp_snd_flush();
    if (end == END_W_MATE || end == END_B_MATE) {
        sp_voice(SP_WV_PULSE);
        sp_tone(523, 70); sp_tone(659, 70); sp_tone(784, 70); sp_tone(1047, 180);
        return;
    }
    if (end >= END_STALE) {
        sp_voice(SP_WV_TRI);
        sp_tone(440, 80); sp_tone(392, 120);
        return;
    }
    if (check) {
        sp_voice(SP_WV_PULSE);
        sp_tone(660, 45); sp_tone(880, 75);
        return;
    }
    if (flags & MF_PROMO_Q) {
        sp_voice(SP_WV_PULSE);
        sp_tone(587, 40); sp_tone(784, 40); sp_tone(1175, 90);
        return;
    }
    if (flags & (MF_CASTLE_K | MF_CASTLE_Q)) {
        sp_voice(SP_WV_TRI);
        sp_tone(240, 22); sp_quiet(28); sp_tone(310, 28);
        return;
    }
    if (flags & MF_CAPTURE) {
        sp_voice(SP_WV_SQUARE);
        sp_noise(16);
        sp_sweep(340, 150, 38);
        return;
    }
    /* Crisp tactile wooden Staunton clack */
    sp_voice(SP_WV_TRI);
    sp_noise(8);
    sp_sweep(280, 170, 22);
}

static void commit_move(cmove_t m)
{
    static const int mat_pts[7] = { 0, 1, 3, 3, 5, 9, 0 };
    static const char pchar[7] = { ' ', ' ', 'N', 'B', 'R', 'Q', 'K' };

    int mover = S->pos.turn;
    int8_t pc = S->pos.bd[m.from];
    int8_t cap = S->pos.bd[m.to];
    if (m.flags & MF_EP)
        cap = (int8_t)(mover == 0 ? -P_PAWN : P_PAWN);

    /* Track captures & material */
    if (cap != 0) {
        int ct = abs(cap);
        if (ct >= 1 && ct <= 5) {
            if (mover == 0) { S->cap_w[ct]++; S->mat_w += mat_pts[ct]; }
            else            { S->cap_b[ct]++; S->mat_b += mat_pts[ct]; }
        }
    }

    /* Short algebraic notation for bottom ticker */
    if (m.flags & MF_CASTLE_K) {
        strcpy(S->last_note, "O-O");
    } else if (m.flags & MF_CASTLE_Q) {
        strcpy(S->last_note, "O-O-O");
    } else {
        int k = 0;
        if (abs(pc) > P_PAWN) S->last_note[k++] = pchar[abs(pc)];
        else if (cap != 0)    S->last_note[k++] = (char)('A' + sq_file(m.from));
        if (cap != 0)         S->last_note[k++] = 'X';
        S->last_note[k++] = (char)('A' + sq_file(m.to));
        S->last_note[k++] = (char)('8' - sq_rank(m.to));
        if (m.flags & MF_PROMO_Q) { S->last_note[k++] = '='; S->last_note[k++] = 'Q'; }
        S->last_note[k] = 0;
    }

    S->anim_piece = (m.flags & MF_PROMO_Q) ? (int8_t)(mover == 0 ? P_QUEEN : -P_QUEEN) : pc;
    S->anim_from = m.from;
    S->anim_to = m.to;
    S->anim_t = 1.0f;

    apply_move(&S->pos, m);
    S->last_from = m.from;
    S->last_to = m.to;
    S->sel_sq = -1;

    S->legal_n = gen_legal_moves(&S->pos, S->legal);
    S->check_sq = find_king(&S->pos, S->pos.turn);
    S->in_check = (S->check_sq >= 0) && is_sq_attacked(&S->pos, S->check_sq, 1 - S->pos.turn);

    if (S->legal_n == 0) {
        if (S->in_check) {
            S->game_end = (S->pos.turn == 1) ? END_W_MATE : END_B_MATE;
            strcat(S->last_note, "#");
        } else {
            S->game_end = END_STALE;
        }
        S->end_t = 3.0f;
    } else if (is_insufficient_material(&S->pos)) {
        S->game_end = END_INSUFF;
        S->end_t = 3.0f;
    } else if (S->pos.halfmove >= 100) {
        S->game_end = END_50MOVE;
        S->end_t = 3.0f;
    } else if (S->in_check) {
        strcat(S->last_note, "+");
    }

    if (m.flags & MF_PROMO_Q) {
        spawn_burst(m.to, SP_GOLD, 18);
        flash_t = 0.24f;
        flash_col = SP_GOLD;
    } else if (cap != 0) {
        spawn_burst(m.to, cap > 0 ? RGB(246, 236, 210) : RGB(140, 152, 174), 14);
    } else {
        spawn_burst(m.to, looks[cur_mode].inlay, 5);
    }
    if (S->in_check) {
        flash_t = 0.28f;
        flash_col = SP_RED;
    }

    snd_move(m.flags, S->in_check, S->game_end);
    S->ai_delay = 0.48f;
}

static bool has_legal_from(int sq)
{
    for (int i = 0; i < S->legal_n; i++)
        if (S->legal[i].from == sq)
            return true;
    return false;
}

static int find_legal_move(int from, int to)
{
    for (int i = 0; i < S->legal_n; i++)
        if (S->legal[i].from == from && S->legal[i].to == to)
            return i;
    return -1;
}

/* ---- lifecycle & input ------------------------------------------------------ */
static void start_mp(int mode, int role, uint32_t seed)
{
    cur_mode = sp_clampi(mode, 0, 2);
    mp_role = role;
    rng_st = seed ? seed : 0x51A7E29u;
    gtime = 0;
    intro_t = 1.6f;
    flash_t = 0;

    S = (chess_t *)sp_alloc(sizeof *S);
    if (!S) return;
    init_pos(&S->pos);
    S->sel_sq = -1;
    S->last_from = S->last_to = -1;
    S->anim_from = S->anim_to = -1;
    S->cur_f[0] = 4; S->cur_r[0] = 6;   /* e2 for White */
    S->cur_f[1] = 4; S->cur_r[1] = 1;   /* e7 for Black */
    S->legal_n = gen_legal_moves(&S->pos, S->legal);
    S->check_sq = find_king(&S->pos, 0);
}

static void start(int mode) { start_mp(mode, -1, 0xC4E551u + (uint32_t)mode * 131u); }

static void handle_player_input(const sp_in_t *in, int side)
{
    /* P1 moves in standard White orientation; P2 moves in flipped Black orientation */
    int df = 0, dr = 0;
    if (in->repeat & SP_LEFT)  df = -1;
    if (in->repeat & SP_RIGHT) df =  1;
    if (in->repeat & SP_UP)    dr = -1;
    if (in->repeat & SP_DOWN)  dr =  1;
    if (side == 1) { df = -df; dr = -dr; }

    if (df || dr) {
        int nf = sp_clampi(S->cur_f[side] + df, 0, 7);
        int nr = sp_clampi(S->cur_r[side] + dr, 0, 7);
        if (nf != S->cur_f[side] || nr != S->cur_r[side]) {
            S->cur_f[side] = nf;
            S->cur_r[side] = nr;
            /* Play subtle click only on the local player's device (or solo) */
            if (mp_role < 0 || mp_role == side) {
                sp_voice(SP_WV_TRI);
                sp_tone(780, 10);
            }
        }
    }

    if (in->pressed & SP_A) {
        if (S->sel_sq >= 0) {
            S->sel_sq = -1;
            if (mp_role < 0 || mp_role == side) sp_sfx_ui();
        }
    }

    if (in->pressed & SP_B) {
        int sq = sq_of(S->cur_f[side], S->cur_r[side]);
        int8_t pc = S->pos.bd[sq];
        bool own = (pc != 0) && ((pc > 0) == (side == 0));

        if (S->sel_sq >= 0) {
            if (sq == S->sel_sq) {
                S->sel_sq = -1;
                if (mp_role < 0 || mp_role == side) sp_sfx_ui();
            } else {
                int mi = find_legal_move(S->sel_sq, sq);
                if (mi >= 0) {
                    commit_move(S->legal[mi]);
                } else if (own && has_legal_from(sq)) {
                    S->sel_sq = sq;
                    if (mp_role < 0 || mp_role == side) {
                        sp_voice(SP_WV_TRI);
                        sp_tone(540, 18); sp_tone(720, 22);
                    }
                } else {
                    if (mp_role < 0 || mp_role == side) sp_sfx_bad();
                }
            }
        } else {
            if (own && has_legal_from(sq)) {
                S->sel_sq = sq;
                if (mp_role < 0 || mp_role == side) {
                    sp_voice(SP_WV_TRI);
                    sp_tone(540, 18); sp_tone(720, 22);
                }
            } else {
                if (mp_role < 0 || mp_role == side) sp_sfx_bad();
            }
        }
    }
}

static bool update_mp(const sp_in_t *p1, const sp_in_t *p2, float dt)
{
    if (!S) return false;
    gtime += dt;
    if (intro_t > 0) intro_t -= dt;
    if (flash_t > 0) flash_t = flash_t > dt ? flash_t - dt : 0;
    if (S->anim_t > 0) {
        S->anim_t -= dt / 0.16f;
        if (S->anim_t < 0) S->anim_t = 0;
    }

    for (int i = 0; i < MAXSP; i++) {
        spark_t *sp = &S->sparks[i];
        if (sp->life <= 0) continue;
        sp->x += sp->vx * dt;
        sp->y += sp->vy * dt;
        sp->vx *= 0.90f;
        sp->vy = sp->vy * 0.90f + 55.0f * dt;
        sp->life -= dt;
    }

    if (S->game_end != END_NONE) {
        S->end_t -= dt;
        if (S->end_t <= 0) return false;
        return true;
    }

    if (S->anim_t > 0.05f) return true;

    if (S->pos.turn == 0) {
        handle_player_input(p1, 0);
    } else if (mp_role >= 0) {
        handle_player_input(p2, 1);
    } else {
        /* Solo CPU playing Black */
        S->ai_delay -= dt;
        if (S->ai_delay <= 0 && S->legal_n > 0)
            commit_move(pick_cpu_move());
    }

    return true;
}

static bool update(const sp_in_t *in, float dt)
{
    static const sp_in_t empty;
    return update_mp(in, &empty, dt);
}

/* ---- rendering helpers ------------------------------------------------------ */
static void draw_piece_at(int x, int y, int8_t pc, bool on_dark, bool lifted)
{
    int type = abs(pc) - 1;
    if (type < 0 || type > 5) return;
    bool is_white = pc > 0;
    const char (*art)[19] = piece_art[type];

    /* Fast grounded soft pedestal shadow (direct framebuffer darken, zero sqrt overhead) */
    {
        int sy0 = y + (lifted ? 19 : 17);
        static const int8_t sx_lo[3] = { 4, 2, 5 };
        static const int8_t sx_hi[3] = { 14, 16, 13 };
        for (int dr = 0; dr < 3; dr++) {
            int py = sy0 + dr;
            if ((unsigned)py >= (unsigned)SP_H) continue;
            px_t *dst = sp_fb + py * SP_W;
            int a = x + sx_lo[dr], b = x + sx_hi[dr];
            if (a < 0) a = 0;
            if (b > SP_W) b = SP_W;
            for (int px = a; px < b; px++) {
                px_t p = dst[px];
                px_t half = (px_t)((p >> 1) & 0x7BEFu);
                dst[px] = (px_t)(half + ((half >> 1) & 0x39E7u));   /* ~75% brightness */
            }
        }
    }

    px_t c_out, c_shd, c_mid, c_hi;
    if (is_white) {
        c_out = RGB(34, 28, 24);
        c_shd = RGB(192, 180, 160);
        c_mid = RGB(246, 240, 226);
        c_hi  = RGB(255, 253, 248);
    } else {
        c_out = RGB(16, 18, 24);
        c_shd = RGB(34, 38, 48);
        c_mid = RGB(62, 68, 84);
        c_hi  = RGB(148, 158, 180);
    }

    int r0 = y < 0 ? -y : 0;
    int r1 = y + 20 > SP_H ? SP_H - y : 20;
    int c0 = x < 0 ? -x : 0;
    int c1 = x + 18 > SP_W ? SP_W - x : 18;

    /* Single-pass direct framebuffer blit (10x faster than per-pixel sp_px calls) */
    if (!is_white && on_dark) {
        const px_t rim = RGB(194, 202, 214);
        for (int r = r0; r < r1; r++) {
            px_t *dst = sp_fb + (y + r) * SP_W + x;
            const char *row = art[r];
            const char *up  = r > 0 ? art[r - 1] : NULL;
            const char *dn  = r < 19 ? art[r + 1] : NULL;
            for (int c = c0; c < c1; c++) {
                char ch = row[c];
                if (ch == '.') {
                    if ((up && up[c] == '#') || (dn && dn[c] == '#') ||
                        (c > 0 && row[c - 1] == '#') || (c < 17 && row[c + 1] == '#'))
                        dst[c] = rim;
                } else {
                    dst[c] = (ch == '#') ? c_out : (ch == 's') ? c_shd : (ch == 'm') ? c_mid : c_hi;
                }
            }
        }
    } else {
        for (int r = r0; r < r1; r++) {
            px_t *dst = sp_fb + (y + r) * SP_W + x;
            const char *row = art[r];
            for (int c = c0; c < c1; c++) {
                char ch = row[c];
                if (ch == '.') continue;
                dst[c] = (ch == '#') ? c_out : (ch == 's') ? c_shd : (ch == 'm') ? c_mid : c_hi;
            }
        }
    }
}

static void draw_square_bg(const board_look_t *lk, int sx, int sy, int f, int r, int mode)
{
    bool dark = ((f + r) & 1) != 0;
    px_t base = dark ? lk->sq_dark : lk->sq_light;
    px_t grain = dark ? lk->grain_d : lk->grain_l;
    sp_fill(sx, sy, SQ_SZ, SQ_SZ, base);

    if (mode == 1) {
        /* Subtle horizontal walnut/maple woodgrain streaks */
        uint32_t h = sp_hash((uint32_t)(r * 31 + f * 17 + 7));
        for (int y = 2; y < SQ_SZ; y += 4) {
            int off = (int)((h >> (y & 15)) & 3u);
            sp_fill(sx, sy + y + (off & 1), SQ_SZ, 1, grain);
        }
    } else if (mode == 0) {
        /* Subtle matte club vinyl micro-texture on dark squares */
        if (dark) {
            sp_fill(sx, sy + SQ_SZ - 1, SQ_SZ, 1, grain);
            sp_fill(sx + SQ_SZ - 1, sy, 1, SQ_SZ, grain);
        }
    } else {
        /* Brushed slate hairline sheen */
        sp_fill(sx, sy, SQ_SZ, 1, sp_mix(base, SP_WHITE, 14));
        sp_fill(sx, sy + SQ_SZ - 1, SQ_SZ, 1, grain);
    }
}

static void draw_corner_brackets(int sx, int sy, int sz, px_t col)
{
    int l = 5;
    /* Top-left */
    sp_fill(sx + 1, sy + 1, l, 2, col); sp_fill(sx + 1, sy + 1, 2, l, col);
    /* Top-right */
    sp_fill(sx + sz - 1 - l, sy + 1, l, 2, col); sp_fill(sx + sz - 3, sy + 1, 2, l, col);
    /* Bottom-left */
    sp_fill(sx + 1, sy + sz - 3, l, 2, col); sp_fill(sx + 1, sy + sz - 1 - l, 2, l, col);
    /* Bottom-right */
    sp_fill(sx + sz - 1 - l, sy + sz - 3, l, 2, col); sp_fill(sx + sz - 3, sy + sz - 1 - l, 2, l, col);
}

static void draw_cursor_frame(int sx, int sy, px_t col)
{
    int pulse = 180 + (int)(sp_sin(gtime * 7.5f) * 60.0f);
    px_t c = sp_mix(col, SP_WHITE, sp_clampi(pulse - 180, 0, 90));
    sp_frame(sx, sy, SQ_SZ, SQ_SZ, c);
    sp_frame(sx + 1, sy + 1, SQ_SZ - 2, SQ_SZ - 2, c);
    /* Corner tick accents */
    sp_px(sx + 2, sy + 2, SP_WHITE);
    sp_px(sx + SQ_SZ - 3, sy + 2, SP_WHITE);
    sp_px(sx + 2, sy + SQ_SZ - 3, SP_WHITE);
    sp_px(sx + SQ_SZ - 3, sy + SQ_SZ - 3, SP_WHITE);
}

static void draw(void)
{
    const board_look_t *lk = &looks[cur_mode];
    if (!S) {
        sp_clear(lk->bg_top);
        sp_text_c(SP_F_M, SP_W / 2, 130, "OUT OF MEMORY", SP_RED);
        return;
    }

    /* Outer margins only (avoid overdrawing the 212x207 board frame!) */
    int fx = OX - 10, fy = OY - 7, fw = SQ_SZ * 8 + 20, fh = SQ_SZ * 8 + 15;
    sp_fill(0, 0, SP_W, fy, lk->bg_top);
    sp_fill(0, fy + fh, SP_W, SP_H - (fy + fh), lk->bg_bot);
    sp_fill(0, fy, fx, 140 - fy, lk->bg_top);
    sp_fill(0, 140, fx, fy + fh - 140, lk->bg_bot);
    sp_fill(fx + fw, fy, SP_W - (fx + fw), 140 - fy, lk->bg_top);
    sp_fill(fx + fw, 140, SP_W - (fx + fw), fy + fh - 140, lk->bg_bot);

    /* Beveled outer tournament board frame — 4 rim strips only (zero board overdraw) */
    sp_fill(fx, fy, fw, OY - fy, lk->frame);
    sp_fill(fx, OY + SQ_SZ * 8, fw, (fy + fh) - (OY + SQ_SZ * 8), lk->frame);
    sp_fill(fx, OY, OX - fx, SQ_SZ * 8, lk->frame);
    sp_fill(OX + SQ_SZ * 8, OY, (fx + fw) - (OX + SQ_SZ * 8), SQ_SZ * 8, lk->frame);
    sp_fill(fx, fy, fw, 2, lk->frame_hi);
    sp_fill(fx, fy, 2, fh, lk->frame_hi);
    sp_fill(fx, fy + fh - 2, fw, 2, lk->frame_lo);
    sp_fill(fx + fw - 2, fy, 2, fh, lk->frame_lo);
    sp_frame(OX - 1, OY - 1, SQ_SZ * 8 + 2, SQ_SZ * 8 + 2, lk->inlay);

    bool flip = (mp_role == 1);

    /* Algebraic coordinates along left (1..8) and bottom (A..H) rims */
    for (int i = 0; i < 8; i++) {
        int rank_digit = flip ? i : (7 - i);          /* 0='1' .. 7='8' */
        int file_idx   = flip ? (7 - i) : i;          /* 0='A' .. 7='H' */
        draw_mini_glyph(OX - 6, OY + i * SQ_SZ + 9, mini_digits[rank_digit], lk->coord);
        draw_mini_glyph(OX + i * SQ_SZ + 10, OY + SQ_SZ * 8 + 2, mini_letters[file_idx], lk->coord);
    }

    /* Precompute legal destination lookup for selected piece */
    uint8_t dest_kind[64];
    memset(dest_kind, 0, sizeof dest_kind);
    if (S->sel_sq >= 0) {
        for (int i = 0; i < S->legal_n; i++) {
            if (S->legal[i].from == S->sel_sq)
                dest_kind[S->legal[i].to] = (S->legal[i].flags & MF_CAPTURE) ? 2 : 1;
        }
    }

    /* Squares & highlights */
    for (int sr = 0; sr < 8; sr++) {
        for (int sc = 0; sc < 8; sc++) {
            int f = flip ? (7 - sc) : sc;
            int r = flip ? (7 - sr) : sr;
            int sq = sq_of(f, r);
            int sx = OX + sc * SQ_SZ;
            int sy = OY + sr * SQ_SZ;

            draw_square_bg(lk, sx, sy, f, r, cur_mode);

            /* Last-move translucent highlight */
            if (sq == S->last_from || sq == S->last_to) {
                bool dark = ((f + r) & 1) != 0;
                px_t base = dark ? lk->sq_dark : lk->sq_light;
                sp_fill(sx, sy, SQ_SZ, SQ_SZ, sp_mix(base, lk->last_tint, sq == S->last_to ? 96 : 64));
            }

            /* Pulsing crimson check highlight on King's square */
            if (S->in_check && sq == S->check_sq) {
                int p = 110 + (int)(sp_sin(gtime * 10.0f) * 55.0f);
                bool dark = ((f + r) & 1) != 0;
                px_t base = dark ? lk->sq_dark : lk->sq_light;
                sp_fill(sx, sy, SQ_SZ, SQ_SZ, sp_mix(base, SP_RED, p));
                sp_frame(sx, sy, SQ_SZ, SQ_SZ, RGB(255, 110, 120));
                sp_frame(sx + 1, sy + 1, SQ_SZ - 2, SQ_SZ - 2, SP_RED);
            }

            /* Selected square golden highlight */
            if (sq == S->sel_sq) {
                sp_frame(sx, sy, SQ_SZ, SQ_SZ, lk->sel_col);
                sp_frame(sx + 1, sy + 1, SQ_SZ - 2, SQ_SZ - 2, lk->sel_col);
            }

            /* Legal move markers */
            if (dest_kind[sq] == 1) {
                bool dark = ((f + r) & 1) != 0;
                px_t dot_c = dark ? RGB(248, 224, 110) : RGB(56, 76, 58);
                sp_disc(sx + SQ_SZ / 2, sy + SQ_SZ / 2, 3, dot_c);
                sp_px(sx + SQ_SZ / 2 - 1, sy + SQ_SZ / 2 - 1, SP_WHITE);
            } else if (dest_kind[sq] == 2) {
                draw_corner_brackets(sx, sy, SQ_SZ, RGB(242, 68, 72));
            }
        }
    }

    /* Static pieces (skip moving piece during slide animation) */
    for (int sr = 0; sr < 8; sr++) {
        for (int sc = 0; sc < 8; sc++) {
            int f = flip ? (7 - sc) : sc;
            int r = flip ? (7 - sr) : sr;
            int sq = sq_of(f, r);
            if (S->anim_t > 0 && sq == S->anim_to) continue;
            int8_t pc = S->pos.bd[sq];
            if (!pc) continue;
            int sx = OX + sc * SQ_SZ;
            int sy = OY + sr * SQ_SZ;
            bool dark = ((f + r) & 1) != 0;
            bool lifted = (sq == S->sel_sq);
            draw_piece_at(sx + 3, sy + (lifted ? 0 : 2), pc, dark, lifted);
        }
    }

    /* Sliding animated piece on top */
    if (S->anim_t > 0 && S->anim_piece != 0) {
        int x0, y0, x1, y1;
        sq_to_screen(S->anim_from, &x0, &y0);
        sq_to_screen(S->anim_to, &x1, &y1);
        float u = 1.0f - S->anim_t;
        float ease = u * u * (3.0f - 2.0f * u);
        int ax = (int)lroundf(sp_lerp((float)x0, (float)x1, ease));
        int ay = (int)lroundf(sp_lerp((float)y0, (float)y1, ease) - sp_sin(u * SP_PI) * 5.0f);
        bool dark = ((sq_file(S->anim_to) + sq_rank(S->anim_to)) & 1) != 0;
        draw_piece_at(ax + 3, ay + 1, S->anim_piece, dark, true);
    }

    /* Active player's cursor (only when it's a human turn to act) */
    if (S->game_end == END_NONE && S->anim_t <= 0.05f) {
        bool show_cur = (mp_role < 0 && S->pos.turn == 0) || (mp_role >= 0);
        if (show_cur) {
            int side = S->pos.turn;
            int csq = sq_of(S->cur_f[side], S->cur_r[side]);
            int cx, cy;
            sq_to_screen(csq, &cx, &cy);
            bool my_turn = (mp_role < 0 && side == 0) || (mp_role == side);
            px_t cc = my_turn ? (S->sel_sq >= 0 ? lk->sel_col : lk->cur_col) : RGB(180, 186, 198);
            draw_cursor_frame(cx, cy, cc);
        }
    }

    /* Particles & impact flash */
    for (int i = 0; i < MAXSP; i++) {
        const spark_t *sp = &S->sparks[i];
        if (sp->life <= 0) continue;
        sp_fill((int)sp->x, (int)sp->y, sp->sz, sp->sz, sp->col);
    }
    if (flash_t > 0.01f)
        sp_fill_add(OX, OY, SQ_SZ * 8, SQ_SZ * 8, sp_scale(flash_col, (int)(flash_t * 210.0f)));

    /* Top HUD row (separate buffers!) */
    char vw[12], vb[12], vt[12];
    int adv = S->mat_w - S->mat_b;
    if (adv > 0) snprintf(vw, sizeof vw, "+%d", adv);
    else         snprintf(vw, sizeof vw, "%d", S->mat_w);
    if (adv < 0) snprintf(vb, sizeof vb, "+%d", -adv);
    else         snprintf(vb, sizeof vb, "%d", S->mat_b);
    if (S->game_end != END_NONE)      snprintf(vt, sizeof vt, "END");
    else if (S->in_check)             snprintf(vt, sizeof vt, "CHK");
    else if (S->pos.turn == 0)        snprintf(vt, sizeof vt, "W");
    else                              snprintf(vt, sizeof vt, "B");
    sp_hud_row("WHITE", vw, "BLACK", vb, "TURN", vt);

    /* Bottom status & captured material strip (x=42..198, y=254..271 — 100% safe!) */
    {
        int bx = 42, by = 254, bw = 156, bh = 17;
        px_t edge = S->in_check ? SP_RED : (S->pos.turn == 0 ? RGB(238, 232, 212) : lk->inlay);
        sp_fill(bx, by, bw, bh, sp_th.bg2);
        sp_frame(bx, by, bw, bh, edge);

        const char *status;
        px_t scol = SP_TEXT;
        if (S->game_end == END_W_MATE)      { status = "CHECKMATE!"; scol = SP_GOLD; }
        else if (S->game_end == END_B_MATE) { status = "CHECKMATE!"; scol = SP_RED; }
        else if (S->game_end == END_STALE)  { status = "STALEMATE";  scol = SP_GOLD; }
        else if (S->game_end >= END_INSUFF) { status = "DRAW";       scol = SP_GOLD; }
        else if (S->in_check)               { status = "CHECK!";     scol = SP_RED; }
        else if (S->pos.turn == 0) {
            status = (mp_role == 1) ? "WHITE TURN" : "WHITE TURN";
            scol = RGB(248, 244, 230);
        } else {
            status = (mp_role < 0) ? "CPU THINKING" : "BLACK TURN";
            scol = RGB(188, 206, 228);
        }
        sp_text(SP_F_S, bx + 6, by + 4, status, scol);

        /* Right side of strip: last algebraic move & captured pips */
        if (S->last_note[0])
            sp_text_r(SP_F_S, bx + bw - 6, by + 4, S->last_note, lk->inlay);
    }

    /* End-of-match or intro banner */
    if (S->game_end != END_NONE) {
        const char *top = "DRAW";
        const char *sub = "TOURNAMENT RESULT";
        px_t col = SP_GOLD;
        if (S->game_end == END_W_MATE) {
            bool i_won = (mp_role != 1);
            top = (mp_role >= 0) ? (i_won ? "YOU WIN!" : "WHITE WINS") : "CHECKMATE!";
            sub = "WHITE VICTORIOUS";
            col = i_won ? SP_GREEN : SP_RED;
        } else if (S->game_end == END_B_MATE) {
            bool i_won = (mp_role == 1);
            top = (mp_role >= 0) ? (i_won ? "YOU WIN!" : "BLACK WINS") : "CHECKMATED";
            sub = "BLACK VICTORIOUS";
            col = i_won ? SP_GREEN : SP_RED;
        } else if (S->game_end == END_STALE) {
            top = "STALEMATE"; sub = "NO LEGAL MOVES";
        } else if (S->game_end == END_INSUFF) {
            top = "DRAW"; sub = "INSUFFICIENT MATERIAL";
        } else {
            top = "DRAW"; sub = "50-MOVE RULE";
        }
        sp_banner(SP_W / 2, 124, top, col);
        sp_banner(SP_W / 2, 148, sub, SP_TEXT);
    } else if (intro_t > 0) {
        sp_banner(SP_W / 2, 124, mp_role >= 0 ? "2P LINK CHESS" : "TOURNAMENT CHESS", sp_th.bright);
        sp_banner(SP_W / 2, 148,
                  mp_role == 1 ? "YOU PLAY BLACK" : "YOU PLAY WHITE",
                  mp_role == 1 ? RGB(178, 198, 224) : RGB(252, 246, 226));
    }
}

static int32_t score(void)
{
    if (!S) return 0;
    if (mp_role == 1) return (int32_t)S->mat_b;
    return (int32_t)S->mat_w;
}

static const char *verdict(void)
{
    if (!S) return "GAME OVER";
    if (S->game_end == END_W_MATE) return mp_role == 1 ? "WHITE WINS" : "CHECKMATE!";
    if (S->game_end == END_B_MATE) return mp_role == 1 ? "CHECKMATE!" : "BLACK WINS";
    if (S->game_end == END_STALE)  return "STALEMATE";
    return "DRAW";
}

/* ---- world palette, launcher icon, parade mascot, baroque song -------------- */
static const sp_pal_t pal[3] = {
    /* accent            bright              bg             bg2 */
    { { 110, 198, 124 }, { 236, 246, 224 }, { 16, 26, 20 }, { 26, 42, 32 } }, /* CLUB */
    { { 218, 166, 98  }, { 252, 236, 204 }, { 28, 18, 12 }, { 46, 30, 20 } }, /* WOOD */
    { { 146, 178, 214 }, { 232, 240, 250 }, { 18, 22, 28 }, { 30, 36, 46 } }, /* SLATE */
};

/* Mode-aware Staunton closeup strictly clipped to [cx-99..cx+99, cy-49..cy+49] */
static void icon(int cx, int cy, float t)
{
    int m = 0;
    for (int i = 1; i < 3; i++)
        if (sp_th.accent == RGB(pal[i].accent[0], pal[i].accent[1], pal[i].accent[2]))
            m = i;
    const board_look_t *lk = &looks[m];

    int bx = cx - 98, by = cy - 46, bw = 196, bh = 92;
    sp_fill(bx, by, bw, bh, lk->frame);
    sp_frame(bx, by, bw, bh, lk->frame_hi);
    sp_frame(bx + 3, by + 3, bw - 6, bh - 6, lk->inlay);

    /* 7 x 3 visible board squares (24x24 each inside inner area) */
    int ox = cx - 84, oy = cy - 36;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 7; c++) {
            draw_square_bg(lk, ox + c * 24, oy + r * 24, c, r, m);
        }
    }

    /* Animated legal Knight L-move Royal Fork: (col 2, row 2) -> (col 3, row 0) (dc=+1, dr=-2)!
     * Attacks Black Rook at (1, 1) and puts Black King at (5, 1) in CHECK! */
    float cyc = fmodf(t * 0.50f, 2.0f);
    float u = cyc < 1.0f ? cyc : 2.0f - cyc;
    float smooth = sp_clampf((u - 0.18f) / 0.64f, 0.0f, 1.0f);
    float ease = smooth * smooth * (3.0f - 2.0f * smooth);
    bool landed = (smooth >= 0.96f);

    /* Destination square highlight & Royal Fork CHECK / attack cues when Knight lands */
    int tx = ox + 3 * 24, ty = oy + 0 * 24;
    if (landed) {
        sp_fill(tx, ty, 24, 24, sp_mix(lk->sq_dark, lk->last_tint, 96));
        /* Pulsing crimson CHECK highlight on Black King at (5, 1) */
        int ksx = ox + 5 * 24, ksy = oy + 1 * 24;
        int p = 115 + (int)(sp_sin(t * 12.0f) * 45.0f);
        sp_fill(ksx, ksy, 24, 24, sp_mix(lk->sq_light, SP_RED, p));
        sp_frame(ksx, ksy, 24, 24, RGB(255, 118, 128));
        /* Capture target brackets on forked Black Rook at (1, 1) */
        draw_corner_brackets(ox + 1 * 24, oy + 1 * 24, 24, RGB(242, 68, 72));
    } else if (smooth <= 0.02f) {
        /* Legal destination dot on (3, 0) right before leap */
        sp_disc(tx + 12, ty + 12, 3, RGB(248, 224, 110));
        sp_px(tx + 11, ty + 11, SP_WHITE);
    }

    /* Classic Staunton pieces in a real Royal Fork position */
    draw_piece_at(ox + 1 * 24 + 3, oy + 1 * 24 + 2, -P_ROOK, false, false);
    draw_piece_at(ox + 5 * 24 + 3, oy + 1 * 24 + 2, -P_KING, false, false);
    draw_piece_at(ox + 0 * 24 + 3, oy + 2 * 24 + 2,  P_KING, false, false);
    draw_piece_at(ox + 5 * 24 + 3, oy + 2 * 24 + 2,  P_PAWN, true, false);

    int kx = (int)lroundf(sp_lerp((float)(ox + 2 * 24 + 3), (float)(ox + 3 * 24 + 3), ease));
    int ky = (int)lroundf(sp_lerp((float)(oy + 2 * 24 + 2), (float)(oy + 0 * 24 + 2), ease)
                          - sp_sin(smooth * SP_PI) * 11.0f);
    draw_piece_at(kx, ky, P_KNIGHT, false, smooth > 0.02f && smooth < 0.98f);
}

/* Parade mascot: crisp ivory Staunton Knight hopping to the right (own fixed RGB only) */
static void mascot(int x, int y, float t)
{
    float hop = fabsf(sp_sin(t * 4.4f));
    int lift = (int)lroundf(hop * 9.0f);
    int px = x - 9;
    int py = y - 20 - lift;
    sp_shadow_ellipse(x, y - 1, 8 - lift / 3, 2, 180);

    const char (*art)[19] = piece_art[1];   /* Knight, mirrored horizontally to face RIGHT */
    px_t c_out = RGB(34, 28, 24);
    px_t c_shd = RGB(192, 180, 160);
    px_t c_mid = RGB(246, 240, 226);
    px_t c_hi  = RGB(255, 253, 248);

    for (int r = 0; r < 20; r++) {
        for (int c = 0; c < 18; c++) {
            char ch = art[r][17 - c];
            if (ch == '.') continue;
            px_t col = (ch == '#') ? c_out : (ch == 's') ? c_shd : (ch == 'm') ? c_mid : c_hi;
            sp_px(px + c, py + r, col);
        }
    }
}

/* Baroque harpsichord minuet in D minor: 16 bars, exact 64.00 quarter notes per voice */
static const sp_song_t song = {
    .bpm = 108, .wave = { SP_WV_THIN, SP_WV_TRI }, .vol = { 8, 9 },
    .ch = {
        /* Voice 0: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o5 d4 a4 f g a f | e4 a4 g4 f e | f4 d4 e f g e | f e d c+ d4 r4 |"
        " a4 >d< a b- a g f | g4 >c< g a g f e | f g a b- a g f e | e4 c+4 d4 r4 |"
        " o5 f4 a4 >c< b- a g | a4 f4 g4 e4 | d4 f4 a g f e | f4 d4 c+4 r4 |"
        " b- a g f g a b- g | a g f e f g a f | g f e d c+ e a g | f e d4 d4 r4",
        /* Voice 1: 16 bars x 4.0 beats = 64.00 quarter notes */
        "l8 o3 d4 f4 a4 d4 | c+4 e4 a4 c+4 | d4 f4 g4 a4 | d4 a4 d4 r4 |"
        " f4 a4 g4 b-4 | e4 g4 f4 a4 | d4 b-4 a4 g4 | a4 e4 d4 r4 |"
        " f4 c4 f4 g4 | f4 d4 e4 c4 | d4 f4 g4 a4 | d4 f4 a4 r4 |"
        " g4 b-4 e4 g4 | f4 a4 d4 f4 | e4 g4 a4 a4 | d4 a4 d4 r4",
    },
};

const sp_game_t game_chess = {
    .name = "TOURNAMENT CHESS",
    .sub = "STAUNTON 2P CHESS",
    .pal = pal,
    .ui = SP_UI_BLOCK,
    .song = &song,
    .help = {
        "STICK: MOVE CURSOR ON BOARD",
        "B: PICK PIECE / CONFIRM MOVE",
        "A: CANCEL  2P AUTO-FLIPS P2",
    },
    .unit = " PTS",
    .decimals = 0,
    .start = start,
    .update = update,
    .draw = draw,
    .score = score,
    .verdict = verdict,
    .icon = icon,
    .mascot = mascot,
    .modes = { "CLUB", "WOOD", "SLATE" },
    .start_mp = start_mp,
    .update_mp = update_mp,
};

#ifdef SP_HOST
/* Host test hook for verifying P2 flipped board & game internals */
int chess_dbg(int what, int a, int b);
int chess_dbg(int what, int a, int b)
{
    if (!S) return -1;
    switch (what) {
    case 0: return S->pos.turn;
    case 1: return S->legal_n;
    case 2: return S->pos.bd[a & 63];
    case 3: mp_role = a; return mp_role;
    case 4: return S->game_end;
    case 5: return S->in_check ? 1 : 0;
    default: return (int)(a + b);
    }
}
#endif
