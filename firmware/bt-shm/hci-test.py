#!/usr/bin/env python3
"""
Smoke test for the Linux btbflb driver without BlueZ userspace (the board
has none, and its Python lacks socket.AF_BLUETOOTH): raw HCI sockets via
ctypes.

  hci-test.py [hciN] [--scan SECONDS]

1. HCIDEVUP: the kernel runs its own controller init sequence through the
   driver; report the result, BD_ADDR and stats from HCIGETDEVINFO.
2. HCIDEVDOWN, then the exclusive user channel: HCI_Reset,
   Read_Local_Version, and optionally an LE scan that lists advertisers.
"""
import ctypes
import errno
import os
import select
import struct
import sys
import threading
import time

AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI = 31, 3, 1
HCI_CHANNEL_RAW, HCI_CHANNEL_USER, HCI_CHANNEL_MONITOR = 0, 1, 2
HCI_DEV_NONE = 0xFFFF
HCIDEVUP, HCIDEVDOWN, HCIGETDEVINFO = 0x400448C9, 0x400448CA, 0x800448D3

libc = ctypes.CDLL(None, use_errno=True)


def check(ret):
    if ret < 0:
        e = ctypes.get_errno()
        raise OSError(e, os.strerror(e))
    return ret


def hci_socket(dev=None, channel=HCI_CHANNEL_RAW):
    fd = check(libc.socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI))
    if dev is not None:
        addr = struct.pack("<HHH", AF_BLUETOOTH, dev, channel)
        check(libc.bind(fd, addr, len(addr)))
    return fd


def dev_info(fd, dev):
    buf = ctypes.create_string_buffer(struct.pack("<H", dev) + b"\0" * 90)
    check(libc.ioctl(fd, HCIGETDEVINFO, buf))
    raw = buf.raw
    name = raw[2:10].split(b"\0")[0].decode()
    bdaddr = ":".join(f"{b:02x}" for b in reversed(raw[10:16]))
    flags, typ = struct.unpack_from("<IB", raw, 16)
    acl_mtu, acl_pkts, sco_mtu, sco_pkts = struct.unpack_from("<4H", raw, 44)
    stats = struct.unpack_from("<10I", raw, 52)
    return dict(name=name, bdaddr=bdaddr, flags=flags, type=typ,
                acl_mtu=acl_mtu, acl_pkts=acl_pkts,
                stats=dict(zip(("err_rx", "err_tx", "cmd_tx", "evt_rx",
                                "acl_tx", "acl_rx", "sco_tx", "sco_rx",
                                "byte_rx", "byte_tx"), stats)))


def cmd(fd, ogf, ocf, params=b"", timeout=2.0):
    """Send a command on the user channel, return the Command Complete
    return parameters (or Command Status as ('status', st))."""
    opcode = (ogf << 10) | ocf
    os.write(fd, struct.pack("<BHB", 1, opcode, len(params)) + params)
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        r, _, _ = select.select([fd], [], [], end - time.monotonic())
        if not r:
            break
        pkt = os.read(fd, 1100)
        if pkt[0] != 4:
            continue
        evt, plen = pkt[1], pkt[2]
        if evt == 0x0E and struct.unpack_from("<H", pkt, 4)[0] == opcode:
            return pkt[6:3 + plen]
        if evt == 0x0F and struct.unpack_from("<H", pkt, 5)[0] == opcode:
            return ("status", pkt[3])
    raise TimeoutError(f"no reply to opcode {opcode:#06x}")


