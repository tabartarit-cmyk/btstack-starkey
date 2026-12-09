#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "logger_win.hpp"

namespace asha::win
{
namespace
{
CRITICAL_SECTION g_cs;
std::vector<std::string> g_queue;
HANDLE g_event = nullptr;
HANDLE g_thread = nullptr;
volatile LONG g_stop = 0;
volatile LONG g_started = 0;

void flush_batch(std::vector<std::string>& batch)
{
    if (batch.empty()) return;
    std::string all;
    for (auto const& s : batch) all += s;
    std::fwrite(all.data(), 1, all.size(), stdout);
    std::fflush(stdout);
    batch.clear();
}

DWORD WINAPI log_thread(LPVOID)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::vector<std::string> batch;
    for (;;) {
        WaitForSingleObject(g_event, 200);
        EnterCriticalSection(&g_cs);
        batch.swap(g_queue);
        LeaveCriticalSection(&g_cs);
        flush_batch(batch);
        if (g_stop) {
            EnterCriticalSection(&g_cs);
            const bool empty = g_queue.empty();
            LeaveCriticalSection(&g_cs);
            if (empty) break;
        }
    }
    return 0;
}
} // namespace

void log_start()
{
    if (g_started) return;
    InitializeCriticalSection(&g_cs);
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_stop = 0;
    g_thread = CreateThread(nullptr, 0, log_thread, nullptr, 0, nullptr);
    g_started = g_thread != nullptr;
}

void log_stop()
{
    if (!g_started) return;
    g_stop = 1;
    SetEvent(g_event);
    WaitForSingleObject(g_thread, 2000);
    CloseHandle(g_thread);
    g_thread = nullptr;
    g_started = 0;
}

void logf(const char* fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    if (!g_started) {                       // avant le demarrage du thread : ecriture directe
        std::fwrite(buf, 1, (size_t)n, stdout);
        return;
    }
    EnterCriticalSection(&g_cs);
    g_queue.emplace_back(buf, (size_t)n);
    LeaveCriticalSection(&g_cs);
    SetEvent(g_event);
}
} // namespace asha::win
