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
#include "realtime_win.hpp"
#include "sync_win.hpp"
#include "win_glue.hpp"
#include "logger_win.hpp"

namespace asha::win
{
// Retard par canal (compensation gauche/droite) : le canal de l'aide qui recoit son
// paquet en premier est retarde. Le retard cible est atteint progressivement
// (1 echantillon toutes les 50 ms) pour rester inaudible.
struct DelayLine {
    int16_t buf[1024] = {};
    unsigned pos = 0;
    int cur = 0;
    int target = 0;
    unsigned slew = 0;
    int16_t process(int16_t in)
    {
        buf[pos & 1023u] = in;
        const int16_t out = buf[(pos - (unsigned)cur) & 1023u];
        ++pos;
        if (++slew >= 800u) {
            slew = 0;
            if (cur < target) ++cur;
            else if (cur > target) --cur;
        }
        return out;
    }
};
static DelayLine delay_left, delay_right;
static uint32_t last_write_index = 0;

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
static unsigned absorbed_events = 0;
static uint64_t absorbed_ms = 0;
static uint64_t last_tick_us = 0;
static unsigned max_tick_gap_ms = 0;

void set_tone(bool on, int percent)
{
    tone_on = on;
    if (!on) return;
    if (percent < 0) percent = 0;
    // Limite de securite pour le signal de test : le son part directement
    // dans les aides auditives.
    constexpr int tone_max_percent = 70;
    if (percent > tone_max_percent) {
        asha::win::logf("Signal de test limite a %d %% par securite.\n", tone_max_percent);
        percent = tone_max_percent;
    }
    // Simule la position du curseur de volume Windows : 0 % = minimum
    // (silence), 100 % = maximum.
    const int16_t v = (int16_t)(ASHA_WIN_RANGE_MIN * (100 - percent) / 100);
    asha_audio_set_curr_usb_vol(v, v, v);
}

static void encode_with_sync(struct PCMStereoSample* buf)
{
    for (unsigned i = 0; i < ASHA_PCM_PACKET_SIZE; ++i) {
        buf[i].left = delay_left.process(buf[i].left);
        buf[i].right = delay_right.process(buf[i].right);
    }
    asha_audio_encode_1ms_pcm(buf, ASHA_PCM_PACKET_SIZE);
    const uint32_t wi = asha_audio_get_write_index();
    if (wi != last_write_index) {                 // un paquet de 20 ms est pret
        last_write_index = wi;
        sync_note_sdu_ready(time_us_64());
    }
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
    encode_with_sync(buf);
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
    encode_with_sync(buf);

    int16_t vol;
    if (capture_get_volume(&vol)) {
        asha_audio_set_curr_usb_vol(vol, vol, vol);
    }
}

void audio_tick_1ms()
{
    if (!tone_on && !capture_on) return;

    const uint64_t now = time_us_64();
    if (last_tick_us != 0) {
        const unsigned gap_ms = (unsigned)((now - last_tick_us) / 1000);
        if (gap_ms > max_tick_gap_ms) max_tick_gap_ms = gap_ms;
        if (gap_ms >= 25) {
            asha::win::logf("[audio] boucle principale en retard de %u ms (a %.1f s)\n", gap_ms,
                        (double)(now - start_us) / 1e6);
        }
    }
    last_tick_us = now;
    {
        const SyncOutput so = sync_poll(now);
        delay_left.target = (int)(so.delay_left_ms * 16.0 + 0.5);
        delay_right.target = (int)(so.delay_right_ms * 16.0 + 0.5);
        if (so.shift_ms > 0.0) {
            start_us += (uint64_t)(so.shift_ms * 1000.0);   // retarde la production de paquets
        }
    }
    if (start_us == 0) {
        start_us = now;
        produced_ms = 0;
    }
    const uint64_t due_ms = (now - start_us) / 1000;

    // Une seule SDU (20 ms) a la fois : si le programme a ete retarde (clic, autre
    // programme...), produire plus d'une SDU d'un coup fait croire au code du Pico que
    // le flux a pris du retard, et il relance tout (coupure de plusieurs centaines de ms).
    // On saute donc le surplus : un petit trou plutot qu'un redemarrage.
    constexpr uint64_t max_burst_ms = 20;
    if (due_ms > produced_ms + max_burst_ms) {
        const uint64_t lost = due_ms - produced_ms - max_burst_ms;
        produced_ms += lost;
        ++absorbed_events;
        absorbed_ms += lost;
        if (capture_on) capture_resync();
        asha::win::logf("[audio] retard absorbe : %llu ms de son saute (a %.1f s)\n", (unsigned long long)lost,
                    (double)(now - start_us) / 1e6);
    }
    unsigned n = 0;
    while (produced_ms < due_ms && n < max_burst_ms) {
        if (capture_on) produce_captured_1ms(); else produce_1ms();
        ++produced_ms;
        ++n;
    }
    if (n > max_catch_up) max_catch_up = n;

    if (produced_ms >= last_report_ms + 5000) {
        asha::win::logf("[audio] %llu ms produits en %.1f s (retard max %u ms, rattrapage max %u ms, retards absorbes %u = %llu ms, CPU %.1f %% d'un coeur)",
                    (unsigned long long)produced_ms, (double)(now - start_us) / 1e6, max_tick_gap_ms, max_catch_up,
                    absorbed_events, (unsigned long long)absorbed_ms, cpu_usage_percent());
        max_tick_gap_ms = 0;
        if (capture_on) {
            const CaptureStats st = capture_take_stats();
            asha::win::logf(" ; capture: retard max %u ms ; tampon %u ms, sous-alim. %u, derives %u, silence %u ms",
                        st.max_gap_ms, st.level_ms, st.underruns, st.overruns, (unsigned)silence_counter);
        }
        asha::win::logf("\n");
        last_report_ms = produced_ms;
        max_catch_up = 0;
    }
}
} // namespace asha::win
