#!/usr/bin/env python3
"""docs/M-1_Q4_HYBRID_I1_I2.md: Q limited to widths <= 4, hybrid early/deferred estimate (exp4), I1 batch pivot check and I2 strict storage with sibling merging (exp5). Data only."""
import math, os, openpyxl
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
E4, E5 = '/data/home/xuxin/supernode_lu/exp4', '/data/home/xuxin/supernode_lu/exp5'
ALL = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace".split()
CORE = ALL[:15]
def kv(p):
    d = {}
    if os.path.exists(p):
        for l in open(p):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d[k] = v
    return d
def blocks(p):
    out, cur = [], {}
    if not os.path.exists(p): return out
    for l in open(p):
        l = l.rstrip('\n')
        if l == '---': out.append(cur); cur = {}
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
base = {}
ws = openpyxl.load_workbook('/data/home/xuxin/supernode_lu/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
rows = list(ws.iter_rows(values_only=True)); grp = None; cols = {}
for i, h in enumerate(rows[0]):
    if h: grp = h
    cols[i] = grp
pick = {'FLUME（方案A）': 'FLUME A', 'CKTSO 1T': 'CKTSO 1T', 'KLU 1T': 'KLU 1T', 'GLU3.0（A100, FP32）': 'GLU3 A100'}
for r in rows[2:]:
    if r[0]: base[r[0]] = {pick[cols[i]]: r[i] for i in cols if cols[i] in pick and rows[1][i] and 'ms' in str(rows[1][i])}
out = ['# M-1 补充：Q 的宽度限制、混合早/推迟、I1、I2（只写数据）\n', '都是**周期模型估算**（HBM 延迟 150 拍）；α = 1、下一次适配、O_op = 0、DEC_WPC = 4，除非另注。原始输出 `' + E4 + '`、`' + E5 + '`，生成脚本 `scripts/make_exp45_report.py`。\n']
# ---- Q4 ----
out += ['\n## 1. Q 只对宽度 ≤ 4 的超节点流水化（Q4）与完整 Q（15 个基线矩阵；都在 G2+P 之上）\n', '| 矩阵 | G2+P | G2+P+Q | G2+P+Q4 | Q4 / Q | Q / P | Q4 / P |', '|---|---|---|---|---|---|---|']
a, b2, c2 = [], [], []
for n in CORE:
    d = kv(f'{E4}/{n}.txt'); P, Q, Q4 = (num(d.get(f'early.o0.d4.t2r1ib4096{x}.total')) for x in ('P', 'PQ', 'PQ4'))
    out.append(f'| {n} | {fm(P)} | {fm(Q)} | {fm(Q4)} | {Q4 / Q:.3f} | {Q / P:.3f} | {Q4 / P:.3f} |'); a.append(Q4 / Q); b2.append(Q / P); c2.append(Q4 / P)
out.append(f'| 几何平均 | | | | {geo(a):.3f} | {geo(b2):.3f} | {geo(c2):.3f} |')
# ---- hybrid ----
out += ['\n## 2. 按 owner 混合早更新 / 推迟更新（估算；G2+P+Q，推迟部分 N = 64、M = 64）\n',
        '选择：全部早更新时"地址数 × 存活时长"最大的 owner 优先改为推迟，二分查找最少的个数使地址峰值 ≤ POOL_ADDR = 327,680（不计碎片）。时间线：COMP 顺序上 [推迟 owner 的全部更新（源从 HBM 读，须等源写回）] → FACTOR → [早更新目标的 APPLY]；LOAD 与推迟读共用请求级读通道。"混合（不推迟）"是同一时间线不推迟任何 owner 的结果，用来看这个简化时间线与早更新模型的差别。\n',
        '| 矩阵 | 早更新池 | owner 数 | 推迟的 owner | 全早更新地址峰值 | 混合后峰值 | 放得下 | 全早更新总拍 | 全推迟总拍（H3） | 混合总拍 | 混合（不推迟） | 混合 / 全早 | 混合 / 全推迟 | 混合 HBM 读 GiB |', '|' + '---|' * 14]
for n in "psmigr_1 pre2 Hamrle3 FullChip ML_Laplace ecology1".split():
    d = kv(f'{E4}/{n}.txt'); k = 'hybrid.t2r1ib4096PQ.n64m64.'
    e, de, hy, h0 = (num(d.get(x)) for x in ('early.o0.d4.t2r1ib4096PQ.total', 'deferred3.t2r1ib4096PQ.w3.n64m64.o0.d4.total', k + 'total', k + 'total_no_deferral'))
    ow, dfo = num(d.get(k + 'owners')), num(d.get(k + 'deferred_owners'))
    out.append(f"| {n} | {d.get('pool_allocation')} | {fm(ow)} | {fm(dfo)} ({dfo / ow:.1%}) | {fm(d.get(k + 'peak_all_early'))} | {fm(d.get(k + 'peak'))} | {'yes' if d.get(k + 'fits') == '1' else 'NO'} | {fm(e)} | {fm(de)} | {fm(hy)} | {fm(h0)} | {hy / e:.2f} | {hy / de:.2f} | {num(d.get(k + 'hbm_read_bytes')) / 2**30:.2f} |")
ec = kv(f'{E4}/ecology1.txt')
out.append(f"\necology1 的早更新模型（真池）里 MEM 等待占 {num(ec.get('early.o0.d4.t2r1ib4096PQ.mem_wait')) / num(ec.get('early.o0.d4.t2r1ib4096PQ.total')):.0%}（LOAD 等待前一个占用者 STORE，池地址复用）；混合时间线不模拟池地址复用，所以 ecology1 的\"混合（不推迟）\"比早更新快得多。这一列只说明简化时间线的口径，不是 ecology1 的可达时间。\n")
# ---- I1 ----
out += ['\n## 3. I1：1×1 BTF 块用批量主元检查（每拍 16 个，只做零主元判断和替换），不走 FACTOR\n',
        '批量检查在 MEM 引擎上独立进行：读 + 写各 ⌈n₁/16⌉ 拍，加两次 HBM 延迟；总拍数取 max(主时间线, 批量检查)。打包超节点要求列连续，所以被拿走的 1×1 块会把包切开；"I1(16)" 只拿走连续 ≥ 16 个 1×1 块的整段，零散的 1×1 块仍留在包里。对角配置 G2+P+Q。\n',
        '| 矩阵 | n | 1×1 块列 / n | 形状数：原 → I1 → I1(16) | 原 G2+P+Q | +I1 | +I1(16) | 最好 ms | 最好 ÷ KLU 1T | ÷ CKTSO 1T | ÷ FLUME A |', '|' + '---|' * 11]
for n in "Pd poli4 mult_dcop_03 rajat26 onetone2 add20 ASIC_320k ASIC_680k".split():
    b0 = next((x for x in blocks(f'{E5}/{n}.i2.txt') if x.get('config') == '1/next'), {}); bl = base.get(n, {}); sz = kv(f'{E5}/size1/{n}/plan_report.txt')
    i1 = {x.get('config'): x for x in blocks(f'{E5}/{n}.i1.txt')}
    r1, r16 = i1.get('1/next/unit-batch1', {}), i1.get('1/next/unit-batch16', {})
    def tot(x):
        if not x: return None
        v = num(x.get('early.o0.d4.t2r1ib4096PQ.total_with_unit_batch')); return v if v else num(x.get('early.o0.d4.t2r1ib4096PQ.total'))
    t0, t1, t16 = num(b0.get('early.o0.d4.t2r1ib4096PQ.total')), tot(r1), tot(r16)
    best = min(x for x in (t0, t1, t16) if x); t = best / 250e3
    nn, s1 = num(sz.get('n')), num(sz.get('btf_blocks_size1'))
    cells = [n, fm(nn), ('{:.1%}'.format(s1 / nn) if nn and s1 is not None else '-'), f"{fm(b0.get('supernodes'))} → {fm(r1.get('supernodes'))} → {fm(r16.get('supernodes'))}", fm(t0), fm(t1), fm(t16), '{:.3f}'.format(t)]
    for k in ('KLU 1T', 'CKTSO 1T', 'FLUME A'): v = num(bl.get(k)); cells.append('{:.2f}'.format(t / v) if v else '-')
    out.append('| ' + ' | '.join(cells) + ' |')
out.append('\n1×1 BTF 块所占列数（全部 29 个矩阵；规划器统计，`snlu_plan --stats-only`）：\n')
out += ['| 矩阵 | n | BTF 块数 | 1×1 块数 | 1×1 块列数 / n |', '|---|---|---|---|---|']
for n in ALL:
    d = kv(f'{E5}/size1/{n}/plan_report.txt')
    if not d: out.append(f'| {n} | - | - | - | - |'); continue
    out.append(f"| {n} | {fm(d.get('n'))} | {fm(d.get('btf_blocks'))} | {fm(d.get('btf_blocks_size1'))} | {num(d.get('btf_blocks_size1')) / num(d.get('n')):.1%} |")
# ---- I2 ----
out += ['\n## 4. I2：存储严格、片上补零；允许合并相邻的兄弟叶子（G2+P+Q）\n',
        '"现状" = α = 1、只合并子到父、补零也存进 FACT。I2 的各列：合并补的零（以及合并后符号闭包加的零）只占片上地址，不进 FACT、不进 HBM 流量；FACT 元素按合并前的形状计。兄弟叶子 = 没有任何形状更新它、列连续的两个相邻形状，合并后宽度 ≤ 16，同样按 α 判断。\n',
        '| 矩阵 | 配置 | 超节点 | FACTOR | 兄弟合并 | 流入向量 | 片上地址峰值 | FACT 元素 | 总拍 | 总拍 / 现状 |', '|' + '---|' * 10]
gm = {}
for n in ALL:
    bs = blocks(f'{E5}/{n}.i2.txt')
    if not bs: continue
    cur = next((b for b in bs if b.get('config') == '1/next'), None); t0 = num(cur.get('early.o0.d4.t2r1ib4096PQ.total')) if cur else None
    for b in bs:
        sib = 'siblings' in b.get('config', '')
        lab = ('现状 α=1' if not sib else 'I2 α=' + b.get('alpha', '?'))
        t = num(b.get('early.o0.d4.t2r1ib4096PQ.total')); fact = b.get('stored_elements_premerge') if sib else b.get('stored_elements')
        out.append(f"| {n} | {lab} | {fm(b.get('supernodes'))} | {fm(b.get('factors'))} | {fm(b.get('merged_siblings'))} | {fm(b.get('inflow_beats'))} | {fm(b.get('peak_addresses'))}{'' if b.get('pool_allocation') == 'real' else ' (虚拟池)'} | {fm(fact)} | {fm(t)} | {('{:.3f}'.format(t / t0)) if t and t0 else '-'} |")
        if sib and t and t0 and cur.get('pool_allocation') == 'real' and b.get('pool_allocation') == 'real': gm.setdefault(b.get('alpha'), []).append(t / t0)
out += ['\n汇总（总拍 / 现状，几何平均，两者都放进真池的矩阵）：\n', '| I2 α | 矩阵数 | 比值 |', '|---|---|---|']
for a in ('1', '2', '4', 'inf'):
    if a in gm: out.append(f'| {a} | {len(gm[a])} | {geo(gm[a]):.3f} |')
out += ['\n### 4b. 只放开 α、不合并兄弟（存储严格，15 个基线矩阵；总拍与 α = 1 相比）\n', '| 矩阵 | α=1 超节点 / 总拍 | α=2 | α=4 | α=∞ |', '|---|---|---|---|---|']
for n in CORE:
    cur = next((b for b in blocks(f'{E5}/{n}.i2.txt') if b.get('config') == '1/next'), {}); t0 = num(cur.get('early.o0.d4.t2r1ib4096PQ.total'))
    ns = {b.get('alpha'): b for b in blocks(f'{E5}/{n}.i2ns.txt')}
    cells = [n, f"{fm(cur.get('supernodes'))} / {fm(t0)}"]
    for a in ('2', '4', 'inf'):
        b = ns.get(a, {}); t = num(b.get('early.o0.d4.t2r1ib4096PQ.total'))
        cells.append(f"{fm(b.get('supernodes'))} / {fm(t)} ({t / t0:.3f})" if t and t0 else '-')
    out.append('| ' + ' | '.join(cells) + ' |')
open(ROOT + '/docs/M-1_Q4_HYBRID_I1_I2.md', 'w').write('\n'.join(out) + '\n'); print('written')
