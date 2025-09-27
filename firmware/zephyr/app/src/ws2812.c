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
    ws2812_set_rgb(0, 0, 0);
}

void ws2812_set_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    if (!device_is_ready(gpio_dev))
    {
        return;
    }

    gpio_pin_configure(gpio_dev, WS2812_GPIO_PIN, GPIO_OUTPUT_INACTIVE);
    gpio_pin_set_raw(gpio_dev, WS2812_GPIO_PIN, 0);
    k_busy_wait(300);

    unsigned int key = irq_lock();
    /* SK6805 expects color bytes in GRB order */
    uint8_t grb[3] = {g, r, b};
    for (int byte = 0; byte < 3; ++byte)
    {
        uint8_t value = grb[byte];
        for (int bit = 7; bit >= 0; --bit)
        {
            ws2812_write_bit((value >> bit) & 0x01);
        }
    }
    gpio_pin_set_raw(gpio_dev, WS2812_GPIO_PIN, 0);
    irq_unlock(key);
    k_busy_wait(300);
}
