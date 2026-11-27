/* mini_srv.h - Server Tools of the iPod home (owner, 2026-11-26): log in to the paired server and manage it. Shown on the home while a host is paired. */
#ifndef MINI_SRV_H
#define MINI_SRV_H

/* Asks for the account and password, opens the shell session on the paired host (RemoteDisplay/SPEC.md section 4a) and offers the tools until the person goes back. */
void mini_srv_run(void);

#endif
