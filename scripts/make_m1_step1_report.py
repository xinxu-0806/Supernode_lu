#!/usr/bin/env python3 -I
"""Write docs/M-1_STEP1_REPORT.md (M-1 step 1: SPEC_v0 vs HiSLU structure and the 00b-00d statistics). Data tables come from
docs/m1_step1_spec_check.csv, docs/btf_structure.tsv and docs/stats00d_all_rows.csv; the text is fixed."""
import csv, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GIB = 2 ** 30
sc = {r['matrix']: r for r in csv.DictReader(open(f'{root}/docs/m1_step1_spec_check.csv'))}
bt = {r['matrix']: r for r in csv.DictReader(open(f'{root}/docs/btf_structure.tsv'), delimiter='\t')}
d00 = {r['matrix']: r for r in csv.DictReader(open(f'{root}/docs/stats00d_all_rows.csv')) if r['variant'] == 'nd-denselast'}
tier, t = {}, None
for l in open(f'{root}/matrices.txt'):
    s = l.strip()
    if s.startswith('# ['): t = s[3:s.index(']')]
    elif s and not s.startswith('#'): tier[s.split('/')[1]] = t
order = list(tier)
gi = lambda x: f'{int(float(x)):,}'
def table(head, body): return ['| ' + ' | '.join(head) + ' |', '|' + '|'.join(['---'] * len(head)) + '|'] + ['| ' + ' | '.join(r) + ' |' for r in body]
L = []; A = L.append
A('# M-1 第 1 步：对照规格和已有代码，列出问题（不写规划器和黄金的代码）'); A('')
A('当前状态（2026-11-27）：第 1 步完成，等你答复。依据：`docs/SPEC_v0.md`、`docs/TASK_M-1.md`、`docs/DECISIONS.md`、HiSLU 副本（`third_party/hislu/`，行号同 `HiSLU-F942/`）、00b–00d 统计代码。')
A('估算和实测分开：下文"确定量"= 由 HiSLU 实际结构直接数出来的（可重复）；"估算"= 我按规格字段推的数，会注明；"实测"= 本机运行测得。')
A('')
A('**第 3 项要求的断言检查是代码**，我按"不写代码 = 不写规划器和黄金的代码"理解，把它写成与 00b–00d 同类的统计检查器 `tools/stats/spec_check.{h,cpp}`（自测 `test_spec_check.cpp`，24 项手算检查，11 种变异全被检出）。如果你的意思是连检查器也不写，请告诉我。'); A('')
A('---'); A('')
A('## 一、规格内部的矛盾，以及和已有统计口径不一致的地方'); A('')
A('按对实现的影响排序。每条给出依据和需要你回答的问题。'); A('')
items = [
('零主元规则冲突',
 'SPEC 4.3（`SPEC_v0.md:94-98`）写"若 |p| < floor 则 p ← copysign(floor, p)，floor 默认 1e-13"，即**绝对值小于下限就替换**。DECISIONS 的"零主元"一条（继承自 DESIGN_v0 第 1 节第 8 条的修订）写"默认只替换精确为 0 的主元，另提供"绝对值小于阈值即替换"模式"。HiSLU 的默认行为是前者（`execute.cu:28-34`、`:64-75` 的 `zeros` 保护只替换精确 0；`|p| < floor` 的替换在重试路径 `:48-55`）。另外 SPEC 的写法无法表达"只替换精确 0"：floor = 0 时 `|p| < 0` 永不成立，p = 0 会除零。',
 '黄金和硬件默认用哪一种？建议在 ARITH_ORDER 里同时定义两种模式（精确零 / 小于下限），默认由你定。'),
('池读口数矛盾',
 'SPEC 3.3（`:65`）写"每组每拍可以做一次读和一次写"；SPEC 6（`:166`）写"常驻向量从源所在组的第二个读口读入"。同一个组不可能既只有一个读口又有第二个读口。',
 '常驻向量预装是否占用该组唯一的读口（那么预装要与流入抢读口，周期模型要按此计费），还是每组实际有两个读口？'),
('按地址计的池占用：29 个评测集矩阵里有 6 个放不进 POOL_ADDR = 327,680',
 f'我用检查器按 SPEC 3.3 的口径（一个地址一个向量，占用 = w + |R| + |C| 个地址）算了活跃集峰值（被更新过的 owner 驻留于 [第一次被更新, 自己的分解步]，下限，未含预取）。**峰值超过 327,680 的有 10 个矩阵**，其中 FPGA 评测集（29 个）里有 6 个：FullChip（{gi(sc["FullChip"]["peak_addr_with_transient"])}）、Hamrle3（{gi(sc["Hamrle3"]["peak_addr_with_transient"])}）、ML_Laplace（{gi(sc["ML_Laplace"]["peak_addr_with_transient"])}）、crashbasis（{gi(sc["crashbasis"]["peak_addr_with_transient"])}）、pre2（{gi(sc["pre2"]["peak_addr_with_transient"])}）、psmigr_1（{gi(sc["psmigr_1"]["peak_addr_with_transient"])}）；ecology1（{gi(sc["ecology1"]["peak_addr_with_transient"])}）已占池的 85%。其余 4 个是超出规格的 4 个矩阵。按 SPEC 3.3 的 v0 策略，放不下的矩阵只出周期模型估算、不上板，也就是 **29 个里有 6 个没有板上数据**。原因是窄超节点浪费：一个宽度为 1 的向量占一个地址（64 字节）却只有 4 字节有效，psmigr_1 的 FP32 因子 V_row×4 只有 22 MiB，按地址要 {sc["psmigr_1"]["peak_addr_with_transient"]} 个地址 = {int(sc["psmigr_1"]["peak_addr_with_transient"]) * 64 / 2**20:.0f} MiB。U280 全部 960 个 URAM 按 8 个一段也只有 491,520 个地址（30 MiB），所以光提高 POOL_ADDR 救不了 crashbasis（569,442）及更大的。',
 '接受"6 个评测集矩阵 v0 只出模型估算"吗？还是把"窄超节点一个地址放多个向量"（SPEC 第 12 节留给以后的一项）提前到 M0？'),
('SPEC 第 5 节没有给出确切位格式',
 'TASK_M-1 第 2 步要求"SPEC 第 5 节的确切位格式，写进 docs/ISA_v0.md"，但 SPEC 第 5 节只给了字段名和部分位宽（LOAD：hbm_addr 32、pool_addr 20、n_vec 20、w 5；段字 32 位；位置 16 位），**没有**：指令字长和对齐（硬件按 64 字节突发预取，变长组头 + 子头 + 描述符怎么对齐）、操作码、等待条件的编码（计数器选择 + 32 位值？）、组头和子头各字段的位宽（目标个数、竖臂常驻起点、竖臂流入起点、两条臂的长度、编码类型）、FACTOR 的字段位宽（全局起始列号显然 32 位）。计数器位宽也没定：LD、ST 最大约 267 万（FullChip 的超节点数），CP 最大约 535 万（FullChip：267 万个 FACTOR + 267 万个 APPLY_GROUP），32 位够用。',
 '由我在第 2 步提出一个 ISA_v0 草案再请你确认，还是你给出字长和字段布局？'),
('描述符编码：SPEC 5.4 与 00d 的混合编码 E 不是同一个口径',
 '00d 的 E 是"每臂在 B（源起点 12 位、目标起点 12 位、长度 8 位，放不下用 8 字节）和 C（16 位位置）中取小，外加 1 字节标记"。SPEC 5.4 是"段 = 32 位字（目标起点 20 位、长度 12 位，源是连续的所以不存源起点，更长的段拆开）；位置 = 每向量 16 位、2 个一字；类型放在子头里，不要每臂 1 字节标记"。我按 SPEC 5.4 在全部矩阵上重算了描述符**载荷**字节（见第四节表）：与 00d 的 E 之比：33 个矩阵里 19 个在 0.97–1.03 之间，26 个在 0.93–1.07 之间，最小 0.63（超出规格的 atmosmodd）、最大 1.32（Pd，小矩阵 SPEC 更大，因为位置按 32 位字取整）。**两者都没有计入** 组头、子头（SPEC 5.3 每个目标一个，按字段估约 20 字节，**这是我的估算**，全矩阵 APPLY 数见下表，FullChip 约 1778 万、Hamrle3 约 1735 万）、LOAD/STORE 指令（每个 L 形各一条）。所以 00d 的 7.5 GiB 判断是不完整的，M-1 要重算，这点规格第 3.2 节已经写了。按目前数字，进入评测集的 29 个里最大的 Hamrle3 是 FACT（对齐）0.844 GiB + 载荷 3.375 GiB = 4.22 GiB，即使子头 100 字节也只增加约 1.6 GiB，**成员不会变**。',
 '确认 SPEC 5.4 的格式（没有每臂标记）取代 00d 的 E；规格边界 7.5 GiB 的最终口径等第 2 步给出确切字节数后重算。'),
('FACT 的 64 字节对齐没有计入 00b–00d 的 V_row×4',
 'SPEC 3.2（`:54`）要求每个 L 形起始地址 64 字节对齐、末尾补满 64 字节。我实测了对齐后的 FACT 字节数：我的 `fact_bytes_packed` 与 00d 的 V_row×4 **逐个矩阵完全相等**（33/33，一致性检查通过），对齐后膨胀：Pd 15.2 倍、poli4 15.7 倍、mult_dcop_03 3.3 倍、ASIC_680k 2.6 倍，但这些绝对值都很小；大矩阵都在 1.0–1.1 倍（Hamrle3 1.06、FullChip 1.09、ecology1 1.10）。对 7.5 GiB 的成员判断没有影响。',
 '无需回答；仅说明 00d 的 V_row×4 是未对齐口径。'),
('打包 BTF 块与 V_row 的口径',
 '(a) HiSLU 的超节点从不跨 BTF 块：合并条件要求 U(col−1,col) 非零（`plan.cpp:23-27`），而符号分解只收到对角块的结构（见第二节），块边界处的 (col−1,col) 是耦合项、不在结构里，所以 `join` 为 0。因此 00b–00d 的超节点数和 V_row **没有包含打包**。(b) 规格的打包超节点对角块是 w×w 稠密、块间是 0（`SPEC_v0.md:35-36`），面板的 R、C 是各成员块的并集，所以打包后每个打包超节点的存储比各块单独存放**更大**（对角块按 w×w 存而不是各块的 w_i×w_i 之和，比如 4 个 4×4 块打包成 16×16：256 个元素对 64 个），FACTOR 次数减少但 FACT 字节增加。这个增加量 00b–00d 没有，第 2 步的规划器会给出打包前后的 FACT 字节和 FACTOR 数。(c) 规格说"0 × r = 0、a − 0 = a，结果和逐块分解一样"，这在有限数下成立，数据里有 inf/NaN 时 0×inf = NaN 会传播到别的块，但规格已要求非有限值置错误标志，所以不影响正确矩阵。',
 '无需回答；第 2 步量化。'),
('add20 的版本与"保留显式零"的决定不一致',
 'SPEC 2 第 1 步和 DECISIONS 第 3 条要求保留显式零。但本项目里 add20 用的是**去零的过滤版**（13151 个非零元，为了与基线表 nnz 一致），而 ACTIVSg2000、onetone2、rajat26 用的是含显式零的原版（nnz 29336、227628、249302，与基线表的 28505、222596、247528 不一致；ACTIVSg2000 含零时 BTF 只有 1 个块，去零后有 262 个块，见 `docs/BTF_COMPARISON.md`）。所以"FPGA 时间与基线表并列"对这 4 个矩阵不是同一个结构上的比较。',
 'M-1 的评测集里 add20 用哪个版本？这 3 个矩阵的基线对比是否改用去零版（`plan_stats --drop-zeros` 已支持）？报告里含零/不含零两种计数我会同时给。'),
('稠密阈值 c·√n 里 n 的定义',
 'SPEC 2 第 4 步（`:26`）写"度数 > c·√n 的行列"。00c/00d 实现的是：**所在 BTF 块的阶数**作 n，度数 = 该块内（匹配之后、同一顶点的）行非零个数与列非零个数的较大者，被挪的顶点放到该块排序的最后。对只有一个 BTF 块的矩阵这与"全矩阵 n"相同；对多块矩阵（rajat26、rajat30、FullChip 等）不同。c = 10 已经在这个实现下选定并冻结。',
 '把 SPEC 第 2 节的文字改成"所在 BTF 块的阶数、块内行/列度数的较大者"（我在 DECISIONS 里记一笔），还是你想用全矩阵 n（那样 c=10 要重新验证）？'),
('"超出规格的 5 个只跑规划器统计"里的 cage13',
 'TASK_M-1 第 5 步（`:55`）要求超出规格的 5 个（atmosmodd、atmosmodl、Transport、ML_Geer、cage13）只跑规划器统计。cage13 的 nnz(L+U) 超过 2^32−1，HiSLU 的符号分解（`symbolic.cpp:154`）直接抛异常，规划器的输入（HiSLU 预处理链的输出）根本拿不到。',
 'cage13 在 M-1 里跳过并注明，还是要求规划器自带 64 位符号分解（那是新增工作）？我倾向跳过并注明。'),
('SPEC 4.2：常驻矩阵非零但流为空的臂没有规定',
 '规格只写了"M 全为 0 的臂不发出"。实际有大量臂常驻矩阵非零但流入段长度为 0，比如最后一个有 U 块的列之后没有更多的列，横臂就没有流。检查器统计到 **10,344,796 个**这样的臂（33 个矩阵共 127,074,800 个 APPLY(s→o)，占 8.1%）。它们按"流入长度到面板末尾"推出长度为 0。',
 '补一条规则："流入长度为 0 的臂不发出"？（规划器会按此执行，黄金和周期模型也一致。）'),
('SPEC 5.1：计数器 CP 的粒度',
 '"CP：已完成的 COMP 操作数"，COMP 操作是指一条 FACTOR / APPLY_GROUP 指令，还是每条臂？这决定 STORE 的等待值和周期模型的完成时刻。',
 '我倾向每条 COMP 指令（FACTOR 或 APPLY_GROUP）计一次；请确认。'),
('SPEC 8："有效乘加数"没有定义',
 '阵列利用率 = 有效乘加数 / (256 × 总拍数)，"有效"是按非零掩码数（popcount(掩码)×w_s 每流入向量），还是按 00b 的 update_MACs_row，是否包含 FACTOR 里的三角逆乘法？',
 '请定义；我倾向"掩码内非零位置的乘加，含 FACTOR 的面板求解、不含对角单元 LU"。'),
('SPEC 10：‖PAQ − LU‖/‖A‖ 的范数和缩放',
 '没有写 P、Q 是否含 MC64 缩放（Dr、Dc）、也没写用哪个范数。精化后残差用的是基线表的定义（见第五节），而分解误差检查没有。',
 '建议：对缩放后的矩阵 Dr·A·Dc 的行置换列置换形式，取 ∞-范数（最大行绝对值和）；请确认。'),
]
for k, (title, body, q) in enumerate(items, 1):
    A(f'**问题 {k}：{title}**'); A('')
    A(body); A(''); A(f'> **要你回答：** {q}'); A('')
