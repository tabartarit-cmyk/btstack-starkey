// Mesure le rythme des deux liaisons Bluetooth et en deduit le retard a donner a une
// des deux aides pour qu'elles jouent en meme temps (voir sync_logic.hpp).
#include <cstdio>

#include <btstack.h>

#include "hearing_aid.hpp"
#include "sync_logic.hpp"
#include "sync_win.hpp"
#include "logger_win.hpp"

namespace asha::win
{
namespace
{
bool g_enabled = true;
PhaseHistogram g_hist_left, g_hist_right, g_hist_sdu;
hci_con_handle_t g_handle_left = HCI_CON_HANDLE_INVALID;
hci_con_handle_t g_handle_right = HCI_CON_HANDLE_INVALID;
uint64_t g_last_eval_us = 0;
uint64_t g_last_log_us = 0;
uint64_t g_hold_until_us = 0;
double g_delay_left = 0.0, g_delay_right = 0.0;

double phase_of(uint64_t t_us) { return wrap_ms((double)(t_us % 20000000ull) / 1000.0); }

void reset_all()
{
    g_hist_left.reset();
    g_hist_right.reset();
    g_hist_sdu.reset();
    g_delay_left = 0.0;
    g_delay_right = 0.0;
}
} // namespace

void sync_enable(bool on) { g_enabled = on; }

void sync_note_sdu_ready(uint64_t t_us) { g_hist_sdu.add(phase_of(t_us)); }

void sync_note_nocp(uint16_t handle, uint16_t count, uint64_t t_us)
{
    PhaseHistogram* h = nullptr;
    if (handle == g_handle_left) h = &g_hist_left;
    else if (handle == g_handle_right) h = &g_hist_right;
    if (!h) return;
    for (uint16_t i = 0; i < count; ++i) h->add(phase_of(t_us));
}

SyncOutput sync_poll(uint64_t now_us)
{
    SyncOutput out;
    out.delay_left_ms = g_delay_left;
    out.delay_right_ms = g_delay_right;
    if (!g_enabled) return out;
    if (now_us - g_last_eval_us < 500000ull) return out;   // evaluation toutes les 500 ms
    g_last_eval_us = now_us;

    hci_con_handle_t hl, hr;
    if (!HearingAid::get_stream_handles(hl, hr)) {          // une seule aide ou arret
        if (g_handle_left != HCI_CON_HANDLE_INVALID || g_handle_right != HCI_CON_HANDLE_INVALID) {
            g_handle_left = g_handle_right = HCI_CON_HANDLE_INVALID;
            reset_all();
            out.delay_left_ms = out.delay_right_ms = 0.0;
        }
        return out;
    }
    if (hl != g_handle_left || hr != g_handle_right) {      // nouvelles liaisons
        reset_all();
        g_handle_left = hl;
        g_handle_right = hr;
        g_hold_until_us = now_us + 3000000ull;
        out.delay_left_ms = out.delay_right_ms = 0.0;
        return out;
    }
    if (now_us < g_hold_until_us) return out;
    if (g_hist_left.count() < 60 || g_hist_right.count() < 60 || g_hist_sdu.count() < 60) return out;

    const double e_l = g_hist_left.estimate();
    const double e_r = g_hist_right.estimate();
    const double p = g_hist_sdu.estimate();
    double w_l = sync_wait_ms(p, e_l);
    double w_r = sync_wait_ms(p, e_r);

    // Envoi trop proche d'un rendez-vous (risque de bascule de 20 ms) : on decale.
    if (!sync_wait_ok(w_l, 1.0) || !sync_wait_ok(w_r, 1.0)) {
        const SyncPlan plan = plan_sync(p, e_l, e_r);
        if (plan.ok && plan.shift_ms > 0.0) {
            out.shift_ms = plan.shift_ms;
            g_hist_sdu.reset();                              // la phase d'envoi va changer
            g_hold_until_us = now_us + 2000000ull;
            asha::win::logf("[sync] envoi decale de %.1f ms (attentes avant : G %.1f D %.1f ms)\n", plan.shift_ms,
                        w_l, w_r);
            return out;
        }
    }

    // Retard pour l'aide qui recoit en premier.
    const double d = w_l - w_r;                              // > 0 : la gauche recoit plus tard
    double t_l = d < 0.0 ? -d : 0.0;
    double t_r = d > 0.0 ? d : 0.0;
    if (t_l > 25.0) t_l = 25.0;
    if (t_r > 25.0) t_r = 25.0;
    if (std::fabs(t_l - g_delay_left) > 0.3 || std::fabs(t_r - g_delay_right) > 0.3) {
        g_delay_left = t_l;
        g_delay_right = t_r;
    }
    out.delay_left_ms = g_delay_left;
    out.delay_right_ms = g_delay_right;

    if (now_us - g_last_log_us >= 5000000ull) {
        g_last_log_us = now_us;
        const double margin = (w_l < w_r ? w_l : w_r) - sync_c_ms;
        asha::win::logf("[sync] liens : G %.1f D %.1f ms, envoi %.1f ms ; attentes G %.1f D %.1f ; marge %.1f ms ; retard applique G %.1f D %.1f ms\n",
                        e_l, e_r, p, w_l, w_r, margin, g_delay_left, g_delay_right);
    }
    return out;
}
} // namespace asha::win
