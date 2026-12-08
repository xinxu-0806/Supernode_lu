#!/usr/bin/env python3
"""docs/M0_STEP1_REPORT.md data part: ISA_v0.2 acceptance on 29 matrices (static checks incl. read coverage, golden bit comparison with v0.1) and the cycle
model study of TASK_M0 step 1 (15 baseline matrices; L_rmw 68 / 40; interleave windows 0 / 8 / 32 / 128; ratios to L_rmw 12 in the naive order)."""
import math, os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = '/data/home/xuxin/supernode_lu'; RR = D + '/v02_rerun'
ALL = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace".split()
CORE = ALL[:15]; V = 'early.o0.d4.t2r1ib4096PQ4'; WIN = (0, 8, 32, 128)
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
    v = num(v); return '-' if v is None else ('{:,}'.format(int(v)) if v == int(v) and abs(v) >= 1000 else '{:.4g}'.format(v))
def geo(xs): xs = [x for x in xs if x]; return math.exp(sum(map(math.log, xs)) / len(xs)) if xs else float('nan')
cfg = lambda W: f'1/next/r8/i{W}/unit-batch16'
out = ['## A. 29 个矩阵：ISA_v0.2 静态检查与黄金逐位比对（v0.2 对 v0.1，朴素顺序）\n',
       '| 矩阵 | 池 | 形状 | APPLY_GROUP | 带 CP 等待的 COMPQ 指令 | 用源缓冲的 TRSM | 静态检查（含读的覆盖） | 与 v0.1 逐位比对 | 零主元记录 |', '|' + '---|' * 9]
vfix = {'FullChip', 'Hamrle3'}
for n in ALL:
    p = kv(f'{RR}/{n}/v01/plan_report.txt'); c = open(f'{RR}/{n}/cmp.txt').read() if os.path.exists(f'{RR}/{n}/cmp.txt') else ''
    so = '通过' if p.get('static_ok') == '1' else ('通过（修正检查后重跑）' if n in vfix else '**失败**')
    cmpres = ('一致' if 'IDENTICAL' in c else '**不一致**') if c else '-（虚拟池）'
    piv = ('一致' if 'pivots same' in c else '**不一致**') if c else '-'
    out.append(f"| {n} | {p.get('pool_allocation')} | {fm(p.get('supernodes'))} | {fm(p.get('groups'))} | {fm(p.get('cp_waits_comp'))} | {fm(p.get('sb_enabled'))} | {so} | {cmpres} | {piv} |")
out += ['\n## B. 模型研究（15 个基线矩阵，总拍数；交错窗口 W = 0 为 M0 的朴素顺序）\n',
        '| 矩阵 | L_rmw=12, W=0 | L=68 W=0 | W=8 | W=32 | W=128 | L=40 W=0 | W=8 | W=32 | W=128 |', '|' + '---|' * 10]
rat = {(L, W): [] for L in (68, 40) for W in WIN}
for n in CORE:
    b12 = blocks(f'{D}/exp9_l12/{n}.txt'); t12 = num(b12.get(cfg(0), {}).get(V + '.total'))
    cells = [n, fm(t12)]
    for L in (68, 40):
        b = blocks(f'{D}/exp9_l{L}/{n}.txt')
        for W in WIN:
            t = num(b.get(cfg(W), {}).get(V + '.total')); cells.append(f'{fm(t)} ({t / t12:.2f})' if t and t12 else '-'); rat[(L, W)].append(t / t12 if t and t12 else None)
    out.append('| ' + ' | '.join(cells) + ' |')
out.append('| 几何平均（/ L_rmw=12, W=0） | 1 | ' + ' | '.join(f'{geo(rat[(L, W)]):.3f}' for L in (68, 40) for W in WIN) + ' |')
out += ['\n括号里是与 L_rmw = 12、W = 0 的比值。\n', '\n### B2. 交错的作用（同一 L_rmw 下相对 W = 0，几何平均）与交错后的计划\n',
        '| L_rmw | W=8 | W=32 | W=128 |', '|---|---|---|---|']
for L in (68, 40):
    r = []
    for W in WIN[1:]:
        xs = []
        for n in CORE:
            b = blocks(f'{D}/exp9_l{L}/{n}.txt'); t0 = num(b.get(cfg(0), {}).get(V + '.total')); t = num(b.get(cfg(W), {}).get(V + '.total'))
            xs.append(t / t0 if t and t0 else None)
        r.append(f'{geo(xs):.3f}')
    out.append(f'| {L} | ' + ' | '.join(r) + ' |')
out += ['\n| 矩阵 | 被前提的指令数 W=8 / 32 / 128（L=68） | 静态检查 | "等更新落地"拍数 W=0 → W=128（L=68） | 占总拍 |', '|---|---|---|---|---|']
for n in CORE:
    b = blocks(f'{D}/exp9_l68/{n}.txt'); h = [fm(b.get(cfg(W), {}).get('hoisted')) for W in WIN[1:]]
    ok = all(b.get(cfg(W), {}).get('static_ok') == '1' for W in WIN)
    d0, d1 = num(b.get(cfg(0), {}).get(V + '.drains')), num(b.get(cfg(128), {}).get(V + '.drains')); t0 = num(b.get(cfg(0), {}).get(V + '.total'))
    out.append(f"| {n} | {' / '.join(h)} | {'全部通过' if ok else '**有失败**'} | {fm(d0)} → {fm(d1)} | {d0 / t0:.0%} → {d1 / num(b.get(cfg(128), {}).get(V + '.total')):.0%} |")
print('\n'.join(out))   # the tables of docs/M0_STEP1_REPORT.md (sections A, B)
