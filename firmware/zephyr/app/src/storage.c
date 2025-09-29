#include <zephyr/kernel.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/disk_access.h>
#include <zephyr/logging/log.h>
#include <ff.h>
#include <string.h>
#include <errno.h>

#include "audio.h"
#include "storage.h"

LOG_MODULE_REGISTER(ai_storage, LOG_LEVEL_INF);

// Mount point for FATFS
static const char *mount_point = "/SD:";
static FATFS fat_fs;

static struct fs_mount_t mp = {
    .type = FS_FATFS,
    .mnt_point = "/SD:",
    .fs_data = &fat_fs,
    .storage_dev = (void *)"SD",
};

static struct k_thread storage_thread_data;
static K_THREAD_STACK_DEFINE(storage_stack, 4096);
static k_tid_t storage_tid;

static volatile bool recording = false;
static uint32_t segment_seconds = 300; // default 5 minutes
static bool health_checked;
static uint32_t recording_seq;

static bool char_is_digit(char c)
{
    return (c >= '0') && (c <= '9');
}

static void resume_recording_sequence(void)
{
    struct fs_dir_t dir;
    fs_dir_t_init(&dir);

    char root_path[16];
    int root_len = snprintk(root_path, sizeof(root_path), "%s/", mount_point);
    if (root_len < 0 || root_len >= (int)sizeof(root_path))
    {
        LOG_WRN("Failed to build root path for %s", mount_point);
        recording_seq = 0;
        return;
    }

    LOG_INF("Scanning existing recordings under %s", root_path);

    int rc = fs_opendir(&dir, root_path);
    if (rc < 0)
    {
        LOG_WRN("fs_opendir %s failed: %d", root_path, rc);
        recording_seq = 0;
        return;
    }

    struct fs_dirent entry;
    uint32_t max_seq = 0;
    bool found = false;
    uint32_t scanned = 0;

    while (true)
    {
        rc = fs_readdir(&dir, &entry);
        if (rc < 0)
        {
            LOG_WRN("fs_readdir failed: %d", rc);
            break;
        }

        if (entry.name[0] == '\0')
        {
            break;
        }

        if (entry.type != FS_DIR_ENTRY_FILE)
        {
            continue;
        }

        if (strncmp(entry.name, "recording_", 10) != 0)
        {
            continue;
        }

        const char *dot = strrchr(entry.name, '.');
        if (!dot || strcmp(dot, ".wav") != 0)
        {
            continue;
        }

        const char *digits = entry.name + 10;
        if (digits >= dot)
        {
            continue;
        }

        uint32_t seq = 0;
        bool valid = true;
        while (digits < dot)
        {
            if (!char_is_digit(*digits))
            {
                valid = false;
                break;
            }
            seq = (seq * 10U) + (uint32_t)(*digits - '0');
            ++digits;
        }

        if (!valid)
        {
            continue;
        }

        if (!found || seq > max_seq)
        {
            max_seq = seq;
            found = true;
        }
        ++scanned;
    }

    fs_closedir(&dir);

    if (found)
    {
        recording_seq = max_seq + 1U;
        LOG_INF("Found %u existing recording files; resuming from %u", scanned, recording_seq);
    }
    else
    {
        recording_seq = 0;
        LOG_INF("No existing recording files found; sequence starts at 0");
    }
}

static uint32_t format_recording_filename(char *path, size_t path_len)
{
    uint32_t seq = recording_seq++;
    snprintk(path, path_len, "%s/recording_%04u.wav", mount_point, seq);
    return seq;
}

