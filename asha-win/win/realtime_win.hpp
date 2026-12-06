#pragma once
namespace asha::win
{
// Priorite elevee pour le processus, et fin de la limitation d'energie /
// de resolution de minuterie que Windows 11 applique aux programmes en arriere-plan.
void boost_process();

// A appeler depuis un thread audio : priorite haute + MMCSS ("Pro Audio").
void boost_audio_thread(const char* label);
} // namespace asha::win
