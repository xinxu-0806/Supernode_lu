#!/usr/bin/env python3
"""docs/M-1_REPORT.md and docs/m1_report_rows.csv from the per-matrix outputs (plan_report.txt, golden_report.txt, cycle_report.txt). Data only."""
import csv, os, sys, openpyxl
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIRS = {'first-fit': os.environ.get('M1_FF', '/data/home/xuxin/supernode_lu/m1'), 'next-fit': os.environ.get('M1_NF', '/data/home/xuxin/supernode_lu/m1_nf')}
FULL = "add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace".split()
OOS = "atmosmodd atmosmodl Transport ML_Geer".split()
def kv(p):
    d = {}
    if os.path.exists(p):
        for l in open(p):
            if '=' in l: k, v = l.rstrip('\n').split('=', 1); d[k] = v
    return d
def f(x, fmt='{:.3g}'):
    try: return fmt.format(float(x))
    except Exception: return '-' if x in (None, '') else str(x)
def gib(x): return f(float(x) / 2**30, '{:.3f}') if x not in (None, '') else '-'
base = {}
try:
    ws = openpyxl.load_workbook('/data/home/xuxin/supernode_lu/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx', data_only=True).worksheets[0]
    rows = list(ws.iter_rows(values_only=True)); hdr = rows[0]
    cols = {}; grp = None
    for i, h in enumerate(hdr):
        if h: grp = h
        cols[i] = grp
    pick = {'FLUME（方案A）': 'FLUME A', 'CKTSO 1T': 'CKTSO 1T', 'NICSLU 1T': 'NICSLU 1T', 'KLU 1T': 'KLU 1T', 'PanguLU（A100, FP32）': 'PanguLU A100', 'GLU3.0（A100, FP32）': 'GLU3 A100'}
    for r in rows[2:]:
        if not r[0]: continue
        d = {}
        for i, g in cols.items():
            if g in pick and rows[1][i] and ('分解 ms' in str(rows[1][i])) and 'ms' in str(rows[1][i]): d[pick[g]] = r[i]
        base[r[0]] = d
except Exception as e:
    print('baseline table not read:', e, file=sys.stderr)
out = []; csvrows = []
def row_for(name, policy):
    d = DIRS[policy] + '/' + name; P = kv(d + '/plan_report.txt'); G = kv(d + '/golden_report.txt'); C = kv(d + '/cycle_report.txt'); return P, G, C
def md(table_title, header, rows):
    out.append('\n### ' + table_title + '\n'); out.append('| ' + ' | '.join(header) + ' |'); out.append('|' + '---|' * len(header))
    for r in rows: out.append('| ' + ' | '.join(str(x) for x in r) + ' |')
