/* sp_link.h -- 2-player USB-C auto-launch lobby + lockstep for PICO PLAYGROUND.
 *
 * Modeled after pbc_lobby.c & pbc_lockstep.c over the RP2350 USB PHY direct-IO
 * clocked 2-wire link (src/pbc/usblink.c):
 *   - Background 1 ms listener runs while in menus (when not attached to a PC).
 *   - When either PicoBoy starts a 2P game (sp_link_offer), the paired PicoBoy
 *     automatically accepts and launches the exact same game & arena as P2
 *     without needing to navigate or press any button!
 *   - If both press B simultaneously, the lower hardware board ID becomes P1
 *     (Host/Master) and supplies the match config; the other becomes P2 (Slave).
 *   - During gameplay, deterministic 60 Hz stop-and-wait lockstep exchanges
 *     raw button bitmasks with graceful disconnect timeout.
 */
#ifndef SP_LINK_H
#define SP_LINK_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint8_t  game;
    uint8_t  mode;
    uint32_t seed;
} sp_link_cfg_t;

/* True if 5V VBUS (PC USB host) is present while link is inactive. */
bool sp_link_vbus_present(void);

/* Background 1 ms menu listener: detects partner & auto-accepts incoming offers. */
void sp_link_bg_start(void);
void sp_link_bg_stop(void);
bool sp_link_bg_active(void);
bool sp_link_partner_seen(void);

/* Offer a 2P game to the paired PicoBoy (starts bg listener if not running). */
void sp_link_offer(const sp_link_cfg_t *cfg);
void sp_link_offer_cancel(void);

/* Check if a 2P game match has been negotiated (either our offer was accepted,
 * or the partner started a game and we auto-accepted!). When true, fills
 * *out_cfg and *out_master (true = P1/Host, false = P2/Join) and stops the
 * 1 ms lobby timer so lockstep gameplay can begin immediately. */
bool sp_link_take_ready(sp_link_cfg_t *out_cfg, bool *out_master);

/* Exchange this frame's buttons in 60 Hz lockstep. Returns true with peer's
 * button bitmask in *remote_buttons; false if peer timed out (> 3.5 s). */
bool sp_link_step(uint16_t local_buttons, uint16_t *remote_buttons);

/* Tear down lockstep & release USB PHY completely. */
void sp_link_end(void);

bool sp_link_active(void);
bool sp_link_is_master(void);

/* Live link diagnostics for the lobby screen. */
uint32_t sp_link_line_state(void);
uint32_t sp_link_ok_count(void);
uint8_t  sp_link_fail_code(void);

#endif
