#!/usr/bin/env python3
# SPI loopback test for the Ox64, run ON THE BOARD (the Buildroot rootfs has
# python3 but no spidev_test).
#
# Needs MOSI bridged to MISO (header pin 25 to pin 21) and a spidev on SPI1
# (see TESTING.md, SPI notes). Does full-duplex transfers through the spidev
# ioctl and checks that RX equals TX. SPI1 and DMA2 interrupt counts show
# which path handled the transfer.
#
# Usage: python3 spi-loopback.py [/dev/spidevB.C]   (exit status 1 on mismatch)
import ctypes
import fcntl
import os
import struct
import sys
import time

# _IOW('k', 0, struct spi_ioc_transfer[1]); the struct is 32 bytes
SPI_IOC_MESSAGE_1 = 0x40206B00

dev = sys.argv[1] if len(sys.argv) > 1 else '/dev/spidev0.0'
fd = os.open(dev, os.O_RDWR)


def xfer(data, speed):
    n = len(data)
    tx = ctypes.create_string_buffer(bytes(data), n)
    rx = ctypes.create_string_buffer(n)
    # tx_buf, rx_buf, len, speed_hz, delay_usecs, bits_per_word, cs_change,
    # tx_nbits, rx_nbits, word_delay_usecs, pad
    t = struct.pack('<QQIIHBBBBBB', ctypes.addressof(tx), ctypes.addressof(rx),
                    n, speed, 0, 8, 0, 0, 0, 0, 0)
    fcntl.ioctl(fd, SPI_IOC_MESSAGE_1, t)
    return rx.raw[:n]


def irqs(device):
    with open('/proc/interrupts') as f:
        return sum(int(line.split()[1]) for line in f if device in line)


failed = False

msg = b'hello ox64 spi'
r = xfer(msg, 1000000)
ok = r == msg
failed |= not ok
print('SHORT  tx=%r rx=%r %s' % (msg, r, 'MATCH' if ok else 'MISMATCH'))

# 4096 bytes is spidev's default bufsiz
for n, speed in [(1, 1000000), (63, 1000000), (64, 1000000),
                 (65, 1000000), (4065, 1000000), (4096, 1000000),
                 (4096, 4000000), (4096, 10000000), (4096, 20000000)]:
    data = os.urandom(n)
    spi_before = irqs('30008000.spi')
    dma_before = irqs('30001000.dma-controller')
    t0 = time.time()
    try:
        r = xfer(data, speed)
    except OSError as e:
        failed = True
        print('LEN %5d @ %8d Hz: ERROR %s' % (n, speed, e))
        continue
    ms = (time.time() - t0) * 1000
    bad = sum(a != b for a, b in zip(data, r))
    failed |= bad != 0
    print('LEN %5d @ %8d Hz: %s bad=%d SPI irqs=+%d DMA2 irqs=+%d %.1f ms'
          % (n, speed, 'MATCH' if bad == 0 else 'MISMATCH', bad,
             irqs('30008000.spi') - spi_before,
             irqs('30001000.dma-controller') - dma_before, ms))

print('FAIL' if failed else 'PASS')
sys.exit(1 if failed else 0)