static int wav_open(struct fs_file_t *file, char *path, size_t path_len, uint32_t sample_rate, uint16_t bits, uint16_t channels, uint32_t *out_seq)
{
    // Generate filename (ISO 8601 when RTC is set, otherwise uptime-based)
    uint32_t seq = format_recording_filename(path, path_len);

    int rc = fs_open(file, path, FS_O_CREATE | FS_O_WRITE);
    if (rc < 0)
    {
        LOG_ERR("fs_open %s failed: %d", path, rc);
        return rc;
    }
    if (out_seq)
    {
        *out_seq = seq;
    }
    // Write a 44-byte WAV header placeholder; we will fix sizes on close
    uint8_t header[44] = {0};
    // RIFF chunk
    memcpy(header + 0, "RIFF", 4);
    // chunk size placeholder at +4
    memcpy(header + 8, "WAVE", 4);
    // fmt chunk
    memcpy(header + 12, "fmt ", 4);
    header[16] = 16; // PCM fmt chunk size
    header[20] = 1;  // PCM format
    header[22] = channels & 0xFF;
    header[23] = (channels >> 8) & 0xFF;
    uint32_t sr = sample_rate;
    header[24] = sr & 0xFF;
    header[25] = (sr >> 8) & 0xFF;
    header[26] = (sr >> 16) & 0xFF;
    header[27] = (sr >> 24) & 0xFF;
    uint16_t bps = bits;
    uint16_t block_align = (channels * (bps / 8));
    uint32_t byte_rate = sr * block_align;
    header[28] = byte_rate & 0xFF;
    header[29] = (byte_rate >> 8) & 0xFF;
    header[30] = (byte_rate >> 16) & 0xFF;
    header[31] = (byte_rate >> 24) & 0xFF;
    header[32] = block_align & 0xFF;
    header[33] = (block_align >> 8) & 0xFF;
    header[34] = bps & 0xFF;
    header[35] = (bps >> 8) & 0xFF;
    // data chunk
    memcpy(header + 36, "data", 4);
    // data size at +40 placeholder

    rc = fs_write(file, header, sizeof(header));
    if (rc < 0)
    {
        LOG_ERR("fs_write header failed: %d", rc);
        fs_close(file);
        return rc;
    }
    return 0;
}

static int wav_update_sizes(struct fs_file_t *file)
{
    off_t current = fs_tell(file);
    if (current < 0)
    {
        return (int)current;
    }
    if (current < 44)
    {
        current = 44;
    }
    uint32_t data_size = (uint32_t)(current - 44);
    uint32_t riff_size = (uint32_t)(current - 8);

    uint8_t tmp[4];
    int rc = fs_seek(file, 4, FS_SEEK_SET);
    if (rc < 0)
        return rc;

    tmp[0] = riff_size & 0xFF;
    tmp[1] = (riff_size >> 8) & 0xFF;
    tmp[2] = (riff_size >> 16) & 0xFF;
    tmp[3] = (riff_size >> 24) & 0xFF;
    rc = fs_write(file, tmp, sizeof(tmp));
    if (rc < 0)
        return rc;
    if (rc != sizeof(tmp))
        return -EIO;

    rc = fs_seek(file, 40, FS_SEEK_SET);
    if (rc < 0)
        return rc;

    tmp[0] = data_size & 0xFF;
    tmp[1] = (data_size >> 8) & 0xFF;
    tmp[2] = (data_size >> 16) & 0xFF;
    tmp[3] = (data_size >> 24) & 0xFF;
    rc = fs_write(file, tmp, sizeof(tmp));
    if (rc < 0)
        return rc;
    if (rc != sizeof(tmp))
        return -EIO;

    rc = fs_seek(file, current, FS_SEEK_SET);
    if (rc < 0)
        return rc;

    return 0;
}

static int wav_finalize(struct fs_file_t *file)
{
    int rc = wav_update_sizes(file);
    if (rc < 0)
    {
        return rc;
    }
    return fs_sync(file);
}

static volatile bool g_mounted = false;

bool storage_is_mounted(void)
{
    return g_mounted;
}

bool storage_is_recording(void)
{
    return recording;
}

