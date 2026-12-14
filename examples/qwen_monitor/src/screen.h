#pragma once

#include "metrics.h"

void screen_init(void);
// True on the first idle sample reporting new completions.
bool screen_show(const metrics_t *metrics);
bool screen_step(unsigned elapsed_ms);
