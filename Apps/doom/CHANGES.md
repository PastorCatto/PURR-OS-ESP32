# Changes to the engine (GPL-2.0-or-later, section 2a)

The engine in `engine/` is doomgeneric at commit e257a09527062bfb986b6e5e0780839b6cbd5b71 (see `engine/UPSTREAM`). PURR changes, all in the engine's own files
and marked `PURR:`:

- `m_menu.c` (2026-12-23): choosing an empty save slot fills in a name ("SAVE 1" ...), because the game buttons cannot type one.
- `d_englsh.h` (2026-12-23): the yes/no prompts name Enter and Backspace, which answer them on PURR.
- `i_system.c` (2026-12-23): `I_Quit` calls `exit(0)` at the end, which asks the app to close.

The platform layer (`purr_doom.c`, `purr_libc.c`, `shim/`) is new PURR code under the same licence as the engine.
