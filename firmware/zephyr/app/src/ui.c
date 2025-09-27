#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>

#include "ui.h"
#include "net.h"
#include "storage.h"
#include "ws2812.h"

LOG_MODULE_REGISTER(ai_ui, LOG_LEVEL_INF);

/* Red indicator LED on GPIO20 per ai-pin.ato */
#define UI_LED_GPIO_PIN 20
/* WS2812 data line on GPIO21, hold low to keep pixel dark */
#define UI_NEOPIXEL_GPIO_PIN 21
#define UI_RECORD_BLINK_PERIOD_MS 500

static const struct device *ui_gpio_dev = DEVICE_DT_GET(DT_NODELABEL(gpio0));

void ui_init(void)
{
    if (!device_is_ready(ui_gpio_dev))
    {
        LOG_ERR("GPIO controller not ready");
    }
    else
    {
        int rc = gpio_pin_configure(ui_gpio_dev, UI_LED_GPIO_PIN, GPIO_OUTPUT_INACTIVE);
        if (rc)
        {
            LOG_ERR("gpio_pin_configure failed: %d", rc);
        }

        rc = gpio_pin_configure(ui_gpio_dev, UI_NEOPIXEL_GPIO_PIN, GPIO_OUTPUT_INACTIVE);
        if (rc)
        {
            LOG_ERR("neopixel gpio configure failed: %d", rc);
        }
        else
        {
            ws2812_force_off();
        }
    }
}

void ui_tick(void)
{
    static bool led_on = false;
    static bool last_recording = false;
    static int64_t next_toggle = 0;
    static int64_t next_force_off = 0;

    bool recording = storage_is_recording();
    int64_t now = k_uptime_get();

    if (recording)
    {
        if (!last_recording)
        {
            next_toggle = now;
        }

        if (now >= next_toggle)
        {
            led_on = !led_on;
            next_toggle = now + UI_RECORD_BLINK_PERIOD_MS;

            if (ui_gpio_dev)
            {
                gpio_pin_set(ui_gpio_dev, UI_LED_GPIO_PIN, led_on ? 1 : 0);
            }
        }
    }
    else
    {
        if (now >= next_force_off)
        {
            ws2812_force_off();
            next_force_off = now + 1000;
        }

        if (led_on)
        {
            led_on = false;
            if (ui_gpio_dev)
            {
                gpio_pin_set(ui_gpio_dev, UI_LED_GPIO_PIN, 0);
            }
        }

        next_toggle = now + UI_RECORD_BLINK_PERIOD_MS;
    }

    last_recording = recording;
}