A('---'); A('')
A('## 二、第 2 项：HiSLU 对 BTF 非对角耦合项的处理口径'); A('')
A('**结论：HiSLU 的计划只含 BTF 对角块，耦合项被单独存放、不进分解；00b–00d 的 V_row 不含耦合项。** 与 SPEC 2.1 的口径一致，不需要停下来。')
A('')
A('依据（文件和行号，`third_party/hislu/` 与 `HiSLU-F942/` 同号）：')
A('- `src/preprocessing/preprocessing.cpp:159` `single_block = boundaries.size()==2`；`:172-173` 数每列落在对角块之外的条目数；`:186-190` 逐列分配：`if (single_block || block_owner[row]==block_owner[k]) ordered[dest++]=row; else off.row_indices[outside++]=row;`，即**块内条目留在 CSR、块外条目放进 `off`**（`BtfOffDiagonal`，定义在 `include/preprocessing/preprocessing.h`）；`:197-198` 用只含对角块的新数组替换 `ai`、`ap`。')
A('- `src/api/reusable_lu.cpp:174-175` `btf_nd(...)` 后 `reorder_btf_pattern(...)`；`:180` `sym.fill_in(m.indices, m.ptr)` 收到的就是替换后只含对角块的结构；`:183-184` `csr`、`make_supernode_plan` 在它之上；`:196` 为 `off` 另外分配 `off_values`（留给三角求解）。')
A('- `plan_stats`（00b–00d 的驱动）按同样的顺序调用这几个函数，所以统计的是同一个结构。')
A('')
A('数字证据：LU 的结构一定包含 A 的全部结构，如果 V_row（或 nnz(L+U)）含耦合项，就必有 nnz(L+U) ≥ nnz(A)。下表中有 3 个矩阵 **nnz(L+U) < nnz(A)**，说明耦合项不在里面；其余矩阵都满足 nnz(L+U) ≥ 对角块非零数 = nnz(A) − 块外非零数（对角块下界）。'); A('')
body = []
for m in order:
    b = bt.get(m); r = d00.get(m)
    if not b or not r or b['blocks'] == '1': continue
    nA = int(b['nnz']); off = int(b['nnz_off_diag']); dg = int(b['nnz_diag_blocks']); nlu = int(r['nnz_LU'])
    body.append([m, b['blocks'], gi(nA), gi(off), gi(dg), gi(nlu), gi(r['V_row']), '**是**' if nlu < nA else '否', '是' if nlu >= dg else '**否**'])