for policy in ['first-fit', 'next-fit']:
    if not os.path.isdir(DIRS[policy]): continue
    out.append('\n## 分配策略：' + policy + '\n')
    A, B, Cc, Dd, Ee = [], [], [], [], []
    for name in FULL + OOS:
        P, G, C = row_for(name, policy)
        spec = 'out-of-spec' if name in OOS else ('overflow' if P.get('pool_allocation') == 'virtual' else 'in-spec')
        if not P: A.append([name, spec] + ['(not run)'] + ['-'] * 17); continue
        tot = float(P.get('total_bytes', 0))
        A.append([name, spec, P.get('n'), P.get('nnz_A'), P.get('supernodes_hislu'), P.get('btf_blocks'), P.get('btf_blocks_small'), P.get('factors_before'), P.get('factors_after'), P.get('groups'), P.get('targets'),
                  P.get('memq_bytes'), P.get('compq_header_bytes'), P.get('compq_subhead_bytes'), P.get('compq_descriptor_bytes'), P.get('fact_bytes'), gib(tot) + ('' if P.get('fits_7_5_gib') == '1' else ' (>7.5)'),
                  P.get('peak_addresses') + (' (<=pool)' if P.get('peak_fits_pool') == '1' else ' (>pool)'), P.get('pool_allocation'), P.get('same_group_share'), 'ok' if P.get('static_ok') == '1' else 'FAIL ' + P.get('static_first_message', '')])
        if G:
            B.append([name, G.get('inv_golden_ok'), G.get('inv_zero_pivots'), G.get('inv_nonfinite'), G.get('inv_factor_err_probe'), G.get('inv_dense_recon', '-'), G.get('inv_dense_vs_fp64_lu', '-'), G.get('inv_res0'), G.get('inv_refine_iterations'), G.get('inv_res_final'),
                      G.get('sub_factor_err_probe'), G.get('sub_res0'), G.get('sub_refine_iterations'), G.get('sub_res_final'), G.get('inv_t_golden_s')])
        elif P.get('status') == 'ok': B.append([name] + ['skipped (' + ('virtual pool' if P.get('pool_allocation') == 'virtual' else 'not run') + ')'] + ['-'] * 13)
        if C:
            k = 'early.o0.d4'; kd = 'deferred.o0.d4'
            Cc.append([name, P.get('pool_allocation'), C.get(k + '.total'), C.get(k + '.time_ms'), C.get(k + '.util'), C.get(k + '.apply_inflow'), C.get(k + '.same_group_extra'), C.get(k + '.preload_stall'), C.get(k + '.factor_diag'), C.get(k + '.factor_panel'),
                       C.get(k + '.drains'), C.get(k + '.mem_wait'), C.get(k + '.fetch_stall'), C.get(k + '.decode_stall'), C.get(k + '.tail')])
            Dd.append([name, C.get('early.o0.d4.total'), C.get('early.o8.d4.total'), C.get('early.o32.d4.total'), C.get('early.o0.d2.total'), C.get('early.o0.d8.total'), C.get(kd + '.total'), C.get(kd + '.time_ms'), C.get('deferred.o8.d4.total'), C.get('deferred.o32.d4.total'), C.get('deferred.o0.d2.total'), C.get('deferred.o0.d8.total')])
            b = base.get(name, {}); csvrows.append({'policy': policy, 'matrix': name, 'spec': spec, **{k2: v for k2, v in P.items() if k2 in ('n', 'nnz_A', 'total_bytes', 'peak_addresses', 'same_group_share')}, 'early_total_o0_d4': C.get('early.o0.d4.total'), 'early_ms': C.get('early.o0.d4.time_ms'), 'deferred_ms': C.get(kd + '.time_ms')})
            Ee.append([name, C.get(k + '.time_ms') if spec != 'overflow' else '(virtual pool, estimate)', C.get(kd + '.time_ms')] + [f(b.get(x), '{:.4g}') for x in ['FLUME A', 'CKTSO 1T', 'NICSLU 1T', 'KLU 1T', 'PanguLU A100', 'GLU3 A100']])
    md('表 A 规划器（宽度 16，POOL_ADDR 327,680，字节单位）', ['矩阵', '类别', 'n', 'nnz(A)', 'HiSLU 超节点', 'BTF 块', '≤4 的块', 'FACTOR 打包前', '打包后', 'APPLY_GROUP', '目标子头', 'MEMQ B', 'COMPQ 头 B', '子头 B', '描述符 B', 'FACT B', '总 GiB', '地址活跃峰值', '池分配', '同组流入占比', '静态检查'], A)
    md('表 B 黄金（显式逆 inv / 代入法 sub；残差 = FLUME 定义，≤1e-8 为过）', ['矩阵', '黄金 ok', '零主元', '非有限', '分解误差(探针)', '稠密重构误差', '稠密 vs FP64 LU', '残差 0 步', '精化步数', '终残差', 'sub 分解误差', 'sub 残差 0 步', 'sub 步数', 'sub 终残差', '黄金 s'], B)
    md('表 C 周期模型（早更新，O_op = 0，DEC_WPC = 4，拍）', ['矩阵', '池', '总拍数', '250 MHz ms', '阵列利用率', 'APPLY 流入', '同组减半', '预装停顿', '对角单元', 'FACTOR 面板', '排空', 'MEM 等待', '取指停顿', '译码停顿', '尾部'], Cc)
    md('表 D 扫描（总拍数）', ['矩阵', '早 O0/D4', '早 O8', '早 O32', '早 D2', '早 D8', '全推迟 O0/D4', '全推迟 ms', '全推迟 O8', '全推迟 O32', '全推迟 D2', '全推迟 D8'], Dd)
    md('表 E 250 MHz 时间与基线表（ms；基线 = 用户 15 矩阵对比表，空 = 表中没有）', ['矩阵', '早更新 ms', '全推迟估算 ms', 'FLUME A', 'CKTSO 1T', 'NICSLU 1T', 'KLU 1T', 'PanguLU A100', 'GLU3 A100'], Ee)
text = '# M-1 报告（第 2–5 步，只写数据）\n\n来源：`scripts/run_m1_all.sh` 的输出（`plan_report.txt`、`golden_report.txt`、`cycle_report.txt`），生成脚本 `scripts/make_m1_report.py`。估算和实测分开：规划器字节数、黄金结果是确定的计算结果；周期数和 ms 是**模型估算**（参数见 `tools/cyclemodel/cyclemodel.cfg`、`docs/CYCLE_MODEL.md`）。\n' + '\n'.join(out) + '\n'
open(ROOT + '/docs/M-1_REPORT.md', 'w').write(text)
if csvrows:
    keys = sorted({k for r in csvrows for k in r}); w = csv.DictWriter(open(ROOT + '/docs/m1_report_rows.csv', 'w', newline=''), fieldnames=keys); w.writeheader(); w.writerows(csvrows)
print('written')
