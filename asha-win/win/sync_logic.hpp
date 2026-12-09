#pragma once
// Synchronisation gauche/droite : logique pure (sans Windows ni BTstack).
//
// Chaque aide recoit un paquet de 20 ms a chaque "rendez-vous" (evenement de
// connexion) de sa liaison ; les rendez-vous des deux liaisons sont decales d'une
// valeur quelconque entre 0 et 20 ms. Comme chaque aide joue le paquet des qu'elle
// le recoit, ce decalage s'entend entre les deux oreilles. On le compense en
// retardant le son de l'aide qui recoit en premier. Toutes les durees sont en ms.
#include <array>
#include <cmath>

namespace asha::win
{
constexpr double sync_interval_ms = 20.0;

inline double wrap_ms(double x)
{
    x = std::fmod(x, sync_interval_ms);
    if (x < 0.0) x += sync_interval_ms;
    return x;
}

// Histogramme circulaire d'une phase (instant modulo 20 ms), avec oubli progressif.
// L'estimation prend le mode : un paquet de service isole ne la perturbe pas.
class PhaseHistogram
{
public:
    void add(double phase_ms)
    {
        for (auto& b : bins_) b *= decay_;
        int i = (int)(wrap_ms(phase_ms) / sync_interval_ms * bins_n);
        if (i >= bins_n) i = bins_n - 1;
        bins_[(size_t)i] += 1.0;
        if (count_ < 1000000u) ++count_;
    }
    unsigned count() const { return count_; }
    void reset() { bins_.fill(0.0); count_ = 0; }

    // Phase estimee (ms, 0..20), centre de gravite autour du mode.
    double estimate() const
    {
        int m = 0;
        for (int i = 1; i < bins_n; ++i) {
            if (bins_[(size_t)i] > bins_[(size_t)m]) m = i;
        }
        double num = 0.0, den = 0.0;
        for (int k = -3; k <= 3; ++k) {
            const double w = bins_[(size_t)((m + k + bins_n) % bins_n)];
            num += w * k;
            den += w;
        }
        const double centre = (double)m + (den > 0.0 ? num / den : 0.0) + 0.5;
        return wrap_ms(centre * sync_interval_ms / bins_n);
    }

private:
    static constexpr int bins_n = 80; // 0,25 ms
    static constexpr double decay_ = 0.995;
    std::array<double, bins_n> bins_{};
    unsigned count_ = 0;
};

// Parametres du modele. c = delai entre le debut du rendez-vous et le retour du
// tampon ; m = marge de securite avant de risquer de "rater" le rendez-vous.
constexpr double sync_c_ms = 2.0;
constexpr double sync_margin_ms = 3.0;

// Attente physique entre l'envoi du paquet (phase p) et le retour de tampon du lien
// (phase e) : comprise dans [c, 20 + c[ ; juste en dessous de c, le paquet vient de
// rater son rendez-vous et attend un intervalle de plus.
inline double sync_wait_ms(double p, double e, double shift = 0.0)
{
    return sync_c_ms + wrap_ms(e - p - shift - sync_c_ms);
}

inline bool sync_wait_ok(double w, double extra_margin = 0.0)
{
    return w >= sync_c_ms + sync_margin_ms - extra_margin
        && w <= sync_interval_ms + sync_c_ms - sync_margin_ms + extra_margin;
}

struct SyncPlan {
    bool ok = false;
    double shift_ms = 0.0;        // retard supplementaire a donner a l'envoi des paquets
    double delay_left_ms = 0.0;   // retard a ajouter au son de l'aide gauche
    double delay_right_ms = 0.0;  // idem, droite
    double wait_left_ms = 0.0;    // attentes apres decalage
    double wait_right_ms = 0.0;
};

// p : phase d'envoi des paquets ; e_left / e_right : phases des liens.
inline SyncPlan plan_sync(double p, double e_left, double e_right)
{
    SyncPlan best;
    double best_cost = 1e9;
    for (int i = 0; i < 200; ++i) {
        const double shift = 0.1 * i;
        const double wl = sync_wait_ms(p, e_left, shift);
        const double wr = sync_wait_ms(p, e_right, shift);
        if (!sync_wait_ok(wl) || !sync_wait_ok(wr)) continue;
        // delai total entre le moment ou le son est pret et son arrivee
        const double lat_l = shift + wl;
        const double lat_r = shift + wr;
        const double cost = (lat_l > lat_r ? lat_l : lat_r) + 0.001 * shift;
        if (cost < best_cost) {
            best_cost = cost;
            best.ok = true;
            best.shift_ms = shift;
            best.wait_left_ms = wl;
            best.wait_right_ms = wr;
            const double d = lat_l - lat_r;           // > 0 : la gauche arrive plus tard
            best.delay_left_ms = d < 0.0 ? -d : 0.0;
            best.delay_right_ms = d > 0.0 ? d : 0.0;
        }
    }
    return best;
}
} // namespace asha::win
