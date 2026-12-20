/* The Everest Semiconductor ES8311 audio codec: a speaker (DAC and amplifier) and a microphone (ADC) behind one I2C control port and one I2S data port.
 * The Waveshare ESP32-S3-ePaper-1.54 has one; a board that adds a codec only needs a device entry.
 *
 * A driver of class PURR_DRV_CLASS_AUDIO (purr_driver_class.h). Its device is configured by named values (purr_kv_cfg_t):
 *     sda=47 scl=48  addr=24    the control port (the 7-bit address, 0x18 = 24; 0x19 = 25 with the address pin high)
 *     i2s=0                     the I2S port (0 or 1)
 *     mclk=14 bclk=15 ws=38     the clock pins (the codec is a slave: the chip makes MCLK at 256 x the sample rate, BCLK and WS)
 *     dout=45                   sound to the codec; din=16 sound from it (-1 for a direction the board does not wire)
 *     pa=46                     the speaker amplifier's enable, high = on (-1: none)
 *     pwr=42 pwron=0            the codec's supply switch and its "on" level (pwron=0: active low, as on the Waveshare board; -1: always powered)
 *
 * Power: at start the codec's supply and the amplifier are OFF and nothing is open, so the board draws nothing for sound. open() switches the supply on, starts
 * the I2S port and sets the codec up for 16-bit I2S at 256 x the sample rate; close() mutes, switches the amplifier and the supply off and releases the port
 * (the port's buffers are internal RAM). The OS decides who may open the microphone (the "mic" permission); this driver only offers it.
 *
 * The register values are the ones in Espressif's es8311 driver for a codec slave on a 256 x fs master clock (esp-bsp components/es8311, Apache-2.0; the
 * copyright holder is Espressif Systems), written out for this one clock configuration. No libc, no floating point.
 */
#include "purr_driver.h"
#include "purr_driver_bus.h"
#include "purr_driver_class.h"

static const purr_driver_bus_table_t *s_bus;

/* register addresses (the ES8311's own names in brackets) */
#define R_RESET   0x00   /* RESET */
#define R_CLK1    0x01   /* CLK_MANAGER 1: which clock, and the clock gates */
#define R_CLK2    0x02   /* pre-divider and multiplier */
#define R_CLK3    0x03   /* ADC fs mode and oversampling */
#define R_CLK4    0x04   /* DAC oversampling */
#define R_CLK5    0x05   /* ADC and DAC clock dividers */
#define R_CLK6    0x06   /* BCLK divider and polarity */
#define R_CLK7    0x07   /* LRCK divider, high bits */
#define R_CLK8    0x08   /* LRCK divider, low byte */
#define R_SDPIN   0x09   /* DAC serial port format */
#define R_SDPOUT  0x0A   /* ADC serial port format */
#define R_SYS0D   0x0D   /* analog power-up */
#define R_SYS0E   0x0E   /* PGA and ADC modulator */
#define R_SYS12   0x12   /* DAC power-up */
#define R_SYS13   0x13   /* output driver */
#define R_SYS14   0x14   /* microphone select and PGA gain */
#define R_ADC16   0x16   /* ADC gain scale */
#define R_ADC17   0x17   /* ADC volume */
#define R_ADC1C   0x1C   /* ADC equalizer and DC offset */
#define R_DAC31   0x31   /* DAC mute */
#define R_DAC32   0x32   /* DAC volume */
#define R_DAC37   0x37   /* DAC equalizer */

#define RATE_COUNT 7
static const uint32_t s_rates[RATE_COUNT] = {8000, 16000, 22050, 24000, 32000, 44100, 48000};

typedef struct {
    int in_use;
    uint32_t i2c;               /* the control port's handle */
    uint32_t i2s;               /* the data port's handle, 0 while closed */
    int i2s_port, mclk, bclk, ws, dout, din, pa, pwr, pwron;
    int powered;
    uint32_t what;              /* PURR_AUDIO_CAP_* bits of the open stream */
    int channels;
    uint32_t rate;
    int volume;                 /* percent */
    int mic_gain_db;
} es_t;

static es_t s_dev[1];

/* ---------------------------------------------------------------- registers */

static int reg_write(es_t *d, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return s_bus->i2c_write(d->i2c, b, 2, 100) >= 0 ? 0 : -1;
}

