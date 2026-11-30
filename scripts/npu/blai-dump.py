#!/usr/bin/env python3
# Decode a BLAI model for the BL808 NPU (format of the Sipeed M1s SDK,
# components/stage/blai/blai_nn): the 32-byte size header, the DSP_HEADER
# instruction of the CPU stream (patch memory, flags) and the NPU layer
# instructions. Input: a raw .blai file, or a C header from the SDK's
# dsp2_cli_demo/include/models with a blai_model_bin[] array.
#   blai-dump.py model.blai|model.h [--split DIR] [--raw OUT.blai]
import re, struct, sys, os

def load(path):
    data = open(path, 'rb').read()
    if path.endswith('.h'):
        txt = data.decode()
        arr = txt[txt.index('blai_model_bin[]'):]
        arr = arr[arr.index('{') + 1:arr.index('};')]
        data = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})', arr))
    return data

def bits(buf, base, n):          # fetch_info(): little-endian bit order
    v = int.from_bytes(buf, 'little')
    return (v >> base) & ((1 << n) - 1)

data = load(sys.argv[1])
h = struct.unpack('<8I', data[:32])
names = ['cpu_inst', 'cpu_bias', 'cpu_weights', None, 'npu_inst', 'npu_bias', 'npu_weights', None]
parts, pos = {}, 32
for n, sz in zip(names, h):
    if n:
        parts[n] = data[pos:pos + sz]
        pos += sz
print(f'file {len(data)} bytes, sections end at {pos}')
for n in names:
    if n:
        print(f'  {n:12s} {len(parts[n]):8d}')

cpu = parts['cpu_inst']
for off in range(0, len(cpu), 16):
    ins = cpu[off:off + 16]
    if bits(ins, 0, 5) == 0:     # DSP_HEADER
        ver = bits(ins, 5, 8)
        ps, pc = 1 << bits(ins, 13, 6), bits(ins, 19, 7)
        print(f'DSP_HEADER: version {ver}, patch {ps} B x {pc} = {ps * pc} B, '
              f'unsigned_input {bits(ins, 26, 1)}, relu_n {bits(ins, 27, 5)}, '
              f'tflite {bits(ins, 32, 1)}, layers {bits(ins, 33, 10)}, '
              f'app_type {bits(ins, 43, 5 if ver else 3)}, '
              f'npu_accel {bits(ins, 48 if ver else 46, 1)}')
        break

npu = parts['npu_inst']
layer = 0
for off in range(0, len(npu), 16):
    ins = npu[off:off + 16]
    last = ins[15] >> 7
    if ins[0] & 1:               # extension: stride/dilation/groups
        if not last:
            print(f'  ext   stride {bits(ins, 85, 3) + 1} dilation {bits(ins, 88, 3) + 1} '
                  f'groups {bits(ins, 37, 12)}')
        continue
    print(f'L{layer:<3d} {bits(ins, 1, 12)}x{bits(ins, 13, 12)}x{bits(ins, 25, 12)} '
          f'-> c{bits(ins, 49, 12)} k{bits(ins, 91, 3)} act {bits(ins, 94, 5)} '
          f'mem in {bits(ins, 102, 5)}/{bits(ins, 107, 5)} out {bits(ins, 112, 5)} '
          f'q d{bits(ins, 61, 5)} w{bits(ins, 66, 5)} b{bits(ins, 71, 5)} o{bits(ins, 86, 5)} '
          f'op {bits(ins, 99, 3)}{" LAST" if last else ""}')
    layer += 1
    if last:
        break

if '--split' in sys.argv:
    d = sys.argv[sys.argv.index('--split') + 1]
    os.makedirs(d, exist_ok=True)
    for n, b in parts.items():
        open(os.path.join(d, n + '.bin'), 'wb').write(b)

if '--raw' in sys.argv:
    open(sys.argv[sys.argv.index('--raw') + 1], 'wb').write(data)
