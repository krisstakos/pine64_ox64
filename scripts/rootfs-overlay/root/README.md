# Ox64 quick reference

How to use the board's interfaces from the shell on this image. All
examples were run on the board (kernel 7.4-rc4, 2026-12-01). Test scripts
are in `/root/tests` (run them with `python3`).

## Header pins

The right-hand row counts from the bottom up: pin 21 is the corner pin next
to the USB-C connector, and pin 40 (VBUS) is next to the micro-USB
connector. **Keep wires off pin 37 (3V3_EN)**, which switches the 3.3 V
regulator. Full pinout: <https://wiki.pine64.org/images/2/24/Ox64_pinout.png>

| Pin | GPIO   | Used for here                         |
|-----|--------|---------------------------------------|
| 21  | GPIO29 | SPI MISO                              |
| 22  | GPIO28 | SPI chip select                       |
| 24  | GPIO31 | SPI SCLK                              |
| 25  | GPIO30 | SPI MOSI                              |
| 26  | GPIO7  | I2C SDA                               |
| 27  | GPIO6  | I2C SCL                               |
| 28  | GND    |                                       |
| 29  | GPIO11 | ADC channel 3 / DAC output A          |
| 31  | GPIO17 | Linux console RX                      |
| 32  | GPIO16 | Linux console TX (115200 baud)        |
| 34  | GPIO18 | ADC channel 9                         |
| 36  | 3V3    | 3.3 V output                          |

All I/O is 3.3 V. Not 5 V tolerant.

## GPIO

One chip, `gpiochip0`, with lines 0-45 (line N = GPION). The tools are
libgpiod v1:

```sh
gpioinfo gpiochip0           # "[used]" lines belong to a driver
gpioget gpiochip0 27         # read GPIO27
gpioset gpiochip0 27=1       # drive GPIO27 high (stays set after exit)
gpiomon gpiochip0 27         # print edges until Ctrl-C
```

A line that a driver uses (SPI, I2C, ADC, ...) can't be requested: you get
`Invalid argument` / `Device or resource busy`. To use the SPI pins as
GPIOs, unbind SPI first:
`echo 30008000.spi > /sys/bus/platform/drivers/bflb-spi/unbind` (`bind` to
undo). Loopback test with a wire from pin 25 to pin 21:
`python3 /root/tests/gpio-loopback.py`.

## I2C

Bus 2, `/dev/i2c-2`, 400 kHz. SCL on pin 27, SDA on pin 26.

- The driver can't enable the internal pull-ups: fit 2.2-4.7 kΩ from SCL
  and SDA to 3.3 V (pin 36).
- The controller can't send zero-length messages, so scan with reads (`-r`):

```sh
i2cdetect -y -r 2                    # scan
i2cget -y 2 0x48 0x00                # read register 0x00 of device 0x48
i2cset -y 2 0x48 0x01 0x60           # write 0x60 to register 0x01
i2ctransfer -y 2 w1@0x48 0x00 r2     # write 1 byte, then read 2
```

Every access failing with `No such device or address` usually means
missing pull-ups or wiring.

## SPI

`/dev/spidev0.0`: SPI1, chip select 0 on pin 22 (active low), SCLK pin 24,
MOSI pin 25, MISO pin 21. Tested up to 20 MHz.

There's no `spidev_test` on the image. `/root/tests/spi-loopback.py` is a
small python3 example of the spidev ioctl (wire pin 25 to pin 21 to run
it as a test). It prints PASS or FAIL.

## PWM

`/sys/class/pwm/pwmchip0`, 4 channels sharing one period. Only channel 1
is routed to a pin, GPIO26. 1 kHz at 25 %:

```sh
cd /sys/class/pwm/pwmchip0
echo 1 > export
echo 1000000 > pwm1/period        # ns
echo 250000 > pwm1/duty_cycle     # ns
echo 1 > pwm1/enable
echo 0 > pwm1/enable; echo 1 > unexport
```

- Periods from 25 ns to about 107 s (40 MHz counter).
- A second channel with a different period fails with `EBUSY`: disable all
  channels first.

## ADC (GPADC)

IIO device `bl808-gpadc`. Find it by name, because the number can change:

```sh
A=$(dirname $(grep -l bl808-gpadc /sys/bus/iio/devices/*/name))
cat $A/in_voltage9_raw $A/in_voltage_scale    # pin 34; mV = raw * scale
cat $A/in_voltage3_raw                        # pin 29, same scale
cat $A/in_voltage18_raw $A/in_voltage18_scale # supply (vbat), about 3200 mV
cat $A/in_temp_input                          # chip temperature, m°C
```

