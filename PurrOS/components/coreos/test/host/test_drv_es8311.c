#include <stdio.h>
#include <string.h>

#include "fakebus.h"
#include "testkit.h"
#include "../../../../../Modules/drivers/es8311_module.c"

/* A register file behind the fake I2C bus, and the order the writes came in. */
static uint8_t s_reg[256];
static int s_log_reg[512], s_log_val[512], s_log_n, s_nack;
static int es_hook(const uint8_t *tx, size_t n, uint8_t *rx, size_t rn)
{
    if (s_nack) return -1;
    if (n == 2 && rn == 0) {
        s_reg[tx[0]] = tx[1];
        s_log_reg[s_log_n] = tx[0];
        s_log_val[s_log_n++] = tx[1];
    } else if (n == 1 && rn == 1) {
        rx[0] = s_reg[tx[0]];
    }
    return 0;
}

static int first_write_of(int reg)
{
    for (int i = 0; i < s_log_n; i++) if (s_log_reg[i] == reg) return i;
    return -1;
}

static const purr_audio_ops_t *t_ops;
static void *s_h;

static int probe_waveshare(int with_din)
{
    static purr_driver_bus_table_t t;
    t = fb_table();
    const purr_driver_t *drv = es8311_entry(&t);
    CHECK_EQ((int)purr_driver_class_id(drv), PURR_DRV_CLASS_AUDIO);
    fb_reset();
    memset(&fb_cfg, 0, sizeof(fb_cfg));
    fb_cfg_set("sda", 47);
    fb_cfg_set("scl", 48);
    fb_cfg_set("i2s", 0);
    fb_cfg_set("mclk", 14);
    fb_cfg_set("bclk", 15);
    fb_cfg_set("ws", 38);
    fb_cfg_set("dout", 45);
    fb_cfg_set("din", with_din ? 16 : -1);
    fb_cfg_set("pa", 46);
    fb_cfg_set("pwr", 42);
    fb_cfg_set("pwron", 0);
    memset(s_reg, 0, sizeof(s_reg));
    s_log_n = 0;
    s_nack = 0;
    fb_i2s_open_calls = fb_i2s_closed = 0;
    fb_i2s_out_frames = fb_i2s_in_frames = fb_i2s_in_pos = 0;
    fb_i2c_hook = es_hook;
    fb_gpio[42] = 1;                                 /* the rail is off at start (active low) */
    purr_device_t dev = fb_dev("codec0", "es8311");
    int rc = drv->probe(&dev, NULL, &s_h);
    t_ops = drv->ops;
    return rc;
}

static void test_probe_leaves_everything_off(void)
{
    CHECK_EQ(probe_waveshare(1), 0);
    CHECK_EQ(fb_i2c_sda, 47);
    CHECK_EQ(fb_i2c_scl, 48);
    CHECK_EQ((int)fb_i2c_addr, 0x18);
    CHECK_EQ((int)t_ops->version, 1);
    CHECK_EQ((int)t_ops->caps, PURR_AUDIO_CAP_PLAY | PURR_AUDIO_CAP_CAPTURE);
    CHECK_EQ(fb_i2c_probes, 1);
    CHECK_EQ(fb_gpio[42], 1);                        /* off again after looking for the chip */
    CHECK_EQ(fb_gpio[46], 0);                        /* the amplifier is off */
    CHECK_EQ(fb_i2s_open_calls, 0);                  /* nothing opened, no buffers held */
    CHECK_EQ(s_log_n, 0);                            /* no register was touched */
    t_ops = NULL;
}

static void test_no_chip_no_driver(void)
{
    static purr_driver_bus_table_t t;
    t = fb_table();
    es8311_entry(&t);
    s_dev[0].in_use = 0;
    fb_reset();
    memset(&fb_cfg, 0, sizeof(fb_cfg));
    fb_cfg_set("sda", 47);
    fb_cfg_set("scl", 48);
    fb_cfg_set("bclk", 15);
    fb_cfg_set("ws", 38);
    fb_cfg_set("dout", 45);
    fb_cfg_set("pwr", 42);
    fb_cfg_set("pwron", 0);
    s_nack = 1;
    fb_i2c_hook = es_hook;
    fb_i2c_removed = 0;
    purr_device_t dev = fb_dev("codec0", "es8311");
    void *h = NULL;
    CHECK(es8311_entry(&t)->probe(&dev, NULL, &h) != 0);
    CHECK_EQ(fb_i2c_removed, 1);
    CHECK_EQ(fb_gpio[42], 1);
    s_nack = 0;
    s_dev[0].in_use = 0;
}

