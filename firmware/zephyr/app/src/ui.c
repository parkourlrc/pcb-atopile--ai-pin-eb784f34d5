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

#define UI_NEOPIXEL_RECORD_R 0x40
#define UI_NEOPIXEL_RECORD_G 0x00
#define UI_NEOPIXEL_RECORD_B 0x00

static const struct device *ui_gpio_dev = DEVICE_DT_GET(DT_NODELABEL(gpio0));
static uint8_t ui_pixel_r;
static uint8_t ui_pixel_g;
static uint8_t ui_pixel_b;

static void ui_set_pixel(uint8_t r, uint8_t g, uint8_t b)
{
    if (ui_pixel_r == r && ui_pixel_g == g && ui_pixel_b == b)
    {
        return;
    }

    ws2812_set_rgb(r, g, b);
    ui_pixel_r = r;
    ui_pixel_g = g;
    ui_pixel_b = b;
}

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

        /* Small status LED stays on as a power indicator */
        gpio_pin_set(ui_gpio_dev, UI_LED_GPIO_PIN, 1);

        /* Ensure the WS2812 starts dark */
        ui_set_pixel(0, 0, 0);
    }
}

void ui_tick(void)
{
    static bool blink_on = false;
    static bool last_recording = false;
    static int64_t next_toggle = 0;

    bool recording = storage_is_recording();
    int64_t now = k_uptime_get();

    if (recording)
    {
        if (!last_recording)
        {
            blink_on = true;
            ui_set_pixel(UI_NEOPIXEL_RECORD_R, UI_NEOPIXEL_RECORD_G, UI_NEOPIXEL_RECORD_B);
            next_toggle = now + UI_RECORD_BLINK_PERIOD_MS;
        }
        else if (now >= next_toggle)
        {
            blink_on = !blink_on;
            next_toggle = now + UI_RECORD_BLINK_PERIOD_MS;
            ui_set_pixel(blink_on ? UI_NEOPIXEL_RECORD_R : 0,
                         blink_on ? UI_NEOPIXEL_RECORD_G : 0,
                         blink_on ? UI_NEOPIXEL_RECORD_B : 0);
        }
    }
    else
    {
        if (last_recording)
        {
            ui_set_pixel(0, 0, 0);
        }
        else
        {
            ui_set_pixel(0, 0, 0);
        }
        blink_on = false;
        next_toggle = now + UI_RECORD_BLINK_PERIOD_MS;
    }

    last_recording = recording;
}
