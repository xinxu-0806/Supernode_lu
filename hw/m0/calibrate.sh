#!/usr/bin/env bash
# calibrate.sh [-c CFG] [matrix ...]: first calibration of the cycle model against the RTL (TASK_M0 stop point C). For each matrix (default Pd add20) and each order (naive, blocked level):
# RTL cosim (TAPA fast cosim + xsim) of the plan in $PLANS/l4_<matrix>_<order> with tb_m0 --perf (performance block of the LOG), the cycle model (snlu_cycles, config CFG, default
# tools/cyclemodel/cyclemodel.cfg) on the same streams, and calib_compare.py. The cosims run in parallel. Output: calib_<matrix>_<order>_<time>.log (cosim) and .cmp (table).
# Needs build/m0.xo of the kernel to calibrate against (build.sh synth). Software simulation times are not used: only RTL cycle counts.
set -u
cd "$(dirname "$0")"; ROOT=$(cd ../.. && pwd); B=$ROOT/build_b; CFG=$ROOT/tools/cyclemodel/cyclemodel.cfg
[ "${1:-}" = -c ] && { CFG=$2; shift 2; }
PLANS=${PLANS:-/data/home/xuxin/supernode_lu/m0_plans}; MS=${*:-Pd add20}; T=$(TZ=Asia/Shanghai date +%Y%m%d_%H%M)
export FRT_COSIM_TIMEOUT_SECONDS=${FRT_COSIM_TIMEOUT_SECONDS:-14400}
for m in $MS; do for o in naive lvl; do
  d=$PLANS/l4_${m}_$o; [ -f $d/memq.bin ] || { echo "no plan $d (run l4.sh $m)"; exit 2; }
  ./build.sh cosim $d --perf > calib_${m}_${o}_$T.log 2>&1 &
done; done; wait
for m in $MS; do for o in naive lvl; do
  d=$PLANS/l4_${m}_$o; $B/snlu_cycles --dir $d --cfg $CFG > /dev/null 2>&1
  { echo "== $m $o: $(grep -E 'M0 CSIM (PASSED|FAILED)' calib_${m}_${o}_$T.log | tail -1)"; CALIB_CFG=$CFG ./calib_compare.py calib_${m}_${o}_$T.log $d/cycle_report.txt; } | tee calib_${m}_${o}_$T.cmp
done; done
