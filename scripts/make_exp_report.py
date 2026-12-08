#!/usr/bin/env python3
"""docs/M-1_EXPERIMENTS.md from the experiment outputs: exp/NAME.{alpha,policy}.txt (snlu_explore) and expB/NAME/golden_report.txt (snlu_golden). Data only."""
import math, os, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXP = os.environ.get('EXP', '/data/home/xuxin/supernode_lu/exp'); EXPB = os.environ.get('EXPB', '/data/home/xuxin/supernode_lu/expB')
ALL = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace".split()
CORE = ALL[:15]
GOLD = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 thermomech_dK ASIC_320k ASIC_680k mc2depi rajat30 ecology1 Freescale1".split()
ALPHAS = ['-1', '0', '0.25', '0.5', '1', '2']
def blocks(path):
    out = []
    if not os.path.exists(path): return out
    cur = {}
    for l in open(path):
        l = l.rstrip('\n')
        if l == '---': out.append(cur); cur = {}; continue
        if '=' in l: k, v = l.split('=', 1); cur[k] = v
    return out
def kvfile(p):
    d = {}
    if os.path.exists(p):
        for l in open(p):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d[k] = v
    return d
def num(x):
    try: return float(x)
    except Exception: return None
def fm(x, f='{:.3g}'):
    v = num(x)
    if v is None: return '-'
    if not math.isfinite(v): return str(v)
    if v == int(v) and 1000 <= abs(v) < 1e15: return '{:,}'.format(int(v))
    return f.format(v)
def ms(c): v = num(c); return '-' if v is None else '{:.3f}'.format(v / 250e3)
def geo(xs):
    xs = [x for x in xs if x and x > 0]; return math.exp(sum(math.log(x) for x in xs) / len(xs)) if xs else float('nan')
alpha = {n: {b.get('alpha'): b for b in blocks(f'{EXP}/{n}.alpha.txt')} for n in ALL}
policy = {n: {b.get('policy'): b for b in blocks(f'{EXP}/{n}.policy.txt')} for n in ALL}
out = []
def table(title, hdr, rows, note=None):
    out.append('\n### ' + title + '\n')
    if note: out.append(note + '\n')
    out.append('| ' + ' | '.join(hdr) + ' |'); out.append('|' + '---|' * len(hdr))
    for r in rows: out.append('| ' + ' | '.join(str(x) for x in r) + ' |')
T = 'early.o0.d4.total'
# ---------------- policies ----------------
out.append('\n## 1. 池分配策略（α 不合并，O_op = 0，DEC_WPC = 4）\n')
rows = []
for n in ALL:
    r = [n]
    for p in ['first', 'next', 'earliest']:
        b = policy[n].get(p, {})
        if not b: r += ['-', '-', '-']; continue
        own = b.get('policy_failure', '-') == '-' and b.get('pool_allocation') == 'real'
        fit = 'yes' if own else ('no→first-fit' if b.get('pool_allocation') == 'real' else 'no (virtual)')
        r += [fit, fm(b.get('early.o0.d4.mem_wait')), fm(b.get(T))]
    rows.append(r)
table('表 1 三种策略：本策略是否放得下 / MEM 等待拍 / 早更新总拍数', ['矩阵', '首次 放得下', '首次 MEM 等待', '首次 总拍', '下一次 放得下', '下一次 MEM 等待', '下一次 总拍', '最早释放 放得下', '最早释放 MEM 等待', '最早释放 总拍'], rows,
      '"no→first-fit"：该策略放不下，整份计划退回首次适配（总拍数是首次适配的）；"no (virtual)"：首次适配也放不下，虚拟池估算。')
sumr = []
for p in ['first', 'next', 'earliest']:
    real = [n for n in ALL if policy[n].get('first', {}).get('pool_allocation') == 'real']
    ratio = geo([num(policy[n][p][T]) / num(policy[n]['first'][T]) for n in real if p in policy[n] and num(policy[n][p].get(T))])
    fits = sum(1 for n in ALL if policy[n].get(p, {}).get('policy_failure', '-') == '-' and policy[n].get(p, {}).get('pool_allocation') == 'real')
    sumr.append([p, fits, '{:.3f}'.format(ratio)])
table('表 1b 汇总', ['策略', '本策略放得下的矩阵数（29 个中）', '总拍数 / 首次适配（几何平均，首次适配放得下的矩阵）'], sumr)
# ---------------- F ----------------
out.append('\n## 2. 实验 F：超节点松弛合并（下一次适配，放不下退回首次适配）\n')
rows = []
for n in ALL:
    for a in ALPHAS:
        b = alpha[n].get(a, {})
        if not b: rows.append([n, a] + ['-'] * 10); continue
        rows.append([n, 'no merge' if a == '-1' else a, b.get('supernodes'), b.get('factors'), b.get('merged'), b.get('stored_elements'), b.get('closure_fill'), b.get('inflow_beats'), b.get('peak_addresses'), b.get('fact_bytes'),
                     b.get('pool_allocation') + ('' if b.get('policy_used') in (None, 'next-fit') else ' (' + b.get('policy_used') + ')'), b.get(T)])
