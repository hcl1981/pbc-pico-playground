/* games.c -- the games, in the order of the launcher (as on sparkade.de). */
#include "../sp.h"

extern const sp_game_t game_zyklo;
extern const sp_game_t game_plasmacut;
extern const sp_game_t game_orbitax;
extern const sp_game_t game_volthop;
extern const sp_game_t game_slingz;
extern const sp_game_t game_warprush;
extern const sp_game_t game_zapbrick;
extern const sp_game_t game_bastionz;
extern const sp_game_t game_neonbite;
extern const sp_game_t game_serpex;
extern const sp_game_t game_synapse;
extern const sp_game_t game_fluxpair;
extern const sp_game_t game_neondrift;
extern const sp_game_t game_vectorjet;
extern const sp_game_t game_drainline;
extern const sp_game_t game_conquerx;
extern const sp_game_t game_conquerx_vs;
extern const sp_game_t game_apexwire;
extern const sp_game_t game_cavex;
extern const sp_game_t game_skyhop;
extern const sp_game_t game_city;       /* new in PICO PLAYGROUND: shmup.c */

/* 2-Player USB-C Link games */
extern const sp_game_t game_circuit;
extern const sp_game_t game_stomp;
extern const sp_game_t game_powder;
extern const sp_game_t game_rally;
extern const sp_game_t game_baron;
extern const sp_game_t game_kabuto;
extern const sp_game_t game_scopeduel;
extern const sp_game_t game_airpuck;
extern const sp_game_t game_tankridge;
extern const sp_game_t game_quaddrop;
extern const sp_game_t game_chess;
extern const sp_game_t game_gridpen;
extern const sp_game_t game_synapse_vs;

const sp_game_t *const sp_games[] = {
    &game_zyklo,
    &game_plasmacut,
    &game_orbitax,
    &game_volthop,
    &game_slingz,
    &game_warprush,
    &game_zapbrick,
    &game_bastionz,
    &game_neonbite,
    &game_serpex,
    &game_synapse,
    &game_fluxpair,
    &game_neondrift,
    &game_vectorjet,
    &game_drainline,
    &game_conquerx,
    &game_apexwire,
    &game_cavex,
    &game_skyhop,
    &game_city,
};
const int sp_game_count = (int)(sizeof sp_games / sizeof sp_games[0]);

const sp_game_t *const sp_mp_games[] = {
    &game_circuit,
    &game_stomp,
    &game_powder,
    &game_rally,
    &game_baron,
    &game_kabuto,
    &game_scopeduel,
    &game_airpuck,
    &game_tankridge,
    &game_quaddrop,
    &game_chess,
    &game_gridpen,
    &game_synapse_vs,
    &game_conquerx_vs,
};
const int sp_mp_game_count = (int)(sizeof sp_mp_games / sizeof sp_mp_games[0]);
