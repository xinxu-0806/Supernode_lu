#!/usr/bin/env python3
"""docs/M-1_ISA_V01_RESULTS.md: ISA_v0.1 acceptance (static checks, golden bit comparison with v0 on 29 matrices) and the cycle model on v0.1 streams
(ring depth R = 1/2/4/8; L_rmw = 68 from the shell, and 12 for comparison). Data only."""
import math, os, openpyxl
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = '/data/home/xuxin/supernode_lu'
RR, E68, E12, E7 = D + '/v01_rerun', D + '/exp8_explore8', D + '/exp8_explore8_lrmw12', D + '/exp7_local'
ALL = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace".split()
CORE = ALL[:15]
V = 'early.o0.d4.t2r1ib4096PQ4'
def kv(p):
    d = {}
    if os.path.exists(p):
        for l in open(p):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d.setdefault(k, v)
    return d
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
def fm(v):
    v = num(v)
    if v is None: return '-'
    return '{:,}'.format(int(v)) if v == int(v) and abs(v) >= 1000 else '{:.4g}'.format(v)
def geo(xs): xs = [x for x in xs if x and x > 0]; return math.exp(sum(map(math.log, xs)) / len(xs)) if xs else float('nan')
def tot(b, v=V): x = num(b.get(v + '.total_with_unit_batch')); return x if x else num(b.get(v + '.total'))
cfg = lambda R: f'1/next/r{R}/unit-batch16'
base = {}
ws = openpyxl.load_workbook(D + '/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
rows = list(ws.iter_rows(values_only=True)); grp = None; cols = {}
for i, h in enumerate(rows[0]):
    if h: grp = h
    cols[i] = grp
pick = {'FLUME（方案A）': 'FLUME A', 'CKTSO 1T': 'CKTSO 1T', 'KLU 1T': 'KLU 1T'}
for r in rows[2:]:
    if r[0]: base[r[0]] = {pick[cols[i]]: r[i] for i in cols if cols[i] in pick and rows[1][i] and 'ms' in str(rows[1][i])}
out = ['# M-1：ISA_v0.1 验收与周期模型（只写数据）\n',
       '规划器、黄金、静态检查、周期模型均为 ISA_v0.1（提交 1902d3c、8804b25）。默认配置：α = 1、下一次适配（放不下时整份退回首次适配）、PIVCHK 段 ≥ 16 个 1×1 块、INV_RING_DEPTH = 8。'
       '周期模型参数 `tools/cyclemodel/explore8.cfg`：实测本地 HBM（读 57 / 写 35 拍、带宽表），L_pool = 10、L_exec = 58（空壳综合），L_rmw = 68；变体 G2 + P + Q4 + 源缓冲 4096。'
       '对照列 L_rmw = 12 用 `explore8_lrmw12.cfg`；"v0 模型"是 `docs/M-1_EXP7_MEASURED_HBM.md` 的本地延迟列（ISA_v0 流，L_rmw 12）。生成脚本 `scripts/make_v01_report.py`。\n']
# ---- 1. acceptance ----
out += ['\n## 1. 29 个矩阵：静态检查、黄金逐位比对（v0.1 对 v0）\n',
        '| 矩阵 | 池 | 形状 | PIVCHK 段 | 1×1 块（PIVCHK） | DIAGQ 字节 | 静态检查 | 黄金 | 与 v0 逐位比对（非零元素） | 零主元记录 |', '|' + '---|' * 10]
nsame = nall = 0
for n in ALL:
    p = kv(f'{RR}/{n}/v01/plan_report.txt'); c = open(f'{RR}/{n}/cmp.txt').read() if os.path.exists(f'{RR}/{n}/cmp.txt') else ''
    g = kv(f'{RR}/{n}/v01/golden_report.txt')
    cmpres = '-'; piv = '-'
    if c:
        line = [l for l in c.splitlines() if l.startswith('entries')][0]
        ident = 'IDENTICAL' in line; nall += 1; nsame += ident
        cmpres = ('一致' if ident else '**不一致**') + ' (' + line.split(':')[0].replace('entries ', '') + ')'
        piv = '一致' if 'pivots same' in c else '**不一致**'
        if 'pivots same' in c: piv += ' (' + c.split('pivots same')[1].strip() + ' 条)'
    gold = '-' if not g else ('通过' if g.get('b_inv_final_pass') == '1' else '精化未达标') if g.get('b_inv_golden_ok') == '1' else ('**失败**' if g else '-')
    out.append(f"| {n} | {p.get('pool_allocation', '-')} | {fm(p.get('supernodes'))} | {p.get('pivchks', '-')} | {fm(p.get('unit_blocks'))} | {fm(p.get('diagq_bytes'))} | {'通过' if p.get('static_ok') == '1' else '**失败**'} | {gold} | {cmpres} | {piv} |")
out.append(f'\n池放得下的 {nall} 个矩阵中 {nsame} 个与 v0 逐位一致。池放不下（虚拟池）的矩阵只做静态检查（与 v0 时一样不跑黄金）。tuma2 精化未达标是已知失败（SPEC 1），v0 时同样。\n')
# ---- 2. R sweep on the 15 baselines ----
out += ['\n## 2. 15 个基线矩阵：环形缓冲深度 R（总拍数，L_rmw = 68）\n',
        '| 矩阵 | R=1 | R=2 | R=4 | R=8 | R=1 / R=8 | R=2 / R=8 | R=4 / R=8 | R=8, L_rmw=12 | 68 / 12 | v0 模型 | R=8 ms（纯分解） | 墙钟 ms（+31–38 µs） | ÷ KLU 1T | ÷ CKTSO 1T | ÷ FLUME A |', '|' + '---|' * 16]
g1 = []; g2 = []; g4 = []; gl = []; gv = []
for n in CORE:
    b = blocks(f'{E68}/{n}.txt'); b12 = blocks(f'{E12}/{n}.txt'); t = {R: tot(b.get(cfg(R), {})) for R in (1, 2, 4, 8)}; t12 = tot(b12.get(cfg(8), {}))
    v0 = tot(blocks(f'{E7}/{n}.txt').get('1/next/unit-batch16', {}))
    ms = t[8] / 250e3
    cells = [n] + [fm(t[R]) for R in (1, 2, 4, 8)] + [f'{t[1] / t[8]:.3f}', f'{t[2] / t[8]:.3f}', f'{t[4] / t[8]:.3f}', fm(t12), f'{t[8] / t12:.3f}', fm(v0), f'{ms:.3f}', f'{ms + 0.031:.3f}–{ms + 0.038:.3f}']
    for k in ('KLU 1T', 'CKTSO 1T', 'FLUME A'): v = num(base.get(n, {}).get(k)); cells.append(f'{ms / v:.2f}' if v else '-')
    out.append('| ' + ' | '.join(cells) + ' |'); g1.append(t[1] / t[8]); g2.append(t[2] / t[8]); g4.append(t[4] / t[8]); gl.append(t[8] / t12); gv.append(t12 / v0 if v0 else None)
out.append(f'| 几何平均 | | | | | {geo(g1):.3f} | {geo(g2):.3f} | {geo(g4):.3f} | | {geo(gl):.3f} | | | | | | |')
out.append(f'\nL_rmw = 12 时 v0.1 模型 / v0 模型（同参数）的几何平均：{geo(gv):.3f}（差别来自 ISA：DIAG 按 CP 等整条 APPLY_GROUP 完成、DIAG 端口争用、只在 TRSM→APPLY 排空）。\n')
# ---- 3. breakdown ----
out += ['\n## 3. 拍数分解（R = 8，L_rmw = 68）\n', '| 矩阵 | 总拍 | 流入 | 同组减半 | 对角单元（暴露） | 面板 | 排空 / 等更新落地 | DIAG 端口 | MEM 等待 | 预装停顿 | 译码 | 尾部 |', '|' + '---|' * 12]
for n in CORE:
    b = blocks(f'{E68}/{n}.txt').get(cfg(8), {})
    out.append('| ' + ' | '.join([n, fm(tot(b))] + [fm(b.get(f'{V}.{k}')) for k in ('apply_inflow', 'same_group_extra', 'factor_diag', 'factor_panel', 'drains', 'diag_port', 'mem_wait', 'preload_stall', 'decode_stall', 'tail')]) + ' |')
# ---- 4. other matrices, R = 8 ----
out += ['\n## 4. 其余 14 个矩阵（R = 8）\n', '| 矩阵 | 池 | L_rmw=68 | L_rmw=12 | 68 / 12 | R=1 / R=8 |', '|---|---|---|---|---|---|']
for n in ALL[15:]:
    b = blocks(f'{E68}/{n}.txt'); b12 = blocks(f'{E12}/{n}.txt'); t8 = tot(b.get(cfg(8), {})); t1 = tot(b.get(cfg(1), {})); t12 = tot(b12.get(cfg(8), {}))
    out.append(f"| {n} | {b.get(cfg(8), {}).get('pool_allocation', '-')} | {fm(t8)} | {fm(t12)} | {t8 / t12:.3f} | {t1 / t8:.3f} |" if t8 and t12 and t1 else f'| {n} | - | - | - | - | - |')
open(ROOT + '/docs/M-1_ISA_V01_RESULTS.md', 'w').write('\n'.join(out) + '\n'); print('written')
