#!/usr/bin/env python3
"""Experiment K (orders by level, docs/M0_EXP_K_REPORT.md tables): 15 baseline matrices + Freescale1, rajat30; L_rmw 68 and 40;
naive order, naive + interleave window 8, (a) by level, (b) by level in blocks; totals relative to L_rmw 12 in the naive order."""
import math, os
D = '/data/home/xuxin/supernode_lu'; V = 'early.o0.d4.t2r1ib4096PQ4'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis Freescale1 rajat30".split()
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
cfg = lambda o, w: f'1/next/r8/i{w}/o{o}/unit-batch16'
VARS = [('朴素', 0, 0), ('交错 W=8', 0, 8), ('(a) 按层', 1, 0), ('(b) 分块按层', 2, 0)]
out = []
for L in (68, 40):
    out += [f'\n### L_rmw = {L}\n', '| 矩阵 | 超节点 | 层数 (a) | 块数 (b) | 层数 (b，块内最大) | ' + ' | '.join(f'{v[0]} 总拍（/L12）' for v in VARS) + ' | ' + ' | '.join(f'{v[0]} 等落地占比' for v in VARS) + ' | ' + ' | '.join(f'{v[0]} 池峰值 / 放得下' for v in VARS) + ' | 静态检查 |',
            '|' + '---|' * (6 + 3 * len(VARS))]
    rat = {v[0]: [] for v in VARS}
    for n in MATS:
        b12 = blocks(f'{D}/expK_l12/{n}.txt'); t12 = num(b12.get(cfg(0, 0), {}).get(V + '.total'))
        b = blocks(f'{D}/expK_l{L}/{n}.txt'); rows = {v[0]: b.get(cfg(v[1], v[2]), {}) for v in VARS}
        tot = {k: num(r.get(V + '.total')) for k, r in rows.items()}
        frac = num(rows['(b) 分块按层'].get('order_block_frac'))
        cells = [n, fm(rows['朴素'].get('supernodes')), fm(rows['(a) 按层'].get('levels')), fm(rows['(b) 分块按层'].get('order_blocks')) + (f'（系数 {frac:.2f}）' if frac and frac < 0.89 else ''), fm(rows['(b) 分块按层'].get('levels'))]
        cells += [f'{fm(tot[k])} ({tot[k] / t12:.2f})' if tot[k] and t12 else '-' for k in rat]
        cells += [f"{num(rows[k].get(V + '.drains')) / tot[k]:.0%}" if tot[k] else '-' for k in rat]
        cells += [f"{fm(rows[k].get('peak_addresses'))} / {'是' if rows[k].get('pool_fit') == '1' else '**否**'}" for k in rat]
        bad = [k for k, r in rows.items() if r.get('static_ok') != '1']
        cells.append('全部通过' if not bad else '、'.join(bad) + ' 失败' + ('（同时在用的形状 > 2^20，不可表示）' if all(rows[k].get('virtual_aliased') == '1' for k in bad) else ''))
        out.append('| ' + ' | '.join(cells) + ' |')
        for k in rat: rat[k].append(tot[k] / t12 if tot[k] and t12 else None)
    out.append('| 几何平均（17 个） | | | | | ' + ' | '.join(f'{geo(rat[k]):.3f}' for k in rat) + ' |' + ' |' * (2 * len(VARS) + 1))
    core = {k: geo(v[:15]) for k, v in rat.items()}
    out.append('| 几何平均（15 个基线） | | | | | ' + ' | '.join(f'{core[k]:.3f}' for k in rat) + ' |' + ' |' * (2 * len(VARS) + 1))
print('\n'.join(out))
