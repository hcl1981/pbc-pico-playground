/* sp_link.c -- 2-player USB-C background auto-launch lobby + 60 Hz lockstep.
 *
 * Non-blocking 1 ms timer lobby modeled directly after pbc_lobby.c, combined
 * with pbc_lockstep.c stop-and-wait 60 Hz input exchange over usblink.
 */
#include <string.h>
#include "sp_link.h"
#include "pbc/usblink.h"

#ifdef SP_HOST
extern uint32_t plat_ms(void);
#define NOW_MS()    plat_ms()
#define NOW_US()    (plat_ms() * 1000u)
#define LOCK()      0u
#define UNLOCK(s)   ((void)(s))
#define IN_RAM(f)   f
#else
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "hardware/sync.h"
#define NOW_MS()    to_ms_since_boot(get_absolute_time())
#define NOW_US()    time_us_32()
#define LOCK()      save_and_disable_interrupts()
#define UNLOCK(s)   restore_interrupts(s)
#define IN_RAM(f)   __not_in_flash_func(f)
#endif

#define PROTO_VER       3
#define KNOCK_MS        5u
#define PING_EVERY_MS   650u
#define PING_SPREAD_MS  500u
#define OFFER_EVERY_MS  25u
#define HOLD_MS         20u
#define SEEN_MS         2800u
#define GO_FALLBACK_MS  260u

#define ATTENTION_US    80000u
#define LOST_US         3500000u
#define FIRST_FRAME_US  6000000u

enum {
    PK_NONE   = 0,
    PK_PING   = 1,
    PK_PONG   = 2,
    PK_OFFER  = 3,
    PK_ACCEPT = 4,
    PK_BUSY   = 5,
    PK_GO     = 6,
    PK_GO_ACK = 7,
    PK_FRAME  = 8,
};

enum {
    OFFER_NONE = 0,
    OFFER_ASK  = 1,
    OFFER_GO   = 2,
};

typedef struct {
    uint32_t id;
    uint32_t nonce;
    uint32_t seq;
    uint32_t seed;
    uint16_t input;
    uint16_t input_prev;
    uint8_t  type;
    uint8_t  game;
    uint8_t  mode;
    uint8_t  mark[3];               /* 'P', 'G', PROTO_VER */
} lk_pkt_t;

static struct {
    bool          bg_on;
    bool          in_game;
    bool          knocking;
    bool          seen;
    bool          ready;
    bool          master;
    uint32_t      my_id;
    uint32_t      rnd;
    uint32_t      nonce;
    uint32_t      next_ms;
    uint32_t      hold_ms;
    uint32_t      knock_ms;
    uint32_t      seen_ms;
    uint32_t      go_ms;
    int           offer;            /* OFFER_NONE / OFFER_ASK / OFFER_GO */
    sp_link_cfg_t mine;
    sp_link_cfg_t cfg;
    /* incoming accepted offer tracking */
    bool          in_valid;
    uint32_t      in_id;
    uint32_t      in_nonce;
    uint32_t      in_ms;
    /* lockstep gameplay state */
    bool          started;
    uint32_t      seq;
    uint16_t      input;
    uint16_t      input_prev;
    bool          got;
    uint16_t      remote;
} L;

#ifndef SP_HOST
static repeating_timer_t bg_timer;
static bool bg_timer_on;
#endif

static uint32_t device_id(void)
{
#ifdef SP_HOST
    uint32_t h = 0x50430001u ^ (plat_ms() * 2654435761u);
    return h ? h : 1u;
#else
    pico_unique_board_id_t uid;
    pico_get_unique_board_id(&uid);
    uint32_t h = 2166136261u;
    for (int i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++) {
        h ^= uid.id[i];
        h *= 16777619u;
    }
    return h ? h : 1u;
#endif
}

static uint32_t next_rnd(void)
{
    L.rnd = L.rnd * 1103515245u + 12345u;
    return L.rnd >> 16;
}

static inline bool IN_RAM(pkt_ok)(const lk_pkt_t *p)
{
    return p->mark[0] == 'P' && p->mark[1] == 'G' && p->mark[2] == PROTO_VER;
}

static inline void IN_RAM(pkt_mark)(lk_pkt_t *p)
{
    p->mark[0] = 'P';
    p->mark[1] = 'G';
    p->mark[2] = PROTO_VER;
}

