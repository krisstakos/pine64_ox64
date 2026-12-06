# Ox64 Wi-Fi and BLE firmware prototype

This M0 image runs the Zephyr Wi-Fi and BLE stacks with the BL808 radio
libraries. Its UART0 shell provides the test interface. Use a disposable
test network and credentials because the prototype uses Zephyr's test random
generator.

## Build

From the primary Ox64 checkout, with the environment topic at
`src/radio-coex-env`, run the existing Bluetooth firmware setup first if
the Zephyr workspace is missing. Then build the prototype.

```sh
./ox64 run bash /work/src/radio-coex-env/scripts/radio-coex-fw.sh setup
./ox64 run bash /work/src/radio-coex-env/scripts/radio-coex-fw.sh build
```

The build produces `out/radio-coex/bl808-m0-coex.bin` and its ELF. The
image starts at `0x53f00000`, and its heap occupies the last 48 KiB of the
1 MiB Linux reservation. The Wi-Fi MAC buffers remain at `0x2203b000`.

## Board test

Keep the Linux D0 serial console available for recovery. Copy the binary and
`firmware/bt-hci/m0-load.py` to the board's `/tmp` while the stock network is
up. Through the Linux serial console, stop the stock radio driver and start
the prototype. Redirect `radio off` output so it returns to the serial shell.

```sh
radio off >/tmp/radio-coex-switch.log 2>&1
radio status
# Verify the status is off before loading the image.
python3 /tmp/m0-load.py /tmp/bl808-m0-coex.bin
```

UART0 on GPIO14/15 provides the M0 shell at 115200 baud. Run `wifi scan`
and `bt init sync`, then run `bt scan on` and confirm both scanners report
results in the same boot. For a coexistence test, associate to the test AP
with `wifi connect`, verify the DHCP address with `net iface`, and send
repeated `net ping` traffic before and during BLE scanning. Repeat with an
active BLE connection and compare packet loss and BLE disconnects. Reboot
Linux to restore the stock radio firmware.
