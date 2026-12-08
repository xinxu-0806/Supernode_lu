#!/usr/bin/env python3 -I
"""Build docs/BTF_COMPARISON.md: with-BTF vs without-BTF data, side by side, no recommendation.
Needs results/stats (variants nd, nd-nobtf, nd-dropzeros, nd-nobtf-dropzeros) and results/stats/btf_structure.tsv."""
import csv, os, statistics as st
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
R = f'{root}/results/stats'
short, tier, tiers = [], None, {}
for line in open(f'{root}/matrices.txt'):
    s = line.strip()
    if s.startswith('# ['): tier = s[3:s.index(']')]
    elif s and not s.startswith('#'): short.append(s.split('/')[1]); tiers[short[-1]] = tier
def kv(p):
    d = {}
    if os.path.exists(p):
        for l in open(p):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d[k] = v
    return d
def blocks_of(n):
    return kv(f'{R}/{n}/nd/run_info.txt').get('btf_blocks', '—')
def row(n, v, w):
    p = f'{R}/{n}/{v}/W{w}/summary_row.csv'
    return next(csv.DictReader(open(p))) if os.path.exists(p) else None
struct = {r['matrix']: r for r in csv.DictReader(open(f'{R}/btf_structure.tsv'), delimiter='\t')} if os.path.exists(f'{R}/btf_structure.tsv') else {}
fl = lambda r, k: float(r[k])
gi = lambda x: f'{int(float(x)):,}'
def ratio(a, b):  # b/a
    x = float(b) / float(a) if float(a) else float('nan')
    return '=' if abs(x - 1) < 5e-7 else f'{x:.3f}'
def table(head, body): return ['| ' + ' | '.join(head) + ' |', '|' + '|'.join(['---'] * len(head)) + '|'] + ['| ' + ' | '.join(r) + ' |' for r in body]
L = []; A = L.append
A('# BTF_COMPARISON'); A('')
A('做 BTF（`nd`）与不做 BTF（`nd-nobtf`）的对照数据。只给数据，不给结论。两组的匹配、ND/AMD、超节点合并规则、宽度完全相同，唯一差别是"不做 BTF"把匹配后的整个矩阵当作一个块交给排序（补丁 `patches/hislu/nested_dissection_no_btf.patch`）。'); A('')
A('- **确定量**：BTF 结构、nnz(L+U)、超节点数、补零后元素数 V、E、活跃集峰值、最大 L 形（由 HiSLU 实际结构数出）。')
A('- **模型估算**：平均并行度（开销 100 拍的占位模型，非硬件事实）。')
A('- **实测**：排序阶段墙钟（本机共享服务器，数值受负载影响）。')
A('- 列名后的 "off/on" 比值 = 不做 BTF ÷ 做 BTF；`=` 表示完全相同；大于 1 表示不做 BTF 更大。'); A('')
A('## 1. BTF 结构（确定量）'); A('')
A('匹配后（MC64 式）矩阵的强连通分量。`对角块外非零占比` = 落在对角块之外的 nnz 占比（这部分 BTF 不参与分解，只在求解时用）。'); A('')
body = []
for n in short + [f'{x}+dropzeros' for x in ('ACTIVSg2000', 'onetone2', 'rajat26')]:
    r = struct.get(n)
    if not r or r.get('n') in (None, 'ERROR'): body.append([n, '—', '—', '—', '—', '—', '—', '—']); continue
    body.append([n, gi(r['n']), r['blocks'], gi(r['max_block']), gi(r['singleton_blocks']), gi(r['rows_in_blocks_ge2']), f"{100*float(r['off_diag_fraction']):.2f}%", gi(r['nnz'])])
L.extend(table(['矩阵', 'n', 'BTF 块数', '最大块', '1×1 块数', '位于≥2 阶块的行数', '对角块外非零占比', 'nnz(A)'], body)); A('')
A('说明：`X+dropzeros` 是去掉零值条目后的矩阵（与基线表 nnz 一致）。显式零会改变 BTF 结构，所以这三个矩阵的两种口径都列出。'); A('')

def cmp_rows(von, voff, w):
    out = []
    for n in short:
        a, b = row(n, von, w), row(n, voff, w)
        if a and b: out.append((n, a, b))
    return out
secs = {16: '2', 8: '3', 32: '4'}
for w in (16, 8, 32):
    A(f'## {secs[w]}. W = {w}：做 BTF vs 不做 BTF'); A('')
    rs = cmp_rows('nd', 'nd-nobtf', w)
    if not rs: A('（无数据）'); A(''); continue
    A('**确定量（on = 做 BTF，off = 不做）**'); A('')
    L.extend(table(['矩阵', 'BTF 块数', 'nnz(L+U) on', 'nnz(L+U) off', 'off/on', '超节点 on', '超节点 off', 'off/on', 'V on', 'V off', 'off/on', 'V/nnz on', 'V/nnz off', 'E off/on', '峰值 MiB on', '峰值 MiB off', 'off/on'],
        [[n, blocks_of(n), gi(a['nnz_LU']), gi(b['nnz_LU']), ratio(a['nnz_LU'], b['nnz_LU']), gi(a['supernodes']), gi(b['supernodes']), ratio(a['supernodes'], b['supernodes']),
          gi(a['V']), gi(b['V']), ratio(a['V'], b['V']), f"{fl(a,'pad_ratio'):.3f}", f"{fl(b,'pad_ratio'):.3f}", ratio(a['E'], b['E']),
          f"{fl(a,'peak_active_MiB'):.4g}", f"{fl(b,'peak_active_MiB'):.4g}", ratio(a['peak_active_MiB'], b['peak_active_MiB'])] for n, a, b in rs]))
    A(''); A('**模型估算（占位模型，非硬件事实）**'); A('')
    L.extend(table(['矩阵', '平均并行度 on', '平均并行度 off', 'off/on', '最大 L 形 KiB on', '最大 L 形 KiB off'],
        [[n, f"{fl(a,'avg_par_oh100'):.1f}", f"{fl(b,'avg_par_oh100'):.1f}", ratio(a['avg_par_oh100'], b['avg_par_oh100']), f"{fl(a,'max_lshape_KiB'):.1f}", f"{fl(b,'max_lshape_KiB'):.1f}"] for n, a, b in rs]))
    A('')
