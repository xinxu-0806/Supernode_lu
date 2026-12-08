#!/usr/bin/env python3
"""Tables of docs/M0_STOP_C_REPORT.md: the 15 baseline matrices with the cycle model calibrated against the M0 RTL (tools/cyclemodel/m0_kernel.cfg; outputs of
scripts/run_m0_baselines.sh), naive order and blocked level order, against FLUME (plan A), CKTSO 1T, KLU 1T and GLU3.0 (A100) from the comparison workbook.
Prints markdown to stdout. Times: model cycles / 250 MHz (pure factorization); wall clock adds the measured empty-kernel launch round trip (31-38 us)."""
import math, os, sys, openpyxl
D = '/data/home/xuxin/supernode_lu'; OUT = sys.argv[1] if len(sys.argv) > 1 else D + '/m0cal_base'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis".split()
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
def key(b):
    ks = [k for k in b if k.endswith('.total') and k.startswith('early.')]
    return ks[0] if ks else None
VAR = [('+P', 't0r1ib4096P'), ('+Q4', 't0r1ib4096Q4'), ('+P+Q4', 't0r1ib4096PQ4')]   # m0_kernel.cfg variants on top of the RTL diagonal unit
out = ['| 矩阵 | 超节点 | 朴素 拍 | 分块按层 拍 | 分块按层 ms（纯分解） | ' + ' | '.join(f'÷ {k}' for k in K) + ' | 等对角单元占比 | ' + ' | '.join(f'{v} 拍（收益）' for v, _ in VAR) + ' |', '|' + '---|' * (6 + len(K) + len(VAR))]
rat = {k: [] for k in K}; lv_over_nv = []; gain = {v: [] for v, _ in VAR}; ratv = {v: [] for v, _ in VAR}
for n in MATS:
    b = blocks(f'{OUT}/{n}.txt'); nv = b.get('1/next/r8/i0/o0/unit-batch16', {}); lv = b.get('1/next/r8/i0/o2/unit-batch16', {})
    tn, tl = num(nv.get(key(nv) or '')), num(lv.get(key(lv) or ''))
    if not tl: out.append(f'| {n} |' + ' - |' * (5 + len(K) + len(VAR))); continue
    ms = tl / 250e3; cells = [n, nv.get('supernodes', '-'), f'{int(tn):,}' if tn else '-', f'{int(tl):,}', f'{ms:.3f}']
    for k in K:
        v = num(base.get(n, {}).get(k)); r = ms / v if v else None; cells.append(f'{r:.2f}' if r else '-')
        if r: rat[k].append(r)
    kk = key(lv)[:-len('.total')]; fd = num(lv.get(kk + '.factor_diag')); cells.append(f'{100 * fd / tl:.0f}%' if fd is not None else '-')
    for v, lab in VAR:
        tv = num(lv.get(kk + '.' + lab + '.total'))
        if tv: gain[v].append(tl / tv); fl = num(base.get(n, {}).get('FLUME A')); ratv[v].append(tv / 250e3 / fl) if fl else None
        cells.append(f'{int(tv):,}（{100 * (1 - tv / tl):.1f}%）' if tv else '-')
    out.append('| ' + ' | '.join(cells) + ' |')
    if tn: lv_over_nv.append(tl / tn)
out.append('| **几何平均** | | | | |' + ''.join(f' **{geo(rat[k]):.2f}** |' for k in K) + ' |' + ''.join(f' 加速 {geo(gain[v]):.3f}×，÷FLUME A {geo(ratv[v]):.2f} |' for v, _ in VAR))
out.append(f'\n分块按层 / 朴素 的几何平均：{geo(lv_over_nv):.3f}（15 个矩阵）。"÷ X" = 本设计分块按层的纯分解估算时间 ÷ X 的实测数值分解时间，< 1 表示本设计更快。等对角单元占比 = 阵列等 DG / 总拍数。+P / +Q4 / +P+Q4 = 同一模型在 RTL 对角单元上再加 P、Q4、两者（估算），括号内为相对分块按层的拍数减少。')
print('\n'.join(out))
