#!/usr/bin/env python3
"""M1 model study, part 2 (2026-12-07): top-separator round robin, big + small clusters, per-cluster pool capacity with block cutting (snlu_mc --blocks;
outputs /data/home/xuxin/supernode_lu/m1b/<m>_<cfg>.txt). Totals: instruction-level cycle model K=1 x (snlu_mc config / snlu_mc K=1), time = cycles / 250 MHz
+ 0.035 ms. A matrix does not fit when a cluster's pool overflows (nothing left to free) or a single shape is larger than its pool: it needs M2 (deferred updates)."""
import math, openpyxl
D = '/data/home/xuxin/supernode_lu'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi".split()
# config tag, label, kernel LUT (k), DSP, URAM (estimate, docs/M1_MODEL_STUDY.md method; shell ~148k LUT)
CFGS = [('K1', 'K=1 16×16', 260, 276, 584), ('K2h', 'K=2 16×16（上层归最重子树）', 503, 552, 592), ('K2r', 'K=2 16×16（上层轮流）', 503, 552, 592),
        ('K4s8h', 'K=4 8×8（上层归最重子树）', 455, 304, 608), ('K4s8r', 'K=4 8×8（上层轮流）', 455, 304, 608),
        ('H1608x2', '1×16×16 + 2×8×8', 479, 428, 600), ('H1608x3', '1×16×16 + 3×8×8', 589, 504, 608), ('K4r', 'K=4 16×16（上层轮流，上限参考）', 990, 1104, 608)]
def kv(p):
    d = {}
    for l in open(p):
        if '=' in l: k, v = l.strip().split('=', 1); d[k] = v
    return d
ws = openpyxl.load_workbook(D + '/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
rows = list(ws.iter_rows(values_only=True)); grp = None; cols = {}
for i, h in enumerate(rows[0]):
    if h: grp = h
    cols[i] = grp
pick = {'FLUME（方案A）': 'FLUME A', 'KLU 1T': 'KLU 1T'}
base = {}
for r in rows[2:]:
    if r[0]: base[r[0]] = {pick[cols[i]]: r[i] for i in cols if cols[i] in pick and rows[1][i] and 'ms' in str(rows[1][i])}
geo = lambda xs: math.exp(sum(map(math.log, xs)) / len(xs))
tot = {}; nofit = {}
for tag, *_ in CFGS:
    tot[tag] = {}; nofit[tag] = []
    for m in MATS:
        k1 = int(open(f'{D}/m0bd/{m}_ls/model_board_opt_mem.txt').read()); ref = kv(f'{D}/m1b/{m}_K1.txt'); d = kv(f'{D}/m1b/{m}_{tag}.txt')
        tot[tag][m] = k1 * int(d['total']) / int(ref['total']); K = int(d['K'])
        if any(int(d[f'c{j}.overflow']) or int(d[f'c{j}.too_big']) for j in range(K)): nofit[tag].append(m)
print('| 配置 | 总拍数（相对单簇） | ÷ FLUME A | ÷ KLU 1T | LUT（含 shell，占比） | DSP | URAM | 放不下（需 M2） |'); print('|---|---|---|---|---|---|---|---|')
for tag, lab, lut, dsp, uram in CFGS:
    g = geo([tot[tag][m] / tot['K1'][m] for m in MATS]); f = geo([(tot[tag][m] / 250e3 + 0.035) / float(base[m]['FLUME A']) for m in MATS]); k = geo([(tot[tag][m] / 250e3 + 0.035) / float(base[m]['KLU 1T']) for m in MATS])
    tl = lut + 148; mark = '' if tl / 1303.68 <= 0.70 else ' **放不进**'
    print(f'| {lab} | {g:.3f} | {f:.2f} | {k:.2f} | {tl}k（{100 * tl / 1303.68:.0f}%）{mark} | {dsp} | {uram} | {", ".join(nofit[tag]) or "无"} |')
print(); print('| 矩阵 | ' + ' | '.join(lab for _, lab, *_ in CFGS) + ' |'); print('|---|' + '---|' * len(CFGS))
for m in MATS: print(f'| {m} | ' + ' | '.join(f'{tot[tag][m] / tot["K1"][m]:.2f}' for tag, *_ in CFGS) + ' |')