# dropzero variants
A('## 5. 去零口径（基线表 nnz）下的对照（W = 16）'); A('')
body = []
for n in ('ACTIVSg2000', 'onetone2', 'rajat26'):
    a, b = row(n, 'nd-dropzeros', 16), row(n, 'nd-nobtf-dropzeros', 16)
    if a and b:
        body.append([n, struct.get(n + '+dropzeros', {}).get('blocks', '—'), gi(a['nnz_LU']), gi(b['nnz_LU']), ratio(a['nnz_LU'], b['nnz_LU']), gi(a['V']), gi(b['V']), ratio(a['V'], b['V']), ratio(a['E'], b['E']),
                     f"{fl(a,'peak_active_MiB'):.4g}", f"{fl(b,'peak_active_MiB'):.4g}", f"{fl(a,'avg_par_oh100'):.1f}", f"{fl(b,'avg_par_oh100'):.1f}"])
if body: L.extend(table(['矩阵', 'BTF 块数', 'nnz(L+U) on', 'nnz(L+U) off', 'off/on', 'V on', 'V off', 'off/on', 'E off/on', '峰值 MiB on', '峰值 MiB off', '并行度(估算) on', '并行度(估算) off'], body))
else: A('（无数据）')
A('')
# summary facts
A('## 6. 汇总（W = 16，事实统计）'); A('')
rs = cmp_rows('nd', 'nd-nobtf', 16)
multi = [(n, a, b) for n, a, b in rs if blocks_of(n) not in ('—', '1')]
single = [(n, a, b) for n, a, b in rs if blocks_of(n) == '1']
A(f'- 有数据的矩阵 {len(rs)} 个；BTF 只有 1 个块（做或不做完全一样）的 {len(single)} 个；BTF 多于 1 个块的 {len(multi)} 个。')
A('- 两组的排序都来自同一个 METIS 种子（HiSLU 固定 seed=26），重复运行结果相同；但不同的块划分会改变 METIS 的输入，因此即使整体结构相近，nnz(L+U) 也会有小幅差异（如 tuma2、sherman3）。')
if single:
    same = [n for n, a, b in single if a['nnz_LU'] == b['nnz_LU'] and a['supernodes'] == b['supernodes']]
    A(f'- 单块矩阵里两组结果完全一致的 {len(same)} / {len(single)} 个。')
def stat(key):
    xs = [(float(b[key]) / float(a[key]), n) for n, a, b in multi]
    if not xs: return None
    return st.median(x for x, _ in xs), min(xs), max(xs), sum(1 for x, _ in xs if x < 0.9995), sum(1 for x, _ in xs if x > 1.0005)
if multi:
    body = []
    for key, label in (('nnz_LU', 'nnz(L+U)'), ('supernodes', '超节点数'), ('V', '补零后元素数 V'), ('E', 'E'), ('peak_active_MiB', '单簇活跃集峰值'), ('avg_par_oh100', '平均并行度(估算)')):
        s_ = stat(key); med, mn, mx, less, more = s_
        body.append([label, f'{med:.3f}', f'{mn[0]:.3f} ({mn[1]})', f'{mx[0]:.3f} ({mx[1]})', str(less), str(more)])
    L.extend(table(['量（off/on，仅多块矩阵）', '中位数', '最小', '最大', '不做BTF更小的矩阵数', '不做BTF更大的矩阵数'], body))
A('')
# measured times
A('## 7. 实测：排序阶段与总墙钟（本机共享服务器）'); A('')
body = []
for n in short:
    ia, ib = kv(f'{R}/{n}/nd/run_info.txt'), kv(f'{R}/{n}/nd-nobtf/run_info.txt')
    sa, sb = kv(f'{R}/{n}/nd/run_status.txt'), kv(f'{R}/{n}/nd-nobtf/run_status.txt')
    if ia.get('t_order_s') and ib.get('t_order_s'):
        body.append([n, ia['t_order_s'], ib['t_order_s'], ia.get('t_fill_s', ''), ib.get('t_fill_s', ''), sa.get('wall_s', ''), sb.get('wall_s', '')])
if body: L.extend(table(['矩阵', '排序 s on', '排序 s off', '符号分解 s on', '符号分解 s off', '总墙钟 s on', '总墙钟 s off'], body))
A(''); A('以上耗时是软件预处理在共享服务器上的实测，受同机其他任务影响，仅供参考；设计的计时口径不含预处理。')
open(f'{root}/docs/BTF_COMPARISON.md', 'w').write('\n'.join(L) + '\n')
print('wrote docs/BTF_COMPARISON.md')
