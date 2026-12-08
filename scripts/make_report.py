#!/usr/bin/env python3 -I
"""Build docs/STATS_REPORT_v0.md from results/stats. Usage: scripts/make_report.py"""
import csv, glob, os, statistics as st
import openpyxl

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
R = f'{root}/results/stats'
VARS = ['nd', 'amd', 'nd-nobtf', 'nd-dropzeros', 'nd-nobtf-dropzeros']
WIDTHS = [8, 16, 32]
names = []
for line in open(f'{root}/matrices.txt'):
    s = line.split('#')[0].strip()
    if s: names.append(s)
tier_of, tier = {}, None
for line in open(f'{root}/matrices.txt'):
    s = line.strip()
    if s.startswith('# ['): tier = s[3:s.index(']')]
    elif s and not s.startswith('#'): tier_of[s.split('/')[1]] = tier
short = [g.split('/')[1] for g in names]

def kv(path):
    d = {}
    if os.path.exists(path):
        for l in open(path):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d[k] = v
    return d
rows, status, info = {}, {}, {}
for n in short:
    for v in VARS:
        d = f'{R}/{n}/{v}'
        if not os.path.isdir(d): continue
        status[(n, v)] = kv(f'{d}/run_status.txt'); info[(n, v)] = kv(f'{d}/run_info.txt')
        for w in WIDTHS:
            p = f'{d}/W{w}/summary_row.csv'
            if os.path.exists(p):
                rows[(n, v, w)] = next(csv.DictReader(open(p)))
man = {r['group_name'].split('/')[1]: r for r in csv.DictReader(open(f'{root}/matrices.manifest.tsv'), delimiter='\t')}
ws = openpyxl.load_workbook(os.path.join(os.path.dirname(root), '15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx'), data_only=True).active
base = {r[0]: (int(r[1]), int(r[2])) for r in ws.iter_rows(min_row=3, values_only=True) if r[0] and r[1] and str(r[1]).isdigit()}

f = lambda x, p=2: '—' if x in ('', None) else f'{float(x):.{p}f}'
pct = lambda x: '—' if x in ('', None) else f'{100*float(x):.1f}%'
gi = lambda x: '—' if x in ('', None) else f'{int(float(x)):,}'
def g(x, p=3): return '—' if x in ('', None) else f'{float(x):.{p}g}'
def table(head, body):
    return ['| ' + ' | '.join(head) + ' |', '|' + '|'.join(['---'] * len(head)) + '|'] + ['| ' + ' | '.join(r) + ' |' for r in body]

L = []
A = L.append
A('# STATS_REPORT_v0'); A('')
A('第 0 号任务第 5 步的统计报告。由 `scripts/make_report.py` 从 `results/stats/` 生成（原始 CSV 在 `results/stats/`，不进 git）。'); A('')
A('## 0. 怎么读这份报告'); A('')
A('- **确定量**：由 HiSLU 实际算出的符号分解和超节点结构直接数出来的量（超节点数、补零后元素数、E、L 形大小、活跃集峰值、各种占比）。同一矩阵、同一排序和宽度下可重复。')
A('- **模型估算**：只有"开销 100 拍时的关键路径与平均并行度"。它来自一个占位模型（每个超节点任务固定开销 100 拍，一个 64 MAC/拍的阵列，见 `tools/stats/fpga_plan_stats.cpp`），**不是硬件事实，也不是实测**。')
A('- **实测**：只有每个任务在本机上的墙钟时间和峰值内存（第 6 节），它们是预处理软件在一台共享服务器上的耗时，不代表硬件性能。')
A('- 默认配置 `nd` = HiSLU 默认流程（MC64 式匹配 → BTF → ND(METIS)+AMD → 符号分解 → 超节点，宽度上限 W）。变体：`amd` = 纯 AMD；`nd-nobtf` = 不做 BTF；`nd-dropzeros` = 去掉零值条目（与基线表 nnz 口径一致）。')
A('- **补零比例 = V / 未补零 nnz(L+U)**，V 为补零后的元素总数。未补零 nnz(L+U) 是 HiSLU 符号分解的结果（对角元算一次）。')
A('- **E** = 所有更新块对的 m×n 之和（每个元素被更新的总次数）。**L 形** = 对角块 + 列面板 + 行面板。**单簇活跃集峰值**：按超节点编号顺序执行，只统计被更新过的 owner，驻留区间为 [第一个更新它的源, 它自己的分解步]；FP32 字节。')
A('- **按宽度的计算量分布**以 `update_MACs`（只算外积更新的乘加）为主，`all_work`（对角 LU + 面板 + 更新，沿用 HiSLU 的 flop 公式，当乘加当量）作为第二列。**顶层隔板占比**同样两列都给，以 `update_MACs` 为主。')
A('- 基线表中各求解器的 FLOP 口径不同；GFLOP/s 的口径以后统一定义，本报告不比较 GFLOP/s。')
A('- 因子大小是否放得进 8 GiB 只比较 FP32 因子元素字节数，不含指令流。')
A('- 纯 pattern 矩阵的数值填 1.0（本批矩阵中没有 pattern 矩阵，见各矩阵的 `note`）。')
A('- **超出 8 GB 规格的 4 个矩阵**：ML_Geer、atmosmodd、atmosmodl、Transport 的 FP32 因子在 W=8/16/32 下均超过 8 GiB（见各表"放进8GiB"列），已标为"超出 8 GB 规格"，**移出 FPGA 评测集，保留 CPU 统计**（`matrices.txt` 的 `[cpu-only]` 一节、DESIGN_v0 第 12 节）。它们仍出现在下面各表里，便于对照。'); A('')

# ---- 1. matrix versions
A('## 1. 矩阵版本、SHA256 与基线对照'); A('')
body = []
for g_ in names:
    n = g_.split('/')[1]; m = man.get(n)
    if not m: body.append([n, '缺失', '', '', '', '']); continue
    ni = info.get((n, 'nd'), {})
    nnz = ni.get('nnz_A', ''); nz = info.get((n, 'nd'), {}).get('explicit_zeros_in_file', '')
    b = base.get(n)
    if b:
        cmp = '一致' if nnz and int(nnz) == b[1] else ('**不一致**' + ('（去零后一致，见 `nd-dropzeros`）' if info.get((n, 'nd-dropzeros'), {}).get('nnz_A', '') == str(b[1]) else ''))
        bl = f'{b[1]:,}'
    else: cmp, bl = '无基线', ''
    body.append([f'{n} ({tier_of[n]})', m['source_kind'], f'`{m["sha256"]}`', gi(nnz) if nnz else '—', bl, cmp])
L += table(['矩阵 (集合)', '来源', 'SHA256', '本报告用的 nnz(A)', '基线 nnz', '与基线'], body)
A(''); A('add20 使用去零的过滤版（基线 nnz=13151）；其余矩阵为本机 `paper_suite` 或用户补充的原文件，未做改动。'); A('')

