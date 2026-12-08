#!/usr/bin/env python3
"""Table of docs/M0_OPT1_SCHED_REPORT.md section 4: the 13 baseline matrices (pool-resident), cycle model m0_kernel_opt4.cfg (outputs of ORDERS=0,2,4 scripts/run_m0_baselines.sh),
naive, blocked level and list schedule (planner default since 2026-12-06), against FLUME (plan A), CKTSO 1T, KLU 1T and GLU3.0 (A100) from the comparison workbook.
Prints markdown to stdout. Times: model cycles / 250 MHz (pure factorization); wall clock adds the measured empty-kernel launch round trip (31-38 us)."""
import math, os, sys, openpyxl
D = '/data/home/xuxin/supernode_lu'; OUT = sys.argv[1] if len(sys.argv) > 1 else D + '/m0cal_sched'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi".split()
def blocks(p):
    out, cur = {}, {}
    if not os.path.exists(p): return out
    for l in open(p):
        l = l.rstrip('\n')
        if l == '---': out[cur.get('config')] = cur; cur = {}
        elif '=' in l: k, v = l.split('=', 1); cur[k] = v
    return out
def num(x):
    try: return float(x)
    except Exception: return None
def geo(xs): xs = [x for x in xs if x and x > 0]; return math.exp(sum(map(math.log, xs)) / len(xs)) if xs else float('nan')
ws = openpyxl.load_workbook(D + '/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
rows = list(ws.iter_rows(values_only=True)); grp = None; cols = {}
for i, h in enumerate(rows[0]):
    if h: grp = h
    cols[i] = grp
pick = {'FLUME（方案A）': 'FLUME A', 'CKTSO 1T': 'CKTSO 1T', 'KLU 1T': 'KLU 1T', 'GLU3.0（A100, FP32）': 'GLU3 A100'}
base = {}
for r in rows[2:]:
    if r[0]: base[r[0]] = {pick[cols[i]]: r[i] for i in cols if cols[i] in pick and rows[1][i] and 'ms' in str(rows[1][i])}
K = ['FLUME A', 'CKTSO 1T', 'KLU 1T', 'GLU3 A100']
def tot(b):
    for k in b:
        if k.startswith('early.') and k.endswith('.total'): return num(b[k])
out = ['| 矩阵 | 朴素 拍 | 分块按层 拍 | 表调度 拍 | 表调度 / 分块按层 | 表调度 ms | ' + ' | '.join(f'÷ {k}' for k in K) + ' |', '|' + '---|' * (6 + len(K))]
rat = {k: [] for k in K}; ratl = {k: [] for k in K}; g = []
for n in MATS:
    b = blocks(f'{OUT}/{n}.txt'); c = lambda o: b.get(f'1/next/r8/i0/o{o}/unit-batch16', {})
    tn, tl, ts = tot(c(0)), tot(c(2)), tot(c(4))
    if not ts: out.append(f'| {n} |' + ' - |' * (5 + len(K))); continue
    ms = ts / 250e3; g.append(ts / tl); cells = [n, f'{int(tn):,}', f'{int(tl):,}', f'{int(ts):,}', f'{ts / tl:.3f}', f'{ms:.3f}']
    for k in K:
        v = num(base.get(n, {}).get(k)); r = ms / v if v else None; cells.append(f'{r:.2f}' if r else '-')
        if r: rat[k].append(r); ratl[k].append(tl / 250e3 / v)
    out.append('| ' + ' | '.join(cells) + ' |')
out.append(f'| **几何平均** | | | | **{geo(g):.3f}** | |' + ''.join(f' **{geo(rat[k]):.2f}** |' for k in K))
out.append(f'| 分块按层（同一模型）| | | | | |' + ''.join(f' {geo(ratl[k]):.2f} |' for k in K))
out.append('\n"÷ X" = 本设计表调度的纯分解估算时间（周期模型 m0_kernel_opt4.cfg，250 MHz）÷ X 的实测数值分解时间，< 1 表示本设计更快。')
print('\n'.join(out))
