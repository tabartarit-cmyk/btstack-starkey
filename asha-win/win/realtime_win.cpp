// Priorite du programme et charge processeur. Un flux audio de 20 ms demande que nos
// threads soient reveilles a l'heure meme quand l'ordinateur est occupe ; ce fichier regle
// cela, avec plusieurs niveaux pour pouvoir comparer.
#include <windows.h>

#include <cstring>

#include <pico/time.h>

#include "logger_win.hpp"
#include "realtime_win.hpp"

namespace asha::win
{
namespace
{
typedef HANDLE(WINAPI* AvSetMmThreadCharacteristicsWFn)(LPCWSTR, LPDWORD);
typedef BOOL(WINAPI* SetProcessInformationFn)(HANDLE, int, LPVOID, DWORD);

struct PowerThrottlingState {
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
};
constexpr int k_ProcessPowerThrottling = 4;
constexpr ULONG k_THROTTLING_VERSION = 1;
constexpr ULONG k_THROTTLING_EXECUTION_SPEED = 0x1;
constexpr ULONG k_THROTTLING_IGNORE_TIMER_RESOLUTION = 0x4;

// Valeurs de l'API Windows (SetPriorityClass / SetThreadPriority).
constexpr DWORD k_IDLE_CLASS = 0x00000040;
constexpr DWORD k_BELOW_NORMAL_CLASS = 0x00004000;
constexpr DWORD k_NORMAL_CLASS = 0x00000020;
constexpr DWORD k_ABOVE_NORMAL_CLASS = 0x00008000;
constexpr DWORD k_HIGH_CLASS = 0x00000080;

Priority g_level = Priority::High;
bool g_mmcss = true;

DWORD process_class(Priority p)
{
    switch (p) {
        case Priority::Idle: return k_IDLE_CLASS;
        case Priority::Below: return k_BELOW_NORMAL_CLASS;
        case Priority::Normal: return k_NORMAL_CLASS;
        case Priority::Above: return k_ABOVE_NORMAL_CLASS;
        default: return k_HIGH_CLASS;
    }
}

int thread_priority(Priority p)
{
    switch (p) {
        case Priority::Idle: return -2;   // THREAD_PRIORITY_LOWEST
        case Priority::Below: return -1;  // BELOW_NORMAL
        case Priority::Normal: return 0;
        case Priority::Above: return 1;   // ABOVE_NORMAL
        default: return 2;                // THREAD_PRIORITY_HIGHEST
    }
}

bool enable_mmcss()
{
    HMODULE av = LoadLibraryW(L"avrt.dll");
    if (!av) return false;
    auto fn = (AvSetMmThreadCharacteristicsWFn)(void*)GetProcAddress(av, "AvSetMmThreadCharacteristicsW");
    if (!fn) return false;
    DWORD task = 0;
    return fn(L"Pro Audio", &task) != nullptr;
}

uint64_t filetime_to_100ns(FILETIME const& ft)
{
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}
} // namespace

bool parse_priority(const char* name, Priority& out)
{
    struct Entry { const char* n; Priority p; };
    static const Entry table[] = {{"idle", Priority::Idle},     {"low", Priority::Idle},
                                  {"below", Priority::Below},   {"normal", Priority::Normal},
                                  {"above", Priority::Above},   {"high", Priority::High}};
    for (auto const& e : table) {
        if (std::strcmp(name, e.n) == 0) {
            out = e.p;
            return true;
        }
    }
    return false;
}

const char* priority_name(Priority p)
{
    switch (p) {
        case Priority::Idle: return "la plus basse (idle)";
        case Priority::Below: return "basse (below normal)";
        case Priority::Normal: return "normale";
        case Priority::Above: return "haute moderee (above normal)";
        default: return "haute";
    }
}

void boost_process(Priority level, bool mmcss)
{
    g_level = level;
    g_mmcss = mmcss && (level == Priority::Above || level == Priority::High);

    const bool prio_ok = SetPriorityClass(GetCurrentProcess(), process_class(level)) != 0;

    // La limitation d'energie n'est desactivee qu'aux niveaux eleves : aux autres niveaux
    // on laisse Windows faire, pour une comparaison fidele a un programme ordinaire.
    bool throttle_ok = false;
    const bool want_throttle_off = (level == Priority::Above || level == Priority::High);
    if (want_throttle_off) {
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        if (k32) {
            auto fn = (SetProcessInformationFn)(void*)GetProcAddress(k32, "SetProcessInformation");
            if (fn) {
                PowerThrottlingState st = {k_THROTTLING_VERSION,
                                           k_THROTTLING_EXECUTION_SPEED | k_THROTTLING_IGNORE_TIMER_RESOLUTION,
                                           0};
                throttle_ok = fn(GetCurrentProcess(), k_ProcessPowerThrottling, &st, sizeof st) != 0;
            }
        }
    }
    asha::win::logf("Priorite : %s %s ; limitation d'energie desactivee : %s ; MMCSS demande : %s\n",
                    priority_name(level), prio_ok ? "OK" : "echec",
                    want_throttle_off ? (throttle_ok ? "OK" : "non disponible") : "non (reglage Windows)",
                    g_mmcss ? "oui" : "non");
    boost_audio_thread("principal");
}

void boost_audio_thread(const char* label)
{
    const bool prio_ok = SetThreadPriority(GetCurrentThread(), thread_priority(g_level)) != 0;
    bool mmcss_ok = false;
    if (g_mmcss) mmcss_ok = enable_mmcss();
    asha::win::logf("Thread %s : priorite %s, MMCSS Pro Audio %s\n", label, prio_ok ? "OK" : "echec",
                    g_mmcss ? (mmcss_ok ? "OK" : "non disponible") : "non utilise");
}

double cpu_usage_percent()
{
    static uint64_t last_cpu = 0;
    static uint64_t last_wall = 0;
    FILETIME c, e, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0.0;
    const uint64_t cpu = filetime_to_100ns(k) + filetime_to_100ns(u);   // unites de 100 ns
    const uint64_t wall = time_us_64() * 10ull;                          // microsecondes -> 100 ns
    double pct = 0.0;
    if (last_wall != 0 && wall > last_wall) {
        pct = 100.0 * (double)(cpu - last_cpu) / (double)(wall - last_wall);
    }
    last_cpu = cpu;
    last_wall = wall;
    return pct;
}
} // namespace asha::win
