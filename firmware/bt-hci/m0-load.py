#!/usr/bin/env python3
"""
Start an M0 image on the Ox64 from Linux, the way drivers/firmware/bflb-m0-fw.c
does it for the Wi-Fi firmware: halt M0, copy the image into the reserved
PSRAM window (m0_psram_reserved, 0x53F00000, 1 MiB), point the M0 reset
vector at it and release M0.

Runs on the board as root:  m0-load.py bt-hci.bin
Refuses while bflb_wifi is loaded (it owns M0 and the same window).
"""
import mmap
import os
import struct
import sys
import time

FW_ADDR = 0x53F00000
FW_MAX = 0x100000

PDS_BASE = 0x2000E000
PDS_CPU_CORE_CFG1 = 0x114     # bit 8: M0 (MCU1) clock enable
PDS_CPU_CORE_CFG14 = 0x148    # M0 reset vector
GLB_BASE = 0x20000000
GLB_SWRST_CFG2 = 0x548        # bit 1: CPU reset

PAGE = mmap.PAGESIZE


class Mem:
    def __init__(self, fd, base, size):
        self.off = base & (PAGE - 1)
        self.m = mmap.mmap(fd, (self.off + size + PAGE - 1) & ~(PAGE - 1),
                           mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE,
                           offset=base - self.off)

    def rd(self, reg):
        return struct.unpack_from("<I", self.m, self.off + reg)[0]

    def wr(self, reg, val):
        struct.pack_into("<I", self.m, self.off + reg, val & 0xFFFFFFFF)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    img = open(sys.argv[1], "rb").read()
    if not img or len(img) > FW_MAX:
        sys.exit(f"image is {len(img)} bytes, window holds {FW_MAX}")
    if os.path.isdir("/sys/module/bflb_wifi"):
        sys.exit("bflb_wifi is loaded and owns M0: rmmod bflb_wifi first")

    fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
    pds = Mem(fd, PDS_BASE, 0x200)
    glb = Mem(fd, GLB_BASE, 0x600)

    # halt: clock off, then reset
    pds.wr(PDS_CPU_CORE_CFG1, pds.rd(PDS_CPU_CORE_CFG1) & ~(1 << 8))
    time.sleep(0.001)
    glb.wr(GLB_SWRST_CFG2, glb.rd(GLB_SWRST_CFG2) | (1 << 1))

    # copy word by word through an uncached mapping, then verify
    img += b"\0" * (-len(img) % 4)
    fw = Mem(fd, FW_ADDR, len(img))
    words = struct.unpack(f"<{len(img) // 4}I", img)
    for i, w in enumerate(words):
        fw.wr(i * 4, w)
    bad = sum(1 for i, w in enumerate(words) if fw.rd(i * 4) != w)
    if bad:
        sys.exit(f"verify failed: {bad} words differ, M0 left halted")

    # release: reset vector, clock on, reset
    pds.wr(PDS_CPU_CORE_CFG14, FW_ADDR)
    pds.wr(PDS_CPU_CORE_CFG1, pds.rd(PDS_CPU_CORE_CFG1) | (1 << 8))
    time.sleep(0.001)
    glb.wr(GLB_SWRST_CFG2, glb.rd(GLB_SWRST_CFG2) | (1 << 1))

    print(f"M0 started at {FW_ADDR:#x} ({len(img)} bytes)")


if __name__ == "__main__":
    main()
