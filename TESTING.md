# Testing on the Ox64 board

Test in three stages, so that if something fails you know which layer caused it:

1. **Prebuilt 2023 release:** proves the wiring, flashing and SD card work.
2. **Reference kernel (6.5):** proves our build setup and the SD-card update step work.
3. **Mainline kernel (`ox64/integration`):** the actual new work.

For normal use you don't need the stages: `./ox64 all` builds an image with
every driver, see [DEVELOPMENT.md](DEVELOPMENT.md#quick-start).

## What you need

- **A 3.3 V USB-UART adapter.** Two is easier: flashing and the Linux console use different pins.
  - **Flashing:** GPIO14 = TX (pin 1), GPIO15 = RX (pin 2).
  - **Linux console:** GPIO16 = TX (pin 32), GPIO17 = RX (pin 31). 115200 baud on
    our images, 2,000,000 on the prebuilt release.
  - Cross TX↔RX and connect GND.
  - The Pine64 docs say FT232RL adapters and the Pine64 JTAG adapter don't work
    for flashing. CP2102, FT232H or a Pico running the ox64-uart firmware do.
    With a Pico, flash with `FLASHER=iot`: the other tools drop the DTR line,
    and the bridge then stops forwarding.
- **The 16 MB flash version of the Ox64.** It's the one with the microSD slot.
  The firmware is written at 8 MB, so the 2 MB version can't run Linux.
- **A microSD card.** Its contents will be erased.

## Stage 1: known-good baseline

```bash
cd pine64_0x64                      # your clone of this repository
./ox64 prebuilt                     # downloads to out/prebuilt/ (skip if already there)

# Bootloader mode: hold BOOT, plug in USB power, release BOOT
SET=prebuilt ./ox64 flash /dev/ttyUSB0    # M0 + D0 lowload + OpenSBI/U-Boot
#   if it fails to handshake, add FLASHER=blisp, or FLASHER=iot

lsblk                               # find the SD card, e.g. /dev/sdb
./ox64 sdcard out/prebuilt/pine64_ox64_full_defconfig/sdcard-pine64_ox64_full_defconfig.img.xz /dev/sdX

./ox64 console /dev/ttyUSB1 2000000 # Linux console adapter
```

Put the card in and power-cycle without BOOT held. You should see OpenSBI, then
U-Boot, then Linux. Log in as `root`; buildroot sets no password.

Notes:
- `SET=prebuilt` flashes all three images from the release. Without it, `flash`
  takes the ones you built, if there are any. The two sets can't be mixed.
- `sdcard` asks you to retype the device path and refuses system disks and
  anything over 256 GB.

## Stage 2: reference kernel 6.5 built by us

```bash
./ox64 fetch
./ox64 kernel reference             # creates and checks out ox64-ref/openbouffalo-v6.5
./ox64 kernel config && ./ox64 kernel build

# keep the release kernel so you can go back (the boot partition is p2)
sudo mount /dev/sdX2 /mnt && sudo cp /mnt/Image /mnt/Image.release && sudo umount /mnt

./ox64 sd-kernel /dev/sdX           # copies Image + DTB to p2 and modules to p3
```

Boot it; `uname -r` should show `6.5.0-…`.

## Stage 3: mainline

```bash
git -C src/linux checkout ox64/integration
./ox64 kernel config && ./ox64 kernel build
./ox64 sd-kernel /dev/sdX
```

Boot it; `uname -r` should show `7.4.0-rc4-…` (or newer if you have rebased).
Run `config` again every time you switch branches, because both kernels share
one build directory.

This card still has the release's root filesystem and boot firmware. The NPU,
Wi-Fi and Bluetooth need ours: use the image and boot firmware from
`./ox64 all` for them.

## What to check on the board, per topic branch

| Check | Branch it tests |
|---|---|
| Boot messages appear at all (earlycon), then the console takes over | `serial-bflb`, `dts-bl808` |
| Root filesystem mounts from SD; `dmesg \| grep -i mmc` | `mmc-sdhci-bflb` |
| `cat /proc/interrupts` shows the bflb / mboxic entries | `irqchip-bflb-mcu`, `mailbox-ipc` |
| `gpiodetect; gpioinfo`, and blink a pin with `gpioset` | `pinctrl-gpio-bflb` |
| `head -c 16 /dev/hwrng \| xxd` | `crypto-seceng` |
| `dmesg \| grep -i -E "bflb\|m0"` | `firmware-m0-loader` |
| `reboot`: the board comes back to the login prompt on its own (about 40 s with Wi-Fi), and anything written before the reboot is still there afterwards | `reboot-bflb` + `firmware-m0-loader` |
| `dmesg \| grep bflb-wdt` shows "timeout 30 s (max 511 s)"; `python3 wdt-test.py feed` keeps the board up and stops cleanly; `python3 wdt-test.py starve` resets it, and after the reboot dmesg adds "last reset was the watchdog" | `wdt-bflb` + `firmware-m0-loader` |
| `python3 adc-selftest.py` (leave pin 34 unconnected): vbat about 3.2 V, chip temperature 15-95 °C, ADC9 about 0 V / 3.1 V with GPIO18 driven low / high. `python3 adc-selftest.py 11 3` does the same for pin 29 | `adc-bflb` |
| Buffered capture, pin 34 unconnected: `python3 adc-stream-test.py` (scan order, every rate within 2 %, a 100 Hz / 25 % PWM on GPIO18 recovered from the samples); `python3 adc-capture.py 30 3 9 18` reports 0 order slips and 0 FIFO overruns; stopping it mid-capture (`kill -STOP`, wait 8 s, `kill -CONT`) gives FIFO overruns: 1 | `adc-bflb` + `dma-bflb` |
| Differential, pins 29 and 34 unconnected: `python3 adc-diff-test.py` (four GPIO level combinations vs the single-ended reads, buffered PWM with signed samples, mixed scan refused) | `adc-bflb` + `dma-bflb` + `pwm-bflb` |
| `cat /sys/class/thermal/thermal_zone0/{type,temp,mode}`: chip-thermal, 40-70 °C, enabled; `cat /sys/class/hwmon/hwmon0/name` is chip_thermal. During a buffered capture the zone reads ENODATA and is still enabled afterwards | `adc-bflb` + generic-adc-thermal |
| `python3 dac-selftest.py` (leave pin 29 unconnected): ADC3 reads about 213 mV at code 0 and 1815 mV at code 1023, in a straight line (worst deviation about 1 mV), "OK" | `dac-bflb` + `adc-bflb` |
| Camera without a sensor: `modprobe bl808-csi`, then `./csi-test -f yuyv -n 20` (also `-f nv12`, `-f ba81`, `-f ba10`, `-p 2`, `-b 2`): every frame reports `untouched words 0` (one line, width / 4 words, for nv12 and ba81: pattern line 238 equals the guard byte), last word = line 479, "0 errors"; sequence gaps are normal because the pattern runs at about 350 fps | `csi-bflb` |
| Host mode: plug a USB stick in (via an OTG adapter/powered hub); `dmesg` shows "new high-speed USB device", `/dev/sda` appears | `usb-bflb` |
| `dmesg \| grep -i dma` shows the 2000c000.dma-controller probing; `ls /sys/class/dma/` lists dma0chan0..7 | `dma-bflb` |
| With the test overlay from the I2S notes: `aplay -l` lists the card; BCLK/FS toggle on a scope during `speaker-test` | `i2s-bflb` (+ `dma-bflb`) |
| `ls /sys/class/spi_master/` shows the 30008000.spi controller; loopback with `spidev_test` (see SPI notes) | `spi-bflb` |
| `ls /sys/class/pwm/` shows a pwmchip for 2000a400.pwm; drive channel 1 on GPIO26 (see PWM notes) and check it with a scope, logic analyser or an LED | `pwm-bflb` (+ `pinctrl-gpio-bflb` for the pin mux) |
| `ls /sys/bus/i2c/devices/` shows `i2c-2` (30003000.i2c, numbered by the DT alias). With a sensor on pins 27 (SCL) / 26 (SDA) + 3.3 V pull-ups: `i2cdetect -y -r 2`, `i2cget -y 2 <addr> <reg>` (needs i2c-tools in the rootfs) | `i2c-bflb` (+ `pinctrl-gpio-bflb` input-enable fix) |

## If mainline doesn't boot

- **Save the full log:** `picocom -b 115200 -g boot.log /dev/ttyUSB1` (2000000 on
  a prebuilt card). Most likely the hang shows which driver caused it. Our image
  boots with `loglevel=3`; set `loglevel=8` in `extlinux.conf` on the boot
  partition for the full log.
- **Get back to a working system:** put the SD card in your PC and run
  `./ox64 sd-kernel` with the reference kernel, or rename `Image.release` back
  to `Image`.
- **Find the faulty driver:** disable one driver at a time with
  `./ox64 kernel menuconfig`. A fix then goes on that feature's own
  `ox64/<topic>` branch, followed by `./ox64 kernel integrate`.

## USB notes

**Not working yet** (last tested 2026-11-27): the board detects a device, but the
first control transfer times out and the port keeps resetting.

- **Interrupt:** the controller's interrupt comes through the MCU
  interrupt mirror (`m0ic`, hwirq 21). It shows up in `/proc/interrupts`
  as soon as the driver probes. No count increase on plug-in means the
  interrupt isn't arriving.
- **Host mode (default):**
  - Plug in a USB stick and check that `dmesg` shows enumeration and
    `/dev/sda`.
  - "timeout waiting for VBUS to enable" in `dmesg` means the controller
    sees no VBUS. Power the device externally (powered hub).
- **Client mode:**
  - Set `dr_mode = "peripheral"` in `&usb` in `bl808-pine64-ox64.dts` and
    rebuild the DTB.
  - Connect the board to a PC, then create a serial gadget:
    ```
    mount -t configfs none /sys/kernel/config
    cd /sys/kernel/config/usb_gadget && mkdir g1 && cd g1
    echo 0x1d6b > idVendor; echo 0x0104 > idProduct
    mkdir strings/0x409 && echo Ox64 > strings/0x409/product
    mkdir functions/acm.usb0 configs/c.1
    ln -s functions/acm.usb0 configs/c.1/
    ls /sys/class/udc > UDC
    ```
  - The PC should get `/dev/ttyACM0`, and the board `/dev/ttyGS0`.
  - For networking, use `ecm.usb0` instead of `acm.usb0`.
- **Role check:** bit 5 of `0x2000e500` (`devmem 0x2000e500`) is 0 in host
  mode and 1 in client mode.

## I2S notes

- **Check the audio PLL first.** The DT assumes 442.368 MHz:
  - `devmem 0x20008768`: the low 19 bits (SDMIN) should be `0x161e5` with
    the 40 MHz crystal.
  - `devmem 0x20008754`: the low 7 bits (post divider) should be 1.
  - If not, fix `clock-frequency` in `&aupll`, or every rate will be off.
- **Pins:** BL808 I2S pin roles go by GPIO number mod 4:
  BCLK = 0, FS = 1, DI = 2, DO = 3. This is inferred from the BL616 SDK
  example; check it against the BL808 datasheet.
  - GPIO28-31 (header pins 22, 21, 25, 24) give BCLK, FS, DI, DO, but
    SPI1 uses them. Disable `&spi1` for the test.
- **Test without a codec:**
  - Add a simple-audio-card with the dummy S/PDIF codecs to
    `bl808-pine64-ox64.dts`, rebuild the DTB, and make sure alsa-utils is in
    the rootfs:
    ```
    / {
            spdif_tx: spdif-tx { compatible = "linux,spdif-dit"; #sound-dai-cells = <0>; };
            spdif_rx: spdif-rx { compatible = "linux,spdif-dir"; #sound-dai-cells = <0>; };
            sound {
                    compatible = "simple-audio-card";
                    simple-audio-card,name = "ox64-i2s-test";
                    simple-audio-card,format = "i2s";
                    simple-audio-card,bitclock-master = <&cpu_dai>;
                    simple-audio-card,frame-master = <&cpu_dai>;
                    cpu_dai: simple-audio-card,cpu { sound-dai = <&i2s>; };
                    simple-audio-card,codec { sound-dai = <&spdif_tx>, <&spdif_rx>; };
            };
    };
    &pinctrl {
            i2s_pins: i2s-pins { pins = "GPIO28", "GPIO29", "GPIO30", "GPIO31"; function = "i2s"; };
    };
    &spi1 { status = "disabled"; };
    &i2s { pinctrl-names = "default"; pinctrl-0 = <&i2s_pins>; status = "okay"; };
    ```
  - `speaker-test -c 2 -r 48000 -F S16_LE -t sine`. On a scope, BCLK
    (GPIO28) should be 1.536 MHz and FS (GPIO29) 48 kHz.
  - `cat /proc/interrupts`: the `m0ic` 15 (DMA0) count should rise once per
    period.
- **Loopback:**
  - Wire DO (GPIO31, pin 24) to DI (GPIO30, pin 25).
  - Run `arecord -c 2 -r 48000 -f S16_LE -d 2 rec.wav` while
    `speaker-test` runs, and check that the tone comes back.
  - If left and right are swapped, the merged-stereo L/R order is wrong
    (`BL808_I2S_FIFO_LR_EXCHG`).
  - If samples are shifted by one bit, the I2S framing assumption is wrong.
    Compare with `simple-audio-card,format = "left_j"`.
- **Checklist:**
  - Underruns or stalls with a rising interrupt count point at the DMA
    residue.
  - No interrupts at all: check `devmem 0x20000584` bit 12 (DMA0 clock
    gate) and that `m0ic` 15 is unmasked.

## SPI notes

- **Header numbering:** the right-hand row counts from the bottom up. Pin 21
  is the corner pin next to the USB-C connector; pin 40 (VBUS) is next to the
  micro-USB one. Pin 37 is 3V3_EN, which switches the 3.3 V regulator: keep
  jumpers off it. Official pinout:
  <https://wiki.pine64.org/images/2/24/Ox64_pinout.png>.
- **Wiring:** header pin 21 = GPIO29 = MISO, 25 = GPIO30 = MOSI,
  24 = GPIO31 = SCLK, 22 = GPIO28 = chip select (GPIO, active low).
  - The Ethernet pin map names these pins by their RMII signals (pin 25 is
    TX_EN). The DT muxes them to SPI instead; `devmem 0x20000938` (GPIO30)
    should show function 18 in bits 12:8 (e.g. `0x00401203`).
- **Loopback test** (no device needed):
  - Power off, then bridge pin 25 to pin 21.
  - `/dev/spidev0.0` is there already: `./ox64 kernel build` applies the local
    overlay `scripts/dts/ox64-spidev.dtso` to the Ox64 DTB (`SPIDEV=0` skips
    it; `./ox64 kernel spidev` applies it to an existing build). It stays out
    of the kernel tree because it describes no real device (`rohm,dh2228fv`
    is just a compatible that spidev binds to).
  - The rootfs has no `spidev_test`, so use `scripts/board/spi-loopback.py`
    (python3 is on the rootfs). With no network, send it over the console as
    base64. From the repo root, with the console on `/dev/ttyACM1` and logged
    in as root:
    ```bash
    printf 'rm -f /tmp/s.b64\r' > /dev/ttyACM1
    base64 -w 76 scripts/board/spi-loopback.py | while read -r l; do
        printf 'echo %s >> /tmp/s.b64\r' "$l" > /dev/ttyACM1; sleep 0.4
    done
    ```
    Then on the board:
    ```
    base64 -d /tmp/s.b64 > /tmp/spi-loopback.py
    md5sum /tmp/spi-loopback.py     # compare with md5sum on the host
    python3 /tmp/spi-loopback.py
    ```
  - It sends a string, then random 1/64/4096-byte buffers at 1, 4, 10 and
    20 MHz, and checks RX equals TX for each. The last line is PASS or FAIL.
  - Without the jumper RX reads all 0x00 or 0xff, so every line mismatches.
- **Short vs. long transfers:**
  - Transfers taking up to 20 µs on the wire are polled.
  - Longer ones use the RX interrupt (PLIC 23).
  - The script prints the SPI interrupt delta per transfer: 0 for 1 byte,
    and a few hundred for 4096 bytes.
- **Expected result** (7.4-rc4, 2026-11-27): all transfers match. 4096 bytes
  take about 34 ms at 1 MHz (32.8 ms on the wire) and about 2.7 ms at
  20 MHz. The actual SCLK rate above 1 MHz hasn't been checked with a scope
  (pin 24).
- **Errors:** "polled transfer timed out" or a hang means the controller
  isn't clocking. Check that GLB master mode got set: bit 27 of 0x20000510
  (`devmem 0x20000510`).
- **Data mismatches with the jumper fitted:** check the pin mux. Before the
  pinctrl function-selector fix, the pins got function 14 instead of 18 and
  SPI never reached them.

## I2C notes

- **Wiring:**
  - Bus: header pin 27 = GPIO6 = SCL, pin 26 = GPIO7 = SDA. Device ground to
    pin 28, power from pin 36 (3V3 OUT).
  - Pull-ups: put 2.2–4.7 kΩ from SCL and SDA to 3.3 V. The driver can't
    enable the internal ones yet.
- **Probing:**
  - Use `i2cdetect -r`, which probes with reads. The controller can't send
    zero-length messages, so the default quick-write probing is not
    supported.
- **Bus speed:**
  - It runs at 400 kHz, so the devices must support fast mode.
  - If `dmesg` says the frequency is "unreachable", the input clock is not the
    160 MHz the DT assumes.
- **Error codes:**
  - Every access returning `-ENXIO`: check the pull-ups and wiring first.
  - Every access timing out: the IRQ (PLIC 21) is probably not arriving;
    check `/proc/interrupts`. Also check the pin mux: GPIO6/7
    (`devmem 0x200008dc`, `0x200008e0`) must show function 19 in bits 12:8.
    Before the pinctrl function-selector fix they got 15, and with no
    I2C signal on the pins every address timed out after 1 s.

## PWM notes

- **Pin:** the Ox64 DT routes channel 1 (positive output) to GPIO26. For an
  LED, put a ~330 Ω resistor in series to ground.
- **1 kHz, 25 % duty:**
  ```
  cd /sys/class/pwm/pwmchip0
  echo 1 > export
  echo 1000000 > pwm1/period
  echo 250000 > pwm1/duty_cycle
  echo 1 > pwm1/enable
  ```
  The counter runs from the 40 MHz crystal, so periods from 25 ns up to
  about 107 s are possible.
- **No output at all:**
  - Check that the pin is muxed: in
    `/sys/kernel/debug/pinctrl/*/pinmux-pins`, GPIO26 should belong to the
    PWM device.
  - Check the clock gate: `devmem 0x20000584` should have bit 20 set. If it
    doesn't, the M0 firmware didn't enable the PWM clock. Set it by hand
    with `devmem 0x20000584 32 $(( $(devmem 0x20000584) | 1<<20 ))`.
  - `devmem 0x2000a440` (CONFIG0): bit 29 is 0 while the counter runs.
- **Other channels:** enabling a second channel with a different period
  fails with `EBUSY`. Disable all channels first to change the period.


## GPIO and PWM loopback

Same bridge as the SPI loopback: header pin 25 (GPIO30) to pin 21 (GPIO29).
Unbind SPI first, rebind it afterwards:
```
echo 30008000.spi > /sys/bus/platform/drivers/bflb-spi/unbind
python3 gpio-loopback.py    # levels, toggle rate, edge interrupts (none lost)
python3 pwm-loopback.py     # PWM0 ch3 on GPIO30, period/duty measured on GPIO29
echo 30008000.spi > /sys/bus/platform/drivers/bflb-spi/bind
```
- Results on ox64/integration (2026-11-28): both PASS. Python reaches about
  5.4 k toggles/s (2.7 kHz square wave); edge events keep up at about
  2.5 k/s with none lost.
- The PWM measurement uses edge timestamps, so it only checks up to ~1 kHz,
  and pulses shorter than ~200 us merge into one interrupt. Faster PWM needs
  a scope or logic analyser.
- pwm-loopback.py muxes the pin to PWM with devmem and puts it back.
- Before 2026-11-28, disabling a PWM with a period over 10 ms often failed
  with "Connection timed out" (ETIMEDOUT): the counter stops only at the end
  of a period, and the driver waited a fixed 10 ms. Fixed on ox64/pwm-bflb
  (copy in patches/pwm/).
- Clocks: `grep -E "mm_|mcu_|gate_pwm" /sys/kernel/debug/clk/clk_summary`
  (mount debugfs first). Each enabled peripheral should show as the consumer
  of its clock; `mcu_pbclk` should be 80 MHz on the Ox64.
