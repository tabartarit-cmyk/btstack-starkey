#pragma once
#include <cstdint>

namespace asha::win
{
// Active ou non la compensation automatique (option --no-auto-sync).
void sync_enable(bool on);

// Un paquet audio de 20 ms vient d'etre pret (thread principal).
void sync_note_sdu_ready(uint64_t t_us);

// Retour de tampon (Number Of Completed Packets) pour une liaison (thread principal).
void sync_note_nocp(uint16_t handle, uint16_t count, uint64_t t_us);

// A appeler regulierement (thread principal). shift_ms : decalage a appliquer a la
// cadence d'envoi, 0 si rien a faire. delay_*_ms : retard cible par canal.
struct SyncOutput {
    double shift_ms = 0.0;
    double delay_left_ms = 0.0;
    double delay_right_ms = 0.0;
};
SyncOutput sync_poll(uint64_t now_us);
} // namespace asha::win
