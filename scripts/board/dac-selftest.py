#!/usr/bin/env python3
# GPDAC check without wiring: DAC channel A and ADC3 share GPIO11 (header
# pin 29), so the ADC reads the DAC output on the same pad. Sweeps the DAC
# code, prints the measured voltage, fits a line and reports the range,
# the mV per code and the worst deviation from the line.
#   python3 dac-selftest.py [step]
# Leave pin 29 unconnected. Exit status 1 if the output does not follow
# the code.
import glob, os, sys, time

STEP = int(sys.argv[1]) if len(sys.argv) > 1 else 64

def iio(name):
    for p in glob.glob('/sys/bus/iio/devices/*/name'):
        if open(p).read().strip() == name:
            return os.path.dirname(p)
    sys.exit(f'no IIO device {name}')

dac, adc = iio('bl808-gpdac'), iio('bl808-gpadc')

def rd(dev, name):
    with open(f'{dev}/{name}') as f:
        return f.read().strip()

def wr(dev, name, val):
    with open(f'{dev}/{name}', 'w') as f:
        f.write(str(val))

scale = float(rd(adc, 'in_voltage3_scale') if os.path.exists(f'{adc}/in_voltage3_scale')
              else rd(adc, 'in_voltage_scale'))

def mv(n=8):
    return sum(int(rd(adc, 'in_voltage3_raw')) for _ in range(n)) * scale / n

off = mv()
wr(dac, 'out_voltage0_raw', 0)
wr(dac, 'out_voltage0_powerdown', 0)
codes = list(range(0, 1024, STEP)) + [1023]
pts = []
for c in codes:
    wr(dac, 'out_voltage0_raw', c)
    time.sleep(0.005)
    pts.append((c, mv()))
    print(f'code {c:4d}: {pts[-1][1]:7.1f} mV')
wr(dac, 'out_voltage0_powerdown', 1)
wr(dac, 'out_voltage0_raw', 0)

n = len(pts)
sx = sum(c for c, _ in pts); sy = sum(v for _, v in pts)
sxx = sum(c * c for c, _ in pts); sxy = sum(c * v for c, v in pts)
slope = (n * sxy - sx * sy) / (n * sxx - sx * sx)
icpt = (sy - slope * sx) / n
dev = max(abs(v - (icpt + slope * c)) for c, v in pts)
print(f'powered down: {off:.1f} mV')
print(f'fit: {icpt:.1f} mV + {slope:.4f} mV/code -> {icpt:.1f}..{icpt + 1023 * slope:.1f} mV, '
      f'worst deviation {dev:.1f} mV')
ok = slope > 0.5 and dev < 0.05 * 1023 * slope
print('OK' if ok else 'BAD')
sys.exit(0 if ok else 1)
