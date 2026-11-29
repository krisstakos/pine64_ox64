#!/usr/bin/env python3
# Buffered (DMA) GPADC test without wiring. Leave header pin 34 unconnected.
#   python3 adc-stream-test.py
# 1. Repeated multi-channel captures: the channel number in every word must
#    follow the scan order, and every run must deliver at the set rate.
# 2. Each sampling_frequency: the measured word rate must match.
# 3. A known waveform: GPIO18 (ADC9) is switched to PWM0 channel 1 with
#    devmem and driven at 100 Hz / 25 %; frequency and duty are recovered
#    from the samples. The pin is put back to analog afterwards.
# Exit status 1 on any failure.
import glob, os, struct, subprocess, sys, time

dev = next(os.path.dirname(p) for p in glob.glob('/sys/bus/iio/devices/*/name')
           if open(p).read().strip() == 'bl808-gpadc')
buf = f'{dev}/buffer0'
node = f'/dev/{os.path.basename(dev)}'

def w(path, v):
    with open(path, 'w') as f: f.write(str(v))
def r(path):
    with open(path) as f: return f.read().strip()
def devmem(addr, val=None):
    cmd = ['devmem', hex(addr), '32'] + ([hex(val)] if val is not None else [])
    out = subprocess.run(cmd, capture_output=True, text=True).stdout.strip()
    return int(out, 16) if val is None else None

def capture(chans, words_wanted, length=16384):
    """Returns (words, words/s measured from the first block to the last)."""
    w(f'{buf}/enable', 0)
    for p in glob.glob(f'{buf}/in_*_en'):
        w(p, 0)
    for c in chans:
        w(f'{buf}/in_voltage{c}_en', 1)
    w(f'{buf}/length', length)
    fd = os.open(node, os.O_RDONLY)
    w(f'{buf}/enable', 1)
    data = bytearray()
    t_start = time.monotonic()
    first = None
    while len(data) < words_wanted * 4 or first is None or len(data) == first[1]:
        data += os.read(fd, 1 << 20)
        if first is None:
            first = (time.monotonic(), len(data))
    t_end = time.monotonic()
    w(f'{buf}/enable', 0)
    os.close(fd)
    words = struct.unpack(f'<{len(data) // 4}I', data[:len(data) // 4 * 4])
    return words, (len(data) - first[1]) / 4 / (t_end - first[0]), first[0] - t_start

def order_errors(words, chans):
    return sum(1 for i, x in enumerate(words) if (x >> 21) & 0x1f != chans[i % len(chans)])

ok = True
freq0 = r(f'{dev}/sampling_frequency')

# 1. alignment and first-block latency over repeated runs (large buffer:
#    two blocks above the 64 KiB DMA segment limit)
w(f'{dev}/sampling_frequency', 9765)
fs = int(r(f'{dev}/sampling_frequency'))
chans = [3, 9, 11]
block_s = 65532 / 4 / fs
for i in range(6):
    words, rate, wait = capture(chans, 40000)
    bad = order_errors(words, chans)
    good = bad == 0 and wait < 1.5 * block_s
    print(f'run {i + 1}: {len(words)} words, first block after {wait:.2f} s '
          f'(one block {block_s:.2f} s), order errors {bad}: {"OK" if good else "BAD"}')
    ok &= good

# 2. rate at each sampling frequency
for f in r(f'{dev}/sampling_frequency_available').split():
    w(f'{dev}/sampling_frequency', f)
    words, rate, _ = capture([18], int(f) * 2, length=2048)
    good = abs(rate - int(f)) / int(f) < 0.02 and order_errors(words, [18]) == 0
    print(f'{int(f):5d} Hz: measured {rate:7.0f} words/s: {"OK" if good else "BAD"}')
    ok &= good

# 3. PWM waveform on ADC9
w(f'{dev}/sampling_frequency', 9765)
fs = int(r(f'{dev}/sampling_frequency'))
PWMCHIP, CH, CFG = '/sys/class/pwm/pwmchip0', 1, 0x200008C4 + 4 * 18
pwm = f'{PWMCHIP}/pwm{CH}'
if not os.path.isdir(pwm):
    w(f'{PWMCHIP}/export', CH)
old = devmem(CFG)
try:
    devmem(CFG, (old & ~(0x1F << 8)) | (16 << 8))      # function PWM0
    w(f'{pwm}/enable', 0); w(f'{pwm}/duty_cycle', 0)
    w(f'{pwm}/period', 10000000); w(f'{pwm}/duty_cycle', 2500000)
    w(f'{pwm}/enable', 1)
    time.sleep(0.1)
    words, _, _ = capture([9], fs * 2, length=8192)
finally:
    w(f'{pwm}/enable', 0)
    devmem(CFG, old)
    w(f'{PWMCHIP}/unexport', CH)
scale = float(r(f'{dev}/in_voltage_scale'))
mv = [(x & 0xffff) * scale for x in words]
hi = [v > 1600 for v in mv]
rises = [i for i in range(1, len(hi)) if hi[i] and not hi[i - 1]]
periods = [b - a for a, b in zip(rises, rises[1:])]
f_meas = fs / (sum(periods) / len(periods)) if periods else 0
duty = 100 * sum(hi[rises[0]:rises[-1]]) / (rises[-1] - rises[0]) if len(rises) > 1 else 0
lo_mv = sorted(mv)[len(mv) // 10]
hi_mv = sorted(mv)[len(mv) * 9 // 10]
good = abs(f_meas - 100) < 1 and abs(duty - 25) < 1.5 and lo_mv < 100 and hi_mv > 3000
print(f'PWM 100 Hz 25 % on ADC9 at {fs} Hz: measured {f_meas:.2f} Hz, {duty:.1f} % high, '
      f'levels {lo_mv:.0f} / {hi_mv:.0f} mV: {"OK" if good else "BAD"}')
ok &= good

w(f'{dev}/sampling_frequency', freq0)
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