static void test_playback(void)
{
    s_dev[0].in_use = 0;
    CHECK_EQ(probe_waveshare(1), 0);
    s_log_n = 0;
    CHECK_EQ(t_ops->open(s_h, PURR_AUDIO_CAP_PLAY, 24000, 1), 0);
    CHECK_EQ(fb_gpio[42], 0);                        /* the supply is on */
    CHECK_EQ(fb_i2s_open_calls, 1);
    CHECK_EQ(fb_i2s_port, 0);
    CHECK_EQ(fb_i2s_mclk, 14);
    CHECK_EQ(fb_i2s_bclk, 15);
    CHECK_EQ(fb_i2s_ws, 38);
    CHECK_EQ(fb_i2s_dout, 45);
    CHECK_EQ(fb_i2s_din, PURR_PIN_NONE);             /* playback only: the microphone line is not opened */
    CHECK_EQ((int)fb_i2s_rate, 24000);
    CHECK_EQ(s_log_reg[0], 0x00);                    /* reset first */
    CHECK_EQ(s_log_val[0], 0x1F);
    CHECK_EQ(s_reg[R_CLK1], 0x3F);
    CHECK_EQ(s_reg[R_CLK3], 0x10);
    CHECK_EQ(s_reg[R_CLK4], 0x10);
    CHECK_EQ(s_reg[R_CLK5], 0x00);
    CHECK_EQ(s_reg[R_CLK6] & 0x1F, 0x03);            /* BCLK = MCLK / 4 */
    CHECK_EQ(s_reg[R_CLK8], 0xFF);                   /* LRCK = MCLK / 256 */
    CHECK_EQ(s_reg[R_SDPIN], 0x0C);
    CHECK_EQ(s_reg[R_SYS0D], 0x01);
    CHECK_EQ(s_reg[R_SYS12], 0x00);
    CHECK_EQ(s_reg[R_SYS13], 0x10);
    CHECK_EQ(s_reg[R_DAC32], 60 * 256 / 100 - 1);    /* 60 % */
    CHECK_EQ(s_reg[R_DAC31] & 0x60, 0);              /* not muted */
    CHECK_EQ(fb_gpio[46], 1);                        /* the amplifier is on, after the codec was set up */
    CHECK(first_write_of(R_DAC32) < s_log_n);
    CHECK_EQ(s_reg[R_ADC17], 0);                     /* no microphone set-up for playback */
    CHECK(t_ops->open(s_h, PURR_AUDIO_CAP_PLAY, 24000, 1) != 0);          /* already open */

    int16_t mono[300];
    for (int i = 0; i < 300; i++) mono[i] = (int16_t)(i - 150);
    CHECK_EQ(t_ops->write(s_h, mono, 300, 100), 300);
    CHECK_EQ((int)fb_i2s_out_frames, 300);
    for (int i = 0; i < 300; i++) {
        CHECK_EQ(fb_i2s_out[2 * i], mono[i]);        /* a mono stream plays on both sides */
        CHECK_EQ(fb_i2s_out[2 * i + 1], mono[i]);
    }
    CHECK(t_ops->read(s_h, mono, 10, 10) < 0);       /* not opened for capture */

    CHECK_EQ(t_ops->set_volume(s_h, 100), 0);
    CHECK_EQ(s_reg[R_DAC32], 255);
    CHECK_EQ(t_ops->set_volume(s_h, 0), 0);
    CHECK_EQ(s_reg[R_DAC32], 0);
    CHECK_EQ(t_ops->set_volume(s_h, 250), 0);        /* clamped */
    CHECK_EQ(s_reg[R_DAC32], 255);

    CHECK_EQ(t_ops->close(s_h), 0);
    CHECK_EQ(fb_gpio[46], 0);
    CHECK_EQ(fb_gpio[42], 1);                        /* the supply is off again */
    CHECK_EQ(fb_i2s_closed, 1);
    CHECK_EQ(s_reg[R_DAC31] & 0x60, 0x60);           /* muted on the way out */
    CHECK(t_ops->write(s_h, mono, 10, 10) < 0);
}

