#!/usr/bin/env bash
# diag_width.sh: RTL cosim of the diagonal unit by width (TASK_M0 stop point C): exw<W> (8 DIAGs of width W) and expk<B> (one packed width-16 supernode of B x B BTF
# blocks); the performance block gives the compute cycles per DIAG and the span of the DIAGQ. Output: diag_width_<time>.txt
set -u
cd "$(dirname "$0")"; P=${PLANS:-/data/home/xuxin/supernode_lu/m0_plans}/ex; T=$(TZ=Asia/Shanghai date +%Y%m%d_%H%M); export FRT_COSIM_TIMEOUT_SECONDS=${FRT_COSIM_TIMEOUT_SECONDS:-7200}
CASES=${CASES:-"exw1 exw2 exw3 exw4 exw6 exw8 exw12 exw16 expk2 expk4"}
for c in $CASES; do ./build.sh cosim $P/$c --perf > dw_${c}_$T.log 2>&1 & done; wait
{ printf "%-7s %-6s %6s %10s %14s %12s %10s\n" case result diags compute cyc_per_diag diag_t_end total
  for c in $CASES; do f=dw_${c}_$T.log; r=$(grep -oE "M0 CSIM (PASSED|FAILED)" $f | tail -1 | cut -d' ' -f3)
    d=$(grep "^PERF diag" $f | grep -oE "diags=[0-9]+" | cut -d= -f2); cc=$(grep "^PERF diag" $f | grep -oE "compute_cycles=[0-9]+" | cut -d= -f2)
    te=$(grep "^PERF diag" $f | grep -oE "t_end=[0-9]+" | cut -d= -f2); tt=$(grep "^PERF magic" $f | grep -oE "total_cycles=[0-9]+" | cut -d= -f2)
    printf "%-7s %-6s %6s %10s %14s %12s %10s\n" $c "${r:-?}" "${d:-?}" "${cc:-?}" "$( [ -n "$d" ] && [ "$d" -gt 0 ] && echo "scale=1; $cc / $d" | bc )" "${te:-?}" "${tt:-?}"; done; } | tee diag_width_$T.txt
