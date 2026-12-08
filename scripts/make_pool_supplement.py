#!/usr/bin/env python3 -I
"""Collect results/statsM1 into docs/m1_step1_spec_check.csv and write docs/M-1_POOL_SUPPLEMENT.md (pool-capacity supplement)."""
import csv, glob, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
rows = [next(csv.DictReader(open(p))) for p in sorted(glob.glob(f'{root}/results/statsM1/*/nd-denselast/W16/spec_check.csv'))]
with open(f'{root}/docs/m1_step1_spec_check.csv', 'w', newline='') as f:
    w = csv.DictWriter(f, fieldnames=list(rows[0].keys())); w.writeheader(); w.writerows(rows)
sc = {r['matrix']: r for r in rows}
tier, t = {}, None
for l in open(f'{root}/matrices.txt'):
    s = l.strip()
    if s.startswith('# ['): t = s[3:s.index(']')]
    elif s and not s.startswith('#'): tier[s.split('/')[1]] = t
order = [m for m in tier if m in sc]
POOL, ALL_URAM = 327680, 491520
gi = lambda x: f'{int(float(x)):,}'
MiB = 2 ** 20
def table(head, body): return ['| ' + ' | '.join(head) + ' |', '|' + '|'.join(['---'] * len(head)) + '|'] + ['| ' + ' | '.join(r) + ' |' for r in body]
L = []; A = L.append
A('# M-1 池容量补充统计（只统计）'); A('')
A('当前状态（2026-11-27）：完成。确定量，宽度 16，BTF + 稠密最后（c = 10）+ ND，由 `tools/stats/spec_check`（`results/statsM1/` 的原始输出，汇总在 `docs/m1_step1_spec_check.csv`）算出。')
A('')
A('**定义。** 活跃集 = 被更新过的 owner 驻留于 [第一次被更新, 自己的分解步]，再加上该步正在分解的、从未被更新过的 L 形（"含瞬时"）；这是**下限**，规划器的预取只会更高。"峰值时刻" = 按地址计的占用（含瞬时）最大的那一步（取第一个），下面的 (a)(b)(c) 和 (d) 的"同一步"列都是这一步的活跃集：')
A('- **(a)** 按元素算的 FP32 字节数 = Σ n_vec·w·4（活跃的 L 形）；')
A('- **(b)** 按地址算的字节数 = 地址数 × 64 B；')
A('- **(c)** 宽度 ≤ 4 的 L 形所占的地址比例；')
A('- **(d)** 假设每个地址放 ⌊16/w⌋ 个向量（w = 1 放 16 个，2 放 8 个，3 放 5 个，4 放 4 个，w ≥ 9 放 1 个），L 形占 ⌈n_vec / ⌊16/w⌋⌉ 个地址。给出同一步的地址数，以及这个新口径自己的峰值（可能在别的步）。')
A(f'- 参照：POOL_ADDR = {POOL:,} 个地址（20 MiB）；U280 全部 960 个 URAM 按 8 个一段最多 {ALL_URAM:,} 个地址（30 MiB）。')
A('')
over = [m for m in order if int(sc[m]['peak_addr_with_transient']) > POOL]
A(f'## 一、按地址计的峰值超过 {POOL:,} 的 {len(over)} 个矩阵'); A('')
body = []
for m in over:
    r = sc[m]; pk = int(r['peak_addr_with_transient']); a = int(r['peak_elem_bytes']); b = int(r['peak_addr_bytes']); w4 = int(r['peak_addr_w4']); pp = int(r['packed_peak']); pat = int(r['packed_at_peak_step'])
    body.append([m + (' †' if tier[m] == 'cpu-only' else ''), '否' if tier[m] == 'cpu-only' else '是', gi(r['peak_step_transient']), gi(pk), f'{a / MiB:.1f}', f'{b / MiB:.1f}', f'{b / a:.1f}×', f'{100 * w4 / pk:.1f}%', gi(pat), gi(pp), f'{pp / pk:.3f}',
                 '是' if pp <= POOL else ('否，但 ≤ 全部 URAM' if pp <= ALL_URAM else '否')])
L.extend(table(['矩阵', 'FPGA 评测集', '峰值时刻（超节点号）', '峰值地址数', '(a) 按元素 FP32 (MiB)', '(b) 按地址 (MiB)', '(b)/(a)', '(c) 宽度≤4 的地址占比', '(d) 同一步的打包地址数', '(d) 打包口径自己的峰值', '(d)峰值/原峰值', '(d) 峰值 ≤ 327,680'], body))
A(''); A('† = 超出 8 GB 规格、仅 CPU 统计的 4 个矩阵。'); A('')
inset_over = [m for m in over if tier[m] != 'cpu-only']
fit_after = [m for m in inset_over if int(sc[m]['packed_peak']) <= POOL]
A(f'要点（确定量）：'); A(f'- 评测集 29 个里按地址放不下的是 {len(inset_over)} 个：' + '、'.join(inset_over) + '。')
A(f'- 改成"每个地址放 ⌊16/w⌋ 个向量"后，这 {len(inset_over)} 个里峰值降到 {POOL:,} 以内的有 {len(fit_after)} 个' + (('：' + '、'.join(fit_after)) if fit_after else '') + '；仍放不下的：' + ('、'.join(m for m in inset_over if m not in fit_after) or '无') + '。')
A(f'- 峰值时刻按地址算的字节数是按元素算的 {min(int(sc[m]["peak_addr_bytes"]) / int(sc[m]["peak_elem_bytes"]) for m in over):.1f}–{max(int(sc[m]["peak_addr_bytes"]) / int(sc[m]["peak_elem_bytes"]) for m in over):.1f} 倍（宽度为 1 的向量浪费 15/16）。')
A('')
A('## 二、全部矩阵（对照）'); A('')
body = []
for m in order:
    r = sc[m]; pk = int(r['peak_addr_with_transient']); pp = int(r['packed_peak']); a = int(r['peak_elem_bytes']); b = int(r['peak_addr_bytes'])
    body.append([m + (' †' if tier[m] == 'cpu-only' else ''), gi(pk), '是' if pk <= POOL else '**否**', f'{a / MiB:.2f}', f'{b / MiB:.2f}', f'{100 * int(r["peak_addr_w4"]) / pk:.1f}%' if pk else '—', gi(pp), '是' if pp <= POOL else '**否**'])
L.extend(table(['矩阵', '峰值地址数', '≤ 327,680', '(a) 元素 (MiB)', '(b) 地址 (MiB)', '(c) 宽度≤4 占比', '(d) 打包口径峰值', '(d) ≤ 327,680'], body))
A(''); A('cage13 没有数据（HiSLU 的 32 位上限，已记为超出规格）。')
open(f'{root}/docs/M-1_POOL_SUPPLEMENT.md', 'w', encoding='utf-8').write('\n'.join(L) + '\n')
print('rows', len(rows), '-> docs/M-1_POOL_SUPPLEMENT.md; over pool:', len(over))