static int ensure_mount(void)
{
    static bool mounted = false;
    static bool attempted_format;
    static uint32_t init_timeout_reports;
    if (mounted)
        return 0;

    // Allow card power-up settle
    k_sleep(K_MSEC(200));
    int rc = disk_access_init("SD");
    if (rc == -ETIMEDOUT)
    {
        if ((init_timeout_reports++ % 10U) == 0U)
        {
            LOG_WRN("SD init timed out (rc=%d); waiting for card", rc);
        }
        return -ENODEV;
    }
    init_timeout_reports = 0U;
    if (rc)
    {
        LOG_ERR("disk_access_init failed: %d", rc);
        return rc;
    }

    LOG_INF("SD init completed");

    uint32_t sector_size = 0;
    bool blank_boot_sector = false;

    rc = disk_access_ioctl("SD", DISK_IOCTL_GET_SECTOR_SIZE, &sector_size);
    if (rc == 0)
    {
        LOG_DBG("SD sector size %u", sector_size);
    }
    else
    {
        LOG_WRN("Failed to read sector size: %d", rc);
    }

    uint8_t boot_sector[512];
    rc = disk_access_read("SD", boot_sector, 0, 1);
    if (rc == 0)
    {
        blank_boot_sector = true;
        for (size_t i = 0; i < sizeof(boot_sector); ++i)
        {
            if (boot_sector[i] != 0x00)
            {
                blank_boot_sector = false;
                break;
            }
        }
    }
    else
    {
        LOG_ERR("disk_access_read LBA0 failed: %d", rc);
    }

    rc = fs_mount(&mp);
    if (rc == -ENODEV && blank_boot_sector && !attempted_format)
    {
        LOG_INF("Blank SD detected; performing initial format");
        int mkfs_rc = fs_mkfs(FS_FATFS, (uintptr_t)mp.storage_dev, NULL, 0);
        if (mkfs_rc)
        {
            LOG_ERR("Initial fs_mkfs failed: %d", mkfs_rc);
            attempted_format = true;
            return mkfs_rc;
        }
        attempted_format = true;
        rc = fs_mount(&mp);
    }

    if (rc == -ENODEV && !attempted_format)
    {
        LOG_WRN("Mount failed; formatting SD card");
        int mkfs_rc = fs_mkfs(FS_FATFS, (uintptr_t)mp.storage_dev, NULL, 0);
        if (mkfs_rc)
        {
            LOG_ERR("fs_mkfs failed: %d", mkfs_rc);
            return mkfs_rc;
        }
        attempted_format = true;
        rc = fs_mount(&mp);
    }
    if (rc == 0)
    {
        LOG_INF("Mounted FAT at %s", mount_point);
        mounted = true;
        g_mounted = true;
    }
    else if (rc == -ENODEV)
    {
        LOG_WRN("No SD card detected yet");
    }
    else
    {
        LOG_ERR("fs_mount failed: %d", rc);
    }
    return rc;
}

static int storage_health_check(void)
{
    if (health_checked)
    {
        return 0;
    }

    char path[32];
    snprintk(path, sizeof(path), "%s/storage_health.txt", mount_point);

    struct fs_file_t file;
    fs_file_t_init(&file);
    int rc = fs_open(&file, path, FS_O_CREATE | FS_O_RDWR);
    if (rc < 0)
    {
        return rc;
    }

    static const char payload[] = "ok\n";
    size_t wrote = fs_write(&file, payload, sizeof(payload) - 1U);
    fs_sync(&file);
    fs_close(&file);
    if (wrote != sizeof(payload) - 1U)
    {
        return -EIO;
    }

    health_checked = true;
    return 0;
}

