#!/usr/bin/env python3
"""Time breakdown of the 15 baseline matrices (blocked level order) from the calibrated cycle model (outputs of scripts/run_m0_baselines.sh, default
/data/home/xuxin/supernode_lu/m0cal_base). The breakdown items of the early model add up to the total; grouped as below. Prints markdown."""
import math, os, sys
OUT = sys.argv[1] if len(sys.argv) > 1 else '/data/home/xuxin/supernode_lu/m0cal_base'
MATS = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis".split()
G = [('APPLY 流入', ['apply_inflow']), ('同组额外拍', ['same_group_extra']), ('TRSM 面板', ['factor_panel']),
     ('装常驻行 APPLY', ['preload_stall', '-preload_trsm']), ('装常驻行 TRSM', ['preload_trsm']),
     ('TRSM 指令开销', ['o_op_trsm']), ('APPLY_GROUP 指令开销', ['o_op_group']), ('目标记录每臂开销', ['o_tgt']), ('指令开销其他', ['o_op_cycles', '-o_op_trsm', '-o_op_group', '-o_tgt']),
     ('译码', ['decode_stall']), ('取指', ['fetch_stall']),
     ('等对角单元', ['factor_diag']), ('等更新落地', ['drains']), ('池口冲突', ['diag_port']), ('MEM/HBM 等待', ['mem_wait', 'hbm_stall']), ('尾部', ['tail'])]
def val(b, pre, ks): return sum((-1 if k[0] == '-' else 1) * float(b.get(pre + '.' + k.lstrip('-'), 0)) for k in ks)
def block(p, cfg):
    cur = {}
    for l in open(p):
        l = l.rstrip('\n')
        if l == '---':
            if cur.get('config') == cfg: return cur
            cur = {}
        elif '=' in l: k, v = l.split('=', 1); cur.setdefault(k, v)
    return cur
print('| 矩阵 | 总拍数 | ' + ' | '.join(g for g, _ in G) + ' |'); print('|' + '---|' * (2 + len(G)))
tot = {g: 0.0 for g, _ in G}; T = 0.0; share = {g: [] for g, _ in G}
for n in MATS:
    b = block(f'{OUT}/{n}.txt', '1/next/r8/i0/o2/unit-batch16'); pre = next(k[:-6] for k in b if k.startswith('early.') and k.endswith('.total') and k.count('.') == 3)
    t = float(b[pre + '.total']); s = sum(val(b, pre, ks) for _, ks in G)
    assert abs(s - t) <= 1, (n, s, t)
    cells = []
    for g, ks in G:
        v = val(b, pre, ks); tot[g] += v; share[g].append(v / t); cells.append(f'{100 * v / t:.0f}%')
    T += t; print(f'| {n} | {int(t):,} | ' + ' | '.join(cells) + ' |')
print('| **15 个的平均占比** | | ' + ' | '.join(f'**{100 * sum(share[g]) / len(share[g]):.0f}%**' for g, _ in G) + ' |')
print('| 按总拍数加权 | | ' + ' | '.join(f'{100 * tot[g] / T:.0f}%' for g, _ in G) + ' |')