static int reg_read(es_t *d, uint8_t reg, uint8_t *val)
{
    return s_bus->i2c_write_read(d->i2c, &reg, 1, val, 1, 100) >= 0 ? 0 : -1;
}

static int reg_update(es_t *d, uint8_t reg, uint8_t keep_mask, uint8_t set_bits)
{
    uint8_t v;
    if (reg_read(d, reg, &v) != 0) return -1;
    return reg_write(d, reg, (uint8_t)((v & keep_mask) | set_bits));
}

/* ---------------------------------------------------------------- power */

static void pa_set(es_t *d, int on)
{
    if (d->pa >= 0) s_bus->gpio_set_output(d->pa, on ? 1 : 0);
}

static int es_power(void *h, int on)
{
    es_t *d = h;
    if (d == NULL || !d->in_use) return -1;
    if (!on) {
        pa_set(d, 0);
        if (d->pwr >= 0) s_bus->gpio_set_output(d->pwr, d->pwron ? 0 : 1);
        d->powered = 0;
        return 0;
    }
    if (!d->powered && d->pwr >= 0) {
        s_bus->gpio_set_output(d->pwr, d->pwron ? 1 : 0);
        s_bus->delay_ms(20);                                     /* the supply settles before the first register write */
    }
    d->powered = 1;
    return 0;
}

/* ---------------------------------------------------------------- the codec set-up for a 256 x fs master clock, I2S, 16 bit, codec as slave */

static int rate_ok(uint32_t rate)
{
    for (int i = 0; i < RATE_COUNT; i++) {
        if (s_rates[i] == rate) return 1;
    }
    return 0;
}

static int codec_init(es_t *d, uint32_t what)
{
    if (reg_write(d, R_RESET, 0x1F) != 0) return -1;             /* reset everything to its defaults */
    s_bus->delay_ms(20);
    if (reg_write(d, R_RESET, 0x00) != 0 || reg_write(d, R_RESET, 0x80) != 0) return -1;     /* then the power-on command */
    if (reg_write(d, R_CLK1, 0x3F) != 0) return -1;              /* all clocks on, the clock comes from the MCLK pin, not inverted */
    if (reg_update(d, R_CLK6, (uint8_t)~0x20, 0x00) != 0) return -1;                         /* BCLK not inverted */
    /* 256 x fs: pre-divider 1, multiplier 1x, ADC and DAC divider 1, single speed, oversampling 0x10, LRCK divider 256, BCLK divider 4 */
    if (reg_update(d, R_CLK2, 0x07, 0x00) != 0) return -1;
    if (reg_write(d, R_CLK3, 0x10) != 0 || reg_write(d, R_CLK4, 0x10) != 0 || reg_write(d, R_CLK5, 0x00) != 0) return -1;
    if (reg_update(d, R_CLK6, 0xE0, 0x03) != 0) return -1;
    if (reg_update(d, R_CLK7, 0xC0, 0x00) != 0 || reg_write(d, R_CLK8, 0xFF) != 0) return -1;
    if (reg_update(d, R_RESET, 0xBF, 0x00) != 0) return -1;      /* serial port in slave mode */
    if (reg_write(d, R_SDPIN, 0x0C) != 0 || reg_write(d, R_SDPOUT, 0x0C) != 0) return -1;    /* 16-bit I2S in and out */
    if (reg_write(d, R_SYS0D, 0x01) != 0 || reg_write(d, R_SYS0E, 0x02) != 0) return -1;     /* analog power, PGA and ADC modulator */
    if (reg_write(d, R_SYS12, 0x00) != 0 || reg_write(d, R_SYS13, 0x10) != 0) return -1;     /* DAC on, output driver on */
    if (reg_write(d, R_ADC1C, 0x6A) != 0 || reg_write(d, R_DAC37, 0x08) != 0) return -1;     /* ADC equalizer bypass; DAC equalizer bypass */
    if (what & PURR_AUDIO_CAP_CAPTURE) {
        if (reg_write(d, R_ADC17, 0xC8) != 0 || reg_write(d, R_SYS14, 0x1A) != 0) return -1; /* the analog microphone, ADC volume */
        if (reg_write(d, R_ADC16, (uint8_t)(d->mic_gain_db / 6)) != 0) return -1;
    }
    return 0;
}

