#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/sys/util.h>

#include "audio.h"

LOG_MODULE_REGISTER(ai_audio, LOG_LEVEL_INF);

#define AUDIO_I2S_CHANNELS 2
#define AUDIO_I2S_FRAME_BYTES (AUDIO_I2S_CHANNELS * sizeof(uint32_t))
#define AUDIO_DMA_BLOCK_FRAMES 128
#define AUDIO_DMA_BLOCK_SIZE (AUDIO_I2S_FRAME_BYTES * AUDIO_DMA_BLOCK_FRAMES)
#define AUDIO_DMA_BLOCK_COUNT 4

K_MEM_SLAB_DEFINE(audio_mem_slab, AUDIO_DMA_BLOCK_SIZE, AUDIO_DMA_BLOCK_COUNT, 4);

static uint8_t audio_ring_buf_mem[AI_AUDIO_RING_BYTES];
static struct ring_buf audio_ring;

static const struct device *i2s_dev;

static struct k_thread audio_thread_data;
static K_THREAD_STACK_DEFINE(audio_stack, 3072);
static k_tid_t audio_tid;

static volatile bool running;
static atomic_t overflow_bytes;
static int active_slot = -1;
static uint32_t overflow_reports;

static inline int32_t sample_abs(int32_t v)
{
    return v < 0 ? -v : v;
}

static inline int16_t be32_to_pcm16(uint32_t word)
{
    /* Samples are 24-bit, left-justified. Drop the low 16 bits. */
    return (int16_t)(((int32_t)word) >> 16);
}

static void audio_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    if (!i2s_dev || !device_is_ready(i2s_dev))
    {
        LOG_ERR("I2S device not ready");
        audio_tid = NULL;
        running = false;
        return;
    }

    struct i2s_config cfg = {
        .word_size = 32,
        .channels = AUDIO_I2S_CHANNELS,
        .format = I2S_FMT_DATA_FORMAT_I2S,
        .options = I2S_OPT_FRAME_CLK_MASTER | I2S_OPT_BIT_CLK_MASTER,
        .frame_clk_freq = AI_AUDIO_SAMPLE_RATE_HZ,
        .mem_slab = &audio_mem_slab,
        .block_size = AUDIO_DMA_BLOCK_SIZE,
        .timeout = 500,
    };

    int ret = i2s_configure(i2s_dev, I2S_DIR_RX, &cfg);
    if (ret < 0)
    {
        LOG_ERR("i2s_configure failed: %d", ret);
        audio_tid = NULL;
        running = false;
        return;
    }

    ret = i2s_trigger(i2s_dev, I2S_DIR_RX, I2S_TRIGGER_START);
    if (ret < 0)
    {
        LOG_ERR("i2s_trigger START failed: %d", ret);
        (void)i2s_trigger(i2s_dev, I2S_DIR_RX, I2S_TRIGGER_DROP);
        audio_tid = NULL;
        running = false;
        return;
    }

    LOG_INF("I2S capture started (%d Hz, slot width 32-bit)", AI_AUDIO_SAMPLE_RATE_HZ);

    uint8_t raw_buf[AUDIO_DMA_BLOCK_SIZE];
    int16_t pcm_buf[AUDIO_DMA_BLOCK_FRAMES];

    while (running)
    {
        size_t pulled = AUDIO_DMA_BLOCK_SIZE;
        ret = i2s_buf_read(i2s_dev, raw_buf, &pulled);

        if (!running && ret == -EIO)
        {
            break;
        }

        if (ret == -EAGAIN)
        {
            continue;
        }

        if (ret < 0)
        {
            LOG_WRN("i2s_buf_read error: %d", ret);
            k_sleep(K_MSEC(10));
            continue;
        }

        if (pulled == 0)
        {
            continue;
        }

        size_t frames = pulled / AUDIO_I2S_FRAME_BYTES;
        if (frames == 0)
        {
            continue;
        }
        if (frames > AUDIO_DMA_BLOCK_FRAMES)
        {
            frames = AUDIO_DMA_BLOCK_FRAMES;
        }

        if (active_slot < 0)
        {
            int64_t energy[2] = {0, 0};
            for (size_t i = 0; i < frames; ++i)
            {
                const uint8_t *frame = raw_buf + (i * AUDIO_I2S_FRAME_BYTES);
                int16_t left = be32_to_pcm16(sys_get_be32(frame));
                int16_t right = be32_to_pcm16(sys_get_be32(frame + sizeof(uint32_t)));
                energy[0] += sample_abs(left);
                energy[1] += sample_abs(right);
            }
            active_slot = (energy[1] > energy[0]) ? 1 : 0;
            LOG_INF("I2S microphone using %s channel", active_slot == 0 ? "left" : "right");
        }

        for (size_t i = 0; i < frames; ++i)
        {
            const uint8_t *frame = raw_buf + (i * AUDIO_I2S_FRAME_BYTES);
            uint32_t word = sys_get_be32(frame + (active_slot * sizeof(uint32_t)));
            pcm_buf[i] = be32_to_pcm16(word);
        }

        size_t bytes_to_store = frames * sizeof(pcm_buf[0]);
        size_t written = ring_buf_put(&audio_ring, (uint8_t *)pcm_buf, bytes_to_store);
        if (written < bytes_to_store)
        {
            atomic_add(&overflow_bytes, bytes_to_store - written);
            if ((overflow_reports++ & 0x3F) == 0)
            {
                LOG_WRN("Audio ring overflow (lost %zu bytes)", bytes_to_store - written);
            }
        }
    }

    (void)i2s_trigger(i2s_dev, I2S_DIR_RX, I2S_TRIGGER_STOP);
    (void)i2s_trigger(i2s_dev, I2S_DIR_RX, I2S_TRIGGER_DROP);

    running = false;
    audio_tid = NULL;
}

void audio_init(void)
{
    ring_buf_init(&audio_ring, sizeof(audio_ring_buf_mem), audio_ring_buf_mem);
    i2s_dev = DEVICE_DT_GET(DT_NODELABEL(i2s));
    if (!device_is_ready(i2s_dev))
    {
        LOG_ERR("I2S device %s not ready", i2s_dev ? i2s_dev->name : "(null)");
    }
}

void audio_start(void)
{
    if (audio_tid)
    {
        return;
    }

    ring_buf_reset(&audio_ring);
    atomic_set(&overflow_bytes, 0);
    active_slot = -1;
    overflow_reports = 0;
    running = true;

    audio_tid = k_thread_create(&audio_thread_data, audio_stack, K_THREAD_STACK_SIZEOF(audio_stack),
                                audio_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
    if (audio_tid)
    {
        k_thread_name_set(audio_tid, "audio_rx");
    }
}

void audio_stop(void)
{
    if (!running)
    {
        return;
    }

    running = false;

    if (i2s_dev)
    {
        (void)i2s_trigger(i2s_dev, I2S_DIR_RX, I2S_TRIGGER_STOP);
        (void)i2s_trigger(i2s_dev, I2S_DIR_RX, I2S_TRIGGER_DROP);
    }
}

size_t audio_read(uint8_t *dst, size_t max_len, k_timeout_t timeout)
{
    size_t n = ring_buf_get(&audio_ring, dst, max_len);
    if (n == 0)
    {
        k_sleep(timeout);
        n = ring_buf_get(&audio_ring, dst, max_len);
    }
    return n;
}
