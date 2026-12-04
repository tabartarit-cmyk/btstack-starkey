// Source audio de la phase 1/2 : signal de test optionnel.
// (La capture du son Windows viendra en phase 3.)
#include <cmath>

#include "asha_audio.h"
#include "win_glue.hpp"

namespace asha::win
{
static bool tone_on = false;
static double phase = 0.0;

// 440 Hz a -30 dBFS environ : volontairement faible.
static constexpr double tone_freq = 440.0;
static constexpr double tone_amp = 1000.0;

void set_tone(bool on, int percent)
{
    tone_on = on;
    if (!on) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    // Simule la position du curseur de volume Windows : 0 % = minimum
    // (silence), 100 % = maximum. Valeur par defaut choisie par main().
    const int16_t v = (int16_t)(ASHA_WIN_RANGE_MIN * (100 - percent) / 100);
    asha_audio_set_curr_usb_vol(v, v, v);
}

void audio_tick_1ms()
{
    if (!tone_on) return;

    struct PCMStereoSample buf[ASHA_PCM_PACKET_SIZE];
    const double step = 2.0 * M_PI * tone_freq / 16000.0;
    for (unsigned i = 0; i < ASHA_PCM_PACKET_SIZE; ++i) {
        const int16_t s = (int16_t)(tone_amp * std::sin(phase));
        buf[i].left = s;
        buf[i].right = s;
        phase += step;
        if (phase > 2.0 * M_PI) phase -= 2.0 * M_PI;
    }
    asha_audio_set_pcm_streaming_enabled(true);
    asha_audio_set_silence_ms(0);
    asha_audio_encode_1ms_pcm(buf, ASHA_PCM_PACKET_SIZE);
}
} // namespace asha::win