static int volume_reg(int percent)
{
    if (percent <= 0) return 0;
    if (percent > 100) percent = 100;
    return percent * 256 / 100 - 1;                              /* 1 gives 1, 100 gives 255; 0 is its own value, silence */
}

static int set_mute(es_t *d, int mute)
{
    return reg_update(d, R_DAC31, (uint8_t)~0x60, mute ? 0x60 : 0x00);
}

/* ---------------------------------------------------------------- the class interface */

static int es_close(void *h)
{
    es_t *d = h;
    if (d == NULL || !d->in_use) return -1;
    if (d->powered) set_mute(d, 1);
    pa_set(d, 0);
    if (d->i2s != 0) {
        s_bus->i2s_close(d->i2s);
        d->i2s = 0;
    }
    d->what = 0;
    es_power(d, 0);
    return 0;
}

static int es_open(void *h, uint32_t what, uint32_t rate_hz, int channels)
{
    es_t *d = h;
    if (d == NULL || !d->in_use || d->i2s != 0) return -1;
    what &= PURR_AUDIO_CAP_PLAY | PURR_AUDIO_CAP_CAPTURE;
    if (what == 0 || !rate_ok(rate_hz) || channels < 1 || channels > 2) return -1;
    if ((what & PURR_AUDIO_CAP_PLAY) && d->dout < 0) return -1;
    if ((what & PURR_AUDIO_CAP_CAPTURE) && d->din < 0) return -1;
    if (es_power(d, 1) != 0) return -1;
    d->i2s = s_bus->i2s_open(d->i2s_port, d->mclk, d->bclk, d->ws, (what & PURR_AUDIO_CAP_PLAY) ? d->dout : PURR_PIN_NONE,
                             (what & PURR_AUDIO_CAP_CAPTURE) ? d->din : PURR_PIN_NONE, rate_hz);
    if (d->i2s == 0) {
        es_power(d, 0);
        return -1;
    }
    s_bus->delay_ms(5);                                          /* MCLK is running before the codec is configured */
    if (codec_init(d, what) != 0 || reg_write(d, R_DAC32, (uint8_t)volume_reg(d->volume)) != 0 || set_mute(d, 0) != 0) {
        es_close(d);
        return -1;
    }
    d->what = what;
    d->channels = channels;
    d->rate = rate_hz;
    if (what & PURR_AUDIO_CAP_PLAY) {
        s_bus->delay_ms(10);
        pa_set(d, 1);                                            /* the amplifier last, so the codec's start-up does not click */
    }
    return 0;
}

#define CHUNK 128

static int es_write(void *h, const int16_t *pcm, size_t frames, uint32_t timeout_ms)
{
    es_t *d = h;
    if (d == NULL || !d->in_use || d->i2s == 0 || !(d->what & PURR_AUDIO_CAP_PLAY) || pcm == NULL) return -1;
    size_t done = 0;
    while (done < frames) {
        size_t n = frames - done > CHUNK ? CHUNK : frames - done;
        int16_t st[CHUNK * 2];
        if (d->channels == 1) {
            for (size_t i = 0; i < n; i++) {
                st[2 * i] = pcm[done + i];
                st[2 * i + 1] = pcm[done + i];
            }
        } else {
            for (size_t i = 0; i < 2 * n; i++) st[i] = pcm[2 * done + i];
        }
        int w = s_bus->i2s_write(d->i2s, st, n, timeout_ms);
        if (w < 0) return done > 0 ? (int)done : -1;
        done += (size_t)w;
        if ((size_t)w < n) break;                                /* the timeout hit: report what went out */
    }
    return (int)done;
}

static int es_read(void *h, int16_t *pcm, size_t frames, uint32_t timeout_ms)
{
    es_t *d = h;
    if (d == NULL || !d->in_use || d->i2s == 0 || !(d->what & PURR_AUDIO_CAP_CAPTURE) || pcm == NULL) return -1;
    size_t done = 0;
    while (done < frames) {
        size_t n = frames - done > CHUNK ? CHUNK : frames - done;
        int16_t st[CHUNK * 2];
        int r = s_bus->i2s_read(d->i2s, st, n, timeout_ms);
        if (r < 0) return done > 0 ? (int)done : -1;
        for (int i = 0; i < r; i++) pcm[done + (size_t)i] = st[2 * i];      /* the microphone is the left slot */
        done += (size_t)r;
        if ((size_t)r < n) break;
    }
    return (int)done;
}

