/* mini_term.h - the Terminal of the Mini PDA desktop (plan1.md "Mini Terminal", RemoteDisplay/SPEC.md section 4a): a scrollback screen, the on-screen keyboard, a small set of LOCAL
 * commands that change nothing (purr_rdterm.h: help clear version uptime mem wifi ip host connect exit), and, after `connect`, a shell on the paired host. */
#ifndef MINI_TERM_H
#define MINI_TERM_H

/* Runs until the person leaves (the bar, or `exit`). */
void mini_term_run(void);

#endif
