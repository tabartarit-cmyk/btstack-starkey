#pragma once
// Capture du son Windows (WASAPI loopback) vers des echantillons ASHA 16 kHz
// stereo. Declarations independantes de windows.h.
#include <cstdint>
#include <string>

#include "asha_audio.h"

namespace asha::win
{
struct CaptureOptions {
    std::string device_filter;      // sous-chaine du nom du peripherique de rendu ("" = defaut)
    int fixed_volume_percent = -1;  // >= 0 : volume fixe, curseur Windows ignore
    int max_volume_percent = 70;    // plafond du curseur (securite)
    int latency_ms = 40;            // pre-remplissage du tampon (robustesse aux retards vs latence)
    bool follow_mute = false;       // vrai : le muet Windows du peripherique coupe aussi les aides
};

struct CaptureStats {
    unsigned level_ms = 0;          // contenu du tampon, en ms
    unsigned underruns = 0;         // sous-alimentations depuis le dernier appel
    unsigned overruns = 0;          // rattrapages de derive depuis le dernier appel
    unsigned max_gap_ms = 0;        // plus long retard du thread de capture depuis le dernier appel
};

// Liste les peripheriques de rendu actifs (--list-devices).
void list_render_devices();

// Demarre le thread de capture. Affiche l'erreur et renvoie false en cas d'echec.
bool capture_start(CaptureOptions const& opts);
void capture_stop();

// Thread principal : remplit 1 ms (ASHA_PCM_PACKET_SIZE echantillons) ; renvoie
// vrai s'il s'agit de vrais echantillons captures, faux pour du silence de remplissage.
bool capture_pull_1ms(PCMStereoSample* buf);

// Thread principal : vrai si le volume ASHA a change ; usb_vol recoit la valeur
// a donner a asha_audio_set_curr_usb_vol().
bool capture_get_volume(int16_t* usb_vol);

// Reglage en direct (touches + / - / m) : passe en volume manuel.
void capture_adjust_volume(int delta_percent);
void capture_toggle_mute();

// Apres un blocage du thread principal : ramene le tampon au pre-remplissage en jetant
// les plus anciens echantillons (evite un retard permanent).
void capture_resync();

CaptureStats capture_take_stats();
} // namespace asha::win
