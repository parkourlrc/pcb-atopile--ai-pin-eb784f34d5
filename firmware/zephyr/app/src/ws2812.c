#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <stdbool.h>

#include "ws2812.h"

#define WS2812_GPIO_PIN 21

static const struct device *gpio_dev = DEVICE_DT_GET(DT_NODELABEL(gpio0));

/* Basic bit-bang timings tuned for ESP32-C3 @ 160 MHz */
static inline void ws2812_nops(uint32_t n)
{
    for (volatile uint32_t i = 0; i < n; ++i)
    {
        __asm__ volatile ("nop");
    }
}

static inline void ws2812_write_bit(bool bit)
{
    gpio_pin_set_raw(gpio_dev, WS2812_GPIO_PIN, 1);
    if (bit)
    {
        ws2812_nops(7);
        gpio_pin_set_raw(gpio_dev, WS2812_GPIO_PIN, 0);
        ws2812_nops(3);
    }
    else
    {
        ws2812_nops(2);
        gpio_pin_set_raw(gpio_dev, WS2812_GPIO_PIN, 0);
        ws2812_nops(8);
    }
}

void ws2812_force_off(void)
{
    if (!device_is_ready(gpio_dev))
    {
        return;
    }

    gpio_pin_configure(gpio_dev, WS2812_GPIO_PIN, GPIO_OUTPUT_INACTIVE);
    gpio_pin_set_raw(gpio_dev, WS2812_GPIO_PIN, 0);
    k_busy_wait(300);

    unsigned int key = irq_lock();
    for (int i = 0; i < 24; ++i)
    {
        ws2812_write_bit(false);
    }
    gpio_pin_set_raw(gpio_dev, WS2812_GPIO_PIN, 0);
    k_busy_wait(80);
    irq_unlock(key);
}
