# HBM 微基准测量计划（TASK_M-1 第 6 步，待用户批准后才上板）

## 构建结果 v2（2026-11-30，新内核：按端口写掩码 + 读写同时测点；未上板）

| xclbin | 路径 | SHA256 | 生成 | 时序（250 MHz） |
|---|---|---|---|---|
| 本地 | `hw/hbm_bench/build_local/hbm_bench_local.xclbin` | `4364d6a538e5c9ff05623146eabf08871293fc9708cbdbf041a40f76892ee2e0` | 11-30 05:41 CST | WNS +0.016 ns，TNS 0，全部满足 |
| 全局 | `hw/hbm_bench/build_global/hbm_bench_global.xclbin` | `92477ee14b423a7754a5f675bd5abbe9746a6b13ff704735c25b9306d1c229f4` | 11-30 07:51 CST | WNS +0.016 ns，TNS 0，全部满足 |

- 两者都由 `hbm_bench.xo`（SHA256 `bdebdb2862f641c4c60d5a080633a130a7f1566adb38964f7ee1e6d5624bbefd`，11-29 10:08 CST 导出，源码 `hbm_bench.cpp` 提交 2532b07 后未改）link；内核参数含 `write_mask`。全局版本的接入点仍是 hmss_0/S01–S08。
- cosim（同一源码，小配置：4 KB 突发、在途 4、端口 0，读写都核对数据）：`docs/hbm_bench_cosim_pass_20261129.log` 第 1250 行 `INFO: [COSIM 212-316] Starting C post checking ...`、第 1636 行 `TB PASSED`、第 1637 行 `INFO: [COSIM 212-1000] *** C/RTL co-simulation finished: PASS ***`。
- 旧内核的两个 xclbin 移到 `build_local_v1_oldkernel/`、`build_global_v1_oldkernel/`，不再使用。

## 构建结果 v1（2026-11-29，旧内核，已作废）

| xclbin | 路径 | 连接 | link | 时序（250 MHz） |
|---|---|---|---|---|
| 本地 | `hw/hbm_bench/build_local/hbm_bench_local.xclbin` | p_i → HBM[4i]（每个端口一个伪通道，每个小交换一个） | rc = 0，0 错误 | WNS +0.016 ns，全部满足 |
| 全局 | `hw/hbm_bench/build_global/hbm_bench_global.xclbin` | p0..p7 → HBM[0:31]；接入点 hmss_0/S01..S08（`automation_summary.txt`） | rc = 0，0 错误 | WNS +0.014 ns，全部满足 |

内核：Vitis HLS `hls::burst_maxi`，8 个 512 位 AXI 主端口（num_outstanding = 64，最大突发 64 拍 = 4 KB），运行时选读/写、突发长度、在途数、请求数、端口掩码。C 仿真通过（读 XOR 校验、写数据回读）。主机：`hbm_bench_host`（XRT native），每个测点跑 3 次取最短时间，带宽 = 字节 / (时间 − 空跑时间)。

## 要运行的配置

| 次序 | 命令 | 内容 |
|---|---|---|
| 1 | `hbm_bench_host --xclbin build_local/hbm_bench_local.xclbin --placement local --out results_local.csv` | 本地伪通道：读、写 × 突发 64 B / 256 B / 1 KB / 4 KB / 64 KB（= 16 个 4 KB 请求）× 在途 1 / 4 / 16 / 64 × 端口 1 / 2 / 4 / 8 = 160 个测点；首拍延迟（单拍请求、在途 1，读和写各 20 万次） |
| 2 | `hbm_bench_host --xclbin build_global/hbm_bench_global.xclbin --placement near --bo-test --out results_near.csv` | 全局连接、缓冲区在接入点自己的伪通道（同上 160 个测点 + 延迟）；**7.5 GiB 单个 BO 在 HBM[0:31] 上能否分配**（分配、每 256 MB 写一个字节、同步 4 KB） |
| 3 | `hbm_bench_host --xclbin build_global/hbm_bench_global.xclbin --placement far --out results_far.csv` | 全局连接、缓冲区在接入点 + 16 个伪通道之外（经交换网络），同上 |

## 补充测点（用户 2026-11-29、2026-11-30）

- 读写同时：端口 0 读、端口 1 写，4 KB 突发，在途 16（同一次内核运行）。
- 空内核（nreq = 0，立即返回）的启动往返时间：重复 100 次，报中位数和 P99。
- 每个测点重复 3 次报中位数；64 B、256 B 的结果在 CSV 的 note 列标为 "sync-loop lower bound"（同步循环下限）；运行后记录 `xbutil examine -d 0000:17:00.1 -r platform` 显示的实际内核时钟（在持有 BO 的进程退出之后，由运行脚本调用，不在主机程序里 fork）。

## 预计时长

每个测点每端口 256 MB（单拍请求的测点至少 1024 个请求）；最慢的是 64 B、在途 1：约 400 万请求 × 约 0.5 µs ≈ 2 s × 3 次。估算：每次运行 3–6 分钟（含 8 × 64 MB 缓冲区初始化），加载 xclbin 两次；**总计约 20–30 分钟**。7.5 GiB BO 测试需要主机内存约 7.5 GB（当前可用约 100 GB）。

## 上板步骤与约束

- 需要用户批准的动作：**加载（program）两个 xclbin**（`xrt::device::load_xclbin`）、运行内核。不做 `xbutil reset`。
- 机器上只有一块 U280（`0000:17:00.1`，`xilinx_u280_gen3x16_xdma_base_1`）。运行前用 `xbutil examine -d 0000:17:00.1` 确认当前没有别的进程在用板卡（同一台机器上有其他用户的 Vitis 构建在跑）；有人在用就停下报告。
- 持有 BO 的进程不 fork；结果只写本仓库 `hw/hbm_bench/results_*.csv`。
- 失败（超时、加载失败、DMA 错误）即停，不重试、不 reset，报告现象。

## 已知限制（结果解读时注明）

- 请求发出和取数在同一个循环里：每完成一个突发才补发一个请求。64 B 突发时内核循环本身可能限制每端口吞吐（每请求约 2 次循环迭代），这一点与 SPEC 第 6 节 MemEngine 的 async_mmap（地址、数据通道分离）不同；4 KB 突发下可忽略。
- AXI 单次突发最大 4 KB，"64 KB 突发"是 16 个连续 4 KB 请求。
- 时间由主机测（含内核启动开销，已减去空跑），不是内核内部计数器。
