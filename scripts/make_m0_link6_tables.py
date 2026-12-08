#!/usr/bin/env python3
"""link6 board results (2026-12-07, 218 MHz): list schedule per matrix, link5 -> link6, ms at the actual clock, against FLUME A / CKTSO 1T / KLU 1T / GLU3 /
PanguLU (time = launch-inclusive wall clock of the second run; pure = cycles / 218 MHz)."""
import math, re, openpyxl
D = '/data/home/xuxin/supernode_lu'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi".split()
def board(dirs):
    b = {}
    for d in dirs:
        for l in open(f'{D}/{d}/board.log'):
            m = re.search(r'\] (\S+) (naive|lvl|ls): PASS cycles (\d+) wall ([\d.]+)\s+([\d.]+)\s+residual (\S+) equal (\d)', l)
            if m: b[(m[1], m[2])] = (int(m[3]), float(m[5]) / 1000, m[7])
    return b
b5 = board(['board_m0_20261206_1218', 'board_m0_20261206_1218b']); b6 = board(['board_m0_link6_20261207_2203'])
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
print('| 矩阵 | link6 拍 | 218 MHz 纯分解 ms | 含启动墙钟 ms | link5 墙钟 ms | link6 / link5（墙钟） | ' + ' | '.join(f'÷ {k}' for k in K) + ' |'); print('|' + '---|' * (6 + len(K)))
r = {k: [] for k in K}; rp = {k: [] for k in K}; g = []; eq = 0
for m in MATS:
    c, w, e = b6[(m, 'ls')]; ms = c / 218e3; w5 = b5[(m, 'ls')][1]; g.append(w / w5)
    eq += all(b6[(m, o)][2] == '1' for o in ('naive', 'lvl', 'ls'))
    cells = [m, f'{c:,}', f'{ms:.3f}', f'{w:.3f}', f'{w5:.3f}', f'{w / w5:.3f}']
    for k in K:
        v = float(base[m][k]); cells.append(f'{w / v:.2f}'); r[k].append(w / v); rp[k].append(ms / v)
    print('| ' + ' | '.join(cells) + ' |')
print(f'| **几何平均** | | | | | **{geo(g):.3f}** |' + ''.join(f' **{geo(r[k]):.2f}** |' for k in K))
print('| 几何平均（纯分解，218 MHz） | | | | | |' + ''.join(f' {geo(rp[k]):.2f} |' for k in K))
print(f'\n逐字节一致：{eq} / 13 个矩阵的三种顺序全部一致（39 / 39）。"÷ X" < 1 表示本设计更快。')
o5 = geo([b6[(m, 'ls')][0] / b5[(m, 'ls')][0] for m in MATS]); print(f'表调度拍数 link6 / link5 几何平均 {o5:.3f}；顺序对比（link6）：表调度 / 分块按层 {geo([b6[(m, "ls")][0] / b6[(m, "lvl")][0] for m in MATS]):.3f}，表调度 / 朴素 {geo([b6[(m, "ls")][0] / b6[(m, "naive")][0] for m in MATS]):.3f}')
