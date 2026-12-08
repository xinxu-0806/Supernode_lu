#!/usr/bin/env bash
# regress.sh [csim|cosim|stress|mutants]: M0 level tests L1-L3 (TASK_M0 4). csim: every case twice, fact_rd / fact_wr as two copies (as in cosim) and on one buffer
# (--fact-shared, as the board host), some with random stalls (--stall SEED:DEN); every run starts with the planner's static check of its streams; cosim: the
# small examples only; stress: random stalls, 4 in parallel x fixed seeds (add20 with / without the source buffer, blocked level order); mutants: each planted
# "counter event too early" bug (LD, ST, SR, DG, CP) must make a stalled run fail (counter audit, docs/TOOLCHAIN_NOTES.md 13). Plans are (re)built in $PLANS when missing. Output: one line per case; exit 1 on any failure.
set -u
cd "$(dirname "$0")"; ROOT=$(cd ../.. && pwd); B=$ROOT/build_b; MAT=/data/home/xuxin/supernode_lu/matrices
PLANS=${PLANS:-/data/home/xuxin/supernode_lu/m0_plans}; mkdir -p $PLANS
plan() { [ -f $PLANS/$1/memq.bin ] || $B/snlu_plan --mtx $MAT/$2.mtx --name $2 --out $PLANS/$1 --order 0 "${@:3}" > /dev/null 2>&1; }
[ -f $PLANS/ex/ex5x5/memq.bin ] || $B/mk_example_plans $PLANS/ex > /dev/null
[ -f $PLANS/piv/memq.bin ] || python3 make_synth.py piv $PLANS/piv
[ -f $PLANS/pivb/memq.bin ] || python3 make_synth.py pivb $PLANS/pivb
for n in Pd add20 sherman3; do plan a2_$n $n; done
for n in Pd add20 sherman3 poli4; do plan l2_$n $n --test-no-groups; done
plan l2r1_add20 add20 --test-no-groups --ring 1; plan l3_add20_nosb add20 --test-no-srcbuf; plan l3_add20_lvl add20 --order 2
P=$PLANS; X=$P/ex
L1="$P/pivb:--floor-bits=3A000000 $P/pivb:--floor-bits=3A000000:--threshold $P/piv:--level=1 $P/a2_Pd:--level=1 $P/a2_add20:--level=1 $P/a2_sherman3:--level=1"
for c in m:3:F0300005 m:3:12300005 m:4:7FFFFFFF m:0:30200028 m:10:00000001 m:0:30000000; do L1="$L1 $P/piv:--level=1:--corrupt=$c"; done
L2="$X/exbound:--floor-bits=3A000000 $X/exbound:--floor-bits=3A000000:--threshold $X/exbound:--floor-bits=3A000000:--threshold:--stall=3:64 $P/l2_add20:--stall=7:256 $P/l2_Pd:--stall=8:256 $X/exdiag $X/ex5x5_nogrp $P/l2_Pd $P/l2_add20 $P/l2_sherman3 $P/l2_poli4 $P/l2r1_add20:--twice $P/l2_add20:--corrupt=d:4:16100000 $X/ex5x5_nogrp:--fact-poke=0:00000000 $X/exdiag:--fact-poke=4:7f800000 $X/exdiag:--fact-poke=4:7fc00000"
L3="$X/ex5x5 $X/ex7x7 $X/ex7x7_nosb $X/ex7x7_level $X/expack $P/a2_add20 $P/l3_add20_nosb $P/l3_add20_lvl $P/a2_add20:--twice $X/ex5x5:--fact-poke=0:00000000 $X/ex5x5:--fact-poke=0:7f800000 $X/ex5x5:--fact-poke=0:7fc00000 $X/ex7x7:--fact-poke=0:7f800000 $X/ex7x7:--fact-poke=20:ff800000"
L3="$L3 $X/ex7x7:--stall=1:64 $X/ex7x7:--stall=2:64 $X/ex7x7:--stall=3:256 $X/expack:--stall=4:64 $P/l3_add20_nosb:--stall=5:256 $P/a2_add20:--stall=6:256 $P/l3_add20_lvl:--stall=9:256 $X/ex7x7:--corrupt=c:13:10280000 $X/ex7x7:--corrupt=c:18:00100001 $X/ex7x7:--corrupt=m:0:F020000A"
fail=0
run() { local lv=$1 spec=$2 mode=$3; local d=${spec%%:*} a=""; [ "$spec" != "$d" ] && a=$(echo "${spec#*:}" | tr ':=' '  ' | sed 's/--corrupt \([mcd]\) \([0-9]*\) /--corrupt \1:\2:/; s/--fact-poke \([0-9]*\) /--fact-poke \1:/; s/--stall \([0-9]*\) \([0-9]*\)/--stall \1:\2/')
  local out; out=$(timeout 3600 ./csim_m0 $d $a $mode 2>&1); local rc=$?
  local leftovers; leftovers=$(echo "$out" | grep -c "leftover")
  printf "%s %-45s %-40s %-14s rc=%d leftovers=%d %s\n" $lv "${d#$PLANS/}" "$a" "${mode:-two-copies}" $rc $leftovers "$(echo "$out" | grep -E 'm0 csim|golden failed' | tail -1 | cut -c1-150)"
  [ $rc -eq 0 ] && [ $leftovers -eq 0 ] || fail=1; }
