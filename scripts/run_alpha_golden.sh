#!/usr/bin/env bash
# run_alpha_golden.sh ALPHA: golden (zero-pivot mode a, explicit inverse and substitution) on the 5 smallest evaluation matrices with the merge alpha.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); B=${BUILD:-$ROOT/build_b}; A=$1; OUT=/data/home/xuxin/supernode_lu/expF_golden/alpha$A; M=/data/home/xuxin/supernode_lu/matrices
mkdir -p "$OUT"
for n in add20 ACTIVSg2000 sherman3 Pd flowmeter5; do
  d=$OUT/$n; $B/snlu_plan --mtx $M/$n.mtx --name $n --out $d --merge $A > $d.plan.log 2>&1; rp=$?
  $B/snlu_golden --dir $d --mtx $M/$n.mtx --name $n > $d.golden.log 2>&1; rg=$?
  rm -f $d/fact.bin $d/memq.bin $d/compq.bin; echo "$n alpha=$A plan rc=$rp golden rc=$rg"
done
