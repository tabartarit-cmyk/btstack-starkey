#pragma once
/* Remplacement minimal de pico/assert.h pour Windows */
#include <stdio.h>
#include <stdlib.h>
#define hard_assert(cond) \
    do { if (!(cond)) { fprintf(stderr, "hard_assert failed: %s:%d\n", __FILE__, __LINE__); abort(); } } while (0)