static void saw_partner(uint32_t now)
{
    L.seen = true;
    L.seen_ms = now;
}

static void schedule_knock(uint32_t now)
{
    L.next_ms = now + (L.offer != OFFER_NONE ? OFFER_EVERY_MS
                                             : PING_EVERY_MS + (next_rnd() % PING_SPREAD_MS));
}

/* ---- Lobby Slave Callback (runs with interrupts off while Master waits) ---- */
static int IN_RAM(lobby_slave_cb)(int rxlen, void *user)
{
    lk_pkt_t **pp = (lk_pkt_t **)user;
    const lk_pkt_t *rx = pp[0];
    lk_pkt_t *tx = pp[1];
    uint32_t now = NOW_MS();

    memset(tx, 0, sizeof *tx);
    pkt_mark(tx);
    tx->id = L.my_id;
    if (rxlen != (int)sizeof *rx || !pkt_ok(rx))
        return (int)sizeof *tx;

    tx->nonce = rx->nonce;
    saw_partner(now);

    if (rx->type == PK_PING) {
        tx->type = PK_PONG;
    } else if (rx->type == PK_OFFER) {
        /* If we are also offering at the exact same moment, lower ID wins! */
        if (L.offer != OFFER_NONE) {
            if (L.my_id < rx->id) {
                tx->type = PK_BUSY;
                return (int)sizeof *tx;
            }
            /* Partner wins tie-break (or equal ID: initiator wins): withdraw our offer */
            L.offer = OFFER_NONE;
        }
        /* Auto-accept partner's game immediately! */
        L.in_valid = true;
        L.in_id = rx->id;
        L.in_nonce = rx->nonce;
        L.in_ms = now;
        L.cfg.game = rx->game;
        L.cfg.mode = rx->mode;
        L.cfg.seed = rx->seed;
        tx->type = PK_ACCEPT;
        tx->game = rx->game;
        tx->mode = rx->mode;
        tx->seed = rx->seed;
    } else if (rx->type == PK_GO) {
        L.offer = OFFER_NONE;
        L.in_valid = false;
        L.cfg.game = rx->game;
        L.cfg.mode = rx->mode;
        L.cfg.seed = rx->seed;
        L.master = false;
        L.ready = true;
        tx->type = PK_GO_ACK;
        tx->game = rx->game;
        tx->mode = rx->mode;
        tx->seed = rx->seed;
    } else if (rx->type == PK_FRAME && L.in_valid && rx->seq == 0) {
        /* Partner already transitioned to frame 0 after PK_GO_ACK got lost: follow! */
        L.offer = OFFER_NONE;
        L.in_valid = false;
        L.master = false;
        L.ready = true;
        tx->type = PK_GO_ACK;
    }
    return (int)sizeof *tx;
}

static void lobby_master_finish(uint32_t now)
{
    static lk_pkt_t tx, rx;
    memset(&tx, 0, sizeof tx);
    pkt_mark(&tx);
    tx.id = L.my_id;
    tx.nonce = L.nonce;
    if (L.offer == OFFER_ASK) {
        tx.type = PK_OFFER;
        tx.game = L.mine.game;
        tx.mode = L.mine.mode;
        tx.seed = L.mine.seed;
    } else if (L.offer == OFFER_GO) {
        tx.type = PK_GO;
        tx.game = L.mine.game;
        tx.mode = L.mine.mode;
        tx.seed = L.mine.seed;
    } else {
        tx.type = PK_PING;
    }

    memset(&rx, 0, sizeof rx);
    int n = usblink_master_finish_exchange(&tx, (int)sizeof tx, &rx, (int)sizeof rx);
    if (n != (int)sizeof rx || !pkt_ok(&rx))
        return;
    saw_partner(now);

    if (tx.type == PK_OFFER && rx.nonce == L.nonce) {
        if (rx.type == PK_ACCEPT) {
            L.offer = OFFER_GO;
            L.go_ms = now;
            L.cfg = L.mine;
        }
        /* PK_BUSY: keep listening; partner's PK_OFFER will arrive shortly */
    } else if (tx.type == PK_GO && rx.nonce == L.nonce && rx.type == PK_GO_ACK) {
        L.offer = OFFER_NONE;
        L.cfg = L.mine;
        L.master = true;
        L.ready = true;
    }
}

