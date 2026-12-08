#!/usr/bin/env python3
"""docs/M-1_G3_H3.md: G3 (packed block-diagonal timing, pipelined diagonal unit) against the baseline table; H3 early vs deferred on the same configuration. Data only."""
import math, os, openpyxl
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); EXP = os.environ.get('EXP3', '/data/home/xuxin/supernode_lu/exp3')
ALL = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace".split()
CORE = ALL[:15]; POOL = 327680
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
BL = ['FLUME A', 'CKTSO 1T', 'KLU 1T', 'GLU3 A100']
V = [('G2', 't2r1ib4096'), ('G2+P', 't2r1ib4096P'), ('G2+Q', 't2r1ib4096Q'), ('G2+P+Q', 't2r1ib4096PQ')]
def early(d, lab): return num(d.get(f'early.o0.d4.{lab}.total'))
out = ['# M-1 补充：G3（打包块对角计时、对角单元流水化）与 H3（同口径的早更新与推迟更新）（只写数据）\n',
       '来源：`snlu_explore --alphas 1 --policies next --deferred --cfg tools/cyclemodel/explore3.cfg`，输出 `' + EXP + '`，生成脚本 `scripts/make_exp3_report.py`。都是**周期模型估算**；HBM 延迟 150 拍（微基准实测后替换）；α = 1，下一次适配，O_op = 0，DEC_WPC = 4。\n',
       'P = 打包 BTF 超节点按块对角计时（T_diag 按包内最大块的宽度，宽度 1 按 15 拍）；Q = 对角单元流水化（无依赖的 FACTOR 每 max(1, w) 拍进一个，延迟仍为 T_diag）。\n',
       '\n## 1. G3：15 个基线矩阵的总拍数（G2 及分别、叠加加上 P、Q）\n']
hdr = ['矩阵'] + [f'{a} 总拍' for a, _ in V] + ['G2+P+Q @250 MHz ms']; out += ['| ' + ' | '.join(hdr) + ' |', '|' + '---|' * len(hdr)]
for n in CORE:
    d = D[n]; g2 = early(d, V[0][1])
    out.append('| ' + ' | '.join([n] + [fm(early(d, l)) + ('' if a == 'G2' or not g2 else ' ({:.2f})'.format(early(d, l) / g2)) for a, l in V] + ['{:.3f}'.format(early(d, V[3][1]) / 250e3)]) + ' |')
out.append('| 几何平均比（相对 G2） | 1 | ' + ' | '.join('{:.3f}'.format(geo([early(D[n], l) / early(D[n], V[0][1]) for n in CORE])) for _, l in V[1:]) + ' | |')
out.append('\n## 2. G3：与基线逐个比值（FPGA 估算时间 ÷ 基线"分解 ms"，< 1 表示估算更快）\n')
hdr = ['矩阵'] + [f'{a} ÷ {b}' for a, _ in V for b in BL]; out += ['| ' + ' | '.join(hdr) + ' |', '|' + '---|' * len(hdr)]
for n in CORE:
    d = D[n]; b = base.get(n, {}); cells = [('**' + n + '**') if n in ('Pd', 'poli4', 'rajat26', 'pesa', 'mult_dcop_03', 'add20') else n]
    for a, l in V:
        t = early(d, l) / 250e3
        for k in BL: v = num(b.get(k)); cells.append('{:.2f}'.format(t / v) if v else '-')
    out.append('| ' + ' | '.join(cells) + ' |')
cells = ['几何平均']
for a, l in V:
    for k in BL: cells.append('{:.2f}'.format(geo([early(D[n], l) / 250e3 / num(base[n][k]) for n in CORE if num(base.get(n, {}).get(k))])))