L.extend(table(['矩阵', 'BTF 块数', 'nnz(A)（含零）', '块外耦合项', '对角块内 nnz', 'nnz(L+U)（00d，c=10）', 'V_row', 'nnz(L+U) < nnz(A)', 'nnz(L+U) ≥ 对角块 nnz'], body))
A(''); A('耦合项要存起来留给三角求解，规模很小（按 4 字节值 + 4 字节索引估算，最大的 TSOPF 约 290 万项、约 23 MB），**不在 SPEC 3.2 的 FACT 里**，也不影响 7.5 GiB 的判断。'); A('')
A('---'); A('')
A('## 三、第 3 项：4.2 节"流入段是连续后缀"和 5.3 节"推出字段"'); A('')
A('**结论：在 HiSLU 结构（宽度 16、固定排序、不含打包）上总是成立：33 个矩阵、127,074,800 个 APPLY(s→o)、共 119,028,045 条竖臂和 107,055,962 条横臂，7 类断言的违反次数全部为 0。**（cage13 被 HiSLU 的 32 位上限卡住，没有数据。）'); A('')
A('"连续后缀"本身是列表有序的平凡结果（R_s、C_s 升序，行号 ≥ 某值的向量必然是尾部），真正要查的是 5.3 节的推出关系和映射的封闭性。检查器对每个 APPLY(s→o) 按 SPEC 定义从有序列表 R_s、C_s 独立算出下列字段，再逐条核对：'); A('')
A('| 断言 | 含义 | 违反次数 |'); A('|---|---|---:|')
tot = lambda k: sum(int(r[k]) for r in sc.values())
for k, text in (('v_stream_not_in_target', '流入的行（列）在目标面板里有位置（填充闭包，SPEC 4.2 "每个流入向量写到目标的一个位置"）'),
                ('v_hres_not_stream_prefix', '横臂常驻向量 L(o,s) = 竖臂流入段的开头 popcount(横臂掩码) 个向量（SPEC 5.3 "横臂常驻起点 = 竖臂流入起点"）'),
                ('v_hstream_derivation', '横臂流入起点 = 竖臂常驻起点 + popcount(竖臂掩码)（SPEC 5.3）'),
                ('v_vres_not_contiguous', '竖臂常驻向量恰是 C_s 里落在 cols(o) 的那些、连续、与掩码一致'),
                ('v_mask_popcount', '掩码位数 ≤ w_o，且发出的臂掩码非零'),
                ('v_width', '宽度 > 16（掩码 16 位、阵列 16×16 的前提）'),
                ('v_stream_not_suffix', '两条臂的流入长度 = 到面板末尾（起点 + 长度 = 面板向量数）')):
    A(f'| `{k}` | {text} | {tot(k):,} |')
