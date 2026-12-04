// Implementation Windows des fonctions pico/time.h utilisees par le code ASHA.
#include <windows.h>
#include <pico/time.h>

static uint64_t qpc_us()
{
    static LARGE_INTEGER freq = {};
    static LARGE_INTEGER start = {};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const uint64_t ticks = (uint64_t)(now.QuadPart - start.QuadPart);
    return (ticks * 1000000ull) / (uint64_t)freq.QuadPart;
}

extern "C" uint32_t time_us_32(void) { return (uint32_t)qpc_us(); }
extern "C" uint64_t time_us_64(void) { return qpc_us(); }
extern "C" void sleep_ms(uint32_t ms) { Sleep(ms); }
