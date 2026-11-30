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
import subprocess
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


class Regs:
    """MMIO registers need single 32-bit accesses; a Python mmap copy may
    split them into byte stores, which these registers drop. Use devmem."""

    def __init__(self, base):
        self.base = base

    def rd(self, reg):
        out = subprocess.check_output(["devmem", hex(self.base + reg), "32"])
        return int(out, 16)

    def wr(self, reg, val, check=True):
        subprocess.check_call(["devmem", hex(self.base + reg), "32",
                               hex(val & 0xFFFFFFFF)])
        if check and self.rd(reg) != val & 0xFFFFFFFF:
            sys.exit(f"write {self.base + reg:#x} = {val:#x} did not stick")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    img = open(sys.argv[1], "rb").read()
    if not img or len(img) > FW_MAX:
        sys.exit(f"image is {len(img)} bytes, window holds {FW_MAX}")
    if os.path.isdir("/sys/module/bflb_wifi"):
        sys.exit("bflb_wifi is loaded and owns M0: rmmod bflb_wifi first")

    fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
    pds = Regs(PDS_BASE)
    glb = Regs(GLB_BASE)

    # halt: clock off, then reset
    pds.wr(PDS_CPU_CORE_CFG1, pds.rd(PDS_CPU_CORE_CFG1) & ~(1 << 8))
    time.sleep(0.001)
    glb.wr(GLB_SWRST_CFG2, glb.rd(GLB_SWRST_CFG2) | (1 << 1), check=False)

    # copy word by word through an uncached mapping, then verify
    img += b"\0" * (-len(img) % 4)
    fw = Mem(fd, FW_ADDR, len(img))
    words = struct.unpack(f"<{len(img) // 4}I", img)
    for i, w in enumerate(words):
        fw.wr(i * 4, w)
    bad = sum(1 for i, w in enumerate(words) if fw.rd(i * 4) != w)
    if bad:
        sys.exit(f"verify failed: {bad} words differ, M0 left halted")

    # The C906 may map /dev/mem cacheable (no svpbmt), so the last ~64 KiB
    # written can still sit in D0's write-back L1D where M0 cannot see it.
    # Evict by dirtying 1 MiB of ordinary memory (L1D is 64 KiB).
    junk = bytearray(1 << 20)
    for i in range(0, len(junk), 64):
        junk[i] = 1
    del junk

    # release: reset vector, clock on, then a 0 -> 1 edge on the CPU reset
    # bit (M0 restarts on the rising edge; the bit then stays 1 while it
    # runs), as drivers/firmware/bflb-m0-fw.c does.
    boot_vec = pds.rd(PDS_CPU_CORE_CFG14)
    pds.wr(PDS_CPU_CORE_CFG14, FW_ADDR)
    pds.wr(PDS_CPU_CORE_CFG1, pds.rd(PDS_CPU_CORE_CFG1) | (1 << 8))
    time.sleep(0.001)
    v = glb.rd(GLB_SWRST_CFG2)
    glb.wr(GLB_SWRST_CFG2, v & ~(1 << 1), check=False)
    glb.wr(GLB_SWRST_CFG2, v | (1 << 1), check=False)

    # M0 fetched its first instruction; put the boot vector back, or a
    # later reboot restarts M0 into this image instead of the boot ROM
    # loader and the board never comes back.
    time.sleep(0.001)
    if boot_vec != FW_ADDR:
        pds.wr(PDS_CPU_CORE_CFG14, boot_vec)

    print(f"M0 started at {FW_ADDR:#x} ({len(img)} bytes)")


if __name__ == "__main__":
    main()