table('表 2 每个矩阵、每个 α', ['矩阵', 'α', '超节点', 'FACTOR', '合并次数', '存储元素', '闭包补零', '流入向量', '地址峰值', 'FACT 字节', '池', '早更新总拍'], rows,
      'α = 0 只做新增元素为 0 的合并；"no merge" 是现状（不做合并步骤）。闭包补零：合并后为保持符号结构封闭而额外加入的元素（不在 α 的成本估计里）。')
summ = []; best_alpha, best_val = None, None
for a in ALPHAS:
    real = [n for n in ALL if alpha[n].get(a, {}).get('pool_allocation') == 'real' and alpha[n].get('-1', {}).get('pool_allocation') == 'real']
    g = geo([num(alpha[n][a][T]) / num(alpha[n]['-1'][T]) for n in real])
    gs = geo([num(alpha[n][a]['stored_elements']) / num(alpha[n]['-1']['stored_elements']) for n in ALL if alpha[n].get(a)])
    gv = geo([num(alpha[n][a]['supernodes']) / num(alpha[n]['-1']['supernodes']) for n in ALL if alpha[n].get(a)])
    fits = sum(1 for n in ALL if alpha[n].get(a, {}).get('pool_allocation') == 'real')
    summ.append([a, '{:.3f}'.format(gv), '{:.3f}'.format(gs), '{:.3f}'.format(g), len(real), fits])
    if a != '-1' and (best_val is None or g < best_val * 0.995): best_alpha, best_val = a, g   # ties within 0.5%: keep the smaller alpha (fewer stored elements)
table('表 2b 汇总（相对不合并，几何平均）', ['α', '超节点数比', '存储元素比', '总拍数比（真池矩阵）', '参与平均的矩阵', '真池放得下的矩阵数'], summ)
out.append(f'\n按总拍数几何平均，最好的 α = **{best_alpha}**（比值 {best_val:.3f}；相差不到 0.5% 时取较小的 α，存储元素更少）。各矩阵各自最好的 α：' + ', '.join(f"{n} {min((a for a in ALPHAS if alpha[n].get(a) and num(alpha[n][a].get(T))), key=lambda a: num(alpha[n][a][T]), default='-')}" for n in ALL) + '\n')
# ---------------- G ----------------
G = [('t0r0s', '现值'), ('t1r0s', 'T_diag 20+10w'), ('t2r0s', 'T_diag w1=15'), ('t0r1s', '排空按依赖'), ('t0r0i', '对角独立'), ('t1r1s', '20+10w + 依赖'), ('t1r0i', '20+10w + 独立'), ('t0r1i', '依赖 + 独立'), ('t1r1i', '20+10w + 依赖 + 独立'), ('t2r1i', 'w1=15 + 依赖 + 独立'), ('t2r1s', 'w1=15 + 依赖'), ('t2r0i', 'w1=15 + 独立')]
def gval(b, lab): return b.get(T) if lab == 't0r0s' else b.get(f'early.o0.d4.{lab}b0.total')
for a_lab, a in [('不合并', '-1'), (f'α = {best_alpha}', best_alpha)]:
    rows = []
    for n in CORE:
        b = alpha[n].get(a, {}); base = num(gval(b, 't0r0s')) if b else None
        rows.append([n] + [fm(gval(b, l)) + ('' if l == 't0r0s' or not base or not num(gval(b, l)) else ' ({:.2f})'.format(num(gval(b, l)) / base)) for l, _ in G])
    gm = ['几何平均比'] + ['1'] + ['{:.3f}'.format(geo([num(gval(alpha[n][a], l)) / num(gval(alpha[n][a], 't0r0s')) for n in CORE if alpha[n].get(a) and num(gval(alpha[n][a], l))])) for l, _ in G[1:]]
    rows.append(gm)
    table(f'表 3 实验 G：固定开销的敏感度（15 个基线矩阵，{a_lab}，早更新总拍数，括号内为相对现值）', ['矩阵'] + [x for _, x in G], rows)
