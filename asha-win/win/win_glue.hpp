#pragma once
#include <cstdint>

namespace asha::win
{
// Initialise la partie ASHA (a appeler avant btstack_run_loop_execute).
void bt_setup();

// Appele toutes les millisecondes par la minuterie audio.
void audio_tick_1ms();

// Signal de test 440 Hz (desactive par defaut). percent = position du curseur
// de volume Windows simulee, 0..100.
void set_tone(bool on, int percent);

// Source audio : capture du son Windows (WASAPI loopback) au lieu du signal de test.
void set_capture(bool on);

// Option --scan-all : affiche toutes les publicites recues (diagnostic).
extern bool scan_all;

// Option --forget : oublier les appairages au demarrage.
extern bool forget_pairings;

// Arret propre : envoie l'ACP Stop aux appareils puis coupe le Bluetooth.
void request_shutdown();
}