/* Called every 1 ms from hardware timer while in menus/lobby. Never blocks. */
static void bg_tick(void)
{
    if (!L.bg_on || L.in_game || L.ready)
        return;

    uint32_t now = NOW_MS();
    if (L.seen && now - L.seen_ms > SEEN_MS)
        L.seen = false;
    if (L.in_valid && now - L.in_ms > 1500u)
        L.in_valid = false;
    if (L.offer == OFFER_GO && now - L.go_ms > GO_FALLBACK_MS) {
        /* If PK_GO_ACK dropped, partner already launched; proceed to lockstep */
        L.offer = OFFER_NONE;
        L.cfg = L.mine;
        L.master = true;
        L.ready = true;
        return;
    }

    if (L.knocking) {
        if (usblink_master_slave_ready()) {
            L.knocking = false;
            lobby_master_finish(now);
            schedule_knock(now);
        } else if (now - L.knock_ms > KNOCK_MS) {
            L.knocking = false;
            usblink_master_abort();
        }
        return;
    }

    if ((int32_t)(now - L.hold_ms) < 0)
        return;

    if (usblink_slave_request_pending()) {
        static lk_pkt_t rx, tx;
        lk_pkt_t *pp[2] = { &rx, &tx };
        int r = usblink_slave_exchange_cb(&rx, (int)sizeof rx, &tx, (int)sizeof tx, lobby_slave_cb, pp);
        if (r < 0 && r != -4)
            L.hold_ms = now + HOLD_MS;
        return;
    }

    if ((int32_t)(now - L.next_ms) >= 0) {
        if (usblink_master_begin_attention()) {
            L.knocking = true;
            L.knock_ms = now;
        }
        schedule_knock(now);
    }
}

#ifndef SP_HOST
static bool on_bg_timer(repeating_timer_t *t)
{
    (void)t;
    bg_tick();
    return true;
}
#endif

static void stop_timer(void)
{
#ifndef SP_HOST
    if (bg_timer_on)
        cancel_repeating_timer(&bg_timer);
    bg_timer_on = false;
#endif
    L.knocking = false;
    usblink_master_abort();
}

/* ---- Public Lobby API ------------------------------------------------------ */
bool sp_link_vbus_present(void)
{
    return usblink_vbus_present();
}

void sp_link_bg_start(void)
{
    if (L.bg_on || L.in_game)
        return;
    memset(&L, 0, sizeof L);
    L.my_id = device_id();
    L.rnd = L.my_id ^ NOW_US() ^ 0x9E3779B9u;
    uint32_t now = NOW_MS();
    L.hold_ms = now;
    L.next_ms = now + (next_rnd() % PING_EVERY_MS);
    usblink_init();
    L.bg_on = true;
#ifndef SP_HOST
    bg_timer_on = add_repeating_timer_ms(1, on_bg_timer, NULL, &bg_timer);
#endif
}

void sp_link_bg_stop(void)
{
    if (!L.bg_on)
        return;
    stop_timer();
    L.bg_on = false;
    if (!L.in_game)
        usblink_deinit();
}

bool sp_link_bg_active(void)    { return L.bg_on; }
bool sp_link_partner_seen(void) { return L.bg_on && L.seen; }

void sp_link_offer(const sp_link_cfg_t *cfg)
{
    if (!L.bg_on)
        sp_link_bg_start();
    uint32_t s = LOCK();
    if (!L.ready) {
        L.mine = *cfg;
        L.nonce = (L.nonce * 1103515245u + 12345u + next_rnd()) | 1u;
        L.offer = OFFER_ASK;
        L.next_ms = NOW_MS();           /* knock immediately! */
    }
    UNLOCK(s);
}

void sp_link_offer_cancel(void)
{
    uint32_t s = LOCK();
    if (L.offer != OFFER_NONE) {
        L.offer = OFFER_NONE;
        schedule_knock(NOW_MS());
    }
    UNLOCK(s);
}