A(''); A(f'另外：目标位置超过 65535 的臂 {tot("arms_pos_over_65535")} 条（SPEC 5.4 允许位置表的前提）；单个 L 形超过 POOL_ADDR 的 {tot("shapes_over_pool")} 个；宽度 > 16 的超节点 {tot("v_width")} 个。'); A('')
A('**用 7×7 例子逐条核对**（修正后的例子：宽度 2,1,2,2，块 S0 列 {D0,L20,L30}、S1 列 {D1,L21}、S2 列 {U02,U12,D2,L32}、S3 列 {U03,U23,D3}；全局下标）。手算的字段如下，已写进 `test_spec_check.cpp` 并通过：'); A('')
L.extend(table(['APPLY', 'R_s / C_s', '竖臂掩码 / 常驻起点', '竖臂流入起点 / 长度', '横臂掩码', '横臂常驻起点（= 竖臂流入起点）', '横臂流入起点（推出 = 常驻起点 + popcount）/ 长度', '目标位置'],
 [['S0→S2', 'R={3,4,5,6} C={3,4,5,6}', '0b11 / 0', '0 / 4', '0b11', '0', '2 = 0 + 2 / 2', '竖 [0,1,2,3]（一段 (0,4)）；横 [0,1]（一段 (0,2)）'],
  ['S0→S3', '同上', '0b11 / 2', '2 / 2', '0b11', '2', '4 = 2 + 2 / **0（无流）**', '竖 [0,1]（一段 (0,2)）'],
  ['S1→S2', 'R=C={3,4}', '0b11 / 0', '0 / 2', '0b11', '0', '2 = 0 + 2 / **0（无流）**', '竖 [0,1]'],
  ['S2→S3', 'R=C={5,6}', '0b11 / 0', '0 / 2', '0b11', '0', '2 = 0 + 2 / **0（无流）**', '竖 [0,1]']]))
