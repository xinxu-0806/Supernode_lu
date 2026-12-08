#!/usr/bin/env python3
"""Tables of docs/M0_STOP_E_REPORT.md (2026-12-06): (A) the 13 baselines on the board (link5 kernel, list schedule) against FLUME A, CKTSO 1T, KLU 1T, GLU3, PanguLU;
(B) cycle model (m0_kernel_board.cfg) vs board, every order; (C) estimates with the board-calibrated model for the branch kernel (m0_kernel_board_opt.cfg) and with the MEM
change (m0_kernel_board_opt_mem.cfg), list schedule plans. Board: board_m0_20261206_1218{,b}/board.log; model totals: m0bd/<m>_<o>/model_<cfg>.txt (/tmp/bdmodel.sh)."""
import math, re, openpyxl
D = '/data/home/xuxin/supernode_lu'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi".split()
LAUNCH_MS = 0.035   # empty-kernel launch round trip measured before (31-38 us): added to the model estimates to compare with the board wall clock
board = {}
for d in ('board_m0_20261206_1218', 'board_m0_20261206_1218b'):
    for l in open(f'{D}/{d}/board.log'):
        m = re.search(r'\] (\S+) (naive|lvl|ls): PASS cycles (\d+) wall ([\d.]+)\s+([\d.]+)', l)
        if m: board[(m[1], m[2])] = (int(m[3]), float(m[5]) / 1000)   # cycles, wall ms of the second run (launch included)
def model(m, o, tag): return int(open(f'{D}/m0bd/{m}_{o}/model_{tag}.txt').read())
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
def geo(xs): xs = [x for x in xs if x and x > 0]; return math.exp(sum(map(math.log, xs)) / len(xs)) if xs else float('nan')
def num(x):
    try: return float(x)
    except Exception: return None
out = ['### A. 板上实测（link5 内核，表调度）', '', '| 矩阵 | 拍 | 纯分解 ms | 含启动墙钟 ms | ' + ' | '.join(f'÷ {k}' for k in K) + ' |', '|' + '---|' * (4 + len(K))]
ra = {k: [] for k in K}; rp = {k: [] for k in K}
for n in MATS:
    c, wall = board[(n, 'ls')]; ms = c / 250e3; cells = [n, f'{c:,}', f'{ms:.3f}', f'{wall:.3f}']
    for k in K:
        v = num(base.get(n, {}).get(k)); cells.append(f'{wall / v:.2f}' if v else '-')
        if v: ra[k].append(wall / v); rp[k].append(ms / v)
    out.append('| ' + ' | '.join(cells) + ' |')
out.append('| **几何平均（含启动墙钟）** | | | |' + ''.join(f' **{geo(ra[k]):.2f}** |' for k in K))
out.append('| 几何平均（纯分解） | | | |' + ''.join(f' {geo(rp[k]):.2f} |' for k in K))
out += ['', '"÷ X" = 本设计时间 ÷ X 的实测数值分解时间，< 1 表示本设计更快。含启动墙钟 = host_m0 第 2 次运行的墙钟（内核启动到完成）。', '',
        '### B. 周期模型（m0_kernel_board.cfg）预测 vs 板上实测', '', '| 矩阵 | 朴素 实测 | 预测 | 误差 | 分块按层 实测 | 预测 | 误差 | 表调度 实测 | 预测 | 误差 |', '|' + '---|' * 10]
errs = []; errs_old = []
for n in MATS:
    cells = [n]
    for o in ('naive', 'lvl', 'ls'):
        b = board[(n, o)][0]; p = model(n, o, 'board'); e = p / b - 1; errs.append(abs(e)); errs_old.append(abs(model(n, o, 'fp') / b - 1))
        cells += [f'{b:,}', f'{p:,}', f'{100 * e:+.1f}%']
    out.append('| ' + ' | '.join(cells) + ' |')
out += ['', f'39 次运行：|误差| 最大 {100 * max(errs):.1f}%，平均 {100 * sum(errs) / len(errs):.1f}%（校准前 m0_kernel_fp.cfg：最大 {100 * max(errs_old):.1f}%，平均 {100 * sum(errs_old) / len(errs_old):.1f}%）。', '',
        '### C. 估算（板上校准模型，表调度计划；毫秒 = 拍 / 250 MHz + 启动 0.035 ms）', '', '| 矩阵 | 板上实测 拍 | 分支现有改进 拍 | + MEM 改动 拍 | ' + ' | '.join(f'÷ {k}（分支 / +MEM）' for k in K) + ' |', '|' + '---|' * (4 + len(K))]
rb = {k: [] for k in K}; rm = {k: [] for k in K}; gb = []; gm = []
for n in MATS:
    c = board[(n, 'ls')][0]; tb = model(n, 'ls', 'board_opt'); tm = model(n, 'ls', 'board_opt_mem'); gb.append(tb / c); gm.append(tm / c)
    cells = [n, f'{c:,}', f'{tb:,}', f'{tm:,}']
    for k in K:
        v = num(base.get(n, {}).get(k))
        if v: a, b2 = (tb / 250e3 + LAUNCH_MS) / v, (tm / 250e3 + LAUNCH_MS) / v; rb[k].append(a); rm[k].append(b2); cells.append(f'{a:.2f} / {b2:.2f}')
        else: cells.append('-')
    out.append('| ' + ' | '.join(cells) + ' |')
out.append(f'| **几何平均** | | {geo(gb):.3f} × 实测 | {geo(gm):.3f} × 实测 |' + ''.join(f' **{geo(rb[k]):.2f} / {geo(rm[k]):.2f}** |' for k in K))
print('\n'.join(out))
