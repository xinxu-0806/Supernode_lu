# raw_bench：HBM 写后可见性微基准（SPEC_M1 第 5.1 节）

测的问题：一个 AXI 端口（A）写入并收到写响应之后，另一个端口（B，可以在另一个 HBM 交换机组）立刻读同一地址，能不能读到新值。M1 用"STORE 写回 + ST 计数 + 别的簇 LOAD"做簇间发布，依赖这一点。

## 构建（已完成，2026-12-08，未上板）

- 内核 `raw_bench.cpp`（Vitis HLS，hls::burst_maxi）：res + p0..p7 九个 m_axi，全部挂 HBM[0:31]（`raw_bench.cfg`）。csim、cosim 通过（`hls.log`）。
- link：250 MHz，`build/raw_bench.xclbin`，布线后 WNS +0.012 ns、WHS +0.006 ns，0 个失败端点（`build/_x/reports/link/imp/impl_1_hw_bb_locked_timing_summary_routed.rpt`）。
- 实际连接（`build/_x/link/int/automation_summary.txt`）：res → hmss_0/S01，p0..p7 → S02..S09。按 hbm_bench 的连接核对（S01 → SAXI_08，S02..S09 → SAXI_12..19），p0（A）与 p1..p3 在同一个交换机组（SAXI_12–15），p4..p7 在另一组（SAXI_16–19）。
- 主机 `raw_bench_host`（`host.cpp`，XRT 原生 API）。

## 测什么

- mode 0（正例）：A 写一个 beat → 等写响应 → 空 gap 拍（0,1,2,4,8,16,64,256）→ B 读同一地址并比较。扫 B ∈ {p1 同组, p4..p7 异组}、步长 {1, 64, 4097} beat、BO 所在伪通道 {A 的, B 的, 远的}，每点 10 万次；另有跨伪通道（1 GiB BO、步长 256 MiB + 64 B）。
- mode 1（负例，竞争）：B 的读不等 A 的写响应——应当有时读到旧值，证明测试能发现问题。
- mode 2（检测器自检）：B 先读完再让 A 写——每次都必须是旧值。
- 判据：mode 0 的不一致数必须为 0（主机返回码 0）；负例的不一致只报告、不判失败。

## 上板（需要用户批准，计划与 link8 同一次申请）

```
cd hw/raw_bench && ./run_board.sh        # 加载 → 确认 Mig Calibrated → --quick → 全量；第一处失败即停，不 reset
```

- 输出 `results_<时间>/`：`raw_quick.csv`、`raw_full.csv`、每步的主机日志和 `xbutil examine` 记录。全量约 5 分钟以内。
- 期望：mode 0 全部 0 不一致；mode 1 有不一致（若全为 0，说明负例没有制造出竞争，结论要打折扣）；mode 2 全部不一致。
- 若 mode 0 出现不一致：按出错的 gap 给出需要的额外延迟，规格第 5.1 节按"PubHub 延后转发"处理。