A(''); A('核对结果：(1) 推出的字段都等于实际值；(2) 4 个 APPLY 里 3 个的横臂常驻矩阵非零但流为空——这就是问题 11 的规则缺口；(3) S0→S2 的竖臂对应设计文档里的行段 (2,0,4)（旧写法带源起点 2），SPEC 5.4 的段字只存 (目标起点 0, 长度 4)，源因连续不存；(4) SPEC 5.4 的载荷：5 条臂各一个段字 = 20 字节，位置表 24 字节，全部选段。'); A('')
A('**局限：** 上面是 HiSLU 原样结构，**没有做 BTF 小块打包**。打包后 R、C 变成各成员块的并集、掩码里出现零行，这些断言在第 2 步规划器里要对打包后的结构重新跑一遍。'); A('')
A('---'); A('')
A('## 四、补充测量（确定量，宽度 16，BTF + 稠密最后 c=10 + ND）'); A('')
A('每个矩阵的 FACT 字节（SPEC 3.2 对齐前后）、SPEC 5.4 的描述符载荷、按地址计的活跃集峰值、APPLY 数。载荷不含组头、子头、LOAD/STORE 指令（格式未定）。'); A('')
body = []
for m in order:
    r = sc.get(m)
    if not r: continue
    v4 = int(r['fact_bytes_packed']); fa = int(r['fact_bytes_aligned']); e = d00.get(m)
    ratio = (int(r['desc_best_bytes']) / int(e['encE'])) if e and int(e['encE']) else 0
    pk = int(r['peak_addr_with_transient']); pool = int(r['pool_addr'])
    body.append([m + (' †' if tier[m] == 'cpu-only' else ''), gi(r['supernodes']), gi(r['groups']), gi(r['pairs']), gi(r['arms_v']) + ' / ' + gi(r['arms_h']), gi(r['arms_empty_stream']),
                 f'{v4 / GIB:.3f}', f'{fa / GIB:.3f}', f'{fa / v4:.2f}', f'{int(r["desc_best_bytes"]) / GIB:.3f}', f'{ratio:.2f}', gi(pk), '**否**' if pk > pool else '是'])
