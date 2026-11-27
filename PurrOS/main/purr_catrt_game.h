/*
 * purr_catrt_game.h - the `game` catcall (purr_catcalls.h, plan6.md "The game surface"). The OS side of a game: who owns the screen and the buttons.
 */
#ifndef PURR_CATRT_GAME_H
#define PURR_CATRT_GAME_H

#include <stdint.h>

/* Registers the `game` catcall with the app runtime. Call once, before apps run. */
void purr_catrt_game_init(void);

/* A second display (VirtualGPU, plan1.md) takes over a game's picture: while a sink is set and active, present() sends it the whole buffer (RGB565, w * h) instead of drawing on the panel. NULL removes it. */
void purr_catrt_game_set_remote(int (*sink)(const uint16_t *px, int w, int h));

#endif /* PURR_CATRT_GAME_H */
