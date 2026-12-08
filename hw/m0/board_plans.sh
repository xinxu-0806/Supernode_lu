#!/usr/bin/env bash
# board_plans.sh [matrix ...]: planner output for board_run.sh (naive, blocked level and list schedule order (ORDERS, default all three), pool 294,912 = the kernel's), with the static check
set -u
cd "$(dirname "$0")"; ROOT=$(cd ../.. && pwd); B=$ROOT/build_b; MAT=/data/home/xuxin/supernode_lu/matrices; PLANS=${PLANS:-/data/home/xuxin/supernode_lu/m0_plans}
MS=${*:-Pd add20 ACTIVSg2000 sherman3 poli4 onetone2 flowmeter5 pesa tuma2 mult_dcop_03 rajat26 thermomech_dK mc2depi}
for m in $MS; do for o in ${ORDERS:-naive lvl ls}; do
  d=$PLANS/board_${m}_$o; a="--order 0"; [ $o = lvl ] && a="--order 2"; [ $o = ls ] && a="--order 4 --store-lead 128"
  [ -f $d/memq.bin ] || { rm -rf $d; ( ulimit -v 62914560; $B/snlu_plan --mtx $MAT/$m.mtx --name $m --out $d $a > $d.plan.log 2>&1 ) || { echo "$m $o: plan FAILED"; continue; }; }
  echo "$m $o: $(grep -E '^(pool_allocation|peak_fits_pool)=' $d/plan_report.txt | tr '\n' ' ') $($B/snlu_check $d | head -1 | grep -o 'static check ok\|STATIC CHECK FAILED') $(du -sh $d/fact.bin | cut -f1)"
done; done
