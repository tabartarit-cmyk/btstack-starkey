#pragma once
// Reechantillonneur en flux (sinus cardinal fenetre de Hann) : n'importe quelle
// frequence d'entree -> 16 kHz. Une image stereo en entree, zero a plusieurs
// images en sortie. Le filtre coupe a 0,45 x la frequence de sortie, donc rien
// au-dessus de ~7,2 kHz ne repasse en repliement.
#include <cmath>
#include <cstddef>
#include <vector>

namespace asha::win
{
class StreamResampler
{
public:
    StreamResampler(double in_rate, double out_rate, int lobes = 8)
        : step_(in_rate / out_rate)
    {
        double fcut = 0.45 * out_rate / in_rate; // en cycles par echantillon d'entree
        if (fcut > 0.45) fcut = 0.45;
        fc2_ = 2.0 * fcut;
        half_ = (long)std::ceil((double)lobes / fc2_);
        // historique initial a zero : le premier echantillon de sortie est valide
        base_ = -half_;
        left_.assign((size_t)half_, 0.0f);
        right_.assign((size_t)half_, 0.0f);
    }

    // emit(float l, float r) est appelee pour chaque image de sortie produite.
    template <class Emit>
    void push(float l, float r, Emit&& emit)
    {
        left_.push_back(l);
        right_.push_back(r);
        const long end = base_ + (long)left_.size(); // indice absolu suivant le dernier
        while ((long)std::floor(pos_) + half_ < end) {
            const long k0 = (long)std::floor(pos_) - half_ + 1;
            const long k1 = (long)std::floor(pos_) + half_;
            double acc_l = 0.0, acc_r = 0.0;
            for (long k = k0; k <= k1; ++k) {
                const double t = (double)k - pos_;
                const double w = 0.5 * (1.0 + std::cos(M_PI * t / (double)half_));
                const double x = (std::fabs(t) < 1e-12) ? fc2_ : std::sin(M_PI * fc2_ * t) / (M_PI * t);
                const double h = x * w;
                const size_t idx = (size_t)(k - base_);
                acc_l += h * left_[idx];
                acc_r += h * right_[idx];
            }
            emit((float)acc_l, (float)acc_r);
            pos_ += step_;
        }
        // elagage de l'historique inutile
        const long keep_from = (long)std::floor(pos_) - half_;
        const long drop = keep_from - base_;
        if (drop > 4096) {
            left_.erase(left_.begin(), left_.begin() + drop);
            right_.erase(right_.begin(), right_.begin() + drop);
            base_ += drop;
        }
    }

private:
    double step_;
    double fc2_ = 0.9;
    long half_ = 9;
    long base_ = 0;
    double pos_ = 0.0;
    std::vector<float> left_, right_;
};
} // namespace asha::win
