# Mini host renderer

Compiles the Mini's real drawing code (`PurrOSMini/main/mini_gfx.c`, `mini_fonts.c`, `mini_ui.c`, `mini_logo.c`) on the host, with the panel replaced by a frame buffer and the touch by a script of taps, and saves the screens as PNG. It is how the Mini's screens are checked against the design canvas when the CYD is not at hand (the CYD must not be flashed without the owner).

    cd PurrOSMini/main && gcc -std=gnu11 -O1 -w -I../../tools/mini/hostrender/stub -I. ../../tools/mini/hostrender/host.c mini_gfx.c mini_fonts.c mini_ui.c mini_logo.c -o /tmp/hostmini
    cd <a scratch folder> && /tmp/hostmini home m-home && python3 <repo>/tools/mini/hostrender/topng.py

Scenes: `home`, `nohost`, `settings`, `code`, `apps` (the apps screen painted from a description: build it with `mini_apps.c`, `Modules/vdisplay/purr_rdview.c`, `PurrOS/components/coreos/src/purr_uidesc.c` and `PurrOS/main/purr_demo_node.c`, which plays the server; add `-I<repo>/Modules/vdisplay -I<repo>/Modules/proximity -I<repo>/PurrOS/components/coreos/include -I<repo>/PurrOS/components/kernel/include`); each tap of the script saves the screen as it stands under `<prefix>-<name>.ppm`.
