# Ox64 Bluetooth controller on M0 (step 1: HCI over UART0)

BL808's BT/BLE controller is a closed blob for the M0 (E907) core
(`libbl606p_btblecontroller_prebuild.a`, from Pine64's
pinevoice_smartspeaker_sdk, packaged in Zephyr's hal_bouffalolab). The Wi-Fi
firmware Linux loads today (`bl808-m0-fh.bin`) has no BT in it, so this is a
separate M0 image: Zephyr's `samples/bluetooth/hci_uart` with the on-chip
controller (Zephyr PR #112946), built for the m1s_dock board plus
`ox64-m0-coproc.overlay/.conf`.

Linux starts it like the Wi-Fi firmware: halt M0, copy into the reserved
PSRAM window 0x53F00000, set the M0 reset vector, release. The Zephyr patch in
`patches/zephyr/` (CONFIG_SOC_BL808_M0_COPROC) keeps the image from touching
anything Linux owns (D0/LP cores, PLLs/root clock, PSRAM/TZC, MM domain, HBN,
eFuse reload); the overlay disables every peripheral except UART0.

Wi-Fi and this image are mutually exclusive (both are M0 firmware).

## Build

    ./ox64 run scripts/bt-fw.sh          # setup + build -> out/bt-fw/

## Test

HCI H4 runs on M0 UART0 = GPIO14/15 = Ox64 header pins 1/2 = the Pico
bridge's /dev/ttyACM0, 115200 8N1, no flow control.

On the board (as root; Wi-Fi goes away, use the serial console):

    rmmod bflb_wifi
    python3 m0-load.py bt-hci.bin

On the PC:

    firmware/bt-hci/hci-probe.py /dev/ttyACM0 115200 --scan 10
    sudo btattach -B /dev/ttyACM0 -P h4 -S 115200   # then bluetoothctl

Board-tested 2026-11-30: HCI_Reset OK, HCI/LMP 12 (5.3), BD_ADDR = Wi-Fi MAC
+ 1, LE scan sees advertisers.

Pitfalls found on the way:

- The boot ROM leaves UART_SWAP_SET set for GPIO12-23, so GPIO14/15 are UART
  signals 8/9, not 2/3. Zephyr's pinctrl ignored that (patch 0002).
- The M0 reset bit (GLB_SWRST_CFG2 bit 1) restarts M0 on a change, not on a
  level; m0-load.py pulses it both ways.
- /dev/mem on the C906 is cacheable: m0-load.py evicts D0's L1D after the
  copy, otherwise the image tail never reaches PSRAM.
- Wi-Fi goes back with a power cycle; `modprobe bflb_wifi` after this image
  hung the board once.

`debug-console.{conf,overlay}` put a Zephyr console on UART0 instead of HCI
(for hello_world and the like).
