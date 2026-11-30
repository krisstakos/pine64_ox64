#!/usr/bin/env python3
"""
Talk raw H4 HCI to the Ox64 M0 controller over a serial port (no root, no
BlueZ): HCI_Reset, Read_Local_Version_Information, Read_BD_ADDR, and
optionally a short LE scan that prints advertisers.

  hci-probe.py /dev/ttyACM0 [baud] [--scan SECONDS]
"""
import os
import select
import struct
import sys
import termios
import time


def open_port(path, baud):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
    attr = termios.tcgetattr(fd)
    speed = getattr(termios, f"B{baud}")
    attr[0] = 0                                   # iflag
    attr[1] = 0                                   # oflag
    attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attr[3] = 0                                   # lflag
    attr[4] = attr[5] = speed
    attr[6][termios.VMIN] = 0
    attr[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attr)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


class H4:
    def __init__(self, fd):
        self.fd = fd
        self.buf = b""

    def _fill(self, timeout):
        r, _, _ = select.select([self.fd], [], [], timeout)
        if r:
            self.buf += os.read(self.fd, 4096)
            return True
        return False

    def event(self, timeout=2.0):
        """Return (evt_code, params) of the next HCI event, skipping junk."""
        end = time.monotonic() + timeout
        while True:
            while self.buf and self.buf[0] != 0x04:
                self.buf = self.buf[1:]
            if len(self.buf) >= 3 and len(self.buf) >= 3 + self.buf[2]:
                code, plen = self.buf[1], self.buf[2]
                params = self.buf[3:3 + plen]
                self.buf = self.buf[3 + plen:]
                return code, params
            left = end - time.monotonic()
            if left <= 0 or not self._fill(left):
                return None

    def cmd(self, ogf, ocf, params=b"", timeout=2.0):
        op = (ogf << 10) | ocf
        os.write(self.fd, struct.pack("<BHB", 1, op, len(params)) + params)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            ev = self.event(end - time.monotonic())
            if ev is None:
                break
            code, p = ev
            if code == 0x0E and struct.unpack_from("<H", p, 1)[0] == op:
                return p[3:]                      # status + return params
            if code == 0x0F and struct.unpack_from("<H", p, 2)[0] == op:
                return p[:1]
        raise TimeoutError(f"no completion for opcode {op:#06x}")


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args:
        sys.exit(__doc__)
    scan = 0.0
    if "--scan" in sys.argv:
        scan = float(sys.argv[sys.argv.index("--scan") + 1])
        args = [a for a in args if a != sys.argv[sys.argv.index("--scan") + 1]]
    baud = int(args[1]) if len(args) > 1 else 115200
    h = H4(open_port(args[0], baud))

    st = h.cmd(0x03, 0x0003)                      # HCI_Reset
    print(f"HCI_Reset status {st[0]:#04x}")
    p = h.cmd(0x04, 0x0001)                       # Read_Local_Version
    st, hv, hrev, lv, manu, lsub = struct.unpack_from("<BBHBHH", p)
    print(f"version: status {st:#04x} HCI {hv} rev {hrev:#06x} "
          f"LMP {lv} manufacturer {manu:#06x} subver {lsub:#06x}")
    p = h.cmd(0x04, 0x0009)                       # Read_BD_ADDR
    print("bd_addr:", ":".join(f"{b:02x}" for b in reversed(p[1:7])))
    p = h.cmd(0x04, 0x0003)                       # Read_Local_Supported_Features
    print("features:", p[1:9].hex())

    if scan:
        h.cmd(0x03, 0x0001, bytes.fromhex("ffffffffffff3f20"))  # event mask
        h.cmd(0x08, 0x0001, bytes.fromhex("ffffffffffffffff"))  # LE event mask
        # passive scan, 10 ms interval/window, public address, accept all
        h.cmd(0x08, 0x000B, bytes.fromhex("0010001000" "0000"))
        h.cmd(0x08, 0x000C, bytes([1, 0]))
        seen = {}
        end = time.monotonic() + scan
        while time.monotonic() < end:
            ev = h.event(end - time.monotonic())
            if ev and ev[0] == 0x3E and ev[1][0] == 0x02:
                p = ev[1]
                addr = ":".join(f"{b:02x}" for b in reversed(p[4:10]))
                dlen = p[10]
                rssi = struct.unpack_from("<b", p, 11 + dlen)[0]
                seen[addr] = rssi
        h.cmd(0x08, 0x000C, bytes([0, 0]))
        print(f"LE scan {scan:.0f} s: {len(seen)} advertisers")
        for a, r in sorted(seen.items(), key=lambda x: -x[1]):
            print(f"  {a} {r} dBm")


if __name__ == "__main__":
    main()
