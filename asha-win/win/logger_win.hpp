#pragma once
// Journal asynchrone : ecrire dans la console Windows bloque l'appelant pendant plusieurs
// millisecondes ; faite depuis la boucle audio, cette pause retardait l'envoi d'un paquet
// et pouvait le faire arriver 20 ms plus tard sur une des deux aides. logf() ne fait que
// mettre le texte en file ; un thread distinct l'ecrit.
namespace asha::win
{
void log_start();
void log_stop();   // vide la file puis arrete le thread

#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
void logf(const char* fmt, ...);
} // namespace asha::win
