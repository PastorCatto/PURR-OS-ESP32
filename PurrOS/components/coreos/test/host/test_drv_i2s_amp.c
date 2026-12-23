/* The I2S amplifier driver (Modules/drivers/i2s_amp_module.c) over the fake bus: no control bus, mono to both sides, the volume applied to the samples. */
#include <stdio.h>
#include <string.h>
#include "fakebus.h"
#include "testkit.h"
#include "../../../../../Modules/drivers/i2s_amp_module.c"

int main(void)
{
    static purr_driver_bus_table_t t;
    t = fb_table();
    const purr_driver_t *drv = i2s_amp_entry(&t);
    CHECK_EQ((int)purr_driver_class_id(drv), PURR_DRV_CLASS_AUDIO);
    const purr_audio_ops_t *ops = drv->ops;
    CHECK_EQ((int)ops->version, 1);
    CHECK_EQ((int)ops->caps, PURR_AUDIO_CAP_PLAY);

    fb_reset();
    memset(&fb_cfg, 0, sizeof(fb_cfg));
    fb_cfg_set("i2s", 0);
    fb_cfg_set("bclk", 7);
    fb_cfg_set("ws", 5);
    fb_cfg_set("dout", 6);
    void *h = NULL;
    purr_device_t dev = fb_dev("speaker", "i2s-amp");
    fb_i2s_open_calls = fb_i2s_closed = 0;
    fb_i2s_out_frames = 0;
    fb_i2s_fail = 0;
    CHECK_EQ(drv->probe(&dev, NULL, &h), 0);
    CHECK_EQ(fb_i2s_open_calls, 0);                                  /* nothing is opened until something plays */
    CHECK_EQ(ops->write(h, (const int16_t[]){1}, 1, 0), -1);           /* not open */
    CHECK_EQ(ops->open(h, PURR_AUDIO_CAP_CAPTURE, 16000, 1), -1);      /* there is no microphone */
    CHECK_EQ(ops->open(h, PURR_AUDIO_CAP_PLAY, 7999, 1), -1);
    CHECK_EQ(ops->open(h, PURR_AUDIO_CAP_PLAY, 11025, 3), -1);
    CHECK_EQ(ops->open(h, PURR_AUDIO_CAP_PLAY, 11025, 1), 0);
    CHECK_EQ(fb_i2s_bclk, 7);
    CHECK_EQ(fb_i2s_ws, 5);
    CHECK_EQ(fb_i2s_dout, 6);
    CHECK_EQ(fb_i2s_mclk, PURR_PIN_NONE);
    CHECK_EQ((int)fb_i2s_rate, 11025);
    CHECK_EQ(ops->open(h, PURR_AUDIO_CAP_PLAY, 11025, 1), -1);         /* one stream at a time */

    int16_t mono[3] = {10000, -10000, 32767};
    CHECK_EQ(ops->set_volume(h, 100), 0);
    CHECK_EQ(ops->write(h, mono, 3, 10), 3);
    CHECK_EQ((int)fb_i2s_out_frames, 3);
    CHECK_EQ(fb_i2s_out[0], 10000);
    CHECK_EQ(fb_i2s_out[1], 10000);                                    /* the same on both sides */
    CHECK_EQ(fb_i2s_out[3], -10000);
    CHECK_EQ(fb_i2s_out[4], 32767);

    fb_i2s_out_frames = 0;
    CHECK_EQ(ops->set_volume(h, 0), 0);
    CHECK_EQ(ops->write(h, mono, 3, 10), 3);
    CHECK_EQ(fb_i2s_out[0], 0);
    CHECK_EQ(fb_i2s_out[5], 0);
    CHECK_EQ(ops->set_volume(h, 500), 0);                              /* clamped to 100 */
    fb_i2s_out_frames = 0;
    CHECK_EQ(ops->write(h, mono, 1, 10), 1);
    CHECK_EQ(fb_i2s_out[0], 10000);
    CHECK_EQ(ops->read(h, mono, 1, 0), -1);

    CHECK_EQ(ops->close(h), 0);
    CHECK_EQ(fb_i2s_closed, 1);
    CHECK_EQ(ops->open(h, PURR_AUDIO_CAP_PLAY, 44100, 2), 0);
    int16_t st[4] = {1000, -2000, 3000, -4000};
    CHECK_EQ(ops->set_volume(h, 50), 0);                               /* a quarter of the amplitude */
    fb_i2s_out_frames = 0;
    CHECK_EQ(ops->write(h, st, 2, 10), 2);
    CHECK_EQ(fb_i2s_out[0], 250);
    CHECK_EQ(fb_i2s_out[1], -500);
    CHECK_EQ(fb_i2s_out[2], 750);
    CHECK_EQ(fb_i2s_out[3], -1000);
    drv->remove(h);
    CHECK_EQ(fb_i2s_closed, 2);                                        /* removing closes what was open */
    CHECK_EQ(drv->probe(&dev, NULL, &h), 0);
    drv->remove(h);
    TK_DONE("test_drv_i2s_amp");
}
