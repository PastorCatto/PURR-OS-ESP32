# Third-party notices

The code in this module is MIT-licensed (see `LICENSE`). It includes this third-party code:

| Component | Location | License | Required notice |
| --- | --- | --- | --- |
| SSD1681 waveform register tables | `components/ssd1681_fast/ssd1681_vendor_tables.h` | MIT-style permission notice in the source file header (see below) | The two 159-byte arrays are byte-identical to `WF_Full_1IN54` and `WF_PARTIAL_1IN54_0` in Waveshare's e-Paper library, https://github.com/waveshareteam/e-Paper, files `RaspberryPi_JetsonNano/c/lib/e-Paper/EPD_1in54_V2.c` and `Arduino/epd1in54_V2/epd1in54_V2.cpp`. The notice below must accompany copies. |
| esp_codec_dev 1.3.4 (ES8311 driver and volume helper) | `components/game_audio/vendor/` | Apache-2.0 | Keep the per-file SPDX headers (Espressif Systems (Shanghai) CO LTD, 2023) and `LICENSE-2.0.txt`. Five files have their `#include` paths changed; `es8311.c` also has one added clock coefficient row. Provenance and file hashes are in `NOTICE.md` and `SOURCE_MANIFEST.json` in the same folder. Upstream: https://components.espressif.com/components/espressif/esp_codec_dev (source: https://github.com/espressif/esp-adf, `components/esp_codec_dev`) |

### Waveshare e-Paper library notice

The files above carry this header (Author: Waveshare team, 2019). The repository
has no top-level LICENSE file and the header has no copyright line; the
permission notice is reproduced exactly as it appears, including its spelling,
with the leading `#` comment markers removed:

> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documnetation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to  whom the Software is
> furished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in
> all copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS OR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
> THE SOFTWARE.

Built against ESP-IDF (Apache-2.0, Espressif Systems (Shanghai) CO LTD), which is not vendored here.
