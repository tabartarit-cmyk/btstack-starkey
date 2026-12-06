// Garde le flux audio regulier quand l'ordinateur est sollicite (clics, autres
// programmes) : sans cela, Windows peut retarder nos threads de plusieurs dizaines
// de millisecondes, ce qui fait "sauter" le son des aides (un paquet toutes les 20 ms).
#include <windows.h>

#include <cstdio>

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
} // namespace

void boost_process()
{
    const bool prio_ok = SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS) != 0;

    bool throttle_ok = false;
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) {
        auto fn = (SetProcessInformationFn)(void*)GetProcAddress(k32, "SetProcessInformation");
        if (fn) {
            PowerThrottlingState st = {k_THROTTLING_VERSION,
                                       k_THROTTLING_EXECUTION_SPEED | k_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
            throttle_ok = fn(GetCurrentProcess(), k_ProcessPowerThrottling, &st, sizeof st) != 0;
        }
    }
    std::printf("Priorite : classe elevee %s ; limitation d'energie desactivee %s\n",
                prio_ok ? "OK" : "echec", throttle_ok ? "OK" : "non disponible");
    std::fflush(stdout);
}

void boost_audio_thread(const char* label)
{
    const bool prio_ok = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0;

    bool mmcss_ok = false;
    HMODULE av = LoadLibraryW(L"avrt.dll");
    if (av) {
        auto fn = (AvSetMmThreadCharacteristicsWFn)(void*)GetProcAddress(av, "AvSetMmThreadCharacteristicsW");
        if (fn) {
            DWORD task = 0;
            mmcss_ok = fn(L"Pro Audio", &task) != nullptr;
        }
    }
    std::printf("Thread %s : priorite haute %s, MMCSS Pro Audio %s\n", label, prio_ok ? "OK" : "echec",
                mmcss_ok ? "OK" : "non disponible");
    std::fflush(stdout);
}
} // namespace asha::win