def le_scan(fd, seconds):
    cmd(fd, 0x03, 0x0001, struct.pack("<Q", 0x3FFFFFFFFFFFFFFF))  # evt mask
    cmd(fd, 0x08, 0x0001, struct.pack("<Q", 0x1F))          # LE evt mask
    st = cmd(fd, 0x08, 0x000B, struct.pack("<BHHBB", 1, 0x10, 0x10, 0, 0))
    if st[0]:
        sys.exit(f"LE_Set_Scan_Parameters failed: {st[0]:#x}")
    st = cmd(fd, 0x08, 0x000C, bytes([1, 0]))
    if st[0]:
        sys.exit(f"LE_Set_Scan_Enable failed: {st[0]:#x}")
    seen, reports = {}, 0
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        r, _, _ = select.select([fd], [], [], end - time.monotonic())
        if not r:
            break
        pkt = os.read(fd, 1100)
        if pkt[0] != 4 or pkt[1] != 0x3E or pkt[3] != 0x02:
            continue
        n, off = pkt[4], 5
        for _ in range(n):
            atype, addr, dlen = pkt[off + 1], pkt[off + 2:off + 8], pkt[off + 8]
            rssi = struct.unpack_from("<b", pkt, off + 9 + dlen)[0]
            a = ":".join(f"{b:02x}" for b in reversed(addr))
            seen[a] = max(seen.get(a, -128), rssi)
            reports += 1
            off += 10 + dlen
    cmd(fd, 0x08, 0x000C, bytes([0, 0]))
    print(f"LE scan {seconds} s: {reports} reports, {len(seen)} devices")
    for a, rssi in sorted(seen.items(), key=lambda x: -x[1]):
        print(f"  {a}  {rssi} dBm")


MON_OPS = {0: "new", 1: "del", 2: "cmd", 3: "evt", 4: "acl-tx", 5: "acl-rx",
           6: "sco-tx", 7: "sco-rx", 8: "open", 9: "close"}


def monitor(fd, stop):
    """Print the kernel's HCI traffic (like btmon) until stop is set."""
    while not stop.is_set():
        r, _, _ = select.select([fd], [], [], 0.2)
        if not r:
            continue
        pkt = os.read(fd, 1100)
        op, idx, ln = struct.unpack_from("<HHH", pkt)
        d = pkt[6:6 + ln]
        if op == 2:
            print(f"  > cmd {struct.unpack_from('<H', d)[0]:#06x} "
                  f"{d[3:].hex()[:40]}")
        elif op == 3:
            if d[0] == 0x0E:
                print(f"  < cmd-complete {struct.unpack_from('<H', d, 3)[0]:#06x}"
                      f" status {d[5]:#04x} {d[6:].hex()[:40]}")
            elif d[0] == 0x0F:
                print(f"  < cmd-status {struct.unpack_from('<H', d, 4)[0]:#06x}"
                      f" status {d[2]:#04x}")
            else:
                print(f"  < evt {d[0]:#04x} {d[2:].hex()[:40]}")
        elif op in MON_OPS and op > 3:
            print(f"  {MON_OPS[op]} hci{idx} {d.hex()[:40]}")


def main():
    args = sys.argv[1:]
    dev, scan = 0, 0
    if args and args[0].startswith("hci"):
        dev = int(args.pop(0)[3:])
    if args[:1] == ["--scan"]:
        scan = int(args[1])

    ctl = hci_socket()
    mon = hci_socket(HCI_DEV_NONE, HCI_CHANNEL_MONITOR)
    stop = threading.Event()
    th = threading.Thread(target=monitor, args=(mon, stop))
    th.start()
    t = time.monotonic()
    try:
        check(libc.ioctl(ctl, HCIDEVUP, dev))
        print(f"hci{dev} up in {time.monotonic() - t:.2f} s")
    except OSError as e:
        if e.errno != errno.EALREADY:
            print(f"HCIDEVUP: {e}")
    time.sleep(0.5)
    stop.set()
    th.join()
    os.close(mon)
    info = dev_info(ctl, dev)
    print(f"  {info['name']} {info['bdaddr']} flags {info['flags']:#x} "
          f"acl {info['acl_mtu']}x{info['acl_pkts']}")
    print(f"  stats {info['stats']}")
    try:
        check(libc.ioctl(ctl, HCIDEVDOWN, dev))
    except OSError as e:
        print(f"HCIDEVDOWN: {e}")

    fd = hci_socket(dev, HCI_CHANNEL_USER)
    st = cmd(fd, 0x03, 0x0003)
    print(f"HCI_Reset status {st[0]:#x}")
    v = cmd(fd, 0x04, 0x0001)
    hci, hrev, lmp, manuf, lsub = struct.unpack_from("<BHBHH", v, 1)
    print(f"version HCI {hci} rev {hrev:#x} LMP {lmp} sub {lsub:#x} "
          f"manufacturer {manuf:#x}")
    a = cmd(fd, 0x04, 0x0009)
    print("BD_ADDR " + ":".join(f"{b:02x}" for b in reversed(a[1:7])))
    if scan:
        le_scan(fd, scan)
    os.close(fd)
    os.close(ctl)


if __name__ == "__main__":
    main()
