/*
 * purr_catrt_game.h - the `game` catcall (purr_catcalls.h, plan6.md "The game surface"). The OS side of a game: who owns the screen and the buttons.
 */
#ifndef PURR_CATRT_GAME_H
#define PURR_CATRT_GAME_H

#include <stdint.h>

#include "purr_surface.h"

/* Registers the `game` catcall with the app runtime. Call once, before apps run. */
void purr_catrt_game_init(void);

/* A second display (VirtualGPU, plan1.md) takes over a game's picture: while one is set, present() draws there instead of on the panel, placed the same way for its
 * size (centred, halved or cropped). The buttons stay with this device, whose panel goes black. `left` is called when a game that drew there gives the screen back.
 * A NULL blit removes it. */
void purr_catrt_game_set_remote(purr_surface_blit_fn blit, int width, int height, void (*left)(void));

/* 1 while a game has the screen and its picture is on a second display. */
int purr_catrt_game_on_remote(void);

#endif /* PURR_CATRT_GAME_H */
