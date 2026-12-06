# Pine64 Ox64 (Bouffalo Lab BL808) — Linux development environment

Everything that compiles runs in the `ox64-dev` Docker image (Ubuntu 22.04).
Only serial-port and SD-card access run on the host. Everything goes through `./ox64`.

```
./ox64 help            # all commands
./ox64 kernel help     # kernel / topic-branch workflow
```

## Layout

| Path | What |
|---|---|
| `ox64` | wrapper; runs scripts in the container with the repo mounted at `/work` |
| `docker/Dockerfile` | toolchains: riscv64-linux-gnu (kernel), T-Head riscv64-unknown-elf 10.2 (M0/D0 firmware), blisp, dtschema |
| `scripts/` | `fetch`, `kernel`, `buildroot`, `lowload`, `flash`, `sdcard`, `prebuilt`, `versions.sh` (pins), `topics.conf`, `board/` (scripts that run on the board) |
| `src/` | sources (gitignored): `linux` (mainline), `buildroot` 2022.11.1, `buildroot_bouffalo`, `OBLFR`, `bl_mcu_sdk` |
| `out/` | build results: `kernel/`, `firmware/`, `images/`, `prebuilt/` |
| `cache/` | buildroot downloads and ccache, container `$HOME` |

## How the board boots (and what each piece is)

```
SPI flash 0x000000  m0_lowload   (E907 core)  forwards peripheral IRQs to D0     <- ./ox64 lowload
SPI flash 0x100000  d0_lowload   (C906 core)  loads OpenSBI + U-Boot into RAM    <- ./ox64 lowload
SPI flash 0x800000  bl808-firmware.bin = OpenSBI + U-Boot + DTB                  <- ./ox64 buildroot
microSD  p1 swap | p2 boot (vfat: Image, *.dtb, extlinux) | p3 rootfs (ext4)       <- buildroot / ./ox64 kernel
```

## Quick start

```bash
./ox64 image                      # build the Docker image (done once)
./ox64 fetch                      # clone all sources at pinned versions

# Option A, fast: prebuilt OpenBouffalo v1.0.1 release (March 2023)
./ox64 prebuilt
# Option B, full build from source (~45-60 min the first time)
./ox64 buildroot                  # or: ./ox64 buildroot pine64_ox64_full_defconfig
./ox64 lowload                    # M0/D0 firmware

# Flash the SPI NOR: hold BOOT, plug in / reset, release. UART on GPIO14/15 (pins 1/2)
./ox64 flash /dev/ttyUSB0         # FLASHER=blisp to use blisp instead of BLFlashCommand
# SD card (DESTRUCTIVE, asks for confirmation; refuses system / >256 GB disks)
./ox64 sdcard out/images/sdcard.img /dev/sdX
# Linux console: GPIO16/17 (pins 32/31) @ 2000000 baud
./ox64 console /dev/ttyUSB1
```

## Kernel work: one topic branch per feature

Mainline Linux (7.4) has **no** Bouffalo Lab support. OpenBouffalo carries 31
patches on v6.5. Here they are split **by path** into one branch per feature
(`scripts/topics.conf`). `git am --include` keeps the original authors and
messages. The topics own disjoint files, so they merge without conflicts.

