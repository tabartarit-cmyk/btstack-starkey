#pragma once
namespace asha::win
{
// Niveaux de priorite du programme (option --priority).
enum class Priority { Idle, Below, Normal, Above, High };

bool parse_priority(const char* name, Priority& out);
const char* priority_name(Priority p);

// Applique la priorite au processus et au thread appelant. Aux niveaux "above" et
// "high", desactive aussi la limitation d'energie de Windows 11 ; mmcss : inscrit le
// thread aupres du service multimedia de Windows (profil "Pro Audio").
void boost_process(Priority level, bool mmcss);

// A appeler depuis un autre thread audio : meme priorite que le thread principal.
void boost_audio_thread(const char* label);

// Charge processeur du programme depuis le dernier appel, en % d'un coeur.
double cpu_usage_percent();
} // namespace asha::win
