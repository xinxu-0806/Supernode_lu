#!/usr/bin/env bash
# run_fact_raw_check.sh [jobs]: static check "no FACT unit is read after it was written in the same run" (FACT overwritten in place: one BO on fact_rd and
# fact_wr, docs/TOOLCHAIN_NOTES.md 11) on the 29 evaluation matrices, naive order and blocked level order (--order 2, M0b default). The planner runs the whole
# static check; this script collects static_ok and static_fact_reads_after_write. Output: $OUT/<name>/{naive,lvl}/plan_report.txt, $OUT/summary.tsv.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); J=${1:-4}
OUT=${OUT:-/data/home/xuxin/supernode_lu/fact_raw_check}; MAT=/data/home/xuxin/supernode_lu/matrices; B=$ROOT/build_b
FULL="add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace"
one() {
  n=$1; d=$OUT/$n; rm -rf "$d"; mkdir -p "$d"
  for o in naive lvl; do
    mkdir -p $d/$o; a="--order 0"; [ $o = lvl ] && a="--order 2"
    ( ulimit -v 31457280; t0=$(date +%s); timeout 7200 $B/snlu_plan --mtx $MAT/$n.mtx --name $n --out $d/$o --no-fact $a > $d/$o/run.log 2>&1; echo "rc=$? $(( $(date +%s) - t0 ))s" >> $d/$o/run.log )
    rm -f $d/$o/*.bin
  done
  echo "$n done"
}
export -f one; export OUT MAT B
mkdir -p $OUT; printf "%s\n" $FULL | xargs -P "$J" -I{} bash -c 'one {}'
kvget() { grep "^$2=" $1 2>/dev/null | head -1 | cut -d= -f2-; }
{ printf "matrix\torder\trc\tpool\tstatic_ok\tviolations\tfact_reads_after_write\tfirst_message\n"
  for n in $FULL; do for o in naive lvl; do f=$OUT/$n/$o/plan_report.txt
    printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n" $n $o "$(tail -1 $OUT/$n/$o/run.log | cut -d' ' -f1)" "$(kvget $f pool_allocation)" "$(kvget $f static_ok)" "$(kvget $f static_violations)" "$(kvget $f static_fact_reads_after_write)" "$(kvget $f static_first_message)"
  done; done; } > $OUT/summary.tsv
echo "summary: $OUT/summary.tsv"
