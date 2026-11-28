#!/usr/bin/env python3
# GPIO loopback test over the GPIO character device (uAPI v2), no libgpiod
# bindings needed. Bridge two header pins, then:
#   python3 gpio-loopback.py [out_line] [in_line] [chip]
# Default: out GPIO30 (header pin 25), in GPIO29 (header pin 21), the same
# bridge as the SPI loopback. Unbind the SPI driver first so the pins are free.
# Exit status 1 on any mismatch or lost edge.
import fcntl, os, random, select, struct, sys, time

OUT = int(sys.argv[1]) if len(sys.argv) > 1 else 30
IN = int(sys.argv[2]) if len(sys.argv) > 2 else 29
CHIP = sys.argv[3] if len(sys.argv) > 3 else '/dev/gpiochip0'

def _iowr(nr, size):
    return (3 << 30) | (size << 16) | (0xB4 << 8) | nr

REQ_SIZE = 592                       # struct gpio_v2_line_request
GET_LINE = _iowr(0x07, REQ_SIZE)
GET_VALUES = _iowr(0x0E, 16)
SET_VALUES = _iowr(0x0F, 16)
F_INPUT, F_OUTPUT = 1 << 2, 1 << 3
F_RISING, F_FALLING = 1 << 4, 1 << 5
EV_SIZE = 48                         # struct gpio_v2_line_event

def request(chip_fd, line, flags, consumer, ev_buf=0):
    offsets = struct.pack('64I', line, *([0] * 63))
    cons = consumer.encode().ljust(32, b'\0')
    config = struct.pack('QI5I', flags, 0, 0, 0, 0, 0, 0) + bytes(240)
    tail = struct.pack('II5Ii', 1, ev_buf, 0, 0, 0, 0, 0, 0)
    buf = bytearray(offsets + cons + config + tail)
    assert len(buf) == REQ_SIZE
    fcntl.ioctl(chip_fd, GET_LINE, buf)
    return struct.unpack_from('i', buf, REQ_SIZE - 4)[0]

def set_val(fd, v):
    fcntl.ioctl(fd, SET_VALUES, struct.pack('QQ', v & 1, 1))

def get_val(fd):
    buf = bytearray(struct.pack('QQ', 0, 1))
    fcntl.ioctl(fd, GET_VALUES, buf)
    return struct.unpack('QQ', buf)[0] & 1

def drain(fd):
    """Read all queued edge events; returns a list of (ts_ns, id, line_seqno)."""
    evs = []
    while select.select([fd], [], [], 0)[0]:
        data = os.read(fd, EV_SIZE * 64)
        for i in range(0, len(data), EV_SIZE):
            ts, eid, off, seq, lseq = struct.unpack_from('QIIII', data, i)
            evs.append((ts, eid, lseq))
    return evs

ok = True
chip = os.open(CHIP, os.O_RDWR)
out_fd = request(chip, OUT, F_OUTPUT, 'loop-out')
in_fd = request(chip, IN, F_INPUT, 'loop-in')
print(f'out GPIO{OUT} -> in GPIO{IN} on {CHIP}')

# 1. static levels
bad = 0
for _ in range(200):
    v = random.getrandbits(1)
    set_val(out_fd, v)
    if get_val(in_fd) != v:
        bad += 1
print(f'LEVELS  200 random writes, read back: {"MATCH" if not bad else "MISMATCH"} bad={bad}')
ok &= not bad

# 2. output toggle rate (ioctl round trips from Python)
N = 20000
t = time.perf_counter()
for i in range(N):
    set_val(out_fd, i)
dt = time.perf_counter() - t
print(f'OUTPUT  {N} toggles in {dt*1e3:.0f} ms = {N/dt/1e3:.1f} k toggles/s ({N/dt/2e3:.1f} kHz square wave)')

# 3. edge interrupts: every toggle must arrive as one event, none lost
os.close(in_fd)
set_val(out_fd, 0)
in_fd = request(chip, IN, F_INPUT | F_RISING | F_FALLING, 'loop-irq', ev_buf=1024)
time.sleep(0.05)
drain(in_fd)
for n, pace in ((200, 0.001), (1000, 0), (5000, 0)):
    first = None
    evs = []
    t = time.perf_counter()
    for i in range(1, n + 1):
        set_val(out_fd, i)
        if pace:
            time.sleep(pace)
        if i % 256 == 0:
            evs += drain(in_fd)
    dt = time.perf_counter() - t
    time.sleep(0.05)
    evs += drain(in_fd)
    rising = sum(1 for e in evs if e[1] == 1)
    seqs = [e[2] for e in evs]
    lost = (seqs[-1] - seqs[0] + 1 - len(seqs)) if seqs else n
    good = len(evs) == n and lost == 0 and abs(2 * rising - n) <= 1
    span = (evs[-1][0] - evs[0][0]) / 1e9 if len(evs) > 1 else 0
    rate = (len(evs) - 1) / span / 1e3 if span else 0
    print(f'EDGES   {n:5d} toggles{" paced 1 ms" if pace else " full speed"}: '
          f'{len(evs)} events ({rising} rising), lost={lost}, '
          f'{rate:.1f} k events/s: {"MATCH" if good else "MISMATCH"}')
    ok &= good
    set_val(out_fd, 0)
    time.sleep(0.02)
    drain(in_fd)

os.close(in_fd)
os.close(out_fd)
os.close(chip)
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
