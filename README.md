# Supernode_lu

Supernodal right-looking sparse LU on a Xilinx U280 (TAPA HLS). Snapshot of the M0 development line (single cluster, branch `m0-opt1` of the private working repository).

- `hw/m0/` — M0 kernel (`m0.cpp`), test bench, host, build / link / board scripts
- `hw/hbm_bench/`, `hw/raw_bench/` — HBM microbenchmarks
- `tools/planner/` — planner (instruction streams), static check; `tools/golden/` — FP32 golden model; `tools/cyclemodel/` — cycle model; `tools/stats/` — matrix statistics
- `scripts/` — experiment drivers and report generators

Not included: `third_party/` (HiSLU, METIS, SuiteSparse subset; `CMakeLists.txt` expects them under `third_party/`), documentation, and measurement logs.
