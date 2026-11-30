<!-- SPDX-License-Identifier: AGPL-3.0-only -->
<!-- SPDX-FileCopyrightText: 2026 CYD32 contributors -->
# Releasing CYD32

Firmware images are **not signed** and no key is used anywhere: OTA is
unsigned, LAN-only, for my own devices (README, *Updating over the local
network*). Requirements: `git`, `gh`, PlatformIO only if you build locally.

## 1. Tag the release

```bash
git tag -a v0.2.0 -m "v0.2.0" && git push origin v0.2.0
```

The `release` workflow builds the **unsigned** images
`firmware-cyd.bin` and `firmware-m5stack-stopwatch.bin`, plus each target's
`bootloader-*.bin`, `partitions-*.bin` and `boot_app0-*.bin`,
`SHA256SUMS`, an SPDX SBOM, the full source archive
(`cyd32-<tag>-source.tar.gz`, AGPL section 6) and a build provenance
attestation, and publishes a GitHub release. The job fails if the source
archive is missing.

## 2. Check the downloads

```bash
gh release download v0.2.0 -p '*.bin' -p SHA256SUMS -D dist/v0.2.0
cd dist/v0.2.0 && grep '\.bin$' SHA256SUMS | sha256sum -c && cd -
gh attestation verify dist/v0.2.0/firmware-cyd.bin -R <owner>/CYD32
gh attestation verify dist/v0.2.0/firmware-m5stack-stopwatch.bin -R <owner>/CYD32
```

Nothing is added to the release after the workflow: the same
`firmware-<env>.bin` is used for the USB install and for a LAN OTA upload.
Each image embeds `CYD32-TARGET:<env>`; the device rejects a file built for
the other board before `set_boot_partition`. Test pre-releases
(`vX.Y.Z-testN`) are published by the `fw-prerelease` workflow (manual run
from `main`).

## Flash a release over USB

There is no merged image: each release ships four separate files per board
(`bootloader-<env>.bin`, `partitions-<env>.bin`, `boot_app0-<env>.bin` and
`firmware-<env>.bin`). Flash all four at these offsets:

| File            | CYD (ESP32) | StopWatch (ESP32-S3) |
|-----------------|-------------|----------------------|
| bootloader      | 0x1000      | 0x0                  |
| partitions      | 0x8000      | 0x8000               |
| boot_app0       | 0xe000      | 0xe000               |
| firmware (app)  | 0x10000     | 0x10000              |

The image headers carry these flash settings (checked with
`esptool image-info` on the v0.2.0-test1 bootloader and firmware files):

| Setting         | CYD (ESP32) | StopWatch (ESP32-S3) |
|-----------------|-------------|----------------------|
| Flash mode      | dio         | dio                  |
| Flash frequency | 40m         | 80m                  |
| Flash size      | 4MB         | 16MB                 |

esptool keeps the header's values by default; pass them explicitly anyway
(below), and choose the same values in the web flasher. For the web flasher
steps, see [INSTALL.md](INSTALL.md). The StopWatch env's `qio_opi` memory type does not change the flash
mode written to the image, and esptool's `--flash_mode` flag does not take
`qio_opi`.

CYD (ESP32, bootloader at 0x1000):

```bash
pip install esptool
esptool.py --chip esp32 --port /dev/ttyUSB0 --baud 921600 write_flash \
  --flash_mode dio --flash_freq 40m --flash_size 4MB \
  0x1000 bootloader-cyd.bin 0x8000 partitions-cyd.bin \
  0xe000 boot_app0-cyd.bin 0x10000 firmware-cyd.bin
```

StopWatch (ESP32-S3, bootloader at 0x0, not 0x1000):

```bash
esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 921600 write_flash \
  --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x0 bootloader-m5stack-stopwatch.bin 0x8000 partitions-m5stack-stopwatch.bin \
  0xe000 boot_app0-m5stack-stopwatch.bin 0x10000 firmware-m5stack-stopwatch.bin
```

Hold the power button until the green LED blinks to enter download mode
(see the official StopWatch documentation).
