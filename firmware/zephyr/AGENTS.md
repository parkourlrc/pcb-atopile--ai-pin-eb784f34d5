# Repository Guidelines

## Project Structure & Module Organization
The Zephyr firmware lives in `app/`, split into feature modules under `src/` (audio, storage, networking, UI, WS2812) with corresponding headers in `include/`. Device-specific overlays sit in `boards/`, while `prj.conf` captures Kconfig toggles for I2S, SPI microSD, Wi-Fi, logging, and settings. Provision Wi-Fi by copying `wifi.txt.example` to your SD card root as `wifi.txt` before booting.

## Build, Test, and Development Commands
Run Zephyr tooling through Docker with the `ghcr.io/zephyrproject-rtos/zephyr-build:latest` image. Keep your west workspace on the host (e.g., `~/zephyrproject`) and mount both the workspace and this repository:
```
docker run --rm -it \
  -v ~/zephyrproject:/workdir/zephyrproject \
  -v /path/to/ai-pin/firmware/zephyr:/workdir/project \
  -w /workdir/zephyrproject \
  ghcr.io/zephyrproject-rtos/zephyr-build:latest \
  west build -b esp32c3_devkitm /workdir/project/app -p always -- -DDTC_OVERLAY_FILE=boards/esp32c3_devkitm.overlay
```
Flash by adding your serial device to the container:
```
docker run --rm -it \
  -v ~/zephyrproject:/workdir/zephyrproject \
  -v /path/to/ai-pin/firmware/zephyr:/workdir/project \
  -w /workdir/zephyrproject \
  --device /dev/ttyUSB0 \
  ghcr.io/zephyrproject-rtos/zephyr-build:latest \
  west flash
```
Monitor serial output in the same way:
```
docker run --rm -it \
  -v ~/zephyrproject:/workdir/zephyrproject \
  --device /dev/ttyUSB0 \
  -w /workdir/zephyrproject \
  ghcr.io/zephyrproject-rtos/zephyr-build:latest \
  west espressif monitor -p /dev/ttyUSB0 -b 115200
```
Fetch ESP-IDF blobs when prompted:
```
docker run --rm -it \
  -v ~/zephyrproject:/workdir/zephyrproject \
  -w /workdir/zephyrproject \
  ghcr.io/zephyrproject-rtos/zephyr-build:latest \
  west blobs fetch hal_espressif
```

## Coding Style & Naming Conventions
Follow Zephyr’s C style: four-space indentation, Allman braces, and `snake_case` for exported symbols. Group Zephyr headers (`<zephyr/...>`) before local includes, register a log module per source file with `LOG_MODULE_REGISTER`, and store configuration constants as uppercase macros. Keep public APIs in `include/` and implement them in the matching `src/` files to preserve module boundaries.

## Testing Guidelines
Validate changes with a Docker-based rebuild (`west build`) and hardware smoke test. Confirm the boot banner (`AI Pin firmware (Zephyr) booting`), SD mounting, and Wi-Fi provisioning from `/SD:/wifi.txt`. Add automated coverage under `tests/` and execute via Docker using `west twister` within the mounted workspace.

## Configuration Tips
`boards/esp32c3_devkitm.overlay` is the single source of truth for pin muxing—edit overlays instead of hard-coding GPIOs. Keep Wi-Fi credentials on the SD card root. On macOS, enable Docker Desktop USB passthrough or flash/monitor with host tools if container access to USB is not available.
