#!/usr/bin/env python3
# GPADC check without wiring: drive an ADC pin as a GPIO output and read the
# same pad through IIO, then read the battery channel. The ADC driver owns
# the pin, so the test switches it to a GPIO output with devmem and puts
# the analog setting back afterwards. Also checks the chip temperature.
#   python3 adc-selftest.py [gpio] [adc_channel]
# Default: GPIO18 = ADC9 (header pin 34). Leave the pin unconnected.
# Exit status 1 if a reading is out of range.
import glob, os, subprocess, sys, time

GPIO = int(sys.argv[1]) if len(sys.argv) > 1 else 18
CH = int(sys.argv[2]) if len(sys.argv) > 2 else 9
dev = next(os.path.dirname(p) for p in glob.glob('/sys/bus/iio/devices/*/name')
           if open(p).read().strip() == 'bl808-gpadc')

def rd(name):
    with open(f'{dev}/{name}') as f:
        return f.read().strip()

def mv(ch, n=16):
    scale = float(rd(f'in_voltage{ch}_scale') if os.path.exists(f'{dev}/in_voltage{ch}_scale')
                  else rd('in_voltage_scale'))
    v = [int(rd(f'in_voltage{ch}_raw')) * scale for _ in range(n)]
    return min(v), sum(v) / n, max(v)

CFG = 0x200008C4 + 4 * GPIO          # GPIO_CFGn
def devmem(addr, val=None):
    cmd = ['devmem', hex(addr), '32'] + ([hex(val)] if val is not None else [])
    out = subprocess.run(cmd, capture_output=True, text=True).stdout.strip()
    return int(out, 16) if val is None else None

ok = True
lo, avg, hi = mv(18)
good = 2900 < avg < 3500 and hi - lo < 50
print(f'vbat (3.3 V rail): {avg:7.1f} mV (min {lo:.1f} max {hi:.1f}) {"OK" if good else "BAD"}')
ok &= good

t = [int(rd('in_temp_input')) / 1000 for _ in range(4)]
good = 15 < min(t) and max(t) < 95 and max(t) - min(t) < 5
print(f'chip temperature: {sum(t) / 4:5.1f} C (min {min(t):.1f} max {max(t):.1f}) '
      f'{"OK" if good else "BAD"}')
ok &= good

old = devmem(CFG)
for v in (0, 1, 0, 1):
    devmem(CFG, (11 << 8) | (1 << 6) | (v << 24))   # GPIO function, output, value
    time.sleep(0.01)
    lo, avg, hi = mv(CH)
    good = avg < 100 if v == 0 else avg > 2900
    print(f'GPIO{GPIO}={v}: adc{CH} {avg:7.1f} mV (min {lo:.1f} max {hi:.1f}) {"OK" if good else "BAD"}')
    ok &= good
devmem(CFG, old)

t = time.perf_counter(); N = 200
for _ in range(N):
    rd(f'in_voltage{CH}_raw')
dt = time.perf_counter() - t
print(f'{N} reads in {dt*1e3:.0f} ms = {N/dt:.0f} conversions/s through sysfs')
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