# ---- 2-4 main tables per width (default nd)
def main_tables(v, w, title):
    A(f'### {title}'); A('')
    rs = [(n, rows[(n, v, w)]) for n in short if (n, v, w) in rows]
    if not rs: A('（无数据）'); A(''); return
    A('**(a) 规模与补零（确定量）**'); A('')
    L.extend(table(['矩阵', 'n', 'nnz(A)', '超节点数', '宽度1占比', '宽度中位数', 'nnz(L+U)', '补零后元素数 V', 'FP32 (MiB)', '补零比例 V/nnz', '放进8GiB'],
        [[n, gi(r['n'] if 'n' in r else info[(n, v)]['n']), gi(r['nnz_A']), gi(r['supernodes']), pct(r['width1_frac']), r['width_median'], gi(r['nnz_LU']), gi(r['V']), f(r['fp32_MiB'], 2), f(r['pad_ratio'], 3), '是' if r['fits_8GiB'] == '1' else '**否**'] for n, r in rs]))
    A(''); A('**(b) 更新量与片上占用（确定量）**'); A('')
    L.extend(table(['矩阵', 'E', 'E/V', '最大L形 (KiB)', '单簇活跃集峰值 (MiB)'],
        [[n, gi(r['E']), f(r['E_over_V'], 2), f(r['max_lshape_KiB'], 1), f(r['peak_active_MiB'], 3)] for n, r in rs]))
    A(''); A('**(c) 按源超节点宽度的乘加分布（update_MACs 占比 / all_work 占比）**'); A('')
    bk = [('w1', '1'), ('w2_3', '2–3'), ('w4_7', '4–7'), ('w8_15', '8–15'), ('w16_31', '16–31'), ('w32p', '32+')]
    L.extend(table(['矩阵'] + [b for _, b in bk],
        [[n] + [f"{100*float(r['upd_'+k]):.1f}% / {100*float(r['all_'+k]):.1f}%" for k, _ in bk] for n, r in rs]))
    A(''); A('**(d) 顶层隔板占比（update_MACs / all_work）**'); A('')
    L.extend(table(['矩阵', '口径', 'ND 隔板（深度≤1，有子区域）', '最后 1% 超节点', '最后 5% 超节点', '调试：字面深度≤1 全部区域'],
        [[n, r['top_basis'], (pct(r['top_sep_upd']) + ' / ' + pct(r['top_sep_all'])) if r['top_basis'] == 'nd' else '—',
          pct(r['tail1_upd']) + ' / ' + pct(r['tail1_all']), pct(r['tail5_upd']) + ' / ' + pct(r['tail5_all']),
          (pct(r['dbg_top_literal_upd']) + ' / ' + pct(r['dbg_top_literal_all'])) if r['dbg_top_literal_upd'] else '—'] for n, r in rs]))
    A(''); A('**(e) 模型估算：开销 100 拍时的关键路径与平均并行度**（占位模型，非硬件事实）'); A('')
    L.extend(table(['矩阵', '关键路径 (拍)', '串行总量 (拍)', '平均并行度'],
        [[n, g(r['cp_oh100'], 4), g(r['serial_oh100'], 4), f(r['avg_par_oh100'], 1)] for n, r in rs]))
    A('')

A('## 2. 默认配置（nd）的结果'); A('')
for w in WIDTHS: main_tables('nd', w, f'2.{WIDTHS.index(w)+1} W = {w}')

# ---- 3. variants at W=16
A('## 3. 排序与 BTF 变体（W = 16）'); A('')
A('同一矩阵在 `nd`、`amd`、`nd-nobtf` 下的对比。`nnz(L+U)` 越小，填充越少。'); A('')
body = []
for n in short:
    cells = [n]
    for v in ('nd', 'amd', 'nd-nobtf'):
        r = rows.get((n, v, 16))
        cells += [gi(r['nnz_LU']), gi(r['supernodes']), f(r['pad_ratio'], 2), f(r['E_over_V'], 1), f(r['peak_active_MiB'], 2)] if r else ['—'] * 5
    body.append(cells)
head = ['矩阵'] + [f'{v}: {c}' for v in ('nd', 'amd', 'nd-nobtf') for c in ('nnz(L+U)', '超节点', 'V/nnz', 'E/V', '峰值MiB')]
L.extend(table(head, body)); A('')
# dropzeros
A('### 去零口径（与基线表 nnz 一致）'); A('')
body = []
for n in short:
    if (n, 'nd-dropzeros', 16) not in rows: continue
    a, b = rows[(n, 'nd', 16)], rows[(n, 'nd-dropzeros', 16)]
    body.append([n, gi(a['nnz_A']), gi(b['nnz_A']), f'{base[n][1]:,}' if n in base else '—', gi(a['nnz_LU']), gi(b['nnz_LU']), gi(a['supernodes']), gi(b['supernodes']), f(a['pad_ratio'], 2), f(b['pad_ratio'], 2)])
if body:
    L.extend(table(['矩阵', 'nnz(A) 原版', 'nnz(A) 去零', '基线 nnz', 'nnz(L+U) 原版', 'nnz(L+U) 去零', '超节点 原版', '超节点 去零', 'V/nnz 原版', 'V/nnz 去零'], body))
A('')

# ---- 4. skipped
A('## 4. 跳过或失败的运行'); A('')
bad = [(n, v, status[(n, v)].get('status', '?'), status[(n, v)].get('wall_s', ''), status[(n, v)].get('peak_rss_gb', '')) for (n, v) in status if status[(n, v)].get('status') != 'ok']
if bad: L.extend(table(['矩阵', '变体', '状态', '墙钟 (s)', '峰值内存 (GB)'], [[a, b, c, d, e] for a, b, c, d, e in sorted(bad)]))
else: A('全部运行成功。')
A(''); A('单个任务限制：墙钟 2 小时、峰值内存 30 GB（进程组合计），超过就杀掉并记录，不重试。'); A('')

# ---- 5. observations (data-driven)
A('## 5. 观察'); A(''); A('只写数据直接支持的结论；不含设计建议。以下句子由脚本从上面的数据生成。'); A('')
def have(v, w): return [(n, rows[(n, v, w)]) for n in short if (n, v, w) in rows]
for w in WIDTHS:
    over = [(n, float(r['peak_active_MiB'])) for n, r in have('nd', w) if float(r['peak_active_MiB']) > 4]
    A(f'- W={w}（nd）：单簇活跃集峰值超过 4 MiB 的矩阵有 {len(over)} 个：' + ('、'.join(f'{n} ({m:.1f} MiB)' for n, m in sorted(over, key=lambda t: -t[1])) if over else '无') + f'；共 {len(have("nd", w))} 个矩阵有数据。')
for w in WIDTHS:
    no = [n for n, r in have('nd', w) if r['fits_8GiB'] != '1']
    A(f'- W={w}（nd）：FP32 因子超过 8 GiB 的矩阵：' + ('、'.join(no) if no else '无') + '。')
A('')
A('**W 从 8 到 16、32 的变化（nd，只统计三个宽度都有数据的矩阵）**'); A('')
common = [n for n in short if all((n, 'nd', w) in rows for w in WIDTHS)]
def med(key, w, conv=float): return st.median(conv(rows[(n, 'nd', w)][key]) for n in common)
if common:
    L.extend(table(['量（中位数，跨矩阵）'] + [f'W={w}' for w in WIDTHS],
        [['超节点数相对 W=8 的比值'] + [f"{st.median(float(rows[(n,'nd',w)]['supernodes'])/float(rows[(n,'nd',8)]['supernodes']) for n in common):.3f}" for w in WIDTHS],
         ['宽度 1 占比'] + [pct(med('width1_frac', w)) for w in WIDTHS],
         ['补零比例 V/nnz'] + [f"{med('pad_ratio', w):.3f}" for w in WIDTHS],
         ['E/V'] + [f"{med('E_over_V', w):.2f}" for w in WIDTHS],
         ['单簇活跃集峰值 (MiB)'] + [f"{med('peak_active_MiB', w):.3f}" for w in WIDTHS],
         ['宽度≥8 的源占 update_MACs'] + [pct(st.median(sum(float(rows[(n,'nd',w)]['upd_'+k]) for k in ('w8_15', 'w16_31', 'w32p')) for n in common)) for w in WIDTHS]]))
    A(f'（{len(common)} 个矩阵）'); A('')
    grow = [(n, float(rows[(n, 'nd', 32)]['pad_ratio']) / float(rows[(n, 'nd', 8)]['pad_ratio'])) for n in common]
    grow.sort(key=lambda t: -t[1])
    A('- 补零比例从 W=8 到 W=32 增长最多的 5 个矩阵（V/nnz 的倍数）：' + '、'.join(f'{n} ×{x:.2f}' for n, x in grow[:5]) + '。')
    mx = max(common, key=lambda n: float(rows[(n, 'nd', 32)]['pad_ratio']))
    A(f'- W=32 时补零比例最大的矩阵是 {mx}（V/nnz = {float(rows[(mx, "nd", 32)]["pad_ratio"]):.2f}）。')
