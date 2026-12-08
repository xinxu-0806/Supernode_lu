#!/usr/bin/env python3
"""Synthetic plan directories for the M0 level tests (written like snlu_plan output: memq.bin compq.bin diagq.bin fact.bin isa_regs.txt).
  pivb DIR: one PIVCHK over the 48 boundary values of the zero-pivot rule (+-0, subnormals, +-inf, NaNs, +-1, the floor, one ulp below and above, largest normals, random)
  piv DIR : one PIVCHK over 40 1x1 blocks, values 1..40 except +0 (block 3), -0 (block 9), a subnormal (block 17) and +inf (block 25),
            then a LOAD / STORE pair of a w = 3 shape behind it (FACT: segment at unit 0..2, shape at unit 3)."""
import struct, sys, os
def words_bin(ws): ws = list(ws) + [0] * (-len(ws) % 16); return struct.pack('<%dI' % len(ws), *ws)
def piv(d):
    os.makedirs(d, exist_ok=True)
    vals = [float(i + 1) for i in range(40)]; bits = [struct.unpack('<I', struct.pack('<f', v))[0] for v in vals]
    bits[3] = 0x00000000; bits[9] = 0x80000000; bits[17] = 0x00000005; bits[25] = 0x7F800000
    seg = bits + [0] * (48 - 40)                                   # 40 FP32 -> 3 units (160 B padded to 192)
    shape = [struct.unpack('<I', struct.pack('<f', 0.5 * (i + 1)))[0] for i in range(3 * 5)] + [0]   # w = 3, n_vec = 5 -> 60 B -> 1 unit
    fact = seg + shape
    open(d + '/fact.bin', 'wb').write(words_bin(fact))
    memq = [(3 << 28) | 40, 0, 0]                                  # PIVCHK n 40, hbm 0, col0 0
    memq += [(1 << 28) | (3 << 20) | 5, 3, 0]                      # LOAD w3 n5 hbm 3 pool 0
    memq += [(2 << 28) | (3 << 20) | 5, 3, 0, 0]                   # STORE (no wait in L1)
    memq = memq[:6] + [(2 << 28) | (3 << 20) | 5, 3, 0] + [0]
    open(d + '/memq.bin', 'wb').write(words_bin(memq)); open(d + '/compq.bin', 'wb').write(words_bin([0])); open(d + '/diagq.bin', 'wb').write(words_bin([0]))
    open(d + '/isa_regs.txt', 'w').write('ISA_VERSION=2\nPOOL_GROUP_ADDRS=147456\nINV_RING_DEPTH=8\n')
# boundary values of the zero-pivot rule (SPEC 4.3), for the floor 0x3A000000 (tb_m0 --floor-bits 3A000000 [--threshold]); shared with mk_example_plans (exbound)
FLOOR = 0x3A000000
def boundary_values():
    v = [0x00000000, 0x80000000,                       # +-0
         0x00000001, 0x80000001, 0x007FFFFF, 0x807FFFFF,   # smallest and largest subnormals (flushed to +-0)
         0x00800000, 0x80800000,                       # smallest normals
         0x7F800000, 0xFF800000,                       # +-inf
         0x7FC00000, 0xFFC00000, 0x7F800001, 0x7FFFFFFF,   # quiet NaN, -qNaN, signalling NaN, NaN with payload
         0x3F800000, 0xBF800000,                       # +-1
         FLOOR, FLOOR - 1, FLOOR + 1, FLOOR | 0x80000000, (FLOOR - 1) | 0x80000000, (FLOOR + 1) | 0x80000000,   # floor, just below, just above, and negatives
         0x7F7FFFFF, 0xFF7FFFFF]                       # largest normals
    x = 12345
    while len(v) < 48:                                 # deterministic pseudo-random normals, some far below the floor
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        e = 100 + (x >> 8) % 40                        # exponent 100..139: 2^-27 .. 2^12
        v.append(((x & 1) << 31) | (e << 23) | ((x * 2654435761) & 0x7FFFFF))
    return v
def pivb(d):
    os.makedirs(d, exist_ok=True)
    bits = boundary_values()
    open(d + '/fact.bin', 'wb').write(words_bin(bits))                 # 48 FP32 = 3 units
    open(d + '/memq.bin', 'wb').write(words_bin([(3 << 28) | 48, 0, 0, 0]))   # PIVCHK n 48, hbm 0, col0 0; END
    open(d + '/compq.bin', 'wb').write(words_bin([0])); open(d + '/diagq.bin', 'wb').write(words_bin([0]))
    open(d + '/isa_regs.txt', 'w').write('ISA_VERSION=2\nPOOL_GROUP_ADDRS=147456\nINV_RING_DEPTH=8\n')
if __name__ == '__main__':
    {'piv': piv, 'pivb': pivb}[sys.argv[1]](sys.argv[2])
