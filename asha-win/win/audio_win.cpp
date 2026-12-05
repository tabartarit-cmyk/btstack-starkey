// Source audio de la phase 2 : signal de test optionnel.
// (La capture du son Windows viendra en phase 3.)
//
// L'audio est cadence sur l'horloge reelle : la minuterie de BTstack sous
// Windows se reveille environ toutes les 1,5 ms et non toutes les 1 ms, donc
// produire 1 ms de son par reveil donnerait un flux a ~64 % du temps reel.
// On produit a chaque reveil autant de millisecondes que le temps ecoule.
#include <cmath>
#include <cstdio>

#include <pico/time.h>

#include "asha_audio.h"
#include "capture_win.hpp"
#include "win_glue.hpp"

namespace asha::win
{
static bool tone_on = false;
static bool capture_on = false;
static uint32_t silence_counter = 0;
// Comme le Pico : apres 10 s de silence, on coupe le flux (economie des piles).
static constexpr uint32_t silence_timeout_ms = 10000;
static double phase = 0.0;

// 440 Hz a -22 dBFS environ ; le niveau final depend du curseur simule.
static constexpr double tone_freq = 440.0;
static constexpr double tone_amp = 2500.0;

static uint64_t start_us = 0;
static uint64_t produced_ms = 0;
static uint64_t last_report_ms = 0;
static unsigned max_catch_up = 0;

void set_tone(bool on, int percent)
{
    tone_on = on;
    if (!on) return;
    if (percent < 0) percent = 0;
    // Limite de securite pour le signal de test : le son part directement
    // dans les aides auditives.
    constexpr int tone_max_percent = 70;
    if (percent > tone_max_percent) {
        std::printf("Signal de test limite a %d %% par securite.\n", tone_max_percent);
        percent = tone_max_percent;
    }
    // Simule la position du curseur de volume Windows : 0 % = minimum
    // (silence), 100 % = maximum.
    const int16_t v = (int16_t)(ASHA_WIN_RANGE_MIN * (100 - percent) / 100);
    asha_audio_set_curr_usb_vol(v, v, v);
}

static void produce_1ms()
{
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

void set_capture(bool on)
{
    capture_on = on;
}

static void produce_captured_1ms()
{
    struct PCMStereoSample buf[ASHA_PCM_PACKET_SIZE];
    capture_pull_1ms(buf);

    int peak = 0;
    for (unsigned i = 0; i < ASHA_PCM_PACKET_SIZE; ++i) {
        const int l = buf[i].left < 0 ? -buf[i].left : buf[i].left;
        const int r = buf[i].right < 0 ? -buf[i].right : buf[i].right;
        if (l > peak) peak = l;
        if (r > peak) peak = r;
    }
    if (peak > 8) {
        silence_counter = 0;
    } else if (silence_counter < silence_timeout_ms) {
        ++silence_counter;
    }
    asha_audio_set_pcm_streaming_enabled(silence_counter < silence_timeout_ms);
    asha_audio_set_silence_ms(silence_counter);
    asha_audio_encode_1ms_pcm(buf, ASHA_PCM_PACKET_SIZE);

    int16_t vol;
    if (capture_get_volume(&vol)) {
        asha_audio_set_curr_usb_vol(vol, vol, vol);
    }
}

void audio_tick_1ms()
{
    if (!tone_on && !capture_on) return;

    const uint64_t now = time_us_64();
    if (start_us == 0) {
        start_us = now;
        produced_ms = 0;
    }
    const uint64_t due_ms = (now - start_us) / 1000;

    // Trop de retard (> 100 ms) : on saute plutot que d'envoyer une rafale.
    if (due_ms > produced_ms + 100) {
        produced_ms = due_ms - 1;
    }
    unsigned n = 0;
    while (produced_ms < due_ms && n < 40) {
        if (capture_on) produce_captured_1ms(); else produce_1ms();
        ++produced_ms;
        ++n;
    }
    if (n > max_catch_up) max_catch_up = n;

    if (produced_ms >= last_report_ms + 5000) {
        std::printf("[audio] %llu ms produits en %.1f s (rattrapage max %u ms)",
                    (unsigned long long)produced_ms, (double)(now - start_us) / 1e6, max_catch_up);
        if (capture_on) {
            const CaptureStats st = capture_take_stats();
            std::printf(" ; tampon %u ms, sous-alimentations %u, derives %u, silence %u ms",
                        st.level_ms, st.underruns, st.overruns, (unsigned)silence_counter);
        }
        std::printf("\n");
        std::fflush(stdout);
        last_report_ms = produced_ms;
        max_catch_up = 0;
    }
}
} // namespace asha::win