# ---------------- D ----------------
rows = []
for n in ALL:
    b = alpha[n].get('-1', {})
    if not b: continue
    tot, same = num(b.get('inflow_beats')) or 0, num(b.get('same_group_beats')) or 0
    r = [n, b.get('inflow_beats'), b.get('same_group_beats')]
    for k in ['4k', '16k', '64k']: r.append('{:.3f}'.format(num(b.get('inflow_src_le_' + k)) / tot) if tot else '-')
    for k in ['4k', '16k', '64k']: r.append('{:.3f}'.format(num(b.get('same_src_le_' + k)) / same) if same else '-')
    rows.append(r)
table('表 4 实验 D：流入拍数按源 L 形向量数分档（不合并）', ['矩阵', '全部流入拍', '同组流入拍', '全部 ≤4K', '全部 ≤16K', '全部 ≤64K', '同组 ≤4K', '同组 ≤16K', '同组 ≤64K'], rows, '占比 = 源 L 形向量数不超过门限的流入拍 / 全部（或同组）流入拍。')
rows = []
for n in CORE:
    b = alpha[n].get('-1', {}); base = num(b.get(T))
    rows.append([n, fm(b.get(T))] + [fm(b.get(f'early.o0.d4.t0r0sb{k}.total')) + (' ({:.3f})'.format(num(b.get(f'early.o0.d4.t0r0sb{k}.total')) / base) if base and num(b.get(f'early.o0.d4.t0r0sb{k}.total')) else '') for k in (4096, 16384, 65536)])
table('表 4b 有源缓冲时的总拍数（15 个基线矩阵，不合并，括号内为相对无缓冲）', ['矩阵', '无缓冲', '缓冲 4K 向量', '缓冲 16K', '缓冲 64K'], rows)
# ---------------- H ----------------
items = ['apply_inflow', 'same_group_extra', 'preload_stall', 'hbm_stall', 'decode_stall', 'fetch_stall', 'factor_diag', 'factor_panel', 'drains', 'o_op_cycles', 'mem_wait', 'tail']
rows = []
for n in ALL:
    b = policy[n].get('next', {})
    if not b or not b.get('deferred.w3.o0.d4.total'): continue
    for mode, pre in [('早更新', 'early.o0.d4.'), ('全推迟 窗口 3', 'deferred.w3.o0.d4.'), ('全推迟 窗口 1', 'deferred.w1.o0.d4.')]:
        rows.append([n, mode, fm(b.get(pre + 'total'))] + [fm(b.get(pre + i)) for i in items] + [fm(b.get(pre + 'hbm_read_bytes')), fm(b.get(pre + 'onchip_peak'))])
table('表 5 实验 H：全推迟与早更新的分项（下一次适配，不合并，O_op = 0，DEC_WPC = 4；拍）', ['矩阵', '模式', '总拍'] + items + ['HBM 读字节', '片上峰值（地址）'], rows,
      '早更新行的 HBM 读字节只含 LOAD；片上峰值只对全推迟有意义（早更新的峰值见规划器的地址峰值）。')
rows = []
for n in ALL:
    b = policy[n].get('next', {})
    if not b or not b.get('deferred.w3.o0.d4.total'): continue
    e, d = num(b.get(T)), num(b.get('deferred.w3.o0.d4.total'))
    diffs = sorted(((num(b.get('deferred.w3.o0.d4.' + i)) or 0) - (num(b.get('early.o0.d4.' + i)) or 0), i) for i in items)
    up = [f'{i} {v:+,.0f}' for v, i in reversed(diffs) if v > 0][:3]
    rows.append([n, fm(e), fm(d), '{:.2f}'.format(d / e) if e else '-', '; '.join(up)])
table('表 5b 全推迟（窗口 3）比早更新多出的拍数主要来自', ['矩阵', '早更新', '全推迟', '比值', '增加最多的三项'], rows)
# ---------------- A / B / C ----------------
gold = {n: kvfile(f'{EXPB}/{n}/golden_report.txt') for n in GOLD}
rows = []
for n in GOLD:
    g = gold[n]
    for mode in ['', 'b_', 'c_']:
        for v in ['inv', 'sub']:
            t = mode + v
            if mode == '' and g.get('inv_golden_ok') is None and g.get('a_inv_golden_ok') is not None: t = 'a_' + v   # newer reports prefix every mode
            if g.get(t + '_golden_ok') is None: rows.append([n, (mode[:-1] or 'a') + '/' + v] + ['-'] * 9); continue
            rows.append([n, (mode[:-1] or 'a') + '/' + v, g.get(t + '_zero_pivots'), g.get(t + '_nonfinite'), fm(g.get(t + '_factor_err_probe')), fm(g.get(t + '_res0')),
                         g.get(t + '_refine_iterations'), fm(g.get(t + '_res_final')), (g.get(t + '_gm_outer', '-') + ' / ' + g.get(t + '_gm_inner', '-')) if g.get(t + '_gm_ran') == '1' else '(未运行)', fm(g.get(t + '_gm_res_final')) if g.get(t + '_gm_ran') == '1' else '-',
                         'pass' if g.get(t + '_refine_pass') == '1' or g.get(t + '_gm_pass') == '1' else 'FAIL'])
