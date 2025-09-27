#pragma once

#include <zephyr/kernel.h>

/*
 * Minimal helpers to drive the on-board SK6805/WS2812 once so it stays dark.
 */

void ws2812_force_off(void);
