#!/usr/bin/env python3
# GPADC differential channel test without wiring. Leave header pins 29 and
# 34 unconnected. Needs the Ox64 DT channel in_voltage3-voltage9.
#   python3 adc-diff-test.py
# 1. Direct reads: GPIO11 (ADC3, pin 29) and GPIO18 (ADC9, pin 34) driven as
#    outputs in all four combinations; the differential reading must have
#    the right sign and match the two single-ended readings.
# 2. Buffered: pin 29 held low, PWM0 channel 1 on pin 34 at 100 Hz / 25 %:
#    the signed samples must sit near -3.1 V for 25 % of the time.
# 3. A scan mixing single-ended and differential channels is refused.
# The pins are put back to analog afterwards. Exit status 1 on any failure.
import array, glob, os, subprocess, sys, time

dev = next(os.path.dirname(p) for p in glob.glob('/sys/bus/iio/devices/*/name')
           if open(p).read().strip() == 'bl808-gpadc')
buf = f'{dev}/buffer0'
node = f'/dev/{os.path.basename(dev)}'
DIFF = 'in_voltage3-voltage9'

def w(path, v):
    with open(path, 'w') as f: f.write(str(v))
def r(path):
    with open(path) as f: return f.read().strip()
def devmem(addr, val=None):
    cmd = ['devmem', hex(addr), '32'] + ([hex(val)] if val is not None else [])
    out = subprocess.run(cmd, capture_output=True, text=True).stdout.strip()
    return int(out, 16) if val is None else None

CFG = {g: 0x200008C4 + 4 * g for g in (11, 18)}
def gpio_out(g, v):
    devmem(CFG[g], (11 << 8) | (1 << 6) | (v << 24))   # GPIO, output, value

def mean_mv(name, scale, n=16):
    v = [int(r(f'{dev}/{name}_raw')) * scale for _ in range(n)]
    return sum(v) / n

ok = True
old = {g: devmem(a) for g, a in CFG.items()}
se_scale = float(r(f'{dev}/in_voltage_scale'))
d_scale = float(r(f'{dev}/{DIFF}_scale'))
print(f'{DIFF} ({r(f"{dev}/{DIFF}_label")}): scale {d_scale} mV, '
      f'single-ended {se_scale} mV')
try:
    # 1. direct reads
    for a, b in ((0, 0), (1, 0), (0, 1), (1, 1)):
        gpio_out(11, a); gpio_out(18, b)
        time.sleep(0.01)
        v3 = mean_mv('in_voltage3', se_scale)
        v9 = mean_mv('in_voltage9', se_scale)
        d = mean_mv(DIFF, d_scale)
        want = {(0, 0): abs(d) < 100, (1, 1): abs(d) < 100,
                (1, 0): d > 2900, (0, 1): d < -2900}[(a, b)]
        good = want and abs(d - (v3 - v9)) < 60
        print(f'pin29={a} pin34={b}: adc3 {v3:7.1f} adc9 {v9:7.1f} mV, '
              f'diff {d:7.1f} mV (adc3 - adc9 = {v3 - v9:7.1f}) {"OK" if good else "BAD"}')
        ok &= good

    # 2. buffered, signed samples through DMA
    gpio_out(11, 0)
    pwm = '/sys/class/pwm/pwmchip0/pwm1'
    if not os.path.isdir(pwm):
        w('/sys/class/pwm/pwmchip0/export', 1)
    w(f'{pwm}/enable', 0); w(f'{pwm}/duty_cycle', 0)
    w(f'{pwm}/period', 10000000); w(f'{pwm}/duty_cycle', 2500000)
    w(f'{pwm}/enable', 1)
    devmem(CFG[18], (old[18] & ~(0x1F << 8)) | (16 << 8))   # PWM0 function
    w(f'{buf}/enable', 0)
    for p in glob.glob(f'{buf}/in_*_en'):
        w(p, 0)
    w(f'{buf}/{DIFF}_en', 1)
    w(f'{dev}/sampling_frequency', 9765)
    w(f'{buf}/length', 4096)
    fd = os.open(node, os.O_RDONLY)
    w(f'{buf}/enable', 1)
    data = bytearray()
    while len(data) < 4 * 9765:             # about 1 s
        data += os.read(fd, 1 << 20)
    w(f'{buf}/enable', 0)
    os.close(fd)
    words = array.array('I', data[:len(data) // 4 * 4])
    ids = sum((x >> 21) & 31 != 3 or (x >> 16) & 31 != 9 for x in words)
    mv = [((x & 0xffff) - ((x & 0x8000) << 1)) * d_scale for x in words]
    low = [v for v in mv if v < -1500]
    high = [v for v in mv if v >= -1500]
    duty = 100 * len(low) / len(mv)
    lo_m = sum(low) / len(low) if low else 0
    hi_m = sum(high) / len(high) if high else 0
    good = ids == 0 and abs(duty - 25) < 1.5 and lo_m < -2900 and abs(hi_m) < 100
    print(f'buffered, pin29 low, 100 Hz 25 % PWM on pin34: {len(words)} samples, '
          f'{duty:.1f} % at {lo_m:.1f} mV, rest at {hi_m:.1f} mV, '
          f'bad channel ids {ids}: {"OK" if good else "BAD"}')
    ok &= good
    w(f'{pwm}/enable', 0)
    w('/sys/class/pwm/pwmchip0/unexport', 1)

    # 3. mixed scan refused
    # (IIO checks the mask as each channel is enabled: EINVAL there)
    try:
        w(f'{buf}/in_voltage3_en', 1)
        w(f'{buf}/enable', 1)
        w(f'{buf}/enable', 0)
        good = False
    except OSError:
        good = True
    print(f'mixed single-ended + differential scan refused: {"OK" if good else "BAD"}')
    ok &= good
    for p in glob.glob(f'{buf}/in_*_en'):
        w(p, 0)
finally:
    for g, a in CFG.items():
        devmem(a, old[g])

# single-ended reads still unsigned and sane afterwards
v = mean_mv('in_voltage18', float(r(f'{dev}/in_voltage18_scale')))
good = 2900 < v < 3500
print(f'vbat afterwards: {v:.1f} mV {"OK" if good else "BAD"}')
ok &= good
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