| Branch | Content | State on mainline |
|---|---|---|
| `ox64/soc-bouffalolab` | `ARCH_BOUFFALOLAB` Kconfig, MAINTAINERS | forward-ported (SOC_→ARCH_ rename) |
| `ox64/serial-bflb` | UART driver + binding | ported: void `remove`, `PORT_GENERIC` |
| `ox64/mailbox-ipc` | M0↔D0 IPC mailbox / irq domain | ported: `irq_domain_create_tree`, void `remove` |
| `ox64/irqchip-bflb-mcu` | MCU interrupt controller | ported: `irq_domain_create_linear` |
| `ox64/mmc-sdhci-bflb` | SD card host | ported: managed sdhci-pltfm, managed clock |
| `ox64/pinctrl-gpio-bflb` | GPIO / pinctrl | ported: int `.set`, `pinctrl_gpio_request(gc, off)`, `PIN_CONFIG_LEVEL`; fixed: muxing to a peripheral now enables the input buffer |
| `ox64/crypto-seceng` | HW RNG / crypto engine | ported |
| `ox64/firmware-m0-loader` | M0 firmware loader | ported; fixed: puts the M0 boot address back on reboot (see [Reboot](#reboot)) |
| `ox64/dts-bl808` | bl808.dtsi, Ox64 + M1s DTS (on top of mailbox-ipc for its header) | ported |
| `ox64/dma-bflb` | **new:** dmaengine driver for the PL080-derived MCU DMA0/DMA1 (slave SG + cyclic) + binding + GLB syscon + DTS (DMA0, IRQ via `m0ic` 15), on top of dts-bl808 | written here; builds clean, checkpatch clean; not yet board-tested |
| `ox64/i2s-bflb` | **new:** ASoC DAI driver for the MCU I2S controller + binding + DTS (I2S node, disabled; audio PLL placeholder clock), on top of dma-bflb | written here; builds clean, checkpatch clean; not yet board-tested |
| `ox64/usb-bflb` | **new:** BL808 support for the mainline FOTG210 dual-role driver (PHY power-up + role from `dr_mode` via a PDS syscon) + bindings + DTS (USB-C port, host mode on Ox64), on top of dts-bl808 | written here; builds clean, checkpatch clean; not yet board-tested |
| `ox64/spi-bflb` | **new:** SPI host driver for the D0 SPI1 + binding + GLB syscon + DTS (SPI1 on Ox64 pins 21/25/24, CS pin 22), on top of dts-bl808 | written here; builds clean, checkpatch clean; not yet board-tested |
| `ox64/i2c-bflb` | **new:** I2C driver for the D0 I2C2/I2C3 + binding + DTS (I2C2 on Ox64 pins 27/26), on top of dts-bl808 | written here; builds clean, checkpatch clean; not yet board-tested |
| `ox64/pwm-bflb` | **new:** PWM driver (4 channels, shared period, waveform API with duty offset) + binding + DTS (channel 1 on GPIO26 on Ox64), on top of dts-bl808 | written here; builds clean, 0 warnings in integration, checkpatch clean, dt_binding_check clean; not yet board-tested |
| `ox64/wifi-bflb` | **new:** cfg80211 fullmac Wi-Fi driver (`bflb_wifi`) for the M0 Wi-Fi firmware + binding + DTS, on top of dts-bl808 + firmware-m0-loader. See [Wi-Fi](#wi-fi) | written here; builds clean (W=1); not yet board-tested |
| `ox64/reboot-bflb` | **new:** `syscon-reboot` node (GLB_SWRST_CFG2 power-on reset), on top of dma-bflb for the GLB syscon node. Needs the firmware-m0-loader fix. See [Reboot](#reboot) | written here; board-tested 2026-11-28 (`reboot` comes back, 4/4) |
| `ox64/clk-consumers` | **new:** clk-bflb + spi/i2c/pwm/usb merged, then one DT commit: D0 UART/I2C/SPI take MM_GLB clocks (placeholders dropped), uart1 takes the new GLB MCU UART clock, PWM gets its bus gate, GLB clocks get `bflb,pds`. Driver side on clk-bflb (MCU system clock tree, MCU UART clock, as `fixup!` commits) and pwm-bflb (optional `bus` clock). See [Clock consumers](#clock-consumers) | **board-tested 2026-11-28** on integration 9ce62728dded: all tests pass |
| `ox64/wdt-bflb` | **new:** watchdog driver for the MCU timer block (`bflb_wdt`, 1..511 s, reports a watchdog reset as `WDIOF_CARDRESET`) + binding + DTS (f32k fixed clock, timer gate as bus clock), on top of clk-bflb. Needs the firmware-m0-loader fix below. See [Watchdog](#watchdog) | **board-tested 2026-11-28**: feeds, stops on magic close, resets the chip and comes back |
| `ox64/adc-bflb` | **new:** IIO driver for the GPADC (12 external channels + battery, 16-bit, efuse gain trim, differential pairs from DT, chip temperature + thermal zone, DMA buffered capture + overrun counter at 2.4-9.8 k words/s) + binding + DTS (enabled on Ox64 pins 29/34), on top of clk-bflb. See [ADC](#adc) | **board-tested 2026-11-29**: both header channels read 0 V / 3.3 V correctly, vbat 3.175 V |
| `ox64/efuse-bflb` | Read-only NVMEM provider for the factory MAC and GPADC trim, with DT bindings and a GPADC consumer. See [ADC](#adc) | **boot-tested 2026-12-03** on `test/sdimg` at `a6b4984248db` |
| `ox64/integration` | `origin/master` + merge of all `ox64/*` | builds clean, 0 warnings; **boot-tested 2026-11-28** (d8913c37a9a4): same drivers bind as on the test kernel plus the clock controllers; SD, Wi-Fi (STA), hwrng, I2C bus scan, PWM sysfs and `reboot` work. Only SDH and DMA0 take clocks from the clock driver so far; the other drivers still use fixed DT clocks, and the MCU bus gates report rate 0 (bus clock not modelled) |
| `ox64-ref/openbouffalo-v6.5` | the untouched stack on v6.5 | known-good reference |

Typical loop:

```bash
./ox64 kernel new-topic usb-bflb            # new feature = new branch (from origin/master)
./ox64 shell                                # edit in src/linux, git commit -s on ox64/usb-bflb
./ox64 kernel integrate                     # rebuild ox64/integration from all topics
./ox64 kernel build                         # -> out/kernel/{Image,bl808-pine64-ox64.dtb,modules}
./ox64 sd-kernel /dev/sdX                   # copy Image/DTB/modules onto the SD card (host, sudo)
./ox64 console                              # boot and watch
```

Parallel work (several people or agents at once): give each topic its own
git worktree and build directory, and never switch branches in someone else's
checkout:

```bash
./ox64 kernel worktree wifi-bflb            # src/linux-wifi-bflb on ox64/wifi-bflb
KTREE=linux-wifi-bflb ./ox64 kernel build   # -> out/kernel-wifi-bflb/ (own build dir)
KTREE=linux-wifi-bflb ./ox64 sd-kernel /dev/sdX
```

Upstream-readiness checks:

```bash
./ox64 kernel checkpatch serial-bflb        # checkpatch.pl on each commit of the topic
./ox64 kernel check                         # dt_binding_check + dtbs_check for the Ox64 DTB
```

`./ox64 kernel config` appends `scripts/kernel-ox64.config` to the OpenBouffalo
defconfig. Add the options for each new driver there.

`./ox64 buildroot` likewise appends `scripts/buildroot-ox64.config` (userspace
for the new drivers, e.g. `iw`, `wpa_supplicant` and `hostapd` for Wi-Fi) to
the buildroot defconfig whenever that file changes. `./ox64 sd-rootfs /dev/sdX`
then replaces the rootfs on p3 with it (no reformat). It keeps `/lib/modules`
(the kernels from `sd-kernel`) and leaves the boot partition alone.

New topics that are not part of the OpenBouffalo patch set (like
`ox64/i2c-bflb`) are not listed in `topics.conf`. `integrate` merges every
`ox64/*` branch anyway.

Other kernel commands:
- `./ox64 kernel topics [base]` rebuilds topics from the patches on a new base. Existing branches are kept unless `FORCE=1`.
- `./ox64 kernel verify` proves that the topic split equals the OpenBouffalo tree on v6.5.
- `./ox64 kernel list` shows each topic branch and how far ahead of the base it is.

When mainline moves: `git -C src/linux fetch`, then rebase each `ox64/<topic>`
onto `origin/master` (one at a time), then `./ox64 kernel integrate`.

## Known gaps / next steps

Step-by-step board testing guide: [TESTING.md](TESTING.md)


- Clock consumers done (2026-11-28, see [Clock consumers](#clock-consumers)).
  Open: the M0 Wi-Fi firmware moves the shared MCU UART clock behind Linux's
  back, so ttyS1 runs at twice its baud rate once the firmware is up.
- Upstreaming to-do from `kernel check`: no binding schemas for `bflb,bl808-sdhci`,
  `bflb,pinctrl`, `bflb-ipc`, `bflb,bl808-mcu-irq`, `bflb,seceng`; the `bflb`
  vendor prefix is not registered; unit addresses like `@0x200008C4` are not valid DT style;
  `pine64,ox64` / `bflb,bl808` have no board binding.
- The commits marked WIP (mailbox) and the ones without Signed-off-by need cleanup before any submission.
- I2C:
  - **Clock:** the I2C2/I2C3 input clock (MM peripheral bus, 160 MHz) is a
    fixed-clock placeholder. Without an MM_GLB clock driver the bus can't go
    below ~156 kHz, so the Ox64 uses 400 kHz.
  - **Pull-ups:** the pinctrl driver has no pinconf ops, so internal pull-ups
    can't be set from DT. Use external pull-ups.
  - **MCU-side controllers:** I2C0/I2C1 would need the M0 firmware to forward
    their IRQs.
  - **MAINTAINERS:** no entry yet. MAINTAINERS belongs to `soc-bouffalolab`,
    and an entry next to the UART one would conflict when merging.
- SPI:
  - **Word size:** only 8-bit words. The hardware also does 16/24/32-bit
    frames, but their byte order is unverified.
  - **No DMA.** Transfers are interrupt-driven, and short ones are polled.
  - **Chip select:** use `cs-gpios`. The native chip select drops whenever the
    FIFO runs empty.
  - **Clock:** the 160 MHz input clock is a fixed-clock placeholder.
  - **Pin roles:** follow GPIO number mod 4 (CS, MISO, MOSI, SCLK). The
    swapped MOSI/MISO mode isn't exposed.
- USB:
  - **Role:** one role per boot, chosen by `dr_mode` in the DT (`host` or
    `peripheral`). No cable-driven role switching.
  - **Client mode:** the gadget driver handles bulk transfers only. Serial,
    Ethernet and mass-storage gadgets are fine; audio/video (isochronous)
    gadgets are not.
  - **VBUS:** unverified whether the Ox64 supplies 5 V to a device on its
    USB-C port in host mode. Use a powered hub if a device doesn't show up.
  - **Clock:** the bus clock is the crystal as a placeholder.
- PWM:
  - **Shared period:** the four channels share one counter. Once a channel
    is enabled, the others can only use the same period (the core rounds
    to it or fails with `-EBUSY`). Changing the period restarts the counter.
  - **Clock gate:** the driver relies on the M0 firmware opening the PWM
    clock gate (GLB_CGEN_CFG1 bit 20, done by OBLFR). There is no GLB clock
    driver yet.
  - **Pins:** with function `pwm0`, GPIO n carries channel (n % 8) / 2,
    positive output on even pins, complementary output on odd pins. This
    mapping comes from the vendor SDK's board files and is unverified.
  - **Not exposed:** dead time, brake inputs, the period interrupt, and
    the second PWM pin function (`pwm1`).
- DMA:
  - **Controllers:** only DMA0 is described. DMA1 (4 channels, 0x20071000)
    and the D0 DMA2 (for SPI1/I2C2/I2C3/UART3) aren't.
  - **Assumption:** the M0 firmware doesn't use DMA0 itself.
- I2S:
  - **Status:** the node is disabled because the Ox64 has no codec. A
    board/overlay enables it and muxes the pins (function `i2s`).
  - **Formats:** S16_LE and S32_LE, 1-2 channels. No S24_LE or TDM yet.
  - **Clock:** the audio PLL is a 442.368 MHz fixed-clock placeholder,
    which makes the 8/16/32/48/96 kHz rates exact. The 44.1 kHz family
    comes out 0.01-0.47% off. Anything more than 0.5% off is refused.
  - **Unverified details:** the I2S-format framing (LJ + 1-bit offset +
    inverted FS) and the L/R order in merged 16-bit stereo. See TESTING.md.
  - **No MCLK output:** the GLB reference clock isn't routed to a pin.
- Before submitting upstream, replace the `Co-Authored-By:` trailers on the new
  commits with the tag the kernel's AI-assistance rules ask for
  (checkpatch flags it as non-standard).
- Not started anywhere: USB, Ethernet (EMAC), Wi-Fi/BLE in Linux (today via M0 firmware), camera, audio, display.

## Notes

- Rootless Docker: container root = your user, so files stay owned by you. With
  rootful Docker the wrapper runs as your uid instead.
- `bouffalolab/toolchain_gcc_t-head_linux` master was emptied upstream; the image pins
  commit `c4afe91` (GCC 10.2, which understands T-Head `-mtune=e907/c906`).
- The OpenBouffalo README warns that BLDevCube ≥ 1.8.4 does not work. Use 1.8.3 if you flash with the GUI.

## Wi-Fi

The BL808 radio belongs to the M0 core. `ox64/wifi-bflb` adds `bflb_wifi`, a
cfg80211 **fullmac** driver. It replaces Bouffalo Lab's out-of-tree
`blwnet_xram` (a fake Ethernet device plus the `blctl` tool) with a normal
`wlan0`. `iw`, `wpa_supplicant` and NetworkManager drive it.

```
 D0 (Linux)                                     M0 (bl808-m0-fh.bin, closed)
 cfg80211 ops --> cmd.c --+                  +-> wifi_mgmr: scan/connect/WPA/SAE
 wlan0 xmit  ------------ xram.c rings ------+-> MAC/PHY
                          (XRAM 0x22020000, IPC doorbells, PLIC IRQ 54)
```

- The driver loads `/lib/firmware/bl808-m0-fh.bin` (installed by the
  `blwnet_xram` buildroot package) into the reserved PSRAM at 0x53F00000 and
  restarts M0 on it. That firmware also does the IRQ forwarding that
  m0_lowload did, as in the stock OpenBouffalo images.
- The firmware runs the supplicant. WPA2 needs wpa_supplicant to pass the PMK
  (4-way handshake offload), and WPA3 needs it to pass the SAE password. Both
  are advertised. `wpa_supplicant -Dnl80211` uses them automatically.
- Scans: the firmware has no "done" event, so results are read 4 s after the
  start. Its records hold no IEs, so SSID/rates/DS/RSN/WPA IEs are built from
  its auth/cipher summary.
- AP mode: `iw dev wlan0 interface add ap0 type __ap` (or retype `wlan0`
  while it is down) and run hostapd on it. The firmware runs the AP: beacons,
  association and the WPA2 4-way handshake, so the driver advertises an AP SME
  and AP PSK offload. Only open and WPA2-PSK/CCMP work. hostapd must pass the
  PSK (`wpa_psk_file`/`wpa_passphrase` are fine; it sends the PMK). There is no
  hidden SSID, only 20 MHz, and channels 1-13. STA + AP run at the same time
  only on the station's channel. The AP has its own firmware MAC. Station
  join/leave is polled every 2 s (`iw dev ap0 station dump`). Single stations
  cannot be kicked. Run udhcpd on the AP interface.
- Not yet: monitor mode, power save, and moving the doorbells onto the
  mailbox framework (the `ox64/mailbox-ipc` driver is only an irq domain
  today).

Board test plan (first boot):

```bash
modprobe bflb_wifi; dmesg | grep bflb       # "BL808 Wi-Fi, firmware ... MAC ..."
cat /sys/kernel/debug/*.wifi/status         # rings, firmware version, firmware DHCP lease
iw dev wlan0 scan | grep -E 'BSS|SSID|signal'
iw dev wlan0 connect <open-ssid>            # open network
wpa_passphrase <ssid> <pass> > /etc/wpa.conf; wpa_supplicant -B -i wlan0 -c /etc/wpa.conf
udhcpc -i wlan0; ping -c3 1.1.1.1
iw dev wlan0 link                           # signal from the firmware link status
```

AP test (needs hostapd in the rootfs: `BR2_PACKAGE_HOSTAPD=y`; udhcpd is in busybox):

```bash
iw dev wlan0 interface add ap0 type __ap
cat > /etc/hostapd-ap0.conf <<'CONF'
interface=ap0
driver=nl80211
ssid=ox64
hw_mode=g
channel=6
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=ox64ox64ox64
CONF
hostapd -B /etc/hostapd-ap0.conf
ip addr add 192.168.4.1/24 dev ap0; udhcpd /etc/udhcpd-ap0.conf
iw dev ap0 station dump                     # phone shows up within ~2 s
```

Open AP questions for the board: whether hostapd accepts a driver that never
sends it management frames (it should, with the device AP SME), whether the
firmware takes a 64-hex-digit PSK as the AP password, and how STA + AP behave
when hostapd asks for a channel other than the station's.

Open question for the board: the firmware also runs its own DHCP client.
Its lease shows up in debugfs. Check whether `udhcpc` on Linux gets the same
address, and whether the firmware's IP stack takes any frames meant for Linux.

## Wi-Fi and Bluetooth coexistence

`ox64/radio-coex-bflb` provides the `bflb_coex_net` Wi-Fi driver for
`coex0`. It loads the shared M0 firmware, which runs Wi-Fi and a
dual-mode Bluetooth controller and takes entropy from the Linux RNG.
The `btbflb` HCI driver attaches to that firmware for BlueZ. Wi-Fi can
stay connected while the HCI driver is unloaded.

From the coexistence environment checkout, with the Linux topic at
`src/linux-radio-coex` and the Zephyr workspace initialized, build the
firmware, kernel, and SD card image.

```sh
./ox64 run scripts/radio-coex-fw.sh net
KTREE=linux-radio-coex ./ox64 kernel build
KTREE=linux-radio-coex ./ox64 buildroot
```

The Buildroot hook installs `bl808-m0-coex-net.bin` from `out/radio-coex/`.
On the board, `radio coex` starts the shared image. See the [board
README](scripts/rootfs-overlay/root/README.md#wi-fi-and-bluetooth) for the
station and open AP configuration and runtime commands.


## Reboot

`reboot` used to hang at "reboot: Restarting system": nothing registered a
restart handler. Two changes fix it; copies of both are in
[patches/reboot/](patches/reboot/), in case the kernel branches get lost:

- `ox64/firmware-m0-loader`: `bflb_reset_m0()` points the M0 reset address
  (PDS_CPU_CORE_CFG14, 0x2000E148) at the Wi-Fi firmware in PSRAM. PDS keeps
  that value through a software chip reset, so the M0 then restarted into
  PSRAM before anything had set it up, and neither core came back. The
  loader first wrote the original address (the boot ROM, 0x90000000) back
  from a reboot notifier. Since 2026-11-28 it writes it back right after
  releasing the M0 (the M0 reads it only as it leaves reset), so a watchdog
  reset comes back too, and the notifier is gone. Patch in
  [patches/wdt/](patches/wdt/).
- `ox64/reboot-bflb`: a `syscon-reboot` node sets REG_CTRL_PWRON_RST (bit 0)
  in GLB_SWRST_CFG2 (0x20000548) and clears REG_CTRL_CPU_RESET (bit 1), which
  the loader leaves set.

Routes that do not work:

- The Wi-Fi firmware's own REBOOT command jumps to a reset routine at
  0x22024000 in Bouffalo's own M0 loader. The OpenBouffalo `m0_lowload` has
  other code there (PLL setup), so the result is different every time:
  sometimes a hang, sometimes a half-reset where Linux boots without a
  console and with a stale root filesystem.
- The TIMER watchdog in reset mode looked unreliable for the same reason: it
  resets the chip without running the notifier. With the loader fix it works
  (see [Watchdog](#watchdog)).

## Watchdog

`ox64/wdt-bflb` drives the 16-bit watchdog in the MCU timer block at
0x2000A500 (patches in [patches/wdt/](patches/wdt/), plus the
firmware-m0-loader fix as `0009`). Facts checked on the board:

- Register layout is the bouffalo_sdk `timer_reg.h` one (TCCR ID byte 0xA5).
  Every watchdog register write needs the keys 0xBABA (WFAR, +0x9C) and
  0xEB10 (WSAR, +0xA0) first.
- Clock: TCCR CS_WDT = 1 selects the 32 kHz clock (measured 32.7 k ticks/s);
  TCDR WCDR = 255 divides it by 256, so 128 ticks/s and 511 s at most.
- WMER = 3 (enable + reset mode) resets the whole chip; WSR bit 0 survives the
  reset and the driver reports it as bootstatus 32 (`WDIOF_CARDRESET`).
- Test: `scripts/board/wdt-test.py feed` / `starve` (see TESTING.md).
- Timers: not done on purpose. The C906 has the CLINT timer, which Linux
  already uses as clocksource and clockevent (`riscv-timer`), so the two
  MCU general timers have no job. Their IRQs go through the M0 interrupt
  controller, and the numbers are not known yet.

## ADC

`ox64/adc-bflb` (patches in [patches/adc/](patches/adc/); 0005-0006 are the
clock fixups for `ox64/clk-bflb`, 0015/0016/0018 are IIO core fixes) adds an IIO driver
for the BL808 GPADC, based on the bl_mcu_sdk `bflb_adc.c` sequence.

- Ox64 inputs (from the Pine64 pinout): header pin 29 = GPIO11 = ADC3 and
  pin 34 = GPIO18 = ADC9. ADC0/ADC8 are the Linux console (pins 31/32) and
  ADC4 is I2C SCL (pin 27), so only 3 and 9 are muxed to analog in the DT.
- Usage: `cat /sys/bus/iio/devices/iio:device0/in_voltage9_raw`, times
  `in_voltage_scale` (mV). `in_voltage18_*` (label `vbat`) is the 3.3 V
  rail; its scale already doubles the VBAT/2 input.
- Range 0..3.2 V (3.2 V reference), 16-bit results, about ±3 mV noise.
  Near full scale it reads about 1.8 % low (3.12 V for the 3.18 V rail).
- Registers: control in AON at 0x2000F90C, result FIFO in GPIP at
  0x20002000, gain trim in efuse word 0x200560F0 bits [25:14] (differs per chip).
- On `test/sdimg`, GPADC reads its gain and temperature calibration from
  the `adc-trim` NVMEM cell. Older device trees can still supply the
  `trim` register resource. The eFuse provider also exposes the factory
  MAC as a separate read-only cell.
- The Ox64 boot test verified both trim parity bits, gain 1997/2048,
  temperature offset 2028, and a factory MAC matching `wlan0`. Across 21
  samples, median VBAT went from 3175.26 to 3175.66 mV and median chip
  temperature went from 49.79 to 50.17 °C. Both medians fell within their
  pre-update ranges.
- Clocks: `clocks = <&glb_clk BL808_GLB_GPADC>, <&glb_clk BL808_GLB_GATE_GPIP>`
  (`adc`, `bus`; both optional in the driver). `glb_gpadc` is GLB_ADC_CFG0
  0x20000110: mux bit 7 (0 audio PLL, 1 XCLK), divider [5:0] (n+1), enable
  bit 8; the boot code leaves 0x181 = XCLK/2 = 20 MHz. `gate_gpip` is
  CGEN_CFG1 bit 2. HBN_PIR_CFG (0x2000F020) GPADC_CS bit 8 could move the
  ADC to f32k; it reads 0 (GLB clock) and is not modelled.
- Chip temperature: `in_temp_input` (m°C, label `chip`). The vendor SDK
  method: internal diode on channel 14, 2.0 V reference, PGA VCM 3, dither,
  two conversions at the two bias currents (CONFIG2 TSVBE_LOW 0/1),
  temp = (|v0 - v1| x 2048/gain - offset) / 7.753. Offset from the trim
  word bits [11:0] (enable bit 13, parity bit 12; differs per chip, SDK
  default 2042). The driver saves the voltage setup, drops one pair, averages
  four and restores; about 75 ms per read. Measured: 52 °C idle, 58-60 °C
  under full CPU load, ±1 °C between reads. Absolute accuracy not checked
  against a reference thermometer. 500+ back-to-back reads with Wi-Fi up:
  no packet loss, so the M0 firmware does not seem to use the ADC.
- Pitfall: the vendor init only read-modify-writes gpadc_reg_cmd. Stale
  mic/sensor-test bits there route a test signal in and every channel
  reads full scale, so the driver writes the reset value 0xF78 first.
- Pitfall: Python mmap of /dev/mem does byte accesses, which these
  registers don't support (reads return the low byte, writes corrupt).
  Use devmem.
- Buffered capture (DMA): `dmas = <&dma0 22>` (DMA0 request 22, source
  GPIP + 4). Enable channels in `buffer0/in_voltageN_en`, set
  `buffer0/length` (scans) and `sampling_frequency`, set `buffer0/enable`,
  then read `/dev/iio:device0`. Each sample is a 32-bit LE word: value
  [15:0], negative channel [20:16] (23 = ground), positive channel [25:21].
  `scripts/board/adc-capture.py [s] [ch...] [-o csv]` does it all.
  - The ADC runs in continuous scan mode (CONFIG1 SCAN_EN, CONT_CONV_EN,
    CLK_ANA_INV, SCAN_LENGTH; slots in SCN_POS1/2, NEG1/2) and the GPIP
    block raises a DMA request per FIFO word.
  - `sampling_frequency` is in words/s, shared by the scanned channels:
    20 MHz / (div x 256 clocks a 16-bit word), div 32..8 = 2441, 3255, 3906,
    4882, 6510, 9765. Measured rates are within 0.1 %. 19.5 k words/s and
    up (div 4, or 12/14-bit modes) stall the capture, so they are not offered.
  - Direct reads and frequency changes return EBUSY while buffering.
  - Two IIO core bugs showed up as a misaligned scan order on every second
    run and a doubled first-block latency: buffer-dma did not reset
    `fileio.next_dequeue` on update (0015), and buffer-dmaengine cut blocks
    above the 64 KiB DMA segment limit to a size that is not whole scans
    (0016, 0018). Both are standalone commits on the topic.
  - Overrun: if the reader falls more than one buffer behind (no free DMA
    block), the 32-word FIFO fills (GPIP_CONFIG count 32, FIFO_FULL) and the
    scan keeps running, so words are dropped and the scan order slips, in 2
    of 3 cases. adc-capture.py resyncs on the channel number and counts
    slips. Seen with a memory-hungry reader on the 46 MB board (swap) and
    reproduced by stopping the reader for 7-16 s with the default 5 s buffer.
  - Soak: 90 s and 2 x 120 s at 9765 words/s, 3 channels, with 1000-byte
    pings at 5/s: no slips while the reader keeps up. A silent board reset
    was seen once at the end of a 30 s capture early on; it did not come
    back in five later long runs, 150 enable/disable cycles or the overrun
    tests, and the cause is unknown (no oops, watchdog inactive).
- Differential inputs (patches 0026-0030): DT children `channel@N {
  reg = <N>; diff-channels = <pos neg>; }` (inputs 0-11) add channels
  `in_voltageP-voltageN_raw/_scale/_label`. Ox64 has `channel@0` =
  ADC3 - ADC9 (pin 29 minus pin 34). Hardware: CONFIG2 DIFF_MODE bit 2,
  CMD NEG_GND bit 13 cleared, NEG_SEL = negative input; results are signed
  16-bit, +-32768 = +-3.2 V, so the scale is twice the single-ended one
  (0.100 mV). The mode is global: the driver switches it per conversion,
  and a buffered scan is all single-ended or all differential (enabling a
  mixed set fails with EINVAL at the `_en` write). Buffer type `le:s16/32`;
  the word's [20:16] holds the negative input. Measured: 3110.8 mV
  differential vs 3111.3 from the two single-ended reads, -3113.4 for the
  reverse, about -8 mV with both pins high; buffered PWM on pin 34 with pin
  29 low gives 25.0 % at -3091 mV. Pitfall: the scan code looks channels up
  by scan index, so differential channels use their array index (14+, after
  the temperature at 13).
- Overrun counter (patches 0023-0025): `iio:device0/fifo_overruns`, reset
  on every buffer enable, from the GPADC interrupt `interrupts-extended =
  <&m0ic 25>` (GPADC_DMA_IRQn in the SDK). GPIP_CONFIG: FIFO_OVERRUN bit 5
  latches only while OVERRUN_MASK bit 13 is clear; OVERRUN_CLR bit 9 is a
  level, pulse it. The flag sets again for every dropped word while the
  FIFO stays full, so the handler masks it and a 10 ms delayed work arms
  it again once FIFO_FULL (bit 3) has cleared: one stall = one count, no
  interrupt storm. Tested: stalls of 7-11 s each counted once (also the
  ones that land aligned and show no slip), two stalls = 2, 60 s capture
  with ping load = 0. ABI in Documentation/ABI/testing/sysfs-bus-iio-adc-bflb-gpadc.
- Thermal zone (patches 0020-0022): `generic-adc-thermal` sensor node
  `chip_temp` (`io-channels = <&adc 14>`, in bl808.dtsi, enabled on Ox64)
  and zone `chip-thermal`, polled every 5 s, one critical trip at 110 °C
  (orderly shutdown; there is no cooling device, no cpufreq). Read it at
  `/sys/class/thermal/thermal_zone0/temp` or hwmon `chip_thermal`
  `temp1_input`. Config: THERMAL, THERMAL_OF, THERMAL_HWMON,
  GENERIC_ADC_THERMAL (in scripts/kernel-ox64.config).
  - The ADC's `io-channels` cell is the hardware channel number (0-11,
    14 temp, 18 vbat), translated by the driver's `fwnode_xlate`, not the
    channel array index.
  - While a buffered capture runs the temperature returns -EAGAIN (the
    zone reads ENODATA): the thermal core then retries every 250 ms
    instead of backing off and disabling the zone after about 2 minutes of
    errors. Tested with a 150 s capture: zone still enabled afterwards, no
    "Temperature check failed".
- Not done: the GPADC's other interrupt sources (ready, underrun, AON
  saturation) are unused; PGA gain and the 12/14-bit modes are fixed.

## DAC

`ox64/dac-bflb` (patches in [patches/dac/](patches/dac/)) adds an IIO driver
for the BL808 GPDAC, based on the bl_mcu_sdk `bflb_dac.c` sequence.
Board-tested 2026-11-29 (module + DTB on integration #21).

- Two 10-bit outputs: channel A on GPIO11 = Ox64 header pin 29 (the same pad
  as ADC3), channel B on GPIO4 (not on the header).
- Usage: `echo 512 > out_voltage0_raw; echo 0 > out_voltage0_powerdown`
  under `/sys/bus/iio/devices/iio:deviceN` (name `bl808-gpdac`). Both
  outputs start powered down. mV = (raw + `out_voltage_offset`) x
  `out_voltage_scale` = (raw + 128) x 1.5625, so the range is 0.2..1.8 V.
- Measured through ADC3 on the same pad (`scripts/board/dac-selftest.py`):
  213 mV at code 0, 1816 mV at code 1023, 1.565 mV/code, within 1 mV of a
  straight line. That is about 13 mV above nominal. The pad floats around
  0.4 V when powered down.
- Registers: analog control and codes in GLB 0x20000120-0x2000012C
  (CTRL: A/B analog reset bits 0/1, REF_SEL bit 8; ACTRL/BCTRL: EN bit 0,
  IO_EN bit 1, RNG [19:18] reset 3; DATA: B [9:0], A [25:16]), reached
  through the `glb` syscon. The digital front end is in GPIP 0x20002040
  (CONFIG: EN bit 0, clock divider [10:8], source select A [19:16] /
  B [23:20], where 0 means the GLB code register; DMA_CONFIG 0x44).
  Bits [27:24] of the GPIP config are undocumented and reset to 0xD, so
  the driver only changes the documented fields.
- Clock: `gate_gpip` (CGEN_CFG1 bit 2), optional. The GPIP sample clock is
  the "DIG 512K" clock (GLB 0x250), which the M0 boot code enables. It is
  not modelled. Register-mode output works with the boot setup
  (GLB 0x250 = 0x134E13E8).
- Pad: the DAC node has no pinctrl. On Ox64, pin 29 is already in the
  analog function through the ADC node (`adc_pins`).
- Raw check without the driver: `scripts/board/dac-devmem.sh`.

## NPU (accel driver)

`ox64/accel-bflb` (patches in [patches/accel/](patches/accel/)) adds a DRM
accel driver for the BLAI-100 NPU, `drivers/accel/blai`, which replaces the
`bflb-npu` debugfs bring-up driver. Board-tested 2026-11-30: layers 0, 2, 6
and 7 of yoloface are bit-exact against the numpy model in
`scripts/npu/npu-layer-test.py`, 80 jobs in a row, about 1 ms per job.

- Needs OpenSBI out of the D0 RAM window (env/opensbi-move, OpenSBI at
  PSRAM 0x53800000). At probe the driver takes the NPU SRAM back
  (MM_MISC VRAM_CTRL blai_rel, 0xD7D6 -> 0x5756) and refuses with -EBUSY
  if any part of 0x3ef80000..0x3effffff is System RAM or reserved memory.
  It gives the SRAM back on remove.
- DT: a `bflb,bl808-mm-misc` syscon at 0x30000000 plus `bflb,mm-misc` on the
  npu node (both in bl808.dtsi).
- uAPI (`include/uapi/drm/blai_accel.h`): BO_CREATE, BO_MMAP_OFFSET,
  BO_WAIT and SUBMIT. One job is one segment, from START or RESUME to the
  next halt. RESUME is accepted only right after a halt of the same file
  with the same buffers. SUBMIT needs CAP_SYS_RAWIO, because there is no
  IOMMU and the instruction stream is not validated.
- BOs are cached (`dma_alloc_noncoherent`), and the driver does the cache
  maintenance. They are physically contiguous with no CMA, so keep them
  small: 2 MiB allocations already fail on a fragmented 64 MiB board.
- Hardware facts found on the way: after a halt the NPU ignores START (no
  interrupt) until it is reset, so START jobs reset it first. INT_STS is
  bit 9 of INT_CFG, and INT_CFG also holds RELU_N, so command writes keep
  RELU_N.
- Board test: `scripts/npu/npu-accel-run.c` (env/npu-tools) runs a job dir
  made by `npu-layer-test.py prep`; then `npu-layer-test.py check DIR`.
- Not done: running a whole model (the blai runtime port still uses the
  debugfs driver), activation-table use, instruction-stream validation.

## Camera (MIPI CSI-2)

`ox64/csi-bflb` (patches in [patches/csi/](patches/csi/)) adds a media
controller driver for the BL808 camera input, `bl808-csi`. The sensor
reference clock is in the clock driver
([patches/clk-mclk/](patches/clk-mclk/), fixups for `ox64/clk-bflb`).
Board-tested 2026-12-01 with the TSRC test pattern only (no camera).

- Path: CSI-2 receiver + D-PHY (0x3001A000, IRQ 53) -> TSRC0 (0x30012800)
  -> DSP2 crossbar (DSP2_MISC 0x30010000) -> DVP2AXI writers 2 and 3
  (0x30012200, IRQ 31). TSRC0 and the crossbar are shared with the OSD
  driver, so the two cannot stream at once; the test kernel leaves the OSD
  off.
- Nodes: subdev `bl808-csi` (sink pad from the sensor, source pad to the
  capture node), video node `bl808-capture`. Formats YUYV, NV12 (writer 3
  stores the UV plane), SBGGR8, SBGGR10. `V4L2_CID_TEST_PATTERN` on the
  subdev turns on the TSRC fake-data generator (1 = line counter,
  2 = fixed value).
- Writer addressing, measured on the board: in software mode the writer
  keeps a running pointer and only wraps it at ADDR + MEM_BCNT x 128, so a
  new ADDR does not start the next frame there. The driver uses hardware
  mode with HW_MODE_FWRAP (CFG bit 11): each frame starts at the ADDR
  latched when the frame begins. At the frame-done interrupt the next frame
  is already being written to the buffer in ADDR, so that buffer is held
  back for a frame. MEM_BCNT stays one frame so a runaway frame wraps inside
  its buffer.
- Sensor clock: `glb_clk BL808_GLB_CAM_REF` (GLB_CAM_CFG0 0x420: source
  xtal / Wi-Fi PLL / 10 / CPU PLL / 4, divider 1..4, gate) and the chip
  clock outputs `BL808_GLB_CLK_OUT0..3` (GLB_DIG_CLK_CFG2 0x258). GPIO n in
  pinctrl function `clock` drives CLK_OUT n % 4. The boot setup gives
  `glb_cam_ref` 24 MHz (96 MHz / 4), what the vendor uses for sensors. A
  sensor node takes `clocks = <&glb_clk BL808_GLB_CLK_OUTn>`.
- Test: `scripts/board/csi-test.c` (see TESTING.md).
- Not tested (no camera): the MIPI PLL power-up, D-PHY settle timing, lane
  configuration and the sensor data path; the MCLK has not been measured on
  a pin.

## Clock consumers

Since 2026-11-28 every enabled peripheral takes its clock from the clock driver;
no fixed-clock placeholders are left apart from `xtal` and the audio codec's `aupll_fixed`
(`ox64/clk-consumers`, patches in `patches/clk-consumers/`):

| Node | Clock | Rate |
|---|---|---|
| uart0 (D0 console, ttyS0) | `mm_glb BL808_MM_UART0` | 40 MHz |
| i2c2 / i2c3 | `mm_glb BL808_MM_I2C0/1` | 160 MHz |
| spi1 | `mm_glb BL808_MM_SPI` | 160 MHz |
| uart1 (MCU UART2, ttyS1) | `glb_clk BL808_GLB_MCU_UART` | 40 MHz at probe |
| pwm0 | `xtal` (counter) + `glb_clk BL808_GLB_GATE_PWM` (bus) | 40 MHz |
| sdhci0 | `glb_clk BL808_GLB_SDH` (Wi-Fi PLL / 10) | 96 MHz (card at 48 MHz, high speed) |
| dma0 | `glb_clk BL808_GLB_GATE_DMA0` | |

- **MCU system clock** (new in the clock driver, read-only because the M0 runs
  on it), as `Clock_System_Clock_Get()` in the Sipeed M1s SDK
  (`bl808_clock.c`): PLL select `PDS_CPU_CORE_CFG1[5:4]` (0 160, 1 192, 2 240,
  3 320 MHz from the Wi-Fi PLL), root `GLB_SYS_CFG0` bit 7 (copy of the HBN
  root select), hclk div `[15:8]`, peripheral bus div `[23:16]`. On the Ox64:
  `mcu_hclk` 320 MHz, `mcu_pbclk` 80 MHz. The MCU bus gates hang off
  `mcu_pbclk` now instead of reporting 0 Hz.
- **MCU UART clock** `GLB_UART_CFG0` (0x150): bit 4 enable, `[2:0]` divider,
  bit 7 picks `mcu_pbclk` / 160 MHz mux, bit 22 picks XCLK over that. Shared
  by the three MCU UARTs, and UART0 is the M0 console, so it is critical and
  read-only.
- **Known issue:** the boot code leaves the MCU UART clock on XCLK
  (`0x00400010`), and the M0 Wi-Fi firmware switches it to `mcu_pbclk`
  (`0x00000010`) when it starts at about 17 s. The clock framework does not see
  that, so ttyS1 then runs at twice its baud rate (measured: 1200 baud set,
  426 us bits). ttyS1 has no pins on the Ox64, so nothing uses it today.
- Tests on the converted kernel: SPI, GPIO and PWM loopback (TESTING.md), I2C
  scan, hwrng, SD read, Wi-Fi ping, reboot: all pass. SD host clock: 64 MiB
  write, drop caches, read back, md5 match.