A('')
A('**顶层隔板（W=16，nd）**'); A('')
nd16 = have('nd', 16)
ndb = [(n, float(r['top_sep_upd'])) for n, r in nd16 if r['top_basis'] == 'nd']
if ndb:
    hi = [(n, x) for n, x in ndb if x >= 0.5]
    A(f'- 有 ND 区域的矩阵 {len(ndb)} 个；其中 ND 隔板（深度≤1）占 update_MACs 一半以上的有 {len(hi)} 个：' + ('、'.join(f'{n} ({100*x:.0f}%)' for n, x in sorted(hi, key=lambda t: -t[1])) if hi else '无') + '。')
    A('- 其余 ND 矩阵的隔板占比最大的 5 个：' + '、'.join(f'{n} ({100*x:.0f}%)' for n, x in sorted(ndb, key=lambda t: -t[1])[:5]) + '。')
tail = [(n, float(r['tail5_upd'])) for n, r in nd16]
A('- 编号最大的 5% 超节点占 update_MACs 最多的 5 个矩阵：' + '、'.join(f'{n} ({100*x:.0f}%)' for n, x in sorted(tail, key=lambda t: -t[1])[:5]) + '。')
A('')
A('**排序与 BTF 变体（W=16）**'); A('')
both = [n for n in short if (n, 'nd', 16) in rows and (n, 'amd', 16) in rows]
if both:
    less = [n for n in both if int(rows[(n, 'amd', 16)]['nnz_LU']) < int(rows[(n, 'nd', 16)]['nnz_LU'])]
    A(f'- 纯 AMD 的 nnz(L+U) 比 nd 少的矩阵有 {len(less)} / {len(both)} 个：' + ('、'.join(less) if less else '无') + '。')
    ratio = sorted(((int(rows[(n, 'amd', 16)]['nnz_LU']) / int(rows[(n, 'nd', 16)]['nnz_LU']), n) for n in both))
    A('- amd/nd 的 nnz(L+U) 比值：最小 ' + f'{ratio[0][0]:.2f} ({ratio[0][1]})，最大 {ratio[-1][0]:.2f} ({ratio[-1][1]})。')
    avgp = [(n, float(rows[(n, 'amd', 16)]['avg_par_oh100']) / float(rows[(n, 'nd', 16)]['avg_par_oh100'])) for n in both]
    A('- 模型估算的平均并行度（100 拍开销）amd/nd 的比值：最小 ' + f'{min(avgp, key=lambda t: t[1])[1]:.2f} ({min(avgp, key=lambda t: t[1])[0]})，最大 {max(avgp, key=lambda t: t[1])[1]:.2f} ({max(avgp, key=lambda t: t[1])[0]})（估算）。')
nb = [n for n in short if (n, 'nd', 16) in rows and (n, 'nd-nobtf', 16) in rows]
if nb:
    chg = [n for n in nb if rows[(n, 'nd', 16)]['nnz_LU'] != rows[(n, 'nd-nobtf', 16)]['nnz_LU']]
    A(f'- 不做 BTF 时 nnz(L+U) 与默认不同的矩阵有 {len(chg)} / {len(nb)} 个（其余完全相同，即 BTF 只有一个块）。')
    d = sorted(((int(rows[(n, 'nd-nobtf', 16)]['nnz_LU']) / int(rows[(n, 'nd', 16)]['nnz_LU']), n) for n in chg))
    if d: A('- 不做 BTF / 默认 的 nnz(L+U) 比值：最小 ' + f'{d[0][0]:.2f} ({d[0][1]})，最大 {d[-1][0]:.2f} ({d[-1][1]})。')
A('')

# ---- 6. resources
A('## 6. 实测：每个任务的墙钟与峰值内存（本机，共享服务器）'); A('')
body = []
for n in short:
    c = [n]
    for v in ('nd', 'amd', 'nd-nobtf'):
        s_ = status.get((n, v))
        c.append('—' if not s_ else f"{s_.get('wall_s','?')} s / {s_.get('peak_rss_gb','?')} GB" + ('' if s_.get('status') == 'ok' else ' (' + s_.get('status', '?').split(':')[0] + ')'))
    body.append(c)
L.extend(table(['矩阵', 'nd', 'amd', 'nd-nobtf'], body))
A(''); A('每个任务包含读矩阵、匹配、排序、符号分解以及三个宽度的计划和统计。这些是软件预处理耗时，不计入设计的"分解时间"口径。')
# aggregated numbers for re-checking (small; the per-matrix CSVs under results/stats stay out of git)
allrows = [dict(variant=v, **rows[(n, v, w)]) for n in short for v in VARS for w in WIDTHS if (n, v, w) in rows]
if allrows:
    with open(f'{root}/docs/stats_all_rows.csv', 'w', newline='') as fh:
        wr = csv.DictWriter(fh, fieldnames=list(allrows[0].keys())); wr.writeheader(); wr.writerows(allrows)

# ---- 7. ordering decision
A(''); A('## 7. 排序选择与规模上限（决定记录）'); A('')
A('已确认的决定（用户，2026-11-26）：')
A('- **BTF 默认开启**（对照数据见 `docs/BTF_COMPARISON.md`）。')
A('- **排序（2026-11-26 更正：固定为 ND，BTF 开启，不再按矩阵挑选；以下 ND/AMD 对照表仅作参考，Task 00b 按下表的"选择"列跑过）**：此前的决定是每个矩阵取 nnz(L+U) 较小者，下表记录当时的选择（nnz(L+U) 与 W 无关，取 W=16 的行；两种排序都开 BTF）。数据文件：`docs/ordering_choice.csv`。')
A('- **规模上限**：cage13 的 32 位溢出记录为 **HiSLU 主机代码**的规模上限（`LU structure exceeds 32-bit indices`，nnz(L+U) 超过 2^32）；我们自己的编排器一律 64 位。'); A('')
oc = list(csv.DictReader(open(f'{root}/docs/ordering_choice.csv'))) if os.path.exists(f'{root}/docs/ordering_choice.csv') else []
if oc:
    L.extend(table(['矩阵', '集合', 'nnz(L+U) nd', 'nnz(L+U) amd', 'amd/nd', '选择', '备注'],
        [[r['matrix'], r['tier'], gi(r['nd_nnz_LU']) if r['nd_nnz_LU'] else '—', gi(r['amd_nnz_LU']) if r['amd_nnz_LU'] else '—', r['amd_over_nd'] or '—', r['chosen'] or '**无**', r['note']] for r in oc]))
    A(''); A(f"选择 nd 的 {sum(1 for r in oc if r['chosen']=='nd')} 个，选择 amd 的 {sum(1 for r in oc if r['chosen']=='amd')} 个，两者都不可用的 {sum(1 for r in oc if not r['chosen'])} 个（cage13）。Transport 的 amd 因内存超过 30 GB 无法评估，按 nd 记录。")
A('')

# ---- 8. Task 00b: row-compressed storage and APPLY segments
R2 = f'{root}/results/stats00b'
rc = {}
for n in short:
    for v in ('nd', 'amd'):
        for w in WIDTHS:
            pth = f'{R2}/{n}/{v}/W{w}/row_compressed_row.csv'
            if os.path.exists(pth): rc[(n, w)] = next(csv.DictReader(open(pth)))
st2 = {}
if os.path.isdir(R2):
    for n in short:
        for v in ('nd', 'amd'):
            d = f'{R2}/{n}/{v}'
            if os.path.isdir(d): st2[n] = (v, kv(f'{d}/run_status.txt'), kv(f'{d}/run_info.txt'))