- Scale is about 0.05 mV per count, range 0 to about 3.2 V.
- Differential channels such as `in_voltage3-voltage9_raw` (pin 29 minus
  pin 34) are listed in `$A`.
- Buffered (DMA) capture: `python3 /root/tests/adc-capture.py`.
- Chip temperature is also at `/sys/class/thermal/thermal_zone0/temp`.

## DAC (GPDAC)

IIO device `bl808-gpdac`, 10 bits. Output A (`out_voltage0`) is on pin 29,
the same pad as ADC channel 3. Output B (`out_voltage1`) isn't on the header.

```sh
D=$(dirname $(grep -l bl808-gpdac /sys/bus/iio/devices/*/name))
echo 512 > $D/out_voltage0_raw
echo 0 > $D/out_voltage0_powerdown     # output on
cat $A/in_voltage3_raw                 # read it back with the ADC
echo 1 > $D/out_voltage0_powerdown     # output off
```

- Measured output: about 213 mV + 1.565 mV per code, so 0.21 to 1.82 V.
  Code 512 reads back about 1014 mV.
- Self-test with pin 29 unconnected: `python3 /root/tests/dac-selftest.py`.

## Wi-Fi and Bluetooth

The M0 core can run standalone Wi-Fi, standalone Bluetooth, or the shared
coexistence firmware. The `radio` command (also named `m0-radio`) selects
the firmware.

```sh
radio status
radio coex                   # coex0 and hci0
radio wifi                   # standalone wlan0
radio bt                     # standalone hci0
radio off
radio default coex           # select coexistence at the next boot
radio bt-for 60 COMMAND      # run standalone Bluetooth, then restore the previous mode
```

Coexistence exposes 2.4 GHz Wi-Fi through cfg80211 and a dual-mode
Bluetooth controller through BlueZ. With the shared firmware installed,
`radio coex` boots M0, starts and powers BlueZ, and brings up `coex0`. Place an open,
WPA2-Personal, or WPA3-Personal network in `/etc/wpa-coex.conf` to start
`wpa_supplicant` automatically. WPA2 uses `key_mgmt=WPA-PSK`. WPA3 uses
`key_mgmt=SAE`, `sae_password="…"`, and `ieee80211w=2` to require
Protected Management Frames. Both use `proto=RSN`, `pairwise=CCMP`, and
`group=CCMP`. Set `sae_pwe=0` outside the network block to select
hunting-and-pecking. The WPA3 access point must support that SAE method
and group 19. Use the usual DHCP client or static IP configuration on
`coex0`. Use `iw dev coex0 scan`,
`iw dev coex0 link`, and `bluetoothctl show` to inspect the two radios.

Coexistence scans use the firmware's channel plan. Scan results include
the SSID and the original security information elements.

With the matching AP-enabled firmware and Linux module, `hostapd` can
run an open AP on `coex0` using the `nl80211` backend. Start it when
`wpa_supplicant` is no longer using `coex0`. Use a visible SSID and a
20 MHz 2.4 GHz channel. The AP supports open authentication.

```ini
interface=coex0
driver=nl80211
ssid=Ox64-AP
hw_mode=g
channel=6
auth_algs=1
```

Run `hostapd /path/to/hostapd.conf`, assign an IP address to `coex0`,
and use `iw dev coex0 station dump` to see associated clients.

Bluetooth Classic supports discovery and ACL data on the shared firmware.
The controller reports no SCO buffer, so SCO voice audio is unavailable.

The default mode is `wifi`. Its Wi-Fi configuration is
`/etc/wpa-sae.conf`. Switching away from a Wi-Fi mode can drop SSH, so
use `radio bt-for` for temporary standalone Bluetooth over SSH.

```sh
radio bt-for 30 sh -c 'bluetoothctl --timeout 15 scan on; bluetoothctl devices'
```

The switch log is `/var/log/m0-radio.log`. Output from `bt-for` goes
to `/var/log/m0-radio-bt.log`.

## Other

- **RTC:** `/dev/rtc0`. The counter keeps time across reboots but not
  across power loss. Use `hwclock -w` after the clock is set (NTP does it
  when the network is up). Wake from suspend: `rtcwake -m freeze -s 10`.
- **Watchdog:** `/dev/watchdog`, for example `watchdog -T 15 -t 2 /dev/watchdog`.
  A hang then resets the board after 15 s.
- **Swap:** 1 GB on `mmcblk0p1`, compressed by zswap on the LZ4 engine
  (`S03zswap-lz4d`).
- **Camera, video codecs, NPU:** `/dev/video*`, `/dev/media0`,
  `/dev/accel/accel0`.
