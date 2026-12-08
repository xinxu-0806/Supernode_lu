# tools/stats

构建（在仓库根目录）：

    cmake -S . -B build/cm && cmake --build build/cm -j16
    scripts/run_selftest.sh            # 正例 + 负例（变异）自测
    build/cm/plan_stats --mtx FILE.mtx --out DIR --width 16 [--ordering nd|amd] [--name NAME]

文件：
- `fpga_plan_stats.{h,cpp}`：由 HiSLU `SupernodePlan` 计算统计，输出 `summary.txt`、`supernodes.csv`、`update_shapes.csv`、`regions.csv`、`summary_row.csv`（来源：随任务提供，已扩展）。
- `plan_stats.cpp`：只用 CPU 的驱动，顺序对应 `HiSLU-F942/src/api/reusable_lu.cpp:164-184`。
- `mm_reader.{h,cpp}`：Matrix Market 读取器（对称展开、pattern 填 1.0、complex 跳过、显式零保留、重复项求和）。
- `test_stats.cpp`：手算期望值的自测（含 DESIGN_v0 第 5 节 7×7 例子）。

新增统计的定义（也写在 `summary.txt` 里）：
- **E** = Σ_s lrows(s)·ucols(s)，即所有块对的 m×n 之和；**V** = 补零后元素总数；**E/V**。
- **未补零 nnz(L+U)** = HiSLU 符号分解 `Symbolic_Matrix::nnz`（对角元只算一次）；**补零比例** = (V − nnz)/V。
- **L 形** = 对角块 + 列面板中 i>s 的块 + 行面板中 j>s 的块；最大 L 形给出元素数、FP32 KiB、超节点号。
- **单簇活跃集峰值**：按超节点编号顺序执行；owner o 在闭区间 [第一个更新它的源, o] 内驻留（没有任何更新时只在 o 一步）；每步取驻留 L 形元素数之和，取最大值。更新 o 的源：L 行 o ≤ 该源最大 U 列，或 U 列 o ≤ 该源最大 L 行。
- **按宽度的计算量分布**：按源超节点宽度分 1、2–3、4–7、8–15、16–31、32+。给两列：`update_MACs`（只算外积更新乘加）和 `all_work`（对角 LU + 面板 + 更新，沿用原文件的 flop 公式，当作乘加当量，不是精确乘加数）。
- **顶层隔板占比**：有 ND 区域（存在有子区域的 region）时，`nd_separators_depth<=1` = region 深度 ≤ 1 且有子区域的隔板；`nd_all_regions_depth<=1(literal)` = 字面按"深度 ≤ 1 的所有区域"（含叶子区域，共享小块 region 0 除外），两个都给。共享小块 region 0（无子区域）永不算 ND 区域。没有 ND 区域时用 `last_1pct` / `last_5pct`（编号最大的 max(1, ⌈p·n_super⌉) 个超节点）。两种基础都输出，`basis=nd|tail` 标明哪个适用。
- **关键路径与平均并行度**：沿用原文件模型（每超节点任务开销 100 拍，64 MAC/拍），`summary_row.csv` 里是 `cp_oh100`、`serial_oh100`、`avg_par_oh100`。**这是模型估算，不是实测。**
- `factors_fit_8GiB` 只比较 FP32 因子元素字节数 ≤ 8 GiB，不含指令流。

注意：
- pattern 矩阵的数值填 1.0，匹配（MC64 式）依赖数值，所以 pattern 矩阵的排序/超节点可能和真实数值不同；`summary_row.csv` 的 `note` 列写 `values=pattern(1.0)`。
- `--ordering amd` = `HISLU_NESTED_LEAF_SIZE=4000000000` + `SNLU_FORCE_AMD=1`；后者来自 `patches/hislu/nested_dissection_force_amd.patch`，CMake 配置时打到生成的副本上，`third_party/hislu` 保持原样。