if rc:
    A(''); A('## 8. 按行压缩的存储量与 APPLY 段数（Task 00b）'); A('')
    A('只写数据，不写建议。范围：核心集 + 扩展集（当时还包含现已标为"超出 8 GB 规格、仅 CPU 统计"的 ML_Geer、atmosmodd、atmosmodl、Transport；cage13 无可用排序，不在内）。排序采用第 7 节表中"选择"列（旧规则，逐矩阵取 nnz(L+U) 较小者，BTF 开；14 个矩阵为纯 AMD）。Task 00c 起固定 ND。W = 8 / 16 / 32。')
    A('')
    A('**定义**')
    A('- 超节点 s（宽 w_s）的 **Lrows_s** = 对角块下方、在 s 的任一列的 struct(L(:,c)) 中真正出现的行（并集）；**Ucols_s** = 对角块右侧、在 s 的任一行的 struct(U(r,:)) 中真正出现的列（并集）。列面板存 (w_s + |Lrows_s|) 行，行面板存 |Ucols_s| 列，每行/列 w_s 个元素。**V_row = Σ (w_s + |Lrows_s| + |Ucols_s|) · w_s**。')
    A('- V 为按块存储（补零）的元素数，沿用前面各节。V_row/nnz(L+U) 中的 nnz(L+U) 是未补零的符号分解结果。')
    A('- **APPLY(s→o)** 对 s 的每个 owner o 一次。竖臂存在当且仅当块 U(s,o) 存在：流是 Lrows_s 中 ≥ ptr[o] 的行，落入 o 的列面板（o 的对角块行，其后是 Lrows_o）。横臂存在当且仅当块 L(o,s) 存在且 s 在 o 的对角块右侧有列：流是 Ucols_s 中 ≥ ptr[o+1] 的列，落入 o 的行面板（Ucols_o）。')
    A('- **段** = 源位置连续且目标位置也连续的一段，对应 DESIGN_v0 第 5 节行段表/列段表里的一项（源起始，目标起始，长度）。每个 APPLY 的段数 = 行段 + 列段。**按块存储**的段数用同一规则，只是列表换成补零的整块。')
    A('- 均值/P50/P99/最大值是对所有 APPLY(s→o) 的段数分布（P50、P99 取最近秩：第 ⌈p·N⌉ 小的值）。**指令流体积 = 总段数 × 8 字节**，这是按"每段 8 字节"假设算的**估算**，不是实测。')
    A('- 所有数字都是由 HiSLU 实际结构数出来的确定量（可重复），不含任何硬件模型。')
    A('')
    for w in WIDTHS:
        rs = [(n, rc[(n, w)]) for n in short if (n, w) in rc]
        if not rs: continue
        A(f'### 8.{WIDTHS.index(w)+1} W = {w}'); A('')
        A('**(a) 存储量**'); A('')
        L.extend(table(['矩阵', '排序', 'V（按块）', 'V_row', 'nnz(L+U)', 'V_row/nnz(L+U)', 'V_row/V'],
            [[n, r['ordering'], gi(r['V']), gi(r['V_row']), gi(r['nnz_LU']), f(r['V_row_over_nnz'], 4), f(r['V_row_over_V'], 4)] for n, r in rs]))
        A(''); A('**(b) 每个 APPLY 的段数：按行压缩存储**'); A('')
        done = [(n, r) for n, r in rs if r['segment_pass'] == 'done']
        L.extend(table(['矩阵', 'APPLY 数', '均值', 'P50', 'P99', '最大值', '总段数', '行段', '列段', '指令流估算 (MiB)'],
            [[n, gi(r['applies']), f(r['c_mean'], 3), r['c_p50'], r['c_p99'], r['c_max'], gi(r['c_total']), gi(r['c_row']), gi(r['c_col']), f(float(r['c_bytes']) / 1048576, 3)] for n, r in done]))
        A(''); A('**(c) 每个 APPLY 的段数：按块存储（对比）**'); A('')
        L.extend(table(['矩阵', '均值', 'P50', 'P99', '最大值', '总段数', '行段', '列段', '指令流估算 (MiB)', '按行压缩/按块 总段数'],
            [[n, f(r['b_mean'], 3), r['b_p50'], r['b_p99'], r['b_max'], gi(r['b_total']), gi(r['b_row']), gi(r['b_col']), f(float(r['b_bytes']) / 1048576, 3), f(r['c_over_b'], 3)] for n, r in done]))
        miss = [(n, r['segment_pass']) for n, r in rs if r['segment_pass'] != 'done']
        if miss: A(''); A('段数统计因工作量上限（5×10^10 次元素步）中止的矩阵（V_row 仍有）：' + '、'.join(n for n, _ in miss) + '。')
        A('')
    A('### 8.4 运行状态与汇总'); A('')
    bad2 = [(n, v, s_.get('status', '?'), s_.get('wall_s', ''), s_.get('peak_rss_gb', '')) for n, (v, s_, i_) in st2.items() if s_.get('status') != 'ok']
    if bad2: L.extend(table(['矩阵', '排序', '状态', '墙钟 (s)', '峰值内存 (GB)'], [list(map(str, b)) for b in sorted(bad2)]))
    else: A('所有 00b 运行均成功。')
    A('')
    agg = []
    for w in WIDTHS:
        rs = [(n, rc[(n, w)]) for n in short if (n, w) in rc]
        if not rs: continue
        vv = [float(r['V_row_over_V']) for _, r in rs]
        vn = [float(r['V_row_over_nnz']) for _, r in rs if r['V_row_over_nnz']]
        cd = [(n, r) for n, r in rs if r['segment_pass'] == 'done']
        ratio = [float(r['c_over_b']) for _, r in cd]
        agg.append([f'W={w}', str(len(rs)), f'{st.median(vv):.3f}', f'{min(vv):.3f} ({min(rs, key=lambda t: float(t[1]["V_row_over_V"]))[0]})', f'{max(vv):.3f}', f'{st.median(vn):.4f}', f'{max(vn):.4f}',
                    str(sum(1 for x in vn if x > 1.00005)), f'{st.median(ratio):.3f}' if ratio else '—', f'{max(ratio):.3f}' if ratio else '—'])
    L.extend(table(['宽度', '矩阵数', 'V_row/V 中位数', 'V_row/V 最小', 'V_row/V 最大', 'V_row/nnz 中位数', 'V_row/nnz 最大', 'V_row/nnz > 1 的矩阵数', '段数 压缩/块 中位数', '段数 压缩/块 最大'], agg))
    allrc = [rc[(n, w)] for n in short for w in WIDTHS if (n, w) in rc]
    # invariants that must hold for any structure: the compressed panels contain every nonzero and are inside the padded blocks
    for r in allrc:
        assert int(r['V_row']) <= int(r['V']), f"V_row > V for {r['matrix']} W={r['W']}"
        if r['nnz_LU'] and int(r['nnz_LU']) > 0: assert int(r['V_row']) >= int(r['nnz_LU']), f"V_row < nnz(L+U) for {r['matrix']} W={r['W']}"
        assert r.get('unmapped', '0') in ('0', ''), f"unmapped rows/columns for {r['matrix']} W={r['W']}"
    with open(f'{root}/docs/stats00b_all_rows.csv', 'w', newline='') as fh:
        wr = csv.DictWriter(fh, fieldnames=list(allrc[0].keys())); wr.writeheader(); wr.writerows(allrc)
    A('')

# ---- 9. Task 00c
R3 = f'{root}/results/stats00c'
def load3(n, v):
    d = f'{R3}/{n}/{v}/W16'
    out = {}
    if os.path.exists(f'{d}/summary_row.csv'): out['s'] = next(csv.DictReader(open(f'{d}/summary_row.csv')))
    if os.path.exists(f'{d}/row_compressed_row.csv'): out['r'] = next(csv.DictReader(open(f'{d}/row_compressed_row.csv')))
    out['info'] = kv(f'{R3}/{n}/{v}/run_info.txt'); out['status'] = kv(f'{R3}/{n}/{v}/run_status.txt')
    return out
