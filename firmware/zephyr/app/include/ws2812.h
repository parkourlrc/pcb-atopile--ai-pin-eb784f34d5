#pragma once

#include <zephyr/kernel.h>

/*
 * Minimal helpers to drive the on-board SK6805/WS2812 pixel.
 */

void ws2812_force_off(void);
void ws2812_set_rgb(uint8_t r, uint8_t g, uint8_t b);