table('表 6 实验 A、B：零主元口径 × 显式逆/代入法；普通 IR 与 GMRES-IR', ['矩阵', '口径/求解', '替换个数', '非有限值', '分解误差(探针)', '残差 0 步', 'IR 步数', 'IR 终残差', 'GMRES-IR 外层/内层', 'GMRES-IR 终残差', '≤1e-8'], rows,
      '口径 a：只替换精确 ±0，下限 1e-13；b：只替换精确 ±0，下限 = sqrt(eps_fp32)·max|A_scaled|；c：|p| < sqrt(eps_fp32)·max|A_scaled| 即替换。IR 步数 -1 = 10 步未达 1e-8；GMRES-IR 只在 IR 未达时运行（外层 -1 = 10 次未达）。')
summ = []
for mode in ['', 'b_', 'c_']:
    for v in ['inv', 'sub']:
        t = mode + v; ir = sum(1 for n in GOLD if gold[n].get(t + '_refine_pass') == '1'); gm = sum(1 for n in GOLD if gold[n].get(t + '_refine_pass') != '1' and gold[n].get(t + '_gm_pass') == '1')
        nf = sum(1 for n in GOLD if (num(gold[n].get(t + '_nonfinite')) or 0) > 0)
        summ.append([(mode[:-1] or 'a') + '/' + v, ir, gm, len(GOLD) - ir - gm, nf])
table('表 6b 汇总（23 个黄金矩阵）', ['口径/求解', 'IR 达标', 'IR 未达、GMRES-IR 达标', '都未达', '出现非有限值的矩阵'], summ)
g, ga = gold.get('mc2depi', {}), kvfile(f'{EXPB}/mc2depi_alt/golden_report.txt')
rows = [[k, g.get('inv_' + k, '-'), g.get('sub_' + k, '-')] for k in ['zero_pivots', 'u_diag_min', 'u_diag_max', 'max_L', 'max_U', 'max_M', 'max_A', 'norm_1TA', 'norm_A1', 'norm_A', 'first_overflow', 'res0', 'res_final', 'x_err_inf']]
rows.append(['max|U| / max|M|', fm(num(g.get('inv_max_U')) / num(g.get('inv_max_M'))) if g.get('inv_max_M') else '-', fm(num(g.get('sub_max_U')) / num(g.get('sub_max_M'))) if g.get('sub_max_M') else '-'])
rows.append(['‖1ᵀA‖∞ / ‖A‖∞', fm(num(g.get('inv_norm_1TA')) / num(g.get('inv_norm_A'))) if g.get('inv_norm_A') else '-', '-'])
rows.append(['‖A·1‖∞ / ‖A‖∞', fm(num(g.get('inv_norm_A1')) / num(g.get('inv_norm_A'))) if g.get('inv_norm_A') else '-', '-'])
rows.append(['b = A·v（v_i = 1 + (i mod 10)/10）：残差历史', ga.get('inv_res_history', '-'), ga.get('sub_res_history', '-')])
rows.append(['b = A·v：GMRES-IR 外层/内层、终残差', ga.get('inv_gm_outer', '-') + ' / ' + ga.get('inv_gm_inner', '-') + ', ' + ga.get('inv_gm_res_final', '-'), ga.get('sub_gm_outer', '-') + ' / ' + ga.get('sub_gm_inner', '-') + ', ' + ga.get('sub_gm_res_final', '-')])
rows.append(['b = A·v：‖x − v‖∞', ga.get('inv_x_err_inf', '-'), ga.get('sub_x_err_inf', '-')])
table('表 7 实验 C：mc2depi 诊断（口径 a）', ['量', '显式逆', '代入法'], rows,
      'max|M| 是被分解的缩放后矩阵的最大元；max|A|、范数是原矩阵的。first_overflow：初次主机求解中第一次出现非有限值的位置（"-" = 没有）。')
text = '# M-1 软件实验（F、G、A、B、C、D、H、E；只写数据）\n\n来源：`scripts/make_exp_report.py` 读 `' + EXP + '`（`snlu_explore`）和 `' + EXPB + '`（`snlu_golden`）。周期数都是**模型估算**（`tools/cyclemodel/explore.cfg`，口径见 `docs/CYCLE_MODEL.md`），黄金结果是确定的计算结果。E 的导出格式见 `docs/EXPORT_FORMAT.md`。\n' + '\n'.join(out) + '\n'
open(ROOT + '/docs/M-1_EXPERIMENTS.md', 'w').write(text); print('written; best alpha', best_alpha)