c3 = {(n, v): load3(n, v) for n in short for v in ('nd', 'nd-denselast') if os.path.isdir(f'{R3}/{n}/{v}')}
cpu_only = {n for n in short if tier_of.get(n) == 'cpu-only'}
if c3:
    deg = {}
    if os.path.exists(f'{R3}/degree_info.tsv'):
        for r in csv.DictReader(open(f'{R3}/degree_info.tsv'), delimiter='\t'): deg[r['matrix']] = r
    mark = lambda n: n + (' †' if n in cpu_only else '')
    A(''); A('## 9. Task 00c：稠密行列、描述符编码、行压缩计算量'); A('')
    A('只写数据，不写建议。**排序固定为 ND（BTF 开启）**，W = 16，范围：全部矩阵（核心集、扩展集、稠密型参考；† = 超出 8 GB 规格、仅 CPU 统计的 4 个矩阵，也跑了便于对照）。没有标注"估算"的数字都是由 HiSLU 实际结构数出来的确定量。')
    A('')
    # 9.1 ML_Geer
    A('### 9.1 ML_Geer 的 nnz(A) 核对'); A('')
    chk = kv(f'{R3}/mlgeer_awk_check.txt') if False else {}
    awk = {}
    if os.path.exists(f'{R3}/mlgeer_awk_check.txt'):
        for l in open(f'{R3}/mlgeer_awk_check.txt'):
            if ':' in l: k, v = l.split(':', 1); awk[k.strip()] = v.strip()
    if awk:
        decl = int(awk['size_line'].split()[2]); z = int(awk['zero_valued']); nzv = int(awk['nonzero_valued'])
        L.extend(table(['项', '数值'], [['我们读到的 nnz(A)（文件声明的条目数）', f'{decl:,}'], ['用 awk 独立统计的条目数', f"{int(awk['entries_read']):,}"],
            ['其中值恰好为 0 的条目（显式零）', f'{z:,}'], ['其中值非零的条目', f'{nzv:,}'], ['用户给出的 SuiteSparse nnz', '110,686,677'],
            ['差值 = 我们的 nnz − SuiteSparse 的 nnz', f'{decl - 110686677:,}'], ['显式零数 − 差值', f'{z - (decl - 110686677):,}']]))
        A(''); A(f"数据：文件中值非零的条目数 {nzv:,} 与 SuiteSparse 的 110,686,677 {'完全相等' if nzv == 110686677 else '不相等'}；差值 {decl - 110686677:,} {'恰好等于' if z == decl - 110686677 else '不等于'}文件里值为 0 的条目数 {z:,}。文件头声明的条目数把显式零也算在内（统计命令：`awk` 跳过 % 注释和尺寸行后数 $3==0 的行，输出在 `results/stats00c/mlgeer_awk_check.txt`；与 `mm_info` 的结果一致）。"); 
    else: A('（尚无数据）')
    A('')
    # 9.2 rajat30
    A('### 9.2 rajat30 的稠密行列'); A('')
    d = deg.get('rajat30')
    if d:
        A(f"n = {int(d['n']):,}，nnz(A) = {int(d['nnz']):,}，阈值 10·√n = {float(d['threshold']):.1f}。行非零个数最大值 {int(d['max_row']):,}，列非零个数最大值 {int(d['max_col']):,}；度数超过阈值的行 {d['rows_over']} 个、列 {d['cols_over']} 个（行或列 {d['rows_or_cols_over']} 个）。"); A('')
        tr = [x.split(':') for x in d['top20_rows'].split(',')]; tc = [x.split(':') for x in d['top20_cols'].split(',')]
        L.extend(table(['名次', '行（下标:度数）', '列（下标:度数）'], [[str(i + 1), f'{a[0]}: {int(a[1]):,}', f'{b[0]}: {int(b[1]):,}'] for i, (a, b) in enumerate(zip(tr, tc))]))
        A(''); A('下标是原矩阵的 0 基下标（匹配之前）。')
    A('')
    A('"稠密最后"：ND 之前，把所在 BTF 块里行数或列数 > 10·√(块阶数) 的顶点（匹配后一个顶点 = 一对行和列）整体放到该块排序的最后，其余顶点照常 ND。补丁：`patches/hislu/nested_dissection_dense_last.patch`。'); A('')
    def row_of(n, v):
        x = c3.get((n, v), {})
        return x.get('s'), x.get('r'), x.get('info', {})
    a_s, a_r, a_i = row_of('rajat30', 'nd'); b_s, b_r, b_i = row_of('rajat30', 'nd-denselast')
    am_s = None; am_r = None
    pth = f'{root}/results/stats/rajat30/amd/W16/summary_row.csv'
    if os.path.exists(pth): am_s = next(csv.DictReader(open(pth)))
    pth = f'{root}/results/stats00b/rajat30/amd/W16/row_compressed_row.csv'
    if os.path.exists(pth): am_r = next(csv.DictReader(open(pth)))
    if a_s and b_s:
        def cell(sr, rr, key, kind='s'):
            src = sr if kind == 's' else rr
            return src.get(key, '') if src else ''
        cols = [('ND', a_s, a_r), ('ND + 稠密最后', b_s, b_r), ('纯 AMD（BTF 开）', am_s, am_r)]
        body = []
        for label, key, kind, fmt in (('被挪到最后的顶点数', None, None, None), ('nnz(L+U)', 'nnz_LU', 's', gi), ('超节点数', 'supernodes', 's', gi), ('V（按块，补零后）', 'V', 's', gi), ('V_row', 'V_row', 'r', gi),
                                      ('关键路径（拍，模型估算）', 'cp_oh100', 's', lambda x: g(x, 4)), ('串行总量（拍，模型估算）', 'serial_oh100', 's', lambda x: g(x, 4)), ('平均并行度（模型估算）', 'avg_par_oh100', 's', lambda x: f(x, 1))):
            if key is None:
                body.append([label, a_i.get('dense_last_moved', '0'), b_i.get('dense_last_moved', '—'), '—']); continue
            body.append([label] + [fmt(cell(sr, rr, key, kind)) if (sr if kind == 's' else rr) else '—' for _, sr, rr in cols])
        L.extend(table(['量', 'ND', 'ND + 稠密最后', '纯 AMD（BTF 开）'], body))
        A(''); A('关键路径、串行总量、平均并行度是占位模型的**估算**（每超节点任务固定开销 100 拍，64 MAC/拍），不是硬件事实；其余为确定量。纯 AMD 一列取自 `results/stats/rajat30/amd`（nnz(L+U)、关键路径）和 `results/stats00b/rajat30/amd`（V_row）。')
    A('')
    # 9.3 dense-last on all
    A('### 9.3 同一阈值（10·√n）在全部矩阵上的效果'); A('')
    rows93 = []
    for n in short:
        a, b = c3.get((n, 'nd'), {}), c3.get((n, 'nd-denselast'), {})
        dd = deg.get(n, {})
        if 's' in a and 's' in b:
            rn = float(b['s']['nnz_LU']) / float(a['s']['nnz_LU'])
            rv = (float(b['r']['V_row']) / float(a['r']['V_row'])) if 'r' in a and 'r' in b and a['r']['V_row'] and b['r']['V_row'] else None
            rc_ = float(b['s']['cp_oh100']) / float(a['s']['cp_oh100'])
            rows93.append((n, dd, b['info'].get('dense_last_moved', '0'), a['s'], b['s'], rn, rv, rc_))
        else:
            rows93.append((n, dd, None, None, None, None, None, None))
    chg = [r for r in rows93 if r[5] is not None and (abs(r[5] - 1) > 0.05 or (r[6] is not None and abs(r[6] - 1) > 0.05) or abs(r[7] - 1) > 0.05)]
    A('阈值 10·√n 下有稠密行/列的矩阵（按原矩阵统计，行或列的度数超过阈值）与实际被挪动的顶点数，以及 nnz(L+U)、V_row、关键路径（模型估算）的变化（ND + 稠密最后 ÷ ND）。'); A('')
    body = []
    for n, dd, moved, a, b, rn, rv, rc_ in rows93:
        if a is None: body.append([mark(n), '—', '—', '—', '—', '—', '—', '—', '无数据（见 9.7）']); continue
        flag = '**是**' if (abs(rn - 1) > 0.05 or (rv is not None and abs(rv - 1) > 0.05) or abs(rc_ - 1) > 0.05) else ''
        body.append([mark(n), dd.get('rows_or_cols_over', '—'), moved, gi(a['nnz_LU']), gi(b['nnz_LU']), f'{rn:.4f}', f'{rv:.4f}' if rv is not None else '—', f'{rc_:.4f}', flag])
    L.extend(table(['矩阵', '度数>阈值的行/列数（A）', '实际挪动的顶点数', 'nnz(L+U) ND', 'nnz(L+U) 稠密最后', 'nnz 比', 'V_row 比', '关键路径比（估算）', '任一项变化 > 5%'], body))
    A(''); A(f"变化超过 5%（nnz(L+U)、V_row 或关键路径比值偏离 1 超过 0.05）的矩阵共 {len(chg)} 个：" + ('、'.join(mark(r[0]) for r in chg) if chg else '无') + '。')
    A('')
    # 9.4 cpu-only
    A('### 9.4 超出 8 GB 规格的 4 个矩阵（† 标记，移出 FPGA 评测集，保留 CPU 统计）'); A('')
    body = []
    for n in sorted(cpu_only, key=short.index):
        x = c3.get((n, 'nd'), {}); r = x.get('s')
        if r: body.append([n, gi(r['nnz_LU']), gi(r['V']), f(float(r['V']) * 4 / 2**30, 2), f(float(x['r']['V_row']) * 4 / 2**30, 2) if 'r' in x else '—', f"{float(r['V']) * 4 / 2**33:.2f}"])
    if body: L.extend(table(['矩阵', 'nnz(L+U)', 'V（按块）', 'V × 4 字节 (GiB)', 'V_row × 4 字节 (GiB)', 'V × 4 / 8 GiB'], body))
    A('')
    # 9.5 E_row
    A('### 9.5 行压缩后的更新量'); A('')
    A('E = Σ_s (L 块行数之和)·(U 块列数之和)（按块），E_row = Σ_s |Lrows_s|·|Ucols_s|（按行压缩）；update_MACs 与 update_MACs_row 在各自的 E 上再乘源超节点宽度 w_s。')
    A(''); body = []
    for n in short:
        x = c3.get((n, 'nd'), {}).get('r')
        if x and x.get('E'): body.append([mark(n), gi(x['E']), gi(x['E_row']), f(x['E_row_over_E'], 4), gi(x['macs']), gi(x['macs_row']), f(x['macs_row_over_macs'], 4)])
    if body: L.extend(table(['矩阵', 'E（按块）', 'E_row', 'E_row/E', 'update_MACs（按块）', 'update_MACs_row', 'MACs_row/MACs'], body))
    A('')
    # 9.6 encodings
    A('### 9.6 描述符编码对比'); A('')
    A('每个 APPLY(s→o) 的描述符总字节数（所有 APPLY 求和），及与 **V_row × 4 字节**（FP32 因子本体）的比值。位置都是面板内下标（与 DESIGN_v0 第 5 节例子相同）。')
    A('- **A** 段表：每段 8 字节。')
    A('- **B** 紧凑段：源起点、目标起点各 ≤ 4095（12 位）且长度 ≤ 255（8 位）时 4 字节，否则 8 字节。')
    A('- **C** 位置表：每条流过的行或列一个目标位置，16 位；目标位置 > 65535 时 32 位（"32 位占比"为按条目数）。')
    A('- **D** 片上合并：每个 APPLY 固定 16 字节，另加每个 L 形的行号表（|Lrows_s| 项）和列号表（|Ucols_s| 项），每项 4 字节（对角块的行/列是隐含的）。"峰值时刻行号表"= 按行压缩的活跃集（被更新过的 owner，驻留区间 [第一次被更新, 自己的分解步]）达到最大元素数的那一步（取第一个），此时驻留的各 L 形的行号表与列号表字节数；"全程最大"= 所有步里这个表大小的最大值。')
    A(''); body1, body2 = [], []
    ab = []
    for n in short:
        x = c3.get((n, 'nd'), {}).get('r')
        if not x: continue
        if x['segment_pass'] != 'done': ab.append(n); continue
        mib = lambda k: f(float(x[k]) / 1048576, 3)
        body1.append([mark(n), gi(x['V_row']), mib('encA'), f(x['encA_over_Vrow4'], 4), mib('encB'), f(x['encB_over_Vrow4'], 4), mib('encC'), f(x['encC_over_Vrow4'], 4), mib('encD'), f(x['encD_over_Vrow4'], 4)])
        sm = int(x['encB_small']); lg = int(x['encB_large'])
        body2.append([mark(n), gi(x['applies']), pct(sm / (sm + lg)) if sm + lg else '—', gi(x['encC_entries']), pct(x['encC_frac32']), f(float(x['encD_tables']) / 1048576, 3), f(float(x['peak_row_elems']) * 4 / 1048576, 3), f(x['tables_at_peak_MiB'], 3), f(float(x['tables_max_bytes']) / 1048576, 3)])
    L.extend(table(['矩阵', 'V_row', 'A (MiB)', 'A/(V_row×4)', 'B (MiB)', 'B/(V_row×4)', 'C (MiB)', 'C/(V_row×4)', 'D (MiB)', 'D/(V_row×4)'], body1))
    A(''); A('**补充数据**'); A('')
    L.extend(table(['矩阵', 'APPLY 数', 'B：4 字节段占比', 'C：流过的行/列条目数', 'C：32 位条目占比', 'D：全部行号/列号表 (MiB)', '行压缩活跃集峰值 (MiB)', 'D：峰值时刻行号表 (MiB)', 'D：行号表全程最大 (MiB)'], body2))
    if ab: A(''); A('段数统计因工作量上限（5×10^10 次元素步）中止，没有编码数据的矩阵：' + '、'.join(mark(n) for n in ab) + '。')
    A('')
    # 9.6b dense-last encodings for the matrices whose numbers changed by more than 5%
    chn = [r[0] for r in chg]
    if chn:
        A(''); A('**"稠密最后"变体下的编码（仅 9.3 中变化超过 5% 的矩阵；上面主表固定为 ND）**'); A('')
        body = []
        for n in chn:
            for v, lab in (('nd', 'ND'), ('nd-denselast', 'ND + 稠密最后')):
                x = c3.get((n, v), {}).get('r')
                if not x or x['segment_pass'] != 'done': continue
                mib = lambda k: f(float(x[k]) / 1048576, 3)
                body.append([mark(n), lab, gi(x['V_row']), mib('encA'), f(x['encA_over_Vrow4'], 4), mib('encB'), f(x['encB_over_Vrow4'], 4), mib('encC'), f(x['encC_over_Vrow4'], 4), mib('encD'), f(x['encD_over_Vrow4'], 4)])
        L.extend(table(['矩阵', '排序', 'V_row', 'A (MiB)', 'A/(V_row×4)', 'B (MiB)', 'B/(V_row×4)', 'C (MiB)', 'C/(V_row×4)', 'D (MiB)', 'D/(V_row×4)'], body))
        A('')
    # 9.7 status
    A('### 9.7 运行状态'); A('')
    bad = [(n, v, x['status'].get('status', '?'), x['status'].get('wall_s', ''), x['status'].get('peak_rss_gb', '')) for (n, v), x in c3.items() if x['status'].get('status') != 'ok']
    if bad: L.extend(table(['矩阵', '变体', '状态', '墙钟 (s)', '峰值内存 (GB)'], [list(map(str, b)) for b in sorted(bad)]))
    else: A('所有 00c 运行均成功。')
    A('')
    # integrity checks on every 00c row (fail loudly instead of printing inconsistent tables)
    for (n, v), x in c3.items():
        r = x.get('r')
        if not r: continue
        assert r.get('unmapped', '0') in ('0', ''), f'unmapped rows/columns for {n} {v}'
        assert int(r['V_row']) <= int(r['V']) and (not r['nnz_LU'] or int(r['V_row']) >= int(r['nnz_LU'])), f'V_row out of range for {n} {v}'
        assert int(r['E_row']) <= int(r['E']) and int(r['macs_row']) <= int(r['macs']), f'E_row/macs_row > block value for {n} {v}'
        if r['segment_pass'] == 'done':
            assert int(r['encA']) == int(r['c_bytes']) == 8 * int(r['c_total']), f'encoding A != 8*segments for {n} {v}'
            assert int(r['encA']) // 2 <= int(r['encB']) <= int(r['encA']), f'encoding B outside [A/2, A] for {n} {v}'
            assert 2 * int(r['encC_entries']) <= int(r['encC']) <= 4 * int(r['encC_entries']), f'encoding C outside [2n, 4n] for {n} {v}'
            assert int(r['encD']) == 16 * int(r['applies']) + int(r['encD_tables']), f'encoding D formula for {n} {v}'
            assert int(r['tables_at_peak_bytes']) <= int(r['tables_max_bytes']) <= int(r['encD_tables']), f'table sizes inconsistent for {n} {v}'
    allc = []
    for (n, v), x in c3.items():
        if 'r' in x: allc.append(dict(variant=v, **{k: vv for k, vv in x['r'].items() if k != 'ordering'}))
    if allc:
        keys = []
        for r in allc:
            for k in r:
                if k not in keys: keys.append(k)
        with open(f'{root}/docs/stats00c_all_rows.csv', 'w', newline='') as fh:
            wr = csv.DictWriter(fh, fieldnames=keys, restval=''); wr.writeheader(); wr.writerows(allc)