out.append('| ' + ' | '.join(cells) + ' |')
out.append('\n重点矩阵（加粗）的基线时间（ms）：' + '; '.join(f"{n}: " + ', '.join(f"{k} {fm(base[n][k])}" for k in BL) for n in ('Pd', 'poli4', 'rajat26', 'pesa', 'mult_dcop_03', 'add20')) + '。\n')
# breakdown of the focus matrices
items = ['apply_inflow', 'same_group_extra', 'preload_stall', 'factor_diag', 'factor_panel', 'drains', 'mem_wait', 'decode_stall', 'fetch_stall', 'tail', 'mem_busy']
out.append('\n### 重点矩阵在 G2+P+Q 下的分项（拍；mem_busy 是 MEM 引擎的忙拍数，不在总拍数的加和里）\n')
out += ['| 矩阵 | 总拍 | ' + ' | '.join(items) + ' |', '|' + '---|' * (len(items) + 2)]
for n in ('Pd', 'poli4', 'rajat26', 'pesa', 'mult_dcop_03', 'add20'):
    d = D[n]; k = 'early.o0.d4.t2r1ib4096PQ.'
    out.append('| ' + ' | '.join([n, fm(d.get(k + 'total'))] + [fm(d.get(k + i)) for i in items]) + ' |')
# ---------------- H3 ----------------
out.append('\n## 3. H3：同口径的早更新与推迟更新（29 个矩阵）\n')
out.append('两边都用 G2+P+Q。推迟更新 = H3 模型：窗口 3，M = 64，N = 16 / 64；源 L 形若仍在窗口内（片上）直接从池读，否则要等它的 STORE 完成后才能从 HBM 读（H2 的模型没有这条约束）。平均读带宽 = HBM 读字节 ÷（总拍数 / 250 MHz）。片上峰值 = 窗口内同时驻留的 L 形地址数之和；早更新的峰值是规划器的地址活跃峰值。\n')
hdr = ['矩阵', '池', '早更新总拍', '早更新地址峰值', '推迟 N=16 总拍', '推迟 N=64 总拍', '推迟/早更新（N=64）', '推迟片上峰值', '最大单个 L 形', '≤ POOL_ADDR', 'HBM 读 GiB（N=64）', '平均读带宽 GB/s（N=64）', '推迟 HBM 停顿占比（N=64）']
out += ['| ' + ' | '.join(hdr) + ' |', '|' + '---|' * len(hdr)]
ratios = []
for n in ALL:
    d = D[n]; e = early(d, 't2r1ib4096PQ'); k16 = 'deferred3.t2r1ib4096PQ.w3.n16m64.o0.d4.'; k64 = 'deferred3.t2r1ib4096PQ.w3.n64m64.o0.d4.'
    t16, t64 = num(d.get(k16 + 'total')), num(d.get(k64 + 'total')); by = num(d.get(k64 + 'hbm_read_bytes')); ms_ = num(d.get(k64 + 'max_shape')); hb = num(d.get(k64 + 'hbm_stall'))
    if e and t64: ratios.append(t64 / e)
    out.append('| ' + ' | '.join([n, d.get('pool_allocation', '-'), fm(e), fm(d.get('peak_addresses')), fm(t16), fm(t64), '{:.2f}'.format(t64 / e) if e and t64 else '-',
                                   fm(d.get(k64 + 'onchip_peak')), fm(ms_), ('yes' if ms_ and ms_ <= POOL else 'NO'), '{:.3f}'.format(by / 2**30) if by else '-',
                                   '{:.2f}'.format(by / (t64 / 250e6) / 1e9) if by and t64 else '-', '{:.0%}'.format(hb / t64) if t64 and hb is not None else '-']) + ' |')
out.append('| 几何平均 | | | | | | {:.3f} | | | | | | |'.format(geo(ratios)))
# correction of the source rule
out.append('\n### H3 模型与 H2 模型的差别（SPEC 参数、窗口 3、N = 64、M = 64；只差"源须先写回 HBM 或仍在窗口内"这一条）\n')
out += ['| 矩阵 | H2 总拍 | H3 总拍 | H3 / H2 |', '|---|---|---|---|']
rr = []
for n in ALL:
    d = D[n]; a = num(d.get('deferred.w3.n64m64.o0.d4.total')); b = num(d.get('deferred3.t0r0sb0.w3.n64m64.o0.d4.total'))
    if a and b: rr.append(b / a)
    out.append(f'| {n} | {fm(a)} | {fm(b)} | ' + ('{:.3f}'.format(b / a) if a and b else '-') + ' |')
out.append('| 几何平均 | | | {:.3f} |'.format(geo(rr)))
open(ROOT + '/docs/M-1_G3_H3.md', 'w').write('\n'.join(out) + '\n'); print('written')
