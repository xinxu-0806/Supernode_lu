#!/usr/bin/env bash
# run_v02_rerun.sh [jobs]: ISA_v0.2 acceptance against v0.1 (REF = saved v0.1 binaries); same steps as run_v01_rerun.sh. Originally: ISA_v0.1 acceptance on the 29 evaluation matrices (2026-11-30). For each matrix: planner v0 (saved binaries, the reference) and v0.1
# (static check: three-queue abstract execution, ring, pairing); for real-pool plans the golden of both (zero-pivot rule b, explicit inverses) and a
# layout-independent bit comparison of the two factorizations (snlu_cmp) and of the zero-pivot records. Output: $OUT/<name>/{v0,v01}/, $OUT/<name>/cmp.txt, $OUT/summary.tsv.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); J=${1:-4}
OUT=${OUT:-/data/home/xuxin/supernode_lu/v02_rerun}; MAT=/data/home/xuxin/supernode_lu/matrices; V0=${REF:-/data/home/xuxin/supernode_lu/v01_bin}; B=$ROOT/build_b
FULL="add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace"
one() {
  n=$1; d=$OUT/$n; rm -rf "$d"; mkdir -p "$d/v0" "$d/v01"; L=$d/run.log
  ( ulimit -v 31457280
    t0=$(date +%s); timeout 7200 $V0/snlu_plan --mtx $MAT/$n.mtx --name $n --out $d/v0 >> $L 2>&1; echo "v0 plan rc=$? $(( $(date +%s) - t0 ))s" >> $L
    t0=$(date +%s); timeout 7200 $B/snlu_plan --mtx $MAT/$n.mtx --name $n --out $d/v01 >> $L 2>&1; echo "v01 plan rc=$? $(( $(date +%s) - t0 ))s" >> $L
    if grep -q '^pool_allocation=real' $d/v01/plan_report.txt 2>/dev/null; then
      t0=$(date +%s); timeout 7200 $V0/snlu_golden --dir $d/v0 --mtx $MAT/$n.mtx --name $n --no-substitution --write-result >> $L 2>&1; echo "v0 golden rc=$? $(( $(date +%s) - t0 ))s" >> $L
      t0=$(date +%s); timeout 7200 $B/snlu_golden --dir $d/v01 --mtx $MAT/$n.mtx --name $n --no-substitution --write-result >> $L 2>&1; echo "v01 golden rc=$? $(( $(date +%s) - t0 ))s" >> $L
      $B/snlu_cmp $d/v0 $d/v01 > $d/cmp.txt 2>&1; echo "cmp rc=$?" >> $L
      if cmp -s <(tail -n +2 $d/v0/golden_pivots.csv | sort) <(tail -n +2 $d/v01/golden_pivots.csv | sort); then echo "pivots same $(($(wc -l < $d/v01/golden_pivots.csv) - 1))" >> $d/cmp.txt; else echo "pivots DIFFERENT" >> $d/cmp.txt; fi
      rm -f $d/v0/fact.bin $d/v0/result.bin $d/v01/fact.bin $d/v01/result.bin
    fi )
  echo "$n done"
}
export -f one; export OUT MAT V0 B
mkdir -p $OUT; printf "%s\n" $FULL | xargs -P "$J" -I{} bash -c 'one {}'
