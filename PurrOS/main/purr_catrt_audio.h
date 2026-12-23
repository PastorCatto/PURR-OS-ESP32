/* purr_catrt_audio.h - the `audio` and `mic` catcalls (purr_catcalls.h): sound out of and in through the board's audio codec, one stream at a time. */
#ifndef PURR_CATRT_AUDIO_H
#define PURR_CATRT_AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif

/* Registers both catcalls with the app runtime. Once, before apps run (after purr_catrt_power_init, whose prompt it uses). */
void purr_catrt_audio_init(void);
/* The user took "mic" (recording = 1) or "audio" away from this app: that stream of its ends now. */
void purr_catrt_audio_revoke(const char *app, int recording);

/* The shell's microphone indicator (plan1.md D22: a privileged role of the shell). 1 and the recording app's name while a recording is open, else 0. Never blocks. */
int purr_mic_dev_active(char *app, unsigned cap);
/* 1 while any stream is open (playing or recording), for the Auditor and for "something is using the codec". Never blocks. */
int purr_audio_dev_busy(void);
/* Counts: how many times a recording was opened since start, and how many were refused. For the privacy dashboard. */
void purr_mic_dev_stats(unsigned *opened, unsigned *refused);

#ifdef __cplusplus
}
#endif

#endif
