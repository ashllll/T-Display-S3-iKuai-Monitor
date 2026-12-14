#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { HISTORY = 60, BODY_LIMIT = 96 * 1024 };
typedef enum {
    WIFI, SYNCING, IDLE, READING, GENERATING, LOADING, ASLEEP, UNLOADED,
    OFFLINE, AUTH_ERROR, BAD_DATA, CONFIGURE
} state_t;

typedef struct {
    state_t state;
    char model[32];
    float rate, best_rate, seconds;
    int tokens, requests, active, slots, queued, gpu, vram, temp;
    int32_t history[HISTORY];
} metrics_t;

// Numeric fields use -1 for unavailable data. The length excludes the terminating NUL.
bool metrics_parse(const char *body, size_t len, metrics_t *out);
