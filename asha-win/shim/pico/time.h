#pragma once
/* Remplacement minimal de pico/time.h pour Windows */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t time_us_32(void);
uint64_t time_us_64(void);
void sleep_ms(uint32_t ms);
#ifdef __cplusplus
}
#endif
