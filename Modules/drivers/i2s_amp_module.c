/* A speaker on an I2S amplifier that has no control bus, such as the MAX98357A on the T-Deck and T-Deck Plus: the amplifier plays whatever arrives on the three
 * I2S lines, so there is nothing to configure or probe. Playback only; no microphone, no master clock.
 *
 * A driver of class PURR_DRV_CLASS_AUDIO (purr_driver_class.h). Its device is configured by named values (purr_kv_cfg_t):
 *     i2s=0             the I2S port
 *     bclk=7 ws=5 dout=6   the bit clock, word select and data pins (T-Deck wiring, LilyGO's utilities.h)
 *
 * The amplifier has no volume control, so the volume is applied to the samples here. */

#include "purr_driver_bus.h"
#include "purr_driver_class.h"

static const purr_driver_bus_table_t *s_bus;

typedef struct {
    int in_use;
    int port, bclk, ws, dout;
    uint32_t i2s;           /* the open stream, or 0 */
    int channels;
    int volume;             /* 0 to 100 */
    int gain;               /* the volume as a factor out of 256, squared: the ear hears loudness in steps, not in samples */
} amp_t;

static amp_t s_amp;

#define CHUNK 128

static void set_gain(amp_t *d, int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    d->volume = percent;
    d->gain = percent * percent * 256 / 10000;
}

static int amp_power(void *h, int on)
{
    amp_t *d = h;
    (void)on;                                       /* the amplifier sits on the board's peripheral supply: nothing to switch */
    return d != NULL && d->in_use ? 0 : -1;
}

static int amp_close(void *h)
{
    amp_t *d = h;
    if (d == NULL || !d->in_use) return -1;
    if (d->i2s != 0) {
        s_bus->i2s_close(d->i2s);
        d->i2s = 0;
    }
    return 0;
}

static int amp_open(void *h, uint32_t what, uint32_t rate_hz, int channels)
{
    amp_t *d = h;
    if (d == NULL || !d->in_use || d->i2s != 0) return -1;
    if ((what & PURR_AUDIO_CAP_PLAY) == 0 || (what & PURR_AUDIO_CAP_CAPTURE) != 0) return -1;
    if (rate_hz < 8000 || rate_hz > 48000 || channels < 1 || channels > 2) return -1;
    d->i2s = s_bus->i2s_open(d->port, PURR_PIN_NONE, d->bclk, d->ws, d->dout, PURR_PIN_NONE, rate_hz);
    if (d->i2s == 0) return -1;
    d->channels = channels;
    return 0;
}

static int amp_write(void *h, const int16_t *pcm, size_t frames, uint32_t timeout_ms)
{
    amp_t *d = h;
    if (d == NULL || !d->in_use || d->i2s == 0 || pcm == NULL) return -1;
    size_t done = 0;
    while (done < frames) {
        size_t n = frames - done > CHUNK ? CHUNK : frames - done;
        int16_t st[CHUNK * 2];                      /* the port is stereo: a mono stream goes to both sides */
        for (size_t i = 0; i < n; i++) {
            int l = d->channels == 1 ? pcm[done + i] : pcm[2 * (done + i)];
            int r = d->channels == 1 ? l : pcm[2 * (done + i) + 1];
            st[2 * i] = (int16_t)(l * d->gain / 256);
            st[2 * i + 1] = (int16_t)(r * d->gain / 256);
        }
        int w = s_bus->i2s_write(d->i2s, st, n, timeout_ms);
        if (w < 0) return done > 0 ? (int)done : -1;
        done += (size_t)w;
        if ((size_t)w < n) break;                   /* the timeout hit: report what went out */
    }
    return (int)done;
}

static int amp_read(void *h, int16_t *pcm, size_t frames, uint32_t timeout_ms)
{
    (void)h;
    (void)pcm;
    (void)frames;
    (void)timeout_ms;
    return -1;                                      /* no microphone */
}

static int amp_volume(void *h, int percent)
{
    amp_t *d = h;
    if (d == NULL || !d->in_use) return -1;
    set_gain(d, percent);
    return 0;
}

static int amp_mic_gain(void *h, int db)
{
    (void)h;
    (void)db;
    return -1;
}

static const purr_audio_ops_t s_ops = {
    .version = 1, .caps = PURR_AUDIO_CAP_PLAY, .power = amp_power, .open = amp_open, .close = amp_close,
    .write = amp_write, .read = amp_read, .set_volume = amp_volume, .set_mic_gain = amp_mic_gain,
};

static int amp_probe(const purr_device_t *dev, const purr_board_t *board, void **out_handle)
{
    (void)board;
    const purr_kv_cfg_t *c = (const purr_kv_cfg_t *)dev->cfg;
    if (c == NULL || s_bus->i2s_open == NULL || s_amp.in_use) return -1;
    amp_t *d = &s_amp;
    d->port = purr_kv(c, "i2s", 0);
    d->bclk = purr_kv(c, "bclk", PURR_PIN_NONE);
    d->ws = purr_kv(c, "ws", PURR_PIN_NONE);
    d->dout = purr_kv(c, "dout", PURR_PIN_NONE);
    d->i2s = 0;
    d->channels = 1;
    set_gain(d, 60);
    if (d->bclk < 0 || d->ws < 0 || d->dout < 0) return -1;
    d->in_use = 1;
    *out_handle = d;
    return 0;
}

static void amp_remove(void *handle)
{
    amp_t *d = handle;
    if (d != NULL && d->in_use) {
        amp_close(d);
        d->in_use = 0;
    }
}

static const purr_driver_t s_driver = {
    .name = "i2s-amp", .compatible = "i2s-amp",
    .probe = amp_probe, .remove = amp_remove,
    .bus_abi = PURR_DRIVER_BUS_ABI_VERSION,
    .class_id = PURR_DRV_CLASS_AUDIO, .ops = (void *)&s_ops,
};

__attribute__((used))
const purr_driver_t *i2s_amp_entry(const purr_driver_bus_table_t *bus)
{
    s_bus = bus;
    return &s_driver;
}
