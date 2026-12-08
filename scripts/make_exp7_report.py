#!/usr/bin/env python3
"""docs/M-1_EXP7_MEASURED_HBM.md: G2+P+Q4+I1(16) on the 15 baseline matrices, hybrid on 6 matrices and experiment J, with the measured HBM parameters
(exp7_local: read 57 / write 35 cycles; exp7_remote: read 65 / write 43 cycles; bandwidth tables from hw/hbm_bench). Data only."""
import math, os, openpyxl
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = '/data/home/xuxin/supernode_lu'
LOC, REM, E4 = D + '/exp7_local', D + '/exp7_remote', D + '/exp4'
CORE = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis".split()
V = 'early.o0.d4.t2r1ib4096PQ4'
def kv(p):
    d = {}
    if os.path.exists(p):
        for l in open(p):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d[k] = v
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
base = {}
ws = openpyxl.load_workbook(D + '/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
rows = list(ws.iter_rows(values_only=True)); grp = None; cols = {}
for i, h in enumerate(rows[0]):
    if h: grp = h
    cols[i] = grp
pick = {'FLUME（方案A）': 'FLUME A', 'CKTSO 1T': 'CKTSO 1T', 'KLU 1T': 'KLU 1T', 'GLU3.0（A100, FP32）': 'GLU3 A100'}
for r in rows[2:]:
    if r[0]: base[r[0]] = {pick[cols[i]]: r[i] for i in cols if cols[i] in pick and rows[1][i] and 'ms' in str(rows[1][i])}
NX = '1/next/unit-batch16'; EF = '1/earliest/unit-batch16'
out = ['# M-1：用实测 HBM 参数重跑（G2+P+Q4+I1、混合、实验 J；只写数据）\n',
       '都是**周期模型估算**，250 MHz。参数来源 `docs/HBM_BOARD_REPORT_20261130.md`：带宽表 读 64 B 1.142 / 256 B 3.763 / 1 KB 8.822 / ≥4 KB 13.2 GB/s，写 1.333 / 4.265 / 9.47 / ≥4 KB 13.16 GB/s（单端口）；'
       '"本地"延迟 读 57 / 写 35 拍（`tools/cyclemodel/explore7_local.cfg`），"远端"延迟 读 65 / 写 43 拍（`explore7_remote.cfg`，测到的最差跨组值）。'
       'α = 1，O_op = 0，DEC_WPC = 4，I1 取"连续 ≥ 16 个 1×1 块"。原始输出 `' + LOC + '`、`' + REM + '`，生成脚本 `scripts/make_exp7_report.py`。'
       '对照列"旧参数"是 `exp4` 的 G2+P+Q4（HBM 延迟 150 拍、无带宽表、无 I1）。\n']
out += ['\n## 1. G2+P+Q4+I1（15 个基线矩阵，下一次适配，LOAD 等 ST）\n',
        '| 矩阵 | 池 | 旧参数 | 本地延迟 | 远端延迟 | 远端 / 本地 | 本地 / 旧 | 本地 ms（纯分解） | 墙钟 ms（+启动 31–38 µs） | ÷ KLU 1T | ÷ CKTSO 1T | ÷ FLUME A |', '|' + '---|' * 12]
r1, r2 = [], []
for n in CORE:
    bl, br = blocks(f'{LOC}/{n}.txt').get(NX, {}), blocks(f'{REM}/{n}.txt').get(NX, {})
    old = num(kv(f'{E4}/{n}.txt').get(V + '.total')); tl, tr = tot(bl), tot(br); ms = tl / 250e3
    cells = [n, bl.get('pool_allocation', '-'), fm(old), fm(tl), fm(tr), f'{tr / tl:.3f}', f'{tl / old:.3f}' if old else '-', f'{ms:.3f}', f'{ms + 0.031:.3f}–{ms + 0.038:.3f}']
    for k in ('KLU 1T', 'CKTSO 1T', 'FLUME A'): v = num(base.get(n, {}).get(k)); cells.append(f'{ms / v:.2f}' if v else '-')
    out.append('| ' + ' | '.join(cells) + ' |'); r1.append(tr / tl); r2.append(tl / old if old else None)
out.append(f'| 几何平均 | | | | | {geo(r1):.3f} | {geo(r2):.3f} | | | | | |')
out += ['\n"本地 / 旧"同时包含参数变化和 I1：Pd、poli4 的大幅下降主要来自 I1（旧参数那一列没有 I1）。\n']
out += ['\n"÷ KLU 1T" 等 = 本地延迟的估算时间 ÷ 该求解器实测数值分解时间（`15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx`），< 1 表示估算更快；比值用纯分解时间。墙钟 = 纯分解 + 实测空内核启动往返（中位数 31–38 µs，`docs/HBM_BOARD_REPORT_20261130.md`）。\n']
# breakdown for the 4 largest
out += ['\n本地延迟下的拍数分解（下一次适配）：\n', '| 矩阵 | 总拍 | 流入 | 对角 | 面板 | 排空 | MEM 等待 | 预取停顿 | HBM 停顿 | MEM 忙 |', '|' + '---|' * 10]
for n in CORE:
    b = blocks(f'{LOC}/{n}.txt').get(NX, {})
    out.append('| ' + ' | '.join([n, fm(tot(b))] + [fm(b.get(f'{V}.{k}')) for k in ('apply_inflow', 'factor_diag', 'factor_panel', 'drains', 'mem_wait', 'preload_stall', 'hbm_stall', 'mem_busy')]) + ' |')
# hybrid
out += ['\n## 2. 混合早更新 / 推迟更新（6 个矩阵；G2+P+Q4，推迟部分 N = 64、M = 64）\n',
        '| 矩阵 | 延迟 | 早更新池 | 推迟的 owner / 总 owner | 混合后峰值 | 放得下 | 全早更新 | 全推迟（H3，窗口 3） | 混合 | 混合（不推迟） | 混合 / 全早 | 混合 / 全推迟 | 混合 HBM 读 GiB |', '|' + '---|' * 13]
for n in "psmigr_1 pre2 Hamrle3 FullChip ML_Laplace ecology1".split():
    for lab, dd in (('本地', LOC), ('远端', REM)):
        d = blocks(f'{dd}/{n}.txt').get(NX, {}); k = 'hybrid.t2r1ib4096PQ4.n64m64.'
        e, de, hy, h0 = (num(d.get(x)) for x in (V + '.total', 'deferred3.t2r1ib4096PQ4.w3.n64m64.o0.d4.total', k + 'total', k + 'total_no_deferral'))
        ow, dfo = num(d.get(k + 'owners')), num(d.get(k + 'deferred_owners'))
        out.append(f"| {n} | {lab} | {d.get('pool_allocation')} | {fm(dfo)} / {fm(ow)} ({dfo / ow:.1%}) | {fm(d.get(k + 'peak'))} | {'yes' if d.get(k + 'fits') == '1' else 'NO'} | {fm(e)} | {fm(de)} | {fm(hy)} | {fm(h0)} | {hy / e:.2f} | {hy / de:.2f} | {num(d.get(k + 'hbm_read_bytes')) / 2**30:.2f} |")
out.append('\n混合时间线不模拟池地址复用（同 `docs/M-1_Q4_HYBRID_I1_I2.md` 第 2 节的说明），ecology1 的"混合（不推迟）"不是可达时间。\n')
# J
out += ['\n## 3. 实验 J：池复用的 LOAD 等 ST 还是等 SR；下一次适配 vs 最早释放优先（放不下时整份计划退回首次适配）\n',
        '| 矩阵 | 延迟 | 策略 | 实际使用 | 等 ST：MEM 等待 | 等 ST：总拍 | 等 SR：MEM 等待 | 等 SR：总拍 | SR / ST |', '|' + '---|' * 9]
jr = {}
for n in "ecology1 mc2depi thermomech_dK Freescale1 rajat30".split():
    for lab, dd in (('本地', LOC), ('远端', REM)):
        bs = blocks(f'{dd}/{n}.txt')
        for pl, cf in (('下一次适配', NX), ('最早释放优先', EF)):
            b = bs.get(cf, {}); st, sr = tot(b), tot(b, V + 'W')
            out.append(f"| {n} | {lab} | {pl} | {b.get('policy_used', '-')}{'' if b.get('pool_allocation') == 'real' else '（虚拟池）'} | {fm(b.get(V + '.mem_wait'))} | {fm(st)} | {fm(b.get(V + 'W.mem_wait'))} | {fm(sr)} | {sr / st:.4f} |")
            jr.setdefault((lab, pl), []).append(sr / st)
out += ['\n| 延迟 | 策略 | SR / ST 几何平均（5 个矩阵） |', '|---|---|---|'] + [f'| {a} | {b} | {geo(v):.4f} |' for (a, b), v in jr.items()]
open(ROOT + '/docs/M-1_EXP7_MEASURED_HBM.md', 'w').write('\n'.join(out) + '\n'); print('written')
