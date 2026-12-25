/* purr_sdmmc.h - the kernel's block driver for a card slot on the SDMMC host (purr_sdmmc.c). */
#ifndef PURR_SDMMC_H
#define PURR_SDMMC_H

/* Once, at start, after the board's table is known: binds the board's "sdmmc" device, if it has one. */
void purr_sdmmc_register(void);

#endif
