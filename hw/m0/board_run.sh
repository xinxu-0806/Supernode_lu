#!/usr/bin/env bash
# board_run.sh XCLBIN [matrix ...]: M0 on the U280 (TASK_M0 7; run only with the user's approval and in the time window the user gives).
# Orders per matrix (ORDERS, default "naive lvl ls"; ls = list schedule, plans from the m0-opt1 planner: same ISA, encoders and static check as master, DECISIONS 2026-12-06).
# Order: Pd, add20 first (every instruction stream; stop unless bit-identical), then the other baselines whose plans fit the pool (294,912).
# Per matrix and order: host_m0 (one BO on fact_rd / fact_wr, golden in-process, 2 invocations; prints the LOG performance block and heartbeats; on a hang it
# prints the heartbeat ring and stops: no reset), then snlu_golden --image (board image vs golden, FP64 refinement residual). Stops at the first failure.
# Output: $OUT/<matrix>_<order>/ (host.log, fact_board.bin, log_board.bin, golden_report.txt) and $OUT/summary.tsv. Kernel clock: xbutil examine before the runs.
set -u
cd "$(dirname "$0")"; ROOT=$(cd ../.. && pwd); B=$ROOT/build_b; MAT=/data/home/xuxin/supernode_lu/matrices; PLANS=${PLANS:-/data/home/xuxin/supernode_lu/m0_plans}
X=${1:?xclbin}; shift; DEV=${DEV:-0000:17:00.1}; DEADLINE=${DEADLINE:-0}   # DEADLINE: epoch seconds; past it, stop after the current matrix (both orders)
 MS=${*:-Pd add20 ACTIVSg2000 sherman3 poli4 onetone2 flowmeter5 pesa tuma2 mult_dcop_03 rajat26 thermomech_dK mc2depi}
T=$(TZ=Asia/Shanghai date +%Y%m%d_%H%M); OUT=${OUT:-/data/home/xuxin/supernode_lu/board_m0_$T}; mkdir -p $OUT
say() { echo "[$(TZ=Asia/Shanghai date +%H:%M:%S)] $*" | tee -a $OUT/board.log; }
say "xclbin $X sha256 $(sha256sum $X | cut -d' ' -f1)"; /opt/xilinx/xrt/bin/xbutil examine -d $DEV -r platform > $OUT/xbutil_platform.txt 2>&1; grep -iE "clock|MHz" $OUT/xbutil_platform.txt | head -8 | tee -a $OUT/board.log
# thermal / electrical record (user's board conditions 2026-12-06): before the runs and before / after every matrix and order; FPGA >= 85 C or a power warning -> stop
thermo() { local f=$OUT/thermal_$1.txt; /opt/xilinx/xrt/bin/xbutil examine -d $DEV -r thermal electrical > $f 2>&1
  local t=$(awk -F: '/^ *FPGA  /{gsub(/[^0-9]/,"",$2); print $2}' $f) p=$(awk -F: '/^ *Power  /{gsub(/ /,"",$2); print $2}' $f) pw=$(awk -F: '/Power Warning/{gsub(/ /,"",$2); print $2}' $f)
  say "thermal $1: FPGA ${t:-?} C, power ${p:-?}, warning ${pw:-?}"
  if [ -z "$t" ] || [ "$t" -ge 85 ] || [ "$pw" != false ]; then say "thermal limit / power warning / unreadable at $1 -> STOP (no reset)"; exit 3; fi; }
thermo start
printf "matrix\torder\tresult\ttotal_cycles\twall_us_run0\twall_us_run1\tres_final\tboard_equal_golden\n" > $OUT/summary.tsv
for m in $MS; do for o in ${ORDERS:-naive lvl ls}; do
  d=$PLANS/board_${m}_$o; [ -f $d/memq.bin ] || { say "no plan $d (board_plans.sh)"; exit 2; }
  r=$OUT/${m}_$o; mkdir -p $r; thermo ${m}_${o}_before; say "$m $o: host_m0"
  ./host_m0 --xclbin $X --plan $d --device $DEV --out $r --runs 2 > $r/host.log 2>&1; rc=$?
  tc=$(grep -m1 "^PERF magic" $r/host.log | grep -oE "total_cycles=[0-9]+" | cut -d= -f2); w=$(grep -oE "run [01]: [0-9.]+ us" $r/host.log | awk '{print $3}' | tr '\n' '\t')
  if [ $rc != 0 ]; then say "$m $o: host_m0 rc=$rc -> STOP (no reset; see $r/host.log, heartbeats)"; /opt/xilinx/xrt/bin/xbutil examine -d $DEV -r thermal electrical > $OUT/thermal_${m}_${o}_fail.txt 2>&1; tail -5 $r/host.log | tee -a $OUT/board.log; printf "%s\t%s\tFAIL rc=%s\t%s\t%s\t\t\n" $m $o $rc "${tc:-}" "$w" >> $OUT/summary.tsv; exit 1; fi
  cp $d/structure.bin $d/precond.bin $r/ 2>/dev/null; $B/snlu_golden --dir $d --mtx $MAT/$m.mtx --name $m --no-substitution --image $r/fact_board.bin > $r/golden.log 2>&1; grc=$?; cp $d/golden_report.txt $r/ 2>/dev/null
  res=$(grep -oE "b_inv_res_final=[^ ]+" $d/golden_report.txt | cut -d= -f2); eq=$(grep -oE "b_inv_board_equal_golden=[01]" $d/golden_report.txt | cut -d= -f2)
  printf "%s\t%s\tPASS\t%s\t%s%s\t%s\n" $m $o "$tc" "$w" "$res" "$eq" >> $OUT/summary.tsv; say "$m $o: PASS cycles $tc wall $w residual $res equal $eq (snlu_golden rc=$grc)"
  thermo ${m}_${o}_after
  if [ "$grc" != 0 ]; then   # known static-pivoting failures (DECISIONS item 5: tuma2): residual reported, not a stop, only when the board image equals the golden
    if [ "$eq" = 1 ] && echo " ${KNOWN_FAIL:-tuma2} " | grep -q " $m "; then say "$m $o: known static-pivoting failure (board image equal to the golden): residual $res reported, continue"
    else say "$m $o: residual / image check failed -> STOP"; exit 1; fi; fi
done
  if [ $m = add20 ]; then /opt/xilinx/xrt/bin/xbutil examine -d $DEV -r platform dynamic-regions > $OUT/xbutil_after_add20.txt 2>&1; fi   # clocks while our xclbin is loaded
  if [ "$DEADLINE" != 0 ] && [ $(date +%s) -ge $DEADLINE ]; then say "time window over after $m: stop"; break; fi
done; /opt/xilinx/xrt/bin/xbutil examine -d $DEV -r dynamic-regions > $OUT/xbutil_end.txt 2>&1; say "done: $OUT/summary.tsv; loaded xclbin: $(grep -A1 'Xclbin UUID' $OUT/xbutil_end.txt | tail -1)"