static void storage_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    int rc;
    uint32_t mount_poll = 0;
    while ((rc = ensure_mount()) != 0)
    {
        if ((mount_poll++ % 10U) == 0U)
        {
            LOG_INF("Waiting for SD card; ensure_mount rc=%d", rc);
        }
        k_sleep(K_MSEC(200));
    }

    rc = storage_health_check();
    if (rc < 0)
    {
        LOG_ERR("SD health check failed: %d", rc);
    }

    LOG_INF("Storage ready; starting audio capture");

    resume_recording_sequence();

    struct fs_file_t file;
    fs_file_t_init(&file);
    char path[64];
    bool file_open = false;

    audio_start();

    uint32_t segment_seq = 0;
    rc = wav_open(&file, path, sizeof(path), AI_AUDIO_SAMPLE_RATE_HZ, AI_AUDIO_BITS_PER_SAMPLE, AI_AUDIO_CHANNELS, &segment_seq);
    if (rc)
    {
        LOG_ERR("Failed to open wav file: %d", rc);
        goto out;
    }
    file_open = true;
    recording = true;
    LOG_INF("Recording segment %u started -> %s", segment_seq, path);

    const uint32_t bytes_per_sec = AI_AUDIO_SAMPLE_RATE_HZ * AI_AUDIO_CHANNELS * (AI_AUDIO_BITS_PER_SAMPLE / 8);
    uint32_t bytes_written_this_segment = 0;

    uint8_t buf[2048];
    int64_t segment_end = k_uptime_get() + (int64_t)segment_seconds * 1000;

    while (true)
    {
        if (!recording)
        {
            k_sleep(K_MSEC(50));
            continue;
        }

        size_t n = audio_read(buf, sizeof(buf), K_MSEC(200));
        if (n > 0)
        {
            int w = fs_write(&file, buf, n);
            if (w < 0)
            {
                LOG_ERR("fs_write failed: %d", w);
                k_sleep(K_MSEC(50));
            }
            else
            {
                int wav_rc = wav_update_sizes(&file);
                if (wav_rc < 0)
                {
                    LOG_WRN("wav_update_sizes failed: %d", wav_rc);
                }
                bytes_written_this_segment += (uint32_t)w;
                if (bytes_written_this_segment >= bytes_per_sec)
                {
                    int sync_rc = fs_sync(&file);
                    if (sync_rc < 0)
                    {
                        LOG_WRN("fs_sync failed: %d", sync_rc);
                    }
                    bytes_written_this_segment = 0;
                }
            }
        }

        if (k_uptime_get() >= segment_end)
        {
            // rotate
            uint32_t completed_seq = segment_seq;
            LOG_INF("Rotating recording segment %u (%s)", completed_seq, path);
            off_t segment_size = fs_tell(&file);
            if (segment_size < 0)
            {
                segment_size = 0;
            }
            wav_finalize(&file);
            fs_close(&file);
            file_open = false;
            LOG_INF("Recording segment %u complete (%s, %lld bytes)", completed_seq, path, (long long)segment_size);
            rc = wav_open(&file, path, sizeof(path), AI_AUDIO_SAMPLE_RATE_HZ, AI_AUDIO_BITS_PER_SAMPLE, AI_AUDIO_CHANNELS, &segment_seq);
            if (rc)
            {
                LOG_ERR("rotate open failed: %d", rc);
                goto out;
            }
            file_open = true;
            bytes_written_this_segment = 0;
            LOG_INF("Recording segment %u started -> %s", segment_seq, path);
            segment_end = k_uptime_get() + (int64_t)segment_seconds * 1000;
        }
    }

out:
    if (file_open)
    {
        wav_finalize(&file);
        fs_close(&file);
    }
    recording = false;
    storage_tid = NULL;
}

int storage_init(void)
{
    mp.mnt_point = mount_point;
    return 0;
}

int storage_start(void)
{
    if (storage_tid)
        return 0;
    storage_tid = k_thread_create(&storage_thread_data, storage_stack, K_THREAD_STACK_SIZEOF(storage_stack),
                                  storage_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(7), 0, K_NO_WAIT);
    return 0;
}

void storage_set_segment_duration(uint32_t seconds)
{
    segment_seconds = seconds;
}

void storage_begin_recording(void)
{
    recording = true;
}

void storage_end_recording(void)
{
    recording = false;
}
