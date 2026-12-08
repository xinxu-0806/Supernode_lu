#!/usr/bin/env python3
# compq_words.py PLAN...: per COMPQ instruction, the words the decoder reads and the rows the array streams (resident + inflow + end marker).
# Two-stage decoder model (SPEC_M1 6.3): the decode stage reads W words per cycle (+ s cycles per instruction); the array takes rows + o cycles
# per instruction (arm switches); with decode / execute overlap the COMPQ time is ~ sum max(decode_i, array_i). Reports decode-bound share.
import sys, struct
def popc(x): return bin(x).count('1')
def parse(path):
    b = open(path + '/compq.bin', 'rb').read(); w = struct.unpack('<%dI' % (len(b) // 4), b); i = 0; out = []
    while i < len(w):
        w0 = w[i]; op = w0 >> 28; nw = (w0 >> 26) & 3; ww = (w0 >> 20) & 31; i0 = i; i += 1 + nw
        if op == 0: break
        if op == 3:
            R, C = w[i], w[i + 1]; i += 3
            out.append((i - i0, 2 * ww + R + C + 1, 'T'))
        elif op == 2:
            ncol, nrow, ntg = w[i], w[i + 1], w[i + 2]; i += 5; Rs = ncol - ww; rows = 1
            for _ in range(ntg):
                t0, t1, t2, t3, t4, vn, hn = w[i:i + 7]; i += 7
                vmask, hmask = t2 & 0xFFFF, t2 >> 16; vlen = Rs - t4; hst = t3 + popc(vmask); hlen = nrow - hst
                if vn: rows += popc(vmask) + vlen
                if hn: rows += popc(hmask) + hlen
                i += vn + hn
            out.append((i - i0, rows, 'A'))
        else: raise SystemExit(f'bad op {op} at {i0}')
    return out
for p in sys.argv[1:]:
    ins = parse(p); name = p.rstrip('/').split('/')[-1]
    words = sum(x[0] for x in ins); rows = sum(x[1] for x in ins)
    res = []
    for W in (1, 2, 4):
        s, o = 3, 3   # per-instruction decode start-up / array arm-switch cycles (link8 RTL: arm switches ~3.7 per arm)
        dec = [-(-x[0] // W) + s for x in ins]; arr = [x[1] + o for x in ins]
        t = sum(max(d, a) for d, a in zip(dec, arr)); ta = sum(arr); bound = sum(1 for d, a in zip(dec, arr) if d > a) / len(ins)
        res.append(f'W{W}: time/array-only {t / ta:.3f}, decode-bound {bound * 100:.0f}%')
    print(f'{name:22s} instr {len(ins):7d} words/instr {words / len(ins):5.1f} rows/instr {rows / len(ins):5.1f} | ' + ' | '.join(res))
