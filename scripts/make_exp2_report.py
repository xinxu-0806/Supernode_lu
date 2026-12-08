#!/usr/bin/env python3
"""docs/M-1_G2_H2.md: G2 (combined configuration vs the baseline table) and H2 (deferred mode with prefetch depth N and in-flight limit M). Data only."""
import math, os, openpyxl
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); EXP = os.environ.get('EXP2', '/data/home/xuxin/supernode_lu/exp2')
ALL = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace".split()
CORE = ALL[:15]
def kv(p):
    d = {}
    if os.path.exists(p):
        for l in open(p):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d[k] = v
    return d
def num(x):
    try: return float(x)
    except Exception: return None
def fm(v):
    v = num(v)
    if v is None: return '-'
    return '{:,}'.format(int(v)) if v == int(v) and abs(v) >= 1000 else '{:.4g}'.format(v)
def ms(c): v = num(c); return '-' if v is None else '{:.3f}'.format(v / 250e3)
def geo(xs): xs = [x for x in xs if x and x > 0]; return math.exp(sum(map(math.log, xs)) / len(xs)) if xs else float('nan')
D = {n: kv(f'{EXP}/{n}.txt') for n in ALL}
base = {}
ws = openpyxl.load_workbook('/data/home/xuxin/supernode_lu/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
rows = list(ws.iter_rows(values_only=True)); grp = None; cols = {}
for i, h in enumerate(rows[0]):
    if h: grp = h
    cols[i] = grp
pick = {'FLUME（方案A）': 'FLUME A', 'CKTSO 1T': 'CKTSO 1T', 'KLU 1T': 'KLU 1T', 'GLU3.0（A100, FP32）': 'GLU3 A100'}
for r in rows[2:]:
    if r[0]: base[r[0]] = {pick[cols[i]]: r[i] for i in cols if cols[i] in pick and rows[1][i] and 'ms' in str(rows[1][i])}
out = ['# M-1 补充：G2 组合配置与 H2 全推迟的提前读取（只写数据）\n',
       '来源：`snlu_explore --alphas 1 --policies next --deferred --cfg tools/cyclemodel/explore2.cfg`，输出在 `' + EXP + '`，生成脚本 `scripts/make_exp2_report.py`。周期数都是**模型估算**；HBM 延迟暂用 150 拍（微基准实测后替换）。基线 = 用户 15 矩阵对比表（ms）。\n',
       '\n## G2：α = 1 + 对角单元三项全开（w = 1 时 15 拍、排空按依赖、对角单元独立）+ 源缓冲 4K（早更新，下一次适配，O_op = 0，DEC_WPC = 4）\n',
       '| 矩阵 | 池 | 现值配置（α = 1）总拍 | G2 总拍 | G2 / 现值 | G2 @250 MHz ms | FLUME A ms | CKTSO 1T ms | KLU 1T ms | GLU3 A100 ms | G2 ÷ FLUME A | G2 ÷ CKTSO 1T | G2 ÷ KLU 1T | G2 ÷ GLU3 |', '|' + '---|' * 14]
rat = {k: [] for k in ['FLUME A', 'CKTSO 1T', 'KLU 1T', 'GLU3 A100']}
for n in CORE:
    d = D[n]; b = base.get(n, {}); g = num(d.get('early.o0.d4.t2r1ib4096.total')); e = num(d.get('early.o0.d4.total')); t = g / 250e3 if g else None
    pool = d.get('pool_allocation', '-') + (' (估算)' if d.get('pool_allocation') == 'virtual' else '')
    cells = [n, pool, fm(e), fm(g), '{:.3f}'.format(g / e) if g and e else '-', ms(g)]
    for k in ['FLUME A', 'CKTSO 1T', 'KLU 1T', 'GLU3 A100']: cells.append(fm(b.get(k)))
    for k in ['FLUME A', 'CKTSO 1T', 'KLU 1T', 'GLU3 A100']:
        v = num(b.get(k)); cells.append('{:.2f}'.format(t / v) if t and v else '-')
        if t and v and d.get('pool_allocation') == 'real': rat[k].append(t / v)
    out.append('| ' + ' | '.join(cells) + ' |')
out.append('| 几何平均（真池矩阵） | | | | ' + '{:.3f}'.format(geo([num(D[n]['early.o0.d4.t2r1ib4096.total']) / num(D[n]['early.o0.d4.total']) for n in CORE if D[n].get('pool_allocation') == 'real'])) + ' | | | | | | ' + ' | '.join('{:.2f}'.format(geo(rat[k])) for k in rat) + ' |')
out.append('\n"G2 ÷ 基线" < 1 表示模型估算的 FPGA 时间比该基线短。时间口径：模型从全部输入已在 HBM 开始，到 L、U 写回结束（SPEC 1）；基线是用户表中的"分解 ms"。crashbasis 现值配置池放不下（α = 1 时放得下，见池列）。\n')
# ---------------- H2 ----------------
items = ['hbm_stall', 'apply_inflow', 'preload_stall', 'mem_wait', 'decode_stall', 'factor_diag', 'drains', 'tail']
out.append('\n## H2：全推迟模式的提前读取深度 N（记录数）与在途上限 M（4 KB 请求）（α = 1，下一次适配，O_op = 0，DEC_WPC = 4，HBM 延迟 150）\n')
for W in (1, 3):
    out.append(f'\n### 窗口 {W}：总拍数（括号内为 HBM 停顿占比）\n')
    hdr = ['矩阵', '早更新', '旧全推迟（一臂预取）'] + [f'N={N} M={M}' for N in (1, 4, 16, 64) for M in (16, 64)] + ['最好 / 早更新']
    out.append('| ' + ' | '.join(hdr) + ' |'); out.append('|' + '---|' * len(hdr))
    for n in ALL:
        d = D[n]; e = num(d.get('early.o0.d4.total')); cells = [n, fm(e), fm(d.get(f'deferred.w{W}.o0.d4.total'))]; best = None
        for N in (1, 4, 16, 64):
            for M in (16, 64):
                k = f'deferred.w{W}.n{N}m{M}.o0.d4.'; t = num(d.get(k + 'total')); h = num(d.get(k + 'hbm_stall'))
                cells.append(fm(t) + (' ({:.0%})'.format(h / t) if t and h is not None else '')); best = t if best is None or (t and t < best) else best
        cells.append('{:.2f}'.format(best / e) if best and e else '-'); out.append('| ' + ' | '.join(cells) + ' |')
out.append('\n### 窗口 3，N = 64、M = 64 的分项（拍）\n')
hdr = ['矩阵', '总拍'] + items + ['HBM 读字节']; out.append('| ' + ' | '.join(hdr) + ' |'); out.append('|' + '---|' * len(hdr))
for n in ALL:
    d = D[n]; k = 'deferred.w3.n64m64.o0.d4.'; out.append('| ' + ' | '.join([n, fm(d.get(k + 'total'))] + [fm(d.get(k + i)) for i in items] + [fm(d.get(k + 'hbm_read_bytes'))]) + ' |')
s = []
for W in (1, 3):
    for N in (1, 4, 16, 64):
        for M in (16, 64):
            s.append([f'w{W}', N, M, '{:.3f}'.format(geo([num(D[n].get(f'deferred.w{W}.n{N}m{M}.o0.d4.total')) / num(D[n].get('early.o0.d4.total')) for n in ALL if D[n].get('early.o0.d4.total')]))])
out.append('\n### 汇总：全推迟 / 早更新（29 个矩阵几何平均）\n'); out.append('| 窗口 | N | M | 比值 |'); out.append('|---|---|---|---|')
for r in s: out.append('| ' + ' | '.join(map(str, r)) + ' |')
out.append('\n模型说明（`docs/CYCLE_MODEL.md` 第 4.1 节）：一个目标记录的源段读请求（常驻向量、流入向量，按 4 KB 拆分）最早在第 j − N 个记录开始计算时发出；同时在途 ≤ M 个 4 KB 请求；每拍发一个请求；数据在发出后 hbm_lat 拍开始返回，读数据通道 64 B/拍、按发出顺序；目标的 LOAD 走同一通道。"旧全推迟"是之前的近似（每臂的请求在前一臂开始时发出，不拆 4 KB、不限在途）。\n')
open(ROOT + '/docs/M-1_G2_H2.md', 'w').write('\n'.join(out) + '\n'); print('written')
