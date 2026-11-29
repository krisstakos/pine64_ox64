#!/usr/bin/env python3
# Single-layer NPU check. Takes one convolution layer of a (non-TFLite)
# BLAI model, runs it alone on the BLAI-100 with pseudo-random input and
# compares the result with a Python model of the layer.
#   npu-layer-test.py prep MODEL.blai LAYER DIR   -> DIR/{inst,bias,weights,input}.bin, DIR/job
#   (on the board: sh npu-layer-run.sh DIR      -> DIR/output.bin)
#   npu-layer-test.py check DIR
# Layout facts used (checked against the model sizes): biases are one byte
# per output channel, padded to 4 channels; weights are one byte each,
# out channels padded to 4 x k*k x channels-per-group padded to 4.
import json, os, random, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from blai_layers import layers

a4 = lambda x: (x + 3) // 4 * 4

def cpg(l):
    cin = l['c'] + l['cn']
    g = l['ext']['g'] if l['ext'] else 0
    return g if g else cin

def wsize(l):
    return a4(l['oc']) * l['k'] * l['k'] * a4(cpg(l))

def is_conv(l):
    return 'CONV' in l['t'] or l['t'] == 'MATMUL'

def s8(b):
    return b - 256 if b > 127 else b

def prep(model, n, d):
    h, L, bias, w = layers(model)
    woff = sum(wsize(l) for l in L[:n] if is_conv(l))
    boff = sum(a4(l['oc']) for l in L[:n] if is_conv(l))
    l = L[n]
    if l['t'] != 'CONV':
        sys.exit(f'layer {n} is {l["t"]}, only CONV is modelled')
    os.makedirs(d, exist_ok=True)
    inst = bytearray(l['ext']['raw'] if l['ext'] else b'') + bytearray(l['raw'])
    inst[-1] |= 0x90      # halt + interrupt: bits 127 and 124, as on a model's last layer
    open(f'{d}/inst.bin', 'wb').write(inst)
    open(f'{d}/bias.bin', 'wb').write(bias[boff:boff + a4(l['oc'])])
    open(f'{d}/weights.bin', 'wb').write(w[woff:woff + wsize(l)])
    rnd = random.Random(n)
    cp = a4(l['c'])
    inp = bytearray(l['w'] * l['h'] * cp)
    for i in range(len(inp)):
        if i % cp < l['c']:
            inp[i] = rnd.randrange(-40, 40) & 0xff
    open(f'{d}/input.bin', 'wb').write(inp)
    job = {k: l[k] for k in ('w', 'h', 'c', 'oc', 'k', 'act', 'fd', 'fw', 'fb', 'fo', 'inm', 'out')}
    job.update(model=model, layer=n, cpg=cpg(l), stride=l['ext']['stride'] if l['ext'] else 1)
    json.dump(job, open(f'{d}/job', 'w'), indent=1)
    # shell-readable job for the board script
    out_bytes = l['w'] * l['h'] * a4(l['oc']) // (job['stride'] ** 2)
    patch = (max(len(inp), out_bytes) + 0xffff) & ~0xffff
    open(f'{d}/job.sh', 'w').write(f"IN_SLOT={l['inm']}\nOUT_SLOT={l['out']}\n"
                                   f"OUT_BYTES={out_bytes}\nPATCH={patch}\n")
    print(f"layer {n}: {l['t']} {l['w']}x{l['h']}x{l['c']} -> {l['oc']} k{l['k']} act{l['act']} "
          f"stride {job['stride']} cpg {job['cpg']}, weights @{woff} ({wsize(l)} B), bias @{boff}")

def model_out(j, inp, wt, bs, order, rnd, act):
    W, H, C, OC, K = j['w'], j['h'], j['c'], j['oc'], j['k']
    cp, ocp, gp = a4(C), a4(OC), a4(j['cpg'])
    sh_acc = j['fd'] + j['fw'] - j['fo']
    sh_b = j['fd'] + j['fw'] - j['fb']
    out = []
    for y in range(H):
        for x in range(W):
            for o in range(ocp):
                acc = 0
                if o < OC:
                    for ky in range(K):
                        for kx in range(K):
                            yy, xx = y + ky - K // 2, x + kx - K // 2
                            if not (0 <= yy < H and 0 <= xx < W):
                                continue
                            for c in range(C):
                                if order == 'o,k,c':
                                    wi = ((o * K + ky) * K + kx) * gp + c
                                elif order == 'o,c,k':
                                    wi = ((o * gp + c) * K + ky) * K + kx
                                elif order == 'k,c,o':
                                    wi = ((ky * K + kx) * gp + c) * ocp + o
                                else:                       # c,k,o
                                    wi = ((c * K + ky) * K + kx) * ocp + o
                                acc += s8(inp[(yy * W + xx) * cp + c]) * s8(wt[wi])
                    acc += s8(bs[o]) << sh_b
                if rnd:
                    acc += 1 << (sh_acc - 1)
                v = acc >> sh_acc
                if act == 'relu':
                    v = max(v, 0)
                out.append(max(-128, min(127, v)) if o < OC else None)
    return out

def check(d):
    j = json.load(open(f'{d}/job'))
    inp, wt, bs = (open(f'{d}/{f}.bin', 'rb').read() for f in ('input', 'weights', 'bias'))
    hw = open(f'{d}/output.bin', 'rb').read()
    best = None
    for order in ('o,k,c', 'o,c,k', 'k,c,o', 'c,k,o'):
        for rnd in (0, 1):
            for act in ('linear', 'relu'):
                exp = model_out(j, inp, wt, bs, order, rnd, act)
                n = sum(1 for e in exp if e is not None)
                ok = sum(1 for e, b in zip(exp, hw) if e is not None and e == s8(b))
                near = sum(1 for e, b in zip(exp, hw) if e is not None and abs(e - s8(b)) <= 1)
                print(f'weights {order}, {"round" if rnd else "floor"}, {act:6s}: '
                      f'{ok}/{n} exact, {near}/{n} within 1')
                if not best or ok > best[0]:
                    best = (ok, n, order, rnd, act)
    print('hardware first:', [s8(b) for b in hw[:16]])
    print('best: %d/%d exact (%s, %s, %s)' % (best[0], best[1], best[2],
          'round' if best[3] else 'floor', best[4]))
    sys.exit(0 if best[0] == best[1] else 1)

if sys.argv[1] == 'prep':
    prep(sys.argv[2], int(sys.argv[3]), sys.argv[4])
else:
    check(sys.argv[2])
