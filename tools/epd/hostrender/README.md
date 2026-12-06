# Host renderer for the Waveshare e-paper home

Draws the real home screen code (`PurrOS/main/purr_epd_home.c`) with the Mini's drawing code (`PurrOSMini/main/mini_gfx.c`, `mini_fonts.c`) onto a 200 x 200 four-shade screen
(`PurrOS/components/kernel/src/purr_epd_quant.c`), through a script of button events, and saves each picture twice: in four shades (what the grayscale mode shows) and as the black and white bitmap of the
standard mode. Nothing here touches a device. No ESP-IDF is needed.

```sh
cd tools/epd/hostrender
R=../../..
gcc -std=c11 -Wall -Wextra -Werror -I $R/PurrOS/main -I $R/PurrOS/components/kernel/include -I $R/PurrOSMini/main -I $R/tools/mini/hostrender/stub \
    host.c $R/PurrOS/main/purr_epd_home.c $R/PurrOS/components/kernel/src/purr_epd_quant.c $R/PurrOSMini/main/mini_gfx.c $R/PurrOSMini/main/mini_fonts.c -o host
mkdir -p out && ./host out/shot && python3 topng.py out
```

The pictures are `out/shot-NN-name-gray.png` and `out/shot-NN-name-mono.png`. Exit code 0 means the script ended with the Grayscale mode chosen on the display page.