static int es_volume(void *h, int percent)
{
    es_t *d = h;
    if (d == NULL || !d->in_use) return -1;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    d->volume = percent;
    if (d->i2s == 0) return 0;                                   /* applied when the stream opens */
    return reg_write(d, R_DAC32, (uint8_t)volume_reg(percent));
}

static int es_mic_gain(void *h, int db)
{
    es_t *d = h;
    if (d == NULL || !d->in_use) return -1;
    if (db < 0) db = 0;
    if (db > 42) db = 42;
    d->mic_gain_db = db / 6 * 6;
    if (d->i2s == 0 || !(d->what & PURR_AUDIO_CAP_CAPTURE)) return 0;
    return reg_write(d, R_ADC16, (uint8_t)(d->mic_gain_db / 6));
}

static purr_audio_ops_t s_ops = {
    .version = 1, .caps = PURR_AUDIO_CAP_PLAY, .power = es_power, .open = es_open, .close = es_close,
    .write = es_write, .read = es_read, .set_volume = es_volume, .set_mic_gain = es_mic_gain,
};

/* ---------------------------------------------------------------- probe */

static int es_probe(const purr_device_t *dev, const purr_board_t *board, void **out_handle)
{
    (void)board;
    const purr_kv_cfg_t *c = (const purr_kv_cfg_t *)dev->cfg;
    if (c == NULL || s_bus->i2c_add_device == NULL || s_bus->i2s_open == NULL || s_dev[0].in_use) return -1;
    es_t *d = &s_dev[0];
    for (unsigned i = 0; i < sizeof(*d); i++) ((char *)d)[i] = 0;
    int sda = purr_kv(c, "sda", PURR_PIN_NONE), scl = purr_kv(c, "scl", PURR_PIN_NONE);
    d->i2s_port = purr_kv(c, "i2s", 0);
    d->mclk = purr_kv(c, "mclk", PURR_PIN_NONE);
    d->bclk = purr_kv(c, "bclk", PURR_PIN_NONE);
    d->ws = purr_kv(c, "ws", PURR_PIN_NONE);
    d->dout = purr_kv(c, "dout", PURR_PIN_NONE);
    d->din = purr_kv(c, "din", PURR_PIN_NONE);
    d->pa = purr_kv(c, "pa", PURR_PIN_NONE);
    d->pwr = purr_kv(c, "pwr", PURR_PIN_NONE);
    d->pwron = purr_kv(c, "pwron", 1);
    d->volume = 60;
    d->mic_gain_db = 24;
    if (sda < 0 || scl < 0 || d->bclk < 0 || d->ws < 0 || (d->dout < 0 && d->din < 0)) return -1;
    d->i2c = s_bus->i2c_add_device(0, sda, scl, (uint16_t)purr_kv(c, "addr", 0x18), 400000);
    if (d->i2c == 0) return -1;
    d->in_use = 1;
    /* Is it there? Switch it on just long enough for it to answer its address, then everything goes back off. */
    int present = 0;
    if (es_power(d, 1) == 0) {
        present = s_bus->i2c_probe != NULL ? s_bus->i2c_probe(d->i2c, 50) == 0 : 1;
        es_power(d, 0);
    }
    if (!present) {
        s_bus->i2c_remove_device(d->i2c);
        d->in_use = 0;
        return -1;
    }
    pa_set(d, 0);
    s_ops.caps = PURR_AUDIO_CAP_PLAY | (d->din >= 0 ? PURR_AUDIO_CAP_CAPTURE : 0);
    *out_handle = d;
    return 0;
}

static void es_remove(void *handle)
{
    es_t *d = handle;
    if (d != NULL && d->in_use) {
        es_close(d);
        s_bus->i2c_remove_device(d->i2c);
        d->in_use = 0;
    }
}

static const purr_driver_t s_driver = {
    .name = "es8311", .compatible = "es8311",
    .probe = es_probe, .remove = es_remove,
    .bus_abi = PURR_DRIVER_BUS_ABI_VERSION,
    .class_id = PURR_DRV_CLASS_AUDIO, .ops = &s_ops,
};

__attribute__((used))
const purr_driver_t *es8311_entry(const purr_driver_bus_table_t *bus)
{
    s_bus = bus;
    return &s_driver;
}
