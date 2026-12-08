#!/usr/bin/env bash
# l4.sh [matrix ...]: M0 level 4 (TASK_M0 4): real matrices in software simulation, naive order and blocked level order (--order 2), fact_rd / fact_wr as two copies and on one
# buffer (--fact-shared), each bit-identical to the golden (FACT image, zero-pivot records, LOG counters incl. non-finite); one run per order with random stalls.
# Plans are built in $PLANS/l4_<matrix>_{naive,lvl}. Output: one line per run, exit 1 on any failure. Default matrices: add20 ACTIVSg2000 sherman3 Pd poli4 onetone2.
set -u
cd "$(dirname "$0")"; ROOT=$(cd ../.. && pwd); B=$ROOT/build_b; MAT=/data/home/xuxin/supernode_lu/matrices
PLANS=${PLANS:-/data/home/xuxin/supernode_lu/m0_plans}; mkdir -p $PLANS
MS=${*:-add20 ACTIVSg2000 sherman3 Pd poli4 onetone2}; fail=0
for m in $MS; do
  for o in naive lvl; do
    d=$PLANS/l4_${m}_$o; a="--order 0"; [ $o = lvl ] && a="--order 2"
    [ -f $d/memq.bin ] || { rm -rf $d; $B/snlu_plan --mtx $MAT/$m.mtx --name $m --out $d $a > $d.plan.log 2>&1 || { echo "L4 $m $o: plan FAILED (see $d.plan.log)"; fail=1; continue; }; }
    chk=$($B/snlu_check $d | head -1 | grep -o "static check ok\|STATIC CHECK FAILED")
    for mode in "" --fact-shared "--stall 1:2048"; do
      t0=$(date +%s); out=$(timeout 7200 ./csim_m0 $d $mode 2>&1); rc=$?; lo=$(echo "$out" | grep -c leftover)
      printf "L4 %-12s %-6s %-16s rc=%d leftovers=%d %3ds  %s | %s\n" $m $o "${mode:-two-copies}" $rc $lo $(( $(date +%s) - t0 )) "$chk" "$(echo "$out" | grep -E 'm0 csim|counter audit|static check FAILED' | head -1 | cut -c1-200)"
      [ $rc -eq 0 ] && [ $lo -eq 0 ] || fail=1
    done
  done
done
echo "l4: $([ $fail -eq 0 ] && echo ALL PASSED || echo FAILURES)"; exit $fail