# ---- 10. Task 00d
R4 = f'{root}/results/stats00d'
GIB = 2 ** 30
def load4(base, n, v, fanin=False):
    d = f'{base}/{n}/{v}/W16'
    out = {'info': kv(f'{base}/{n}/{v}/run_info.txt'), 'status': kv(f'{base}/{n}/{v}/run_status.txt')}
    for key, fn in (('s', 'summary_row.csv'), ('r', 'row_compressed_row.csv')):
        if os.path.exists(f'{d}/{fn}'): out[key] = next(csv.DictReader(open(f'{d}/{fn}')))
    sp = f'{d}/supernodes.csv'
    if fanin and os.path.exists(sp):
        rows_ = list(csv.DictReader(open(sp)))
        ins = [int(r_['in_groups']) for r_ in rows_]
        fcols = [int(r_['first_col']) for r_ in rows_]
        import bisect
        lb_end = out['info'].get('btf_largest_end')
        if lb_end: bi = bisect.bisect_right(fcols, int(lb_end) - 1) - 1; out['fanin_block_last'] = ins[bi]; out['fanin_block_last_at'] = bi; out['block_size'] = int(lb_end) - int(out['info'].get('btf_largest_begin', 0))
        out['fanin_last'] = ins[-1]; out['fanin_max'] = max(ins); out['fanin_max_at'] = ins.index(max(ins)); out['n_super'] = len(ins)
    return out