if [ "${1:-csim}" = stress ]; then   # random stalls: 4 in parallel x SEEDS seeds (fixed 1..SEEDS) x DEN 256 and 2048, add20 with and without the source buffer, blocked level order
  SEEDS=${SEEDS:-12}; T=$(mktemp -d); for d in $P/l3_add20_nosb $P/a2_add20 $P/l3_add20_lvl; do
    for k in 1 2 3 4; do ( n=0; for sd in $(seq $k 4 $SEEDS); do for den in 256 2048; do ./csim_m0 $d --stall $sd:$den > $T/o$k 2>&1; grep -q "M0 CSIM PASSED" $T/o$k || { n=$((n+1)); cp $T/o$k $T/fail_${k}_$sd; }; done; done; echo $n > $T/f$k ) & done; wait
    nf=$(cat $T/f1 $T/f2 $T/f3 $T/f4 | paste -sd+ | bc); echo "stress ${d#$PLANS/}: $nf failures in $((SEEDS * 2)) runs (seeds 1..$SEEDS, DEN 256 and 2048)"; [ "$nf" = 0 ] || fail=1; done; rm -rf $T
elif [ "${1:-csim}" = mutants ]; then   # mutation tests of the counter audit and the stall switch: each planted "event too early" bug must make a run fail
  for m in LD_EARLY ST_EARLY SR_EARLY DG_EARLY CP_NOWAIT CP_TOTAL; do
    ./build.sh csim-mutant $m > /dev/null 2>&1; nd=0; msg=""
    for sd in 1 2 3 4 5 6; do o=$(./csim_m0_mut $P/l3_add20_nosb --stall $sd:256 2>&1); echo "$o" | grep -q "M0 CSIM PASSED" || nd=$((nd+1)); [ -z "$msg" ] && msg=$(echo "$o" | grep "counter audit" | head -1); done
    echo "mutant $m: detected in $nd/6 seeds; first audit message: ${msg:-none}"; [ $nd = 6 ] || fail=1
  done
elif [ "${1:-csim}" = csim ]; then
  # FIFO instances of M0 from the graph TAPA generates (`tapa analyze`, ~4 s): must equal M0_FIFO_EXPECT (DECISIONS 2026-12-07: 111)
  FA=$(mktemp -d); ( TOOLS=/data/home/xuxin/block_lu/.tools; export PATH=$TOOLS/tapa-0.1.20260825/usr/bin:$TOOLS/xilinx-2022.2-shim/bin:$PATH XILINX_HLS=$TOOLS/xilinx-2022.2-shim XILINX_VITIS=$TOOLS/xilinx-2022.2-shim XILINX_VIVADO=$TOOLS/xilinx-2022.2-shim
    cd $FA && tapa -w tapa_work analyze --top M0 --keep-hierarchy -f $OLDPWD/m0.cpp > analyze.log 2>&1 ) && fc=$(python3 -I fifo_count.py $FA/tapa_work/tapa.json --expect ${M0_FIFO_EXPECT:-111}); frc=$?
  echo "FIFO ${fc:-analyze failed} (expected ${M0_FIFO_EXPECT:-111})"; [ "${frc:-1}" = 0 ] || fail=1; rm -rf $FA
  for mode in "" --fact-shared; do
    for s in $L1; do run L1 $s "$mode"; done; for s in $L2; do run L2 $s "$mode"; done; for s in $L3; do run L3 $s "$mode"; done
  done
else   # cosim: in parallel, one log per case (build.sh cosim sets up Vivado)
  export FRT_COSIM_TIMEOUT_SECONDS=${FRT_COSIM_TIMEOUT_SECONDS:-7200}; T=$(TZ=Asia/Shanghai date +%Y%m%d_%H%M)
  cases="L1:piv:$P/piv:--level=1 L1:pivb_zero:$P/pivb:--floor-bits=3A000000 L1:pivb_thr:$P/pivb:--floor-bits=3A000000,--threshold L2:exbound_zero:$X/exbound:--floor-bits=3A000000 L2:exbound_thr:$X/exbound:--floor-bits=3A000000,--threshold L3:ex5x5_inf:$X/ex5x5:--fact-poke=0:7f800000 L2:ex5x5_nogrp:$X/ex5x5_nogrp L2:exdiag:$X/exdiag L3:ex5x5:$X/ex5x5 L3:ex7x7:$X/ex7x7"
  for c in $cases; do IFS=: read lv nm d a <<< "$c"; ./build.sh cosim $d $(echo "$a" | tr '=,' '  ') > cosim_${lv}_${nm}_$T.log 2>&1 & done; wait
  for c in $cases; do IFS=: read lv nm d a <<< "$c"; f=cosim_${lv}_${nm}_$T.log
    printf "%s %-14s %s\n" $lv $nm "$(grep -E 'm0 csim|Check failure|finish failed' $f | tail -1 | cut -c1-200)"; grep -q "M0 CSIM PASSED" $f || fail=1; done
fi
echo "regress: $([ $fail -eq 0 ] && echo ALL PASSED || echo FAILURES)"; exit $fail
