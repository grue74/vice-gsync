#include "vice.h"
#include <emscripten.h>
#include "sound.h"

static int sample_rate, channel_count;

EM_JS(void, browser_audio, (const int16_t *samples, int count, int rate, int channels), {
    Module.onAudio(HEAP16.subarray(samples >> 1, (samples >> 1) + count), rate, channels);
});

static int webaudio_init(const char *param, int *speed, int *fragsize, int *fragnr, int *channels)
{
    sample_rate = *speed;
    channel_count = *channels;
    return 0;
}

static int webaudio_write(int16_t *samples, size_t count)
{
    browser_audio(samples, count, sample_rate, channel_count);
    return 0;
}

static const sound_device_t webaudio_device = {
    "webaudio", webaudio_init, webaudio_write, NULL, NULL, NULL, NULL, NULL, NULL, 0, 2, false
};

int sound_init_dummy_device(void)
{
    return sound_register_device(&webaudio_device);
}