static void test_stereo_and_rates(void)
{
    s_dev[0].in_use = 0;
    CHECK_EQ(probe_waveshare(1), 0);
    CHECK(t_ops->open(s_h, PURR_AUDIO_CAP_PLAY, 12345, 2) != 0);          /* a rate the clock table does not hold */
    CHECK(t_ops->open(s_h, PURR_AUDIO_CAP_PLAY, 24000, 3) != 0);
    CHECK(t_ops->open(s_h, 0, 24000, 2) != 0);
    CHECK_EQ(fb_i2s_open_calls, 0);
    CHECK_EQ(fb_gpio[42], 1);                        /* a refused open leaves the supply off */
    CHECK_EQ(t_ops->open(s_h, PURR_AUDIO_CAP_PLAY, 48000, 2), 0);
    int16_t st[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK_EQ(t_ops->write(s_h, st, 4, 10), 4);
    CHECK_EQ(fb_i2s_out[0], 1);
    CHECK_EQ(fb_i2s_out[1], 2);
    CHECK_EQ(fb_i2s_out[6], 7);
    CHECK_EQ(t_ops->close(s_h), 0);
}

static void test_capture(void)
{
    s_dev[0].in_use = 0;
    CHECK_EQ(probe_waveshare(1), 0);
    for (int i = 0; i < 200; i++) {
        fb_i2s_in[2 * i] = (int16_t)(1000 + i);      /* left: the microphone */
        fb_i2s_in[2 * i + 1] = 0;
    }
    fb_i2s_in_frames = 200;
    CHECK_EQ(t_ops->open(s_h, PURR_AUDIO_CAP_CAPTURE, 16000, 1), 0);
    CHECK_EQ(fb_i2s_dout, PURR_PIN_NONE);
    CHECK_EQ(fb_i2s_din, 16);
    CHECK_EQ(fb_gpio[46], 0);                        /* recording does not switch the speaker amplifier on */
    CHECK_EQ(s_reg[R_ADC17], 0xC8);
    CHECK_EQ(s_reg[R_SYS14], 0x1A);
    CHECK_EQ(s_reg[R_ADC16], 4);                     /* 24 dB */
    CHECK_EQ(t_ops->set_mic_gain(s_h, 42), 0);
    CHECK_EQ(s_reg[R_ADC16], 7);
    CHECK_EQ(t_ops->set_mic_gain(s_h, 17), 0);       /* rounded down to 12 dB */
    CHECK_EQ(s_reg[R_ADC16], 2);
    int16_t buf[256];
    CHECK_EQ(t_ops->read(s_h, buf, 256, 10), 200);
    CHECK_EQ(buf[0], 1000);
    CHECK_EQ(buf[199], 1199);
    CHECK_EQ(t_ops->read(s_h, buf, 256, 10), 0);     /* nothing more arrived */
    CHECK(t_ops->write(s_h, buf, 4, 10) < 0);        /* not opened for playback */
    CHECK_EQ(t_ops->close(s_h), 0);
}

static void test_board_without_microphone(void)
{
    s_dev[0].in_use = 0;
    CHECK_EQ(probe_waveshare(0), 0);
    CHECK_EQ((int)t_ops->caps, PURR_AUDIO_CAP_PLAY);
    CHECK(t_ops->open(s_h, PURR_AUDIO_CAP_CAPTURE, 16000, 1) != 0);
    CHECK_EQ(fb_i2s_open_calls, 0);
    s_dev[0].in_use = 0;
}

int main(void)
{
    test_probe_leaves_everything_off();
    test_no_chip_no_driver();
    test_playback();
    test_stereo_and_rates();
    test_capture();
    test_board_without_microphone();
    TK_DONE("test_drv_es8311");
}