if os.path.isdir(R4):
    mark4 = lambda n: n + (' †' if n in cpu_only else '')
    SWEEP5 = ['rajat30', 'rajat26', 'FullChip', 'psmigr_1', 'heart1']
    d4 = {(n, v): load4(R4, n, v, fanin=(n in SWEEP5)) for n in short for v in ('nd-denselast', 'nd-dense20', 'nd-dense50', 'amd') if os.path.isdir(f'{R4}/{n}/{v}')}
    nd4 = {n: load4(R4, n, 'nd', fanin=(n in SWEEP5)) for n in short if os.path.isdir(f'{R4}/{n}/nd')}
    A(''); A('## 10. Task 00d：稠密阈值扫描、混合编码 E、规格边界'); A('')
    A('只写数据，不写建议。决定见 `docs/DECISIONS.md`：排序 = BTF + "稠密行列放最后" + ND（阈值系数 c 待定，默认 c = 10），存储 = 按行压缩，描述符不做片上合并，规格边界 = V_row×4 + 描述符字节 ≤ 7.5 GiB。W = 16。关键路径、平均并行度是占位模型的**估算**（每超节点任务固定开销 100 拍，64 MAC/拍），不是硬件事实；其余都是确定量。')
    A('')
    # 10.1 sweep
    A('### 10.1 稠密阈值扫描：c·√n，c = 10、20、50'); A('')
    A('度数 > c·√(块阶数) 的顶点（行数或列数，在所在 BTF 块内、匹配后统计）被挪到该块排序的最后，其余顶点照常 ND。**fan-in** = 被多少个源超节点更新（该超节点作为 owner 收到的 APPLY 组数，即 `supernodes.csv` 的 `in_groups`）；"矩阵最后一个超节点"取超节点编号最大的那个（它属于排在最后的 BTF 块，通常是个没有任何源更新它的平凡小块，所以多为 0）；"最大 BTF 块的最后一个超节点"取 BTF 块中阶数最大的那个块里编号最大的超节点（"稠密最后"挪到的位置就在它那里）；"全矩阵最大"取所有超节点中 fan-in 最大的。固定 ND、纯 AMD（BTF 开）并列。')
    A('')
    SWEEP = ['rajat30', 'rajat26', 'FullChip', 'psmigr_1', 'heart1']
    body = []
    for n in SWEEP:
        variants = [('固定 ND', nd4.get(n)), ('c = 10', d4.get((n, 'nd-denselast'))), ('c = 20', d4.get((n, 'nd-dense20'))), ('c = 50', d4.get((n, 'nd-dense50'))), ('纯 AMD（BTF 开）', d4.get((n, 'amd')))]
        for lab, x in variants:
            if not x or 's' not in x or 'r' not in x:
                body.append([n, lab, '—', '—', '—', '—', '—', '—', '—', '—', '—', '—']); continue
            mv = x['info'].get('dense_last_moved', '0') if lab.startswith('c') else ('—' if lab.startswith('纯') else '0')
            body.append([n, lab, mv, gi(x['s']['nnz_LU']), gi(x['r']['V_row']), g(x['s']['cp_oh100'], 4), f(x['s']['avg_par_oh100'], 1),
                         str(x.get('fanin_last', '—')), str(x.get('fanin_block_last', '—')), str(x.get('fanin_max', '—')), str(x.get('fanin_max_at', '—')), str(x.get('n_super', '—'))])
    L.extend(table(['矩阵', '排序', '被挪顶点数', 'nnz(L+U)', 'V_row', '关键路径（拍，估算）', '平均并行度（估算）', '矩阵最后一个超节点 fan-in', '最大 BTF 块的最后一个超节点 fan-in', '全矩阵最大 fan-in', '最大 fan-in 的超节点号', '超节点总数'], body))
    A('')
    degp = f'{R3}/degree_info.tsv'
    if os.path.exists(degp):
        dg = {r_['matrix']: r_ for r_ in csv.DictReader(open(degp), delimiter='\t')}
        if all('over_c10' in v_ for v_ in dg.values()):
            A('**各 c 下度数超过阈值的行/列数（按原矩阵统计，行或列任一超过；匹配和 BTF 之前，只是上界参考，实际被挪顶点数以上表为准）**'); A('')
            body = [[mark4(n), dg[n]['over_c10'], dg[n]['over_c20'], dg[n]['over_c50']] for n in short if n in dg]
            L.extend(table(['矩阵', 'c = 10', 'c = 20', 'c = 50'], body))
            changed = [n for n in short if n in dg and len({dg[n]['over_c10'], dg[n]['over_c20'], dg[n]['over_c50']}) > 1]
            A(''); A('c 从 10 变到 20 或 50 时，超过阈值的行/列数发生变化的矩阵：' + ('、'.join(mark4(n) for n in changed) if changed else '无') + '。'); A('')
    # 10.2 mixed encoding
    A('### 10.2 混合编码 E'); A('')
    A('每个 APPLY 的每条臂（竖臂、横臂分开计，空流不算臂）在 B（紧凑段）和 C（位置表）中取字节少的，**每臂另计 1 字节格式标记**（B、C 字节数相等时取 B）。E 的总字节与 V_row×4 之比，和 A、B、C、D 并列（定义见 9.6）。排序为 BTF + 稠密最后（c = 10）+ ND，W = 16。')
    A(''); body1, body2 = [], []
    ab = []
    for n in short:
        x = d4.get((n, 'nd-denselast'), {}).get('r')
        if not x: continue
        if x['segment_pass'] != 'done': ab.append(n); continue
        v4 = 4.0 * float(x['V_row'])
        mib = lambda k: f(float(x[k]) / 1048576, 3)
        body1.append([mark4(n), gi(x['V_row']), mib('encA'), mib('encB'), mib('encC'), mib('encD'), mib('encE'),
                      f(x['encA_over_Vrow4'], 4), f(x['encB_over_Vrow4'], 4), f(x['encC_over_Vrow4'], 4), f(x['encD_over_Vrow4'], 4), f(x['encE_over_Vrow4'], 4)])
        body2.append([mark4(n), gi(x['arms']), gi(x['arms_B']), pct(x['arms_B_frac']), gi(x['arms_C']), pct(x['arms_C_frac'])])
    L.extend(table(['矩阵', 'V_row', 'A (MiB)', 'B (MiB)', 'C (MiB)', 'D (MiB)', 'E (MiB)', 'A/(V_row×4)', 'B/(V_row×4)', 'C/(V_row×4)', 'D/(V_row×4)', 'E/(V_row×4)'], body1))
    A(''); A('**E 中选 B、选 C 的臂**'); A('')
    L.extend(table(['矩阵', '臂总数', '选 B 的臂', '选 B 占比', '选 C 的臂', '选 C 占比'], body2))
    if ab: A(''); A('段数统计因工作量上限（5×10^10 次元素步）中止、没有编码数据的矩阵：' + '、'.join(mark4(n) for n in ab) + '。')
    A('')
    # 10.3 spec boundary
    A('### 10.3 规格边界表'); A('')
    A('规格：V_row×4 字节 + 描述符字节 ≤ 7.5 GiB（1 GiB = 2^30 字节）的矩阵进入 FPGA 评测集。描述符取混合编码 E。**"描述符放 DDR、HBM 只放因子"**一列只列出 V_row×4 ≤ 7.5 GiB 的矩阵（不实现）。排序为 BTF + 稠密最后（c = 10）+ ND，W = 16。')
    A(''); body = []; inset = []; ddr = []
    for n in short:
        x = d4.get((n, 'nd-denselast'), {}).get('r')
        if n == 'cage13':
            body.append([n, '≥ 16.00', '—', '—', '**超出规格**（nnz(L+U) > 2^32−1，见 10.4）', '否']); continue
        if not x: body.append([n, '—', '—', '—', '无数据', '—']); continue
        fb = 4.0 * float(x['V_row']) / GIB
        if x['segment_pass'] != 'done':
            body.append([mark4(n), f(fb, 3), '—', '—', '段数统计中止', '是' if fb <= 7.5 else '否']); 
            if fb <= 7.5: ddr.append(n)
            continue
        eb = float(x['encE']) / GIB; tot = fb + eb
        ok = tot <= 7.5
        if ok: inset.append(n)
        if fb <= 7.5: ddr.append(n)
        body.append([mark4(n), f(fb, 3), f(eb, 3), f(tot, 3), '**是**' if ok else '否', '是' if fb <= 7.5 else '否'])
    L.extend(table(['矩阵', 'V_row×4 (GiB)', 'E 描述符 (GiB)', '总字节 (GiB)', '≤ 7.5 GiB（进 FPGA 评测集）', '描述符放 DDR 时可进入（V_row×4 ≤ 7.5 GiB）'], body))
    A(''); A('进入 FPGA 评测集的矩阵（' + str(len(inset)) + ' 个）：' + '、'.join(inset) + '。'); A('')
    A('超出 7.5 GiB 的矩阵：' + '、'.join(mark4(n) for n in short if n not in inset and not (n == 'cage13' and False)) + '。'); A('')
    A('描述符放 DDR、HBM 只放因子时可以进入的矩阵（' + str(len(ddr)) + ' 个）：' + '、'.join(ddr) + '。'); A('')
    # 10.4 cage13
    A('### 10.4 cage13 被 32 位上限跳过的计数器'); A('')
    A('抛出的异常消息是 `LU structure exceeds 32-bit indices`（`third_party/hislu/src/analysis/symbolic.cpp:154`）。该处 `count` 是对**所有列**的 L+U 结构条目数求和得到的 `size_t`（对角元算一次，即 nnz(L+U)），与 `std::numeric_limits<unsigned>::max()` = 2^32 − 1 = 4,294,967,295 比较，超过即抛出。同文件第 126 行另有一个"单个区域"的检查（消息为 `LU region exceeds 32-bit indices`），与观察到的消息不同。')
    A('因此被跳过的是 **nnz(L+U) > 2^32 − 1**（不是 2^31）。因为 V_row ≥ nnz(L+U)，V_row×4 字节 > 16 GiB − 4 字节，远大于 7.5 GiB，所以 cage13 直接标为超出规格（`matrices.txt` 的 `[cpu-only]` 一节注明）。HiSLU 的 32 位计数器使我们无法用它得到 cage13 的结构统计；我们自己的编排器一律 64 位。')
    A('')
    # 10.5 status
    A('### 10.5 运行状态'); A('')
    bad = [(n, v, x['status'].get('status', '?'), x['status'].get('wall_s', ''), x['status'].get('peak_rss_gb', '')) for (n, v), x in d4.items() if x['status'].get('status') != 'ok']
    if bad: L.extend(table(['矩阵', '变体', '状态', '墙钟 (s)', '峰值内存 (GB)'], [list(map(str, b)) for b in sorted(bad)]))
    else: A('所有 00d 运行均成功。')
    A('')
    alld = []
    for (n, v), x in d4.items():
        if 'r' in x: alld.append(dict(variant=v, **{k: vv for k, vv in x['r'].items() if k != 'ordering'}, fanin_last=x.get('fanin_last', ''), fanin_max=x.get('fanin_max', ''), moved=x['info'].get('dense_last_moved', '')))
    if alld:
        keys = []
        for r_ in alld:
            for k in r_:
                if k not in keys: keys.append(k)
        with open(f'{root}/docs/stats00d_all_rows.csv', 'w', newline='') as fh:
            wr = csv.DictWriter(fh, fieldnames=keys, restval=''); wr.writeheader(); wr.writerows(alld)
    # integrity checks
    for (n, v), x in d4.items():
        r_ = x.get('r')
        if r_ and r_['segment_pass'] == 'done':
            assert int(r_['arms_B']) + int(r_['arms_C']) == int(r_['arms']), f'arm counts for {n} {v}'
            assert int(r_['encE']) >= int(r_['arms']), f'E smaller than the tag bytes for {n} {v}'
            assert int(r_['encE']) <= int(r_['arms']) + int(r_['encB']) and int(r_['encE']) <= int(r_['arms']) + int(r_['encC']), f'E larger than min(B,C)+tags bound for {n} {v}'
open(f'{root}/docs/STATS_REPORT_v0.md', 'w').write('\n'.join(L) + '\n')
print(f'wrote docs/STATS_REPORT_v0.md  ({len(rows)} stat rows, {len(bad)} non-ok runs)')
