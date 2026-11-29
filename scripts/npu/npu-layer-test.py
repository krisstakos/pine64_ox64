#!/usr/bin/env python3
# Single-layer NPU check. Takes one convolution layer of a (non-TFLite)
# BLAI model, runs it alone on the BLAI-100 with pseudo-random input and
# compares the result with a Python model of the layer.
#   npu-layer-test.py prep MODEL.blai LAYER DIR   -> DIR/{inst,bias,weights,input}.bin, DIR/job
#   (on the board: npu-accel-run DIR [repeat]   -> DIR/output.bin, accel driver;
#    or sh npu-layer-run.sh DIR with the old bflb-npu debugfs driver)
#   npu-layer-test.py check DIR
# Layout facts used (checked against the model sizes): biases are one byte
# per output channel, padded to 4 channels; weights are one byte each,
# out channels padded to 4 x k*k x channels-per-group padded to 4.
# Arithmetic (bit-exact on the board, see model_out): int8 HWC, input
# padded to 4 channels per pixel, output too.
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

# Weight order, bit-exact on the board for yoloface layers 0, 2, 6 and 7
# (layer 6, 6 -> 36 channels, rules out [in-block][out-block]): blocks of
# 4 output x 4 input channels, [o/4][c/4][tap][o%4][c%4], c counted
# within the group.
ORDERS = {
    'ob,cb,k,o4,c4': lambda o, k, c, KK, OB, CB: ((((o // 4) * CB + c // 4) * KK + k) * 4 + o % 4) * 4 + c % 4,
}

def model_out(j, inp, wt, bs, order):
    """int8 HWC conv as the BLAI-100 computes it: centered zero padding,
    acc >> (fd+fw-fo) rounded half away from zero, bias << (fd+fw-fb),
    saturate to int8, then the activation: act 1 = ReLU, act 2 = linear
    (both checked on the board), anything else is not modelled yet. Returns (OH, OW, OC) int64."""
    import numpy as np
    W, H, C, OC, K, st, G = j['w'], j['h'], j['c'], j['oc'], j['k'], j['stride'], j['cpg']
    cp, ocp, gp = a4(C), a4(OC), a4(G)
    groups = C // G
    x = np.frombuffer(inp, np.int8)[:H * W * cp].reshape(H, W, cp)[:, :, :C].astype(np.int64)
    w = np.frombuffer(wt, np.int8).astype(np.int64)
    b = np.frombuffer(bs, np.int8)[:OC].astype(np.int64)
    p = K // 2
    xp = np.zeros((H + 2 * p, W + 2 * p, C), np.int64)
    xp[p:p + H, p:p + W] = x
    OH, OW = H // st, W // st
    f = ORDERS[order]
    acc = np.zeros((OH, OW, OC), np.int64)
    opg = OC // groups
    for ky in range(K):
        for kx in range(K):
            k = ky * K + kx
            win = xp[ky:ky + st * OH:st, kx:kx + st * OW:st]
            for g in range(groups):
                wk = np.array([[w[f(o, k, c, K * K, ocp // 4, gp // 4)] for c in range(G)]
                               for o in range(g * opg, (g + 1) * opg)])
                acc[:, :, g * opg:(g + 1) * opg] += np.einsum('hwc,oc->hwo', win[:, :, g * G:(g + 1) * G], wk)
    acc += b << (j['fd'] + j['fw'] - j['fb'])
    sh = j['fd'] + j['fw'] - j['fo']
    v = np.clip(np.sign(acc) * ((np.abs(acc) + (1 << (sh - 1))) >> sh), -128, 127)
    if j['act'] not in (1, 2):
        sys.exit(f"act {j['act']} not modelled")
    return np.maximum(v, 0) if j['act'] == 1 else v

def check(d):
    import numpy as np
    j = json.load(open(f'{d}/job'))
    j.setdefault('stride', 1); j.setdefault('cpg', j['c'])
    inp, wt, bs = (open(f'{d}/{f}.bin', 'rb').read() for f in ('input', 'weights', 'bias'))
    OH, OW, ocp = j['h'] // j['stride'], j['w'] // j['stride'], a4(j['oc'])
    hw = np.frombuffer(open(f'{d}/output.bin', 'rb').read(), np.int8)[:OH * OW * ocp]
    hw = hw.reshape(OH, OW, ocp)[:, :, :j['oc']].astype(np.int64)
    best = None
    for order in ORDERS:
        e = model_out(j, inp, wt, bs, order)
        ok, near = int((e == hw).sum()), int((abs(e - hw) <= 1).sum())
        print(f'weights {order}: {ok}/{hw.size} exact, {near}/{hw.size} within 1')
        if not best or ok > best[0]:
            best = (ok, order, e)
    ok, order, e = best
    if ok != hw.size:
        bad = np.argwhere(e != hw)[:8]
        print('first mismatches (y, x, o, model, hw):',
              [(int(y), int(x), int(o), int(e[y, x, o]), int(hw[y, x, o])) for y, x, o in bad])
    print(f'best: {ok}/{hw.size} exact ({order})')
    sys.exit(0 if ok == hw.size else 1)

if sys.argv[1] == 'prep':
    prep(sys.argv[2], int(sys.argv[3]), sys.argv[4])
else:
    check(sys.argv[2])
