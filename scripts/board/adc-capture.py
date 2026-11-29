#!/usr/bin/env python3
# Buffered (DMA) GPADC capture through the IIO character device.
#   python3 adc-capture.py [seconds] [channel ...]
# Default: 2 s of ADC9 (header pin 34). Channels are the in_voltageN numbers
# (0-11, 18 = vbat). Prints the sample rate, per-channel min/mean/max in mV
# and checks that the channel number in every word follows the scan order.
# If the reader falls more than one buffer behind, the GPADC FIFO overruns and
# drops words, so the scan order slips. The words are then sorted by their
# channel number (bits 25:21) and each slip is counted; the driver's
# fifo_overruns count (from the GPADC interrupt) is shown too. LEN sets
# the buffer length in scans (default 16384, about 5 s at 3 scans of 9.77 k).
# With -o FILE it also writes the samples (mV) as CSV.
import array, glob, os, sys, time

args = sys.argv[1:]
out = None
if '-o' in args:
    i = args.index('-o'); out = args[i + 1]; del args[i:i + 2]
secs = float(args[0]) if args else 2.0
chans = [int(c) for c in args[1:]] or [9]

dev = next(os.path.dirname(p) for p in glob.glob('/sys/bus/iio/devices/*/name')
           if open(p).read().strip() == 'bl808-gpadc')
buf = f'{dev}/buffer0'
def w(path, v):
    with open(path, 'w') as f: f.write(str(v))
def r(path):
    with open(path) as f: return f.read().strip()

w(f'{buf}/enable', 0)
for p in glob.glob(f'{buf}/in_*_en'):
    w(p, 0)
for c in chans:
    w(f'{buf}/in_voltage{c}_en', 1)
order = sorted(chans, key=lambda c: int(r(f'{buf}/in_voltage{c}_index')))
scale = {c: float(r(f'{dev}/in_voltage{c}_scale') if os.path.exists(f'{dev}/in_voltage{c}_scale')
                  else r(f'{dev}/in_voltage_scale')) for c in chans}
w(f'{buf}/length', int(os.environ.get('LEN', 16384)))

fd = os.open(f'/dev/{os.path.basename(dev)}', os.O_RDONLY)
w(f'{buf}/enable', 1)
# reads return whole DMA blocks: time from the first block to the last
data = bytearray()
t0 = time.monotonic()
first = None
while time.monotonic() - t0 < secs or first is None or len(data) == first[1]:
    data += os.read(fd, 1 << 20)
    if first is None:
        first = (time.monotonic(), len(data))
dt = time.monotonic() - first[0]
rate_words = (len(data) - first[1]) / 4 / dt
w(f'{buf}/enable', 0)
os.close(fd)
# the driver's FIFO overrun count for this capture (needs the GPADC IRQ)
kovr = int(r(f'{dev}/fifo_overruns')) if os.path.exists(f'{dev}/fifo_overruns') else None

# 4 bytes a word: long captures must fit in the board's ~46 MB
words = array.array('I', data[:len(data) // 4 * 4])
del data
n = len(order)
bad = sum((x >> 21) & 0x1f != order[k] for k in range(n) for x in words[k::n])
slips = stray = 0
if bad:
    # resync on the channel number after each FIFO overrun
    pos = {c: k for k, c in enumerate(order)}
    lanes = [array.array('I') for _ in order]
    k = 0
    for x in words:
        c = (x >> 21) & 0x1f
        if c not in pos:
            stray += 1
            continue
        if pos[c] != k:
            slips += 1
            k = pos[c]
        lanes[k].append(x)
        k = (k + 1) % n
else:
    lanes = [words[k::n] for k in range(n)]
if os.environ.get('DUMP'):
    print(' '.join(f'{x:08x}' for x in words[:int(os.environ['DUMP'])]))
    print('last', ' '.join(f'{x:08x}' for x in words[-int(os.environ['DUMP']):]))
print(f'{len(words)} words, {rate_words / 1e3:.2f} k words/s = '
      f'{rate_words / n / 1e3:.2f} k scans/s, order slips: {slips}, stray words: {stray}, '
      f'FIFO overruns: {"n/a" if kovr is None else kovr}')
# an overrun slips the order in 2 of 3 cases: slips without one are a bug
ok = slips == 0 and stray == 0 and not kovr and len(words) > n
if kovr is not None and slips > kovr:
    print(f'FAIL: {slips} order slips but only {kovr} FIFO overruns')
for k, c in enumerate(order):
    v = array.array('H', (x & 0xffff for x in lanes[k]))
    if v:
        m = sum(v) / len(v)
        sd = (sum((x - m) ** 2 for x in v) / len(v)) ** 0.5
        sc = scale[c]
        print(f'  in_voltage{c}: {len(v)} samples, min {min(v) * sc:7.1f} mean {m * sc:7.1f} '
              f'max {max(v) * sc:7.1f} sd {sd * sc:5.2f} mV')
if out:
    with open(out, 'w') as f:
        f.write(','.join(f'in_voltage{c}' for c in order) + '\n')
        # after an overrun the lanes are not time-aligned to each other
        for i in range(min(len(l) for l in lanes)):
            f.write(','.join(f'{(lanes[k][i] & 0xffff) * scale[c]:.1f}'
                             for k, c in enumerate(order)) + '\n')
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
