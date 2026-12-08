#!/usr/bin/env python3
"""M1 candidates re-estimated with the link6 board calibration (2026-12-07): snlu_mc --cfg m0_kernel_board_l6.cfg --uram 584 --xblocks (outputs
/data/home/xuxin/supernode_lu/m1d/). Cycles = link6 board cycles (list schedule) x (snlu_mc config / snlu_mc K=1); time = cycles / f + the launch overhead
measured on link6 for the matrix; f = 218 MHz (link6) and 250 MHz."""
import math, re, openpyxl
D = '/data/home/xuxin/supernode_lu'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi".split()
CIRC = ['add20', 'mult_dcop_03', 'onetone2', 'rajat26']; BIG = ['thermomech_dK', 'mc2depi']
def kv(p):
    d = {}
    for l in open(p):
        if '=' in l: k, v = l.strip().split('=', 1); d[k] = v
    return d
b6 = {}
for l in open(f'{D}/board_m0_link6_20261207_2203/board.log'):
    m = re.search(r'\] (\S+) ls: PASS cycles (\d+) wall ([\d.]+)\s+([\d.]+)', l)
    if m: b6[m[1]] = (int(m[2]), float(m[4]))   # cycles, wall us of the second run
ws = openpyxl.load_workbook(D + '/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
rows = list(ws.iter_rows(values_only=True)); grp = None; cols = {}
for i, h in enumerate(rows[0]):
    if h: grp = h
    cols[i] = grp
fl = {}; klu = {}
for r in rows[2:]:
    if r[0]:
        for i in cols:
            if rows[1][i] and 'ms' in str(rows[1][i]):
                if cols[i] == 'FLUME（方案A）' and r[i] is not None: fl[r[0]] = float(r[i])
                if cols[i] == 'KLU 1T' and r[i] is not None: klu[r[0]] = float(r[i])
geo = lambda xs: math.exp(sum(map(math.log, xs)) / len(xs))
def est(m, tag):
    c6, w6 = b6[m]; ovh = w6 - c6 / 218.0   # us
    d = kv(f'{D}/m1d/{m}_{tag}.txt'); ref = kv(f'{D}/m1d/{m}_K1x.txt'); c = c6 * int(d['total']) / int(ref['total'])
    K = int(d['K']); fit = not any(int(d[f'c{j}.overflow']) or int(d[f'c{j}.too_big']) for j in range(K)); pk = max(int(d[f'c{j}.pool_peak']) for j in range(K))
    return c, (c / 218.0 + ovh) / 1000, (c / 250.0 + ovh) / 1000, fit, pk, int(d['c0.pool_cap'])
TAGS = [('K1x', '单簇（link6 实测）'), ('K2rx', 'K=2 16×16 上层轮流'), ('K4s8rx', 'K=4 8×8 上层轮流')]
print('| 矩阵 | ' + ' | '.join(f'{lab}：拍 / ÷FLUME A（218 / 250 MHz）' for _, lab in TAGS) + ' |'); print('|---|' + '---|' * len(TAGS))
S = {t: {} for t, _ in TAGS}
for m in MATS:
    cells = [m + ('（电路）' if m in CIRC else '（大）' if m in BIG else '')]
    for t, _ in TAGS:
        c, a, b, fit, pk, cap = est(m, t); S[t][m] = (c, a, b, fit, pk, cap)
        cells.append(f'{int(c):,} / {a / fl[m]:.2f} / {b / fl[m]:.2f}' + ('' if fit else f'（放不下：峰值 {pk:,} > {cap:,}）'))
    print('| ' + ' | '.join(cells) + ' |')
print()
print('| | ' + ' | '.join(lab for _, lab in TAGS) + ' |'); print('|---|' + '---|' * len(TAGS))
for lab, sel in (('13 个矩阵拍数（相对单簇）', MATS), ('电路矩阵拍数（相对单簇）', CIRC), ('大矩阵拍数（相对单簇）', BIG)):
    print(f'| {lab} | ' + ' | '.join(f'{geo([S[t][m][0] / S["K1x"][m][0] for m in sel]):.3f}' for t, _ in TAGS) + ' |')
for f, idx in (('218 MHz', 1), ('250 MHz', 2)):
    print(f'| ÷ FLUME A（{f}，13 个） | ' + ' | '.join(f'{geo([S[t][m][idx] / fl[m] for m in MATS]):.2f}' for t, _ in TAGS) + ' |')
    print(f'| ÷ FLUME A（{f}，电路） | ' + ' | '.join(f'{geo([S[t][m][idx] / fl[m] for m in CIRC]):.2f}' for t, _ in TAGS) + ' |')
    print(f'| ÷ KLU 1T（{f}，13 个） | ' + ' | '.join(f'{geo([S[t][m][idx] / klu[m] for m in MATS]):.2f}' for t, _ in TAGS) + ' |')
print('| 放不下的矩阵 | ' + ' | '.join('、'.join(m for m in MATS if not S[t][m][3]) or '无' for t, _ in TAGS) + ' |')
print('| 每簇池地址（URAM 584 = 60.8%） | ' + ' | '.join(f'{S[t]["add20"][5]:,}' for t, _ in TAGS) + ' |')
