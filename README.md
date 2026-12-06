# Linux on the Pine64 Ox64 (Bouffalo Lab BL808)

Mainline Linux (7.4-rc4) on the [Pine64 Ox64](https://wiki.pine64.org/wiki/Ox64),
with drivers for most of the BL808's on-chip blocks, a reproducible Docker
build, and firmware for the chip's second core (M0) that gives Linux Wi-Fi,
Bluetooth, and both at once.

Mainline Linux has no Bouffalo Lab support. The OpenBouffalo project carried
31 patches on Linux 6.5. This repository forward-ports them as one git branch
per feature and adds about 40 new driver topics. Each topic is tested on a
real board where the hardware allows, and the status below says exactly
how.

> **Status:** a working development platform, not an upstream submission.
> The drivers boot and run on the board every day. None are submitted to
> the kernel yet, and the kernel commits still need the author's review and
> Signed-off-by (see [About this project](#about-this-project)).

## The chip

| Core | Role here |
|---|---|
| D0: T-Head C906, 64-bit RISC-V, 480 MHz | runs Linux |
| M0: T-Head E907, 32-bit RISC-V | owns the radio: runs the Wi-Fi, Bluetooth, or combined firmware that Linux loads |
| LP: T-Head E902 | unused |

64 MB of PSRAM, of which about 46 MB is left for Linux. The board boots
from SPI flash into OpenSBI and U-Boot, then Linux runs from the microSD
card.

## What works, and how sure we are

Each row says what was actually checked on an Ox64, not only that the
driver builds. The confidence levels mean:

- **Verified**: run on the board with real I/O and the result checked:
  a wire loopback, bit-exact output against a reference, measured
  values, or repeated runs.
- **Partial**: runs on the board, but part of the path can't be checked
  without extra hardware (no camera, panel or Ethernet PHY), or the
  check was only a smoke test.
- **Untested**: builds clean but has never run on hardware.
- **Dropped**: investigated on the board and deliberately not turned into
  a driver.

Each topic is also built with `W=1` and checked with `checkpatch` and
`dt_binding_check` before it is merged for testing.

### Platform

| Block | Kernel topic | Confidence | Evidence |
|---|---|---|---|
| UART, IRQ mirror, IPC, SD card, pinctrl/GPIO, HW RNG, M0 loader, device tree | `serial-bflb`, `irqchip-bflb-mcu`, `mailbox-ipc`, `mmc-sdhci-bflb`, `pinctrl-gpio-bflb`, `crypto-seceng`, `firmware-m0-loader`, `dts-bl808` (ported from OpenBouffalo) | Verified | Daily use. SD: 64 MiB written, caches dropped, read back, md5 match. GPIO wire loopback: about 5.4 k toggles/s, no edge events lost |
| Clock controllers | `clk-bflb`, `clk-consumers` | Verified | PLL and MCU clock rates match the hardware; UART, I2C, SPI, PWM and SD run from the driver's clocks |
| Reboot | `reboot-bflb` | Verified | 4/4 reboots come back to a login prompt (about 38 s) |
| Watchdog | `wdt-bflb` | Verified | Feeds, stops on magic close, resets the chip and the board comes back |
| RTC and low power | `rtc-bflb`, `lowpower-bflb` | Verified | Keeps time across reboots, `rtcwake -m freeze` wakes, poweroff into hibernate wakes on the RTC alarm |
| eFuse (factory MAC, ADC trim) | `efuse-bflb` | Partial | Boot-tested; the GPADC reads its trim from it |
| DMA0, DMA1, DMA2 | `dma-bflb`, `dma2-bflb` | Verified | DMA0 carries ADC buffered capture; DMA1: 564 memcpy jobs; DMA2: SPI1 and I2C transfers on the board |

### Buses and I/O

| Block | Kernel topic | Confidence | Evidence |
|---|---|---|---|
| SPI1 | `spi-bflb`, `dma2-bflb` | Verified | Wire loopback, 1 to 20 MHz, 8-, 16- and 32-bit words, all modes and bit orders, PIO and DMA |
| I2C2 / I2C3 | `i2c-bflb`, `dma2-bflb` | Partial | Bus scan, NACK recovery and DMA transfers on the board. No I2C device has been attached yet |
| MCU I2C0 | `dma2-bflb` | Partial | Through a temporary overlay: expected NACK and interrupts at 100 kHz |
| UART3 DMA | `dma2-bflb` | Partial | Both DMA request lines move data; a full TTY DMA test is pending |
| PWM | `pwm-bflb` | Verified | Period and duty measured with GPIO edge timestamps, up to about 1 kHz |
| USB (FOTG210, host or gadget) | `usb-bflb` | Untested | No USB device has been tested on the board yet |
| Ethernet MAC (RMII) | `emac-bflb` | Partial | 770 TX completions without errors. Link and RX need an external PHY, which the Ox64 lacks |
| I2S | `i2s-bflb` | Untested | No codec on the board |
| Audio codec | `audio-bflb` | Untested | Its pins only reach the USB-C connector |

### Analog and sensing

| Block | Kernel topic | Confidence | Evidence |
|---|---|---|---|
| GPADC (IIO) | `adc-bflb` | Verified | 0 V and 3.3 V on both header channels, battery about 3.2 V, chip temperature and thermal zone, DMA capture at 2.4 to 9.8 k samples/s, overrun counter, differential inputs |
| GPDAC (IIO) | `dac-bflb` | Verified | 0.21 to 1.82 V, read back through the ADC on the same pad |
| Analog comparator | `acomp-bflb` | Verified | Threshold events, driven by the DAC |
| PIR detector | `pir-bflb` | Verified | Events, driven by the DAC on the same pad |
| IR receiver | `ir-bflb` | Partial | Internal loopback only; no IR receiver module was wired. TX is untested |
| Touch keys | `touch-bflb` | Untested | Probes, but the raw counts stay at 1: the analog front end doesn't respond |

### Multimedia and acceleration

| Block | Kernel topic | Confidence | Evidence |
|---|---|---|---|
| NPU (BLAI-100) | `accel-bflb` | Verified | Four layers of a face-detection network match a reference model bit for bit. No model compiler exists, so whole networks can't be compiled yet |
| LZ4 decompressor | `lz4d-bflb` | Verified | In daily use: it decompresses zswap pages on the board |
| 2D DMA (DMA2D) | `dma2d-bflb` | Verified | 128 of 128 format and rotation cases |
| JPEG encoder and decoder | `jpeg-bflb`, `jpegdec-bflb` | Verified | Encodes and decodes on the board. The decoder accepts IJG quality 2 to 75; the hardware has no quantisation-table RAM |
| H.264 encoder | `h264-bflb` | Verified | QCIF and VGA, Main profile, fixed QP and CBR (1.06 Mbit/s for a 1 Mbit/s target), forced IDR |
| OSD blending and scaler | `osd-bflb`, `scaler-bflb` | Verified | Passthrough bit-exact, all 8 layer formats within about 2 levels of a BT.601 model, stress runs clean, downscale up to 8:1 |
| MIPI CSI-2 camera | `csi-bflb` | Partial | All formats captured from the built-in test-pattern generator. No camera sensor has been tested |
| MIPI DBI display | `dbi-bflb` | Partial | fbcon and KMS run on the board, the clock line was probed on a pin. No panel was attached |
| MIPI DSI display | `dsi-bflb`, `dsi-video-bflb` | Untested | No panel on the board |
| Checksum engine | none | Dropped | Correct results, but 7.3 MB/s against 512 MB/s on the CPU |

### Radio

The radio belongs to the M0 core, so each mode is a firmware image that Linux
loads into M0 plus a Linux driver that talks to it. `radio wifi`,
`radio bt` and `radio coex` switch between them on the board.

| Mode | Pieces | Confidence | Evidence |
|---|---|---|---|
| Wi-Fi (stock firmware) | `wifi-bflb` driver for Bouffalo Lab's closed firmware | Verified (station) | WPA3/SAE station, DHCP, LAN and internet; a 10-minute soak with automatic reconnect. AP mode is implemented but not tested on the board. APs that offer only WPA2 aren't supported yet with this firmware |
| Bluetooth | `bt-bflb` driver plus our [Zephyr](https://zephyrproject.org/) firmware wrapping the vendor controller | Verified | BlueZ brings `hci0` up, LE scanning sees advertisers, Classic L2CAP transfers work |
| Wi-Fi and Bluetooth together | `radio-coex-bflb` drivers plus our combined Zephyr firmware | Partial | Board-tested: Classic L2CAP, 100 x 900 bytes while connected over WPA3, passed in all 25 runs that reached Bluetooth. Not settled: about 1 run in 10 fails to join WPA3, and incoming Bluetooth connections sometimes take 20 to 40 s |

Finding while testing coexistence: while Wi-Fi is associated, the
controller's 3 Mbps EDR packets stop reaching the peer. The combined firmware therefore
limits Classic links to basic rate and 2 Mbps EDR, which fixed the stalls.

## Repository layout

| Path | What it holds |
|---|---|
| `ox64` | Entry point. Runs every build step in the `ox64-dev` Docker image |
| `docker/` | The build image: kernel toolchain, T-Head toolchain for the firmware, flashing tools, dtschema |
| `scripts/` | Fetch, kernel topic workflow, Buildroot, flashing, SD card images, package install onto the board |
| `scripts/rootfs-overlay/` | What the SD card image adds on the board, including the [board README](scripts/rootfs-overlay/root/README.md) and test scripts in `/root/tests` |
| `firmware/` | M0 firmware sources (Bluetooth HCI bridge and others) |
| `patches/` | Patches applied to fetched sources |
| `src/` (not tracked) | Linux, Buildroot, SDKs; each kernel topic in its own git worktree |

## Quick start

```bash
./ox64 image        # build the Docker image, once
./ox64 fetch        # clone all sources at pinned versions
./ox64 buildroot    # kernel, root filesystem and SD card image
./ox64 lowload      # M0/D0 boot firmware
./ox64 flash /dev/ttyUSB0                       # hold BOOT while powering on
./ox64 sdcard out/images/sdcard.img /dev/sdX    # asks before writing
./ox64 console /dev/ttyUSB1                     # Linux console, 2 Mbaud
```

- Full build and kernel workflow: [DEVELOPMENT.md](DEVELOPMENT.md)
- Board bring-up and test steps: [TESTING.md](TESTING.md)
- Using the interfaces on the board: [board README](scripts/rootfs-overlay/root/README.md)

## About this project

Every feature lives in its own topic branch (`ox64/<feature>` in the kernel,
`env/<feature>` here). An integration branch merges them for builds, and
test branches pin what runs on the board.

The drivers were written with AI coding assistants (Anthropic's Claude Code
and OpenAI's Codex), directed and reviewed by the board's owner, who ran
every hardware test. The commits say so. Following the kernel's rules for
AI-assisted work, they don't carry a Signed-off-by yet: that comes only
after human review, before any upstream submission.

## Sources and thanks

This work stands on the shoulders of these projects and their authors:

- **[OpenBouffalo](https://github.com/openbouffalo)**: the original Linux
  patches for the BL808, [buildroot_bouffalo](https://github.com/openbouffalo/buildroot_bouffalo),
  the [OBLFR](https://github.com/openbouffalo/OBLFR) boot firmware, and
  [bouffalo_sdk_bl808](https://github.com/openbouffalo/bouffalo_sdk_bl808).
  The ported platform drivers here are theirs.
- **[Bouffalo Lab](https://github.com/bouffalolab)**:
  [bouffalo_sdk](https://github.com/bouffalolab/bouffalo_sdk),
  [bl808_linux](https://github.com/bouffalolab/bl808_linux),
  [blwnet_xram](https://github.com/bouffalolab/blwnet_xram),
  [bl_docs](https://github.com/bouffalolab/bl_docs), the
  [T-Head toolchain](https://github.com/bouffalolab/toolchain_gcc_t-head_linux),
  and the Wi-Fi firmware and radio libraries. Register layouts come from
  their SDK headers and documentation.
- **[Sipeed](https://github.com/sipeed)**: the
  [M1s BL808 SDK](https://github.com/sipeed/M1s_BL808_SDK) and
  [examples](https://github.com/sipeed/M1s_BL808_example). They hold the
  register headers for the multimedia blocks and the NPU, and the BLAI
  runtime.
- **[Pine64](https://www.pine64.org/)**: the Ox64 board, its schematic and
  [wiki](https://wiki.pine64.org/wiki/Ox64), the
  [blisp](https://github.com/pine64/blisp) flasher, and the
  pinevoice_smartspeaker_sdk, the source of the Bluetooth controller
  libraries.
- **[Zephyr Project](https://github.com/zephyrproject-rtos/zephyr)**: the
  BL808 port, the Bluetooth controller integration (PR #112946),
  [hal_bouffalolab](https://github.com/zephyrproject-rtos/hal_bouffalolab),
  and the SDK. Our M0 firmware is built on them, with hostap for the Wi-Fi
  station.
- **suitable-name**: [suitable-hal-bl808](https://github.com/suitable-name/suitable-hal-bl808)
  and the community SVD register descriptions (suitable-pac-bl808).
- **[Linux](https://kernel.org/)**, **[Buildroot](https://buildroot.org/)**,
  **[OpenSBI](https://github.com/riscv-software-src/opensbi)**,
  **[U-Boot](https://docs.u-boot.org/)**, and the BlueZ, wpa_supplicant and
  hostapd projects.

## License

The code in this repository is licensed under the
[Apache License 2.0](LICENSE), except:

- Files with their own `SPDX-License-Identifier` keep that license, for
  example the GPL-2.0 board test programs under `scripts/board/` and
  `scripts/npu/`.
- `patches/` holds changes to other projects. Each patch is under its
  project's license: GPL-2.0 for the Linux kernel patches, Apache-2.0
  for Zephyr, and BSD for hostap.
- The kernel drivers themselves live in the kernel topic branches and
  are GPL-2.0, like the rest of the kernel.
- The vendor Wi-Fi firmware and radio libraries are Bouffalo Lab binaries
  under their own terms. The build downloads them; this repository
  doesn't include them.