L.extend(table(['矩阵', '超节点数（FACTOR 数，未打包）', 'APPLY_GROUP 数', '目标子头数（= APPLY 对数）', '竖臂 / 横臂数', '空流臂数', 'FACT V_row×4 (GiB)', 'FACT 对齐后 (GiB)', '对齐膨胀', '描述符载荷 SPEC 5.4 (GiB)', '载荷 / 00d 的 E', '按地址计活跃集峰值（含瞬时）', '≤ POOL_ADDR 327,680'], body))
A(''); A('† = 超出 8 GB 规格、仅 CPU 统计的 4 个矩阵（cage13 无数据）。活跃集峰值定义：被更新过的 owner 驻留于 [第一次被更新, 自己的分解步]，再加上该步被分解的从未被更新的 L 形（"含瞬时"）；这是**下限**，规划器的预取会更高。'); A('')
A('---'); A('')
A('## 五、第 4 项：Route 3 黄金里的 FTZ/DAZ 与舍入仿真代码'); A('')
A('以下是我读 FLUME 工作树（只读）的结果，**使用前要再核对原文件**（你之前的要求）。路径前缀 `X` = `/data/home/xuxin/block_lu-route3-x-influence`。'); A('')
A('**位置：**')
A('- `X/tools/packing_numeric_reference.cpp:14-35`：独立的"HW-FTZ"数值参考。`flush()`（`:20-23`）：非有限值**抛异常**；指数域为 0（零或次正规数）一律变成**保留符号的零**（sign-preserving DAZ/FTZ）。`initialize_fp()`（`:28-31`）把舍入置为就近偶数。`add/sub/mul/divide`（`:32-35`）：操作数先 `flush`，用主机 `volatile float` 做一次运算（`volatile` 防止编译器合并成 FMA），结果再 `flush`。`:458` 的输出元数据写着 "rounding: nearest_even; subnormal: sign_preserving_daz_ftz"。')
A('- `X/tools/product_a_core_golden_v1.cpp:4` 注明：这个独立参考只做**交叉检查**，浮点的权威是核心 C++ 模型（`route3_core_hls_v8`）本身；`:84` 与 `product_a_record_golden_v1/2/3.cpp`（`:67`/`:59`/`:68`）设置主机 `MXCSR` 的 FTZ|DAZ（`_mm_setcsr(_mm_getcsr()|0x8040u)`）。`X/docs/route3/CONTRACT_A_PE_CORES_20261025.md:180` 写明"浮点口径以核心 C++ 模型本身为准，不用宿主的原生浮点"。')
A('- 官方位精确 C 模型的校准：`X/tools/route3_fp_ip_cmodel_calibration_v1.py` 用 Xilinx Floating-Point v7.1 的位精确 C 模型（`floating_point_v7_1_bitacc_cmodel.h`，函数 `xip_fpo_add_flt` 等）生成 28,672 个向量（含 0、次正规数 `0x00000001`、`0x007fffff`、最大值、inf、NaN 的两两组合边界），与 fadd/fsub/fmul/fdiv/fcmp 的 IP RTL 逐位比较，状态 `PASS_OFFICIAL_IP_CMODEL_CALIBRATION_NOT_DUT_QUALIFICATION`（`X/results/x_influence_gate_20261021/mainline_fp_ip_cmodel_calibration_20261029_v1/STATE.json`）。这个 C 模型头文件在本机：`/data/home/xuxin/Xilinx/Vitis_HLS/2022.2/include/floating_point_v7_1_bitacc_cmodel.h`。')
A('')
A('**能否原样复用：**')
A('- **浮点原语（`flush` + 四个运算，共 20 来行）可以原样搬过来**，但要改一处：它遇到非有限值抛异常，而 SPEC 4.3 要求"非有限值置错误标志"并继续，所以黄金里要把异常换成标志位。')
A('- **但我没有在文件里看到 `packing_numeric_reference` 与官方位精确 C 模型逐位一致的证据**：校准比较的是"官方 C 模型 vs IP RTL"，而 `packing_numeric_reference` 是与核心 C++ 模型交叉检查。所以**不建议直接当作"与 Xilinx IP 一致"的依据**。建议在第 3 步把这四个原语和官方 C 模型放在**同一份 28,672 向量的语料**上逐位比较（语料生成代码在校准工具里，可以复用），通过后再采用。这是第 3 步的一项验收，不是现在要回答的问题。')
A('- 次正规数的行为（DAZ/FTZ 是否保留符号、inf/NaN 的结果位）只有在这个比较里才能最终确定。')
A(''); A('---'); A('')
A('## 六、第 5 项：基线对比表的残差定义'); A('')
A('**表格本身没有写定义**：`15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx` 只有列"最大后向残差"（PanguLU、GLU 各一列，`AY2`、`BF2`）和说明 A27（"CPU 各配置均通过 1e-8 残差校验；PanguLU、GLU3.0 为 FP32，残差多数未达 1e-8"）、A29（"每次正式分解后残差 ≤ 1e-8"）、`AZ17`（"指定残差通过（零 RHS）"，含义我没弄清）。')
A('')
A('定义在 FLUME 主线的 CPU 计时程序里：`/data/home/xuxin/block_lu-route3-host-e/tools/paper_suite_16t_timer.cpp`（第 1 行注明"基于归档的 paper-suite 计时程序，数值 API、默认值和残差**未改**"）：')
A('- 右端项（第 37 行）：`b[r] = Σ_k A[r][k]`，即 **b = A·1**（精确解为全 1 向量）。')
A('- 残差（第 38 行 `backward`）：先检查解 x 全部有限（否则返回 ∞）；然后 **‖Ax − b‖∞ / (‖A‖∞ · ‖x‖∞ + ‖b‖∞)**，其中 ‖A‖∞ = 最大行绝对值和，‖·‖∞ 对向量取最大绝对值；A 是**原矩阵**（未缩放、未置换）。')
A('- 通过条件（第 99 行）：残差有限且 ≤ **1e-8**，否则状态记为 `residual_failed`；JSON 里的字段叫 `backward_error_inf`（第 104 行）。')
A('')
A('**不确定的一点：** xlsx 里的 CPU 数据来自"CPU_ThinkStation 重测批次 phaseb_resume_20261113… 与 recovery7_run_20261113…"，我没有找到把这些批次与上面这个程序直接联系起来的文件，只是该程序的注释说沿用归档的 paper-suite 残差。请你确认基线表的残差就是这个定义（原矩阵、b = A·1、∞ 范数的相对后向误差、1e-8）。如果是，第 3 步的 FP64 精化后残差就按它计算（精化用 FP64 的原矩阵 A 和 FP32 因子，最后用这个公式评价）。')
A(''); A('---'); A('')
A('## 七、需要你答复的问题汇总'); A('')
for k, (title, body, q) in enumerate(items, 1):
    A(f'{k}. **{title}** — {q}')
