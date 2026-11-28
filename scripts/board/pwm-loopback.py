#!/usr/bin/env python3
# PWM loopback test: drive a PWM channel on one pin and measure it on another,
# bridged, pin through GPIO edge events (uAPI v2, timestamps in ns).
#   python3 pwm-loopback.py [pwm_gpio] [in_gpio]
# Default: PWM out on GPIO30 (header pin 25, PWM0 channel 3 positive),
# measured on GPIO29 (header pin 21), the bridge used by the SPI loopback.
# Unbind the SPI driver first. The pin is muxed to PWM with devmem, and
# set back to a plain GPIO afterwards. Exit status 1 if a setting is off by
# more than the tolerance.
import fcntl, os, select, struct, subprocess, sys, time

PWM_GPIO = int(sys.argv[1]) if len(sys.argv) > 1 else 30
IN = int(sys.argv[2]) if len(sys.argv) > 2 else 29
CH = (PWM_GPIO % 8) // 2             # BL808: pin % 8 -> channel*2 (+1 = negative)
assert PWM_GPIO % 2 == 0, 'use the positive output of a channel'
CFG = 0x200008C4 + 4 * PWM_GPIO      # GPIO_CFGn
PWMCHIP = '/sys/class/pwm/pwmchip0'
FUNC_PWM0 = 16

def _iowr(nr, size):
    return (3 << 30) | (size << 16) | (0xB4 << 8) | nr
GET_LINE = _iowr(0x07, 592)
F_INPUT, F_RISING, F_FALLING = 1 << 2, 1 << 4, 1 << 5

def request_edges(chip_fd, line):
    offsets = struct.pack('64I', line, *([0] * 63))
    cons = b'pwm-measure'.ljust(32, b'\0')
    flags = F_INPUT | F_RISING | F_FALLING
    config = struct.pack('QI5I', flags, 0, 0, 0, 0, 0, 0) + bytes(240)
    tail = struct.pack('II5Ii', 1, 1024, 0, 0, 0, 0, 0, 0)
    buf = bytearray(offsets + cons + config + tail)
    fcntl.ioctl(chip_fd, GET_LINE, buf)
    return struct.unpack_from('i', buf, 588)[0]

def events(fd, seconds):
    evs, end = [], time.monotonic() + seconds
    while time.monotonic() < end:
        if select.select([fd], [], [], 0.05)[0]:
            data = os.read(fd, 48 * 256)
            for i in range(0, len(data), 48):
                ts, eid, off, seq, lseq = struct.unpack_from('QIIII', data, i)
                evs.append((ts, eid, lseq))
    return evs

def devmem(addr, val=None):
    cmd = ['devmem', hex(addr), '32'] + ([hex(val)] if val is not None else [])
    out = subprocess.run(cmd, capture_output=True, text=True).stdout.strip()
    return int(out, 16) if val is None else None

def w(path, val):
    with open(path, 'w') as f:
        f.write(str(val))

pwm = f'{PWMCHIP}/pwm{CH}'
if not os.path.isdir(pwm):
    w(f'{PWMCHIP}/export', CH)
old_cfg = devmem(CFG)
devmem(CFG, (old_cfg & ~(0x1F << 8)) | (FUNC_PWM0 << 8))
print(f'PWM0 channel {CH} on GPIO{PWM_GPIO} (cfg {old_cfg:#010x} -> {devmem(CFG):#010x}), '
      f'measured on GPIO{IN}')

chip = os.open('/dev/gpiochip0', os.O_RDWR)
fd = request_edges(chip, IN)
ok = True
# (frequency Hz, duty %): the edge-event path tops out around 2-3 k events/s
# pulses shorter than ~200 us merge into one interrupt (latency ~100 us)
for hz, duty in ((50, 50), (100, 25), (200, 10), (500, 75), (1000, 50), (1000, 75)):
    period = round(1e9 / hz)
    w(f'{pwm}/enable', 0)
    w(f'{pwm}/duty_cycle', 0)
    w(f'{pwm}/period', period)
    w(f'{pwm}/duty_cycle', period * duty // 100)
    w(f'{pwm}/enable', 1)
    time.sleep(0.1)
    events(fd, 0.05)                         # drop the settling edges
    evs = events(fd, max(0.5, 40 / hz))
    lost = (evs[-1][2] - evs[0][2] + 1 - len(evs)) if evs else 0
    rises = [e[0] for e in evs if e[1] == 1]
    # high time: each rising edge to the next falling edge
    highs, periods = [], []
    for a, b in zip(evs, evs[1:]):
        if a[1] == 1 and b[1] == 2:
            highs.append(b[0] - a[0])
    periods = [b - a for a, b in zip(rises, rises[1:])]
    if len(periods) < 5:
        print(f'{hz:5d} Hz {duty:3d} %: only {len(evs)} edges, FAIL')
        ok = False
        continue
    p = sorted(periods)[len(periods) // 2]
    h = sorted(highs)[len(highs) // 2]
    f_meas, d_meas = 1e9 / p, 100 * h / p
    jitter = (max(periods) - min(periods)) / 1e3
    good = abs(f_meas - hz) / hz < 0.02 and abs(d_meas - duty) < 3 and lost == 0
    print(f'{hz:5d} Hz {duty:3d} %: measured {f_meas:8.2f} Hz {d_meas:5.1f} % '
          f'({len(periods)} periods, timestamp jitter {jitter:.0f} us, lost {lost}) '
          f'{"MATCH" if good else "MISMATCH"}')
    ok &= good

w(f'{pwm}/enable', 0)
os.close(fd)
os.close(chip)
devmem(CFG, old_cfg)
w(f'{PWMCHIP}/unexport', CH)
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
