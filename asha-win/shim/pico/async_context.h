#pragma once
/* Types vides : le gestionnaire de LED du Pico n'existe pas sous Windows. */
#include <stddef.h>
#include <stdint.h>
typedef struct async_context { int unused; } async_context_t;
typedef struct async_at_time_worker {
    void (*do_work)(async_context_t *, struct async_at_time_worker *);
    void *user_data;
} async_at_time_worker_t;