A('')
A('另：本次发现并处理了两件事，需要你知道：')
A('- **仓库里误提交了原始输出。** `.gitignore` 只忽略了 `results/stats/`，之后的 `results/stats00b|00c|00d|statsM1` 被 `git add -A` 提交了（2136 个文件，`.git` 约 715 MB）。已在 `a0b77e6` 停止跟踪并忽略整个 `results/`，但**历史里仍有这些对象**。清理历史会改变我之前汇报过的全部提交号；我没有动。是否清理由你决定（我会先做备份 bundle）。之前汇报里"原始输出（不进 git）"的说法对这几个目录是错的。')
A('- **`paper_suite` 目录在 17:19 被清理**（`EXPANDED_STAGING_REMOVED_20261127.json`），我的 23 个矩阵符号链接和 SuiteSparse 5.10.1 的库路径随之失效。矩阵已改链到 `/data/home/xuxin/block_lu/data/paper_suite/matrices/` 下 SHA256 完全相同的副本（23/23 一致）；SuiteSparse 的 6 个小文件已从原始归档 `…paper_suite_134_16t_20261104.tar.zst`（只读）抽取、哈希与此前记录逐个相同，复制进 `third_party/suitesparse/`（164 KB），不再依赖外部目录。')
open(f'{root}/docs/M-1_STEP1_REPORT.md', 'w', encoding='utf-8').write('\n'.join(L) + '\n')
print('wrote docs/M-1_STEP1_REPORT.md', len(L), 'lines')