bool sp_link_take_ready(sp_link_cfg_t *out_cfg, bool *out_master)
{
#ifdef SP_HOST
    bg_tick();
#endif
    if (!L.ready)
        return false;

    /* Transition smoothly from 1 ms lobby timer to 60 Hz lockstep gameplay! */
    stop_timer();
    L.bg_on = false;
    L.ready = false;
    L.in_game = true;
    L.started = false;
    L.seq = 0;
    L.input = 0;
    L.input_prev = 0;
    L.got = false;
    if (out_cfg)    *out_cfg = L.cfg;
    if (out_master) *out_master = L.master;
    return true;
}

/* ---- Lockstep Gameplay (60 Hz stop-and-wait) ------------------------------- */
static int master_xchg_game(const lk_pkt_t *tx, lk_pkt_t *rx, uint32_t wait_us)
{
    if (!usblink_master_begin_attention())
        return -3;
    uint32_t t0 = NOW_US();
    while (!usblink_master_slave_ready()) {
        if (NOW_US() - t0 > wait_us) {
            usblink_master_abort();
            return -1;
        }
    }
    return usblink_master_finish_exchange(tx, (int)sizeof *tx, rx, (int)sizeof *rx);
}

static int IN_RAM(game_slave_cb)(int rxlen, void *user)
{
    lk_pkt_t **pp = (lk_pkt_t **)user;
    const lk_pkt_t *rx = pp[0];
    lk_pkt_t *tx = pp[1];
    memset(tx, 0, sizeof *tx);
    pkt_mark(tx);
    tx->id = L.my_id;
    if (rxlen != (int)sizeof *rx || !pkt_ok(rx))
        return (int)sizeof *tx;

    if (rx->type == PK_GO) {
        /* Master still resending PK_GO: reply PK_GO_ACK so it enters frame 0 */
        tx->type = PK_GO_ACK;
        tx->nonce = rx->nonce;
    } else if (rx->type == PK_FRAME && L.started) {
        tx->type = PK_FRAME;
        tx->seq = L.seq;
        tx->input = L.input;
        tx->input_prev = L.input_prev;
        if (rx->seq == L.seq && !L.got) {
            L.remote = rx->input;
            L.got = true;
        }
    }
    return (int)sizeof *tx;
}

bool sp_link_step(uint16_t local_buttons, uint16_t *remote_buttons)
{
    if (!L.in_game)
        return false;

    if (L.started) {
        L.seq++;
        L.input_prev = L.input;
    }
    L.started = true;
    L.input = local_buttons;
    L.got = false;

    uint32_t t0 = NOW_US();
    uint32_t limit = L.seq ? LOST_US : FIRST_FRAME_US;

    if (L.master) {
        lk_pkt_t tx, rx;
        memset(&tx, 0, sizeof tx);
        pkt_mark(&tx);
        tx.id = L.my_id;
        tx.type = PK_FRAME;
        tx.seq = L.seq;
        tx.input = L.input;
        for (;;) {
            int n = master_xchg_game(&tx, &rx, ATTENTION_US);
            if (n == (int)sizeof rx && pkt_ok(&rx) && rx.type == PK_FRAME) {
                if (rx.seq == L.seq) {
                    *remote_buttons = rx.input;
                    return true;
                }
                if (rx.seq == L.seq + 1) {      /* our previous ACK was lost */
                    *remote_buttons = rx.input_prev;
                    return true;
                }
            }
            if (NOW_US() - t0 > limit)
                return false;
        }
    }

    lk_pkt_t rx, tx;
    lk_pkt_t *pp[2] = { &rx, &tx };
    while (!L.got) {
        if (usblink_slave_request_pending())
            usblink_slave_exchange_cb(&rx, (int)sizeof rx, &tx, (int)sizeof tx, game_slave_cb, pp);
        if (NOW_US() - t0 > limit)
            return false;
    }
    *remote_buttons = L.remote;
    return true;
}

void sp_link_end(void)
{
    stop_timer();
    usblink_deinit();
    memset(&L, 0, sizeof L);
}

bool sp_link_active(void)         { return L.in_game || L.bg_on; }
bool sp_link_is_master(void)      { return L.master; }
uint32_t sp_link_line_state(void) { return usblink_line_state(); }
uint32_t sp_link_ok_count(void)   { return usblink_stat_ok; }
uint8_t  sp_link_fail_code(void)  { return usblink_fail_code; }
