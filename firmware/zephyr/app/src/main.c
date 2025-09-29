// Core
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

// Subsystems
#include "audio.h"
#include "storage.h"
#include "net.h"
#include "ui.h"

LOG_MODULE_REGISTER(ai_pin, LOG_LEVEL_INF);

#define FW_REVISION 11
#define RECORD_SEGMENT_SECONDS 30U

static void start_workers(void)
{
    int rc;

    rc = storage_init();
    if (rc)
    {
        LOG_ERR("storage_init failed: %d", rc);
    }

    audio_init();
    ui_init();

    storage_set_segment_duration(RECORD_SEGMENT_SECONDS);
    storage_start();
}

int main(void)
{
    LOG_INF("AI Pin firmware (Zephyr) booting");
    LOG_INF("Firmware revision %d", FW_REVISION);

    start_workers();

    int noted_retry = -1;
    for (int tries = 0; tries < 50 && !storage_is_mounted(); ++tries)
    {
        if (tries == 0 || tries - noted_retry >= 5)
        {
            LOG_INF("Waiting for SD card (attempt %d)", tries + 1);
            noted_retry = tries;
        }
        k_sleep(K_MSEC(200));
    }

    if (storage_is_mounted())
    {
        LOG_INF("SD card mounted at /SD: (WAV segments rotate every %u s)",
                 RECORD_SEGMENT_SECONDS);
    }
    else
    {
        LOG_WRN("SD card not detected; recording will start when it appears");
    }

    while (true)
    {
        ui_tick();
        k_sleep(K_MSEC(100));
    }
    return 0;
}
