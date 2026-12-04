// Pas de LED sous Windows : le gestionnaire ne fait rien.
#include "asha_led.hpp"

namespace asha
{
LEDManager::LEDManager() {}
void LEDManager::set_led(LEDManager::State) {}
void LEDManager::set_led_pattern(LEDManager::Pattern const&) {}
void LEDManager::disable_curr_led_pattern() {}
void LEDManager::handle_led_work(async_context_t*, async_at_time_worker_t*) {}
} // namespace asha
