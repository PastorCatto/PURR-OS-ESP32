/*
 * purr_epd.h - the Waveshare e-paper screen's own controls (plan3.md, Release 1.2, W2): how the fast driver (components/third_party/esp32-ws154, kuslota, MIT) presents the screen.
 * Only the Waveshare ESP32-S3-ePaper-1.54 build has these (CONFIG_PURR_EPD_FAST); the drawing itself is the ordinary `display` catcall.
 *
 * The three modes are the driver authors': FAST draws the screen in black and white with the grays as fixed dot patterns (dithered), at up to 30 updates a second; GRAY
 * drives the four shades for real (slower to settle, a faint trail is possible); STANDARD is the panel's own partial refresh (about 0.3 s) with a cleaning refresh every so often.
 * FAST and GRAY drive the panel with custom waveforms: use at your own risk, they may cause permanent image retention or panel damage (the driver's authors say long-term panel
 * life has not been validated). A key held at power-up forces STANDARD for that start whatever the setting is.
 */
#ifndef PURR_EPD_H
#define PURR_EPD_H

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_EPD_MODE_FAST     0      /* the numbers are the driver's own display_mode_t: dithered, grayscale, standard */
#define PURR_EPD_MODE_GRAY     1
#define PURR_EPD_MODE_STANDARD 2

void purr_epd_set_mode(int mode);             /* takes effect at the next picture, with a full refresh to a clean reference */
int purr_epd_mode(void);                      /* the mode in use now (STANDARD while a start was forced or after a driver error) */
int purr_epd_forced_standard(void);           /* 1 if the boot key forced STANDARD this start, 2 if the driver gave up on its own after errors, else 0 */
int purr_epd_dead(void);                      /* 1 once the panel has failed so often that nothing more is sent to it: what is on the glass can no longer be trusted */
/* Draws shade v as 3 - v from now on (the console's white on black becomes black on white); 1 for the console, 0 for a UI drawn black on white. */
void purr_epd_set_invert(int on);
/* Asks for a clean full refresh of the screen (removes any ghosting); the next picture goes out as one. */
void purr_epd_clean(void);

#ifdef __cplusplus
}
#endif

#endif
