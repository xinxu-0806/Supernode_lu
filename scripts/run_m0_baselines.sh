#!/usr/bin/env bash
# run_m0_baselines.sh [jobs]: the 15 baseline matrices with the cycle model calibrated against the M0 RTL (tools/cyclemodel/m0_kernel.cfg, docs/M0_STOP_C_REPORT.md),
# naive order (--orders 0) and blocked level order (--orders 2), no interleave window, L_rmw = L_exec + L_pool = 37 (the CP latency measured in cosim: 36-40).
# Output: $OUT/<matrix>.txt (snlu_explore blocks), $OUT.log. Same method as experiment K (scripts/make_expK_report.py).
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); J=${1:-4}; OUT=${OUT:-/data/home/xuxin/supernode_lu/m0cal_base}; MAT=/data/home/xuxin/supernode_lu/matrices; CFG=${CFG:-$ROOT/tools/cyclemodel/m0_kernel.cfg}
mkdir -p $OUT
run() { n=$1; ( ulimit -v 31457280; rm -f $OUT/$n.txt; timeout 7200 $ROOT/build_b/snlu_explore --mtx $MAT/$n.mtx --name $n --out $OUT/$n.txt --alphas 1 --policies next --rings 8 --orders ${ORDERS:-0,2,4} --windows 0 --interleave-lat 37 --cfg $CFG > $OUT/$n.log 2>&1; echo "$n rc=$?" ); }
export -f run; export OUT MAT CFG ROOT
printf "%s\n" mc2depi ecology1 crashbasis thermomech_dK onetone2 rajat26 add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 | xargs -P $J -I{} bash -c 'run {}' > $OUT.log 2>&1
echo "done: $OUT.log"
