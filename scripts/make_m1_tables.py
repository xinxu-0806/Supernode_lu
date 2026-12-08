#!/usr/bin/env python3
"""M1 model study (2026-12-06): 13 baselines, K clusters (snlu_mc outputs in /data/home/xuxin/supernode_lu/m1/<m>_K<k>_A<a>_x<bw>.txt, board-calibrated costs of
m0_kernel_board_opt_mem.cfg). Totals: instruction-level cycle model K=1 (m0bd/<m>_ls/model_board_opt_mem.txt) x (snlu_mc config / snlu_mc K=1 16x16): the ratio
removes what the cluster model leaves out (decode, MEMQ order, PIVCHK). Time = cycles / 250 MHz + 0.035 ms launch. Pool peak: the largest cluster's live addresses."""
import math, openpyxl
D = '/data/home/xuxin/supernode_lu'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi".split()
CFGS = [('K=1 16×16', 1, 16), ('K=2 16×16', 2, 16), ('K=4 8×8', 4, 8), ('K=4 16×16', 4, 16)]
POOL = 294912   # total pool addresses (576 URAM), split evenly between the clusters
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
pick = {'FLUME（方案A）': 'FLUME A', 'CKTSO 1T': 'CKTSO 1T', 'KLU 1T': 'KLU 1T', 'GLU3.0（A100, FP32）': 'GLU3', 'PanguLU（A100, FP32）': 'PanguLU'}
base = {}
for r in rows[2:]:
    if r[0]: base[r[0]] = {pick[cols[i]]: r[i] for i in cols if cols[i] in pick and rows[1][i] and 'ms' in str(rows[1][i])}
K = ['FLUME A', 'CKTSO 1T', 'KLU 1T', 'GLU3', 'PanguLU']
geo = lambda xs: math.exp(sum(map(math.log, xs)) / len(xs))
for bw in ('2.7', '4.8'):
    out = [f'### 跨组带宽 {bw} GB/s / 端口', '', '| 矩阵 | ' + ' | '.join(f'{c} 拍（池峰值 / 容量）' for c, _, _ in CFGS) + ' |', '|' + '---|' * (1 + len(CFGS))]
    tot = {c: {} for c, _, _ in CFGS}; fit = {c: 0 for c, _, _ in CFGS}
    for m in MATS:
        k1 = int(open(f'{D}/m0bd/{m}_ls/model_board_opt_mem.txt').read()); ref = kv(f'{D}/m1/{m}_K1_A16_x2.7.txt'); cells = [m]
        for c, k, a in CFGS:
            d = kv(f'{D}/m1/{m}_K{k}_A{a}_x{bw if k > 1 else "2.7"}.txt'); t = k1 * int(d['total']) / int(ref['total']); tot[c][m] = t
            pk = max(int(d[f'c{j}.pool_peak']) for j in range(k)); cap = POOL // k; ok = pk <= cap; fit[c] += ok
            cells.append(f'{int(t):,}（{pk:,} / {cap:,}{"" if ok else " ✗"}）')
        out.append('| ' + ' | '.join(cells) + ' |')
    out.append('| 池放得下的矩阵 | ' + ' | '.join(f'{fit[c]} / 13' for c, _, _ in CFGS) + ' |')
    out += ['', '| 配置 | 拍数 / K=1 | ' + ' | '.join(f'÷ {b}' for b in K) + ' |', '|' + '---|' * (2 + len(K))]
    for c, _, _ in CFGS:
        g = geo([tot[c][m] / tot['K=1 16×16'][m] for m in MATS]); cells = [c, f'{g:.3f}']
        for b in K: cells.append(f'{geo([(tot[c][m] / 250e3 + 0.035) / float(base[m][b]) for m in MATS]):.2f}')
        out.append('| ' + ' | '.join(cells) + ' |')
    print('\n'.join(out)); print()
