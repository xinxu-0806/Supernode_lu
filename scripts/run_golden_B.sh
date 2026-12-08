#!/usr/bin/env bash
# run_golden_B.sh: experiments A, B (and C diagnostics) on the 23 golden matrices: zero-pivot modes a/b/c x explicit inverse / substitution, IR and GMRES-IR.
# Output: $OUT/NAME/golden_report.txt (+ mc2depi with --rhs-alt in $OUT/mc2depi_alt). Planner files are regenerated (FACT image) and deleted afterwards.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); B=${BUILD:-$ROOT/build_b}; OUT=${OUT:-/data/home/xuxin/supernode_lu/expB}; M=/data/home/xuxin/supernode_lu/matrices
mkdir -p "$OUT"; ulimit -v 31457280
for n in add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 thermomech_dK ASIC_320k ASIC_680k mc2depi rajat30 ecology1 Freescale1; do
  d=$OUT/$n; mkdir -p "$d"; t0=$(date +%s)
  timeout 7200 $B/snlu_plan --mtx $M/$n.mtx --name $n --out "$d" > "$d/plan.log" 2>&1; rp=$?
  timeout 7200 $B/snlu_golden --dir "$d" --mtx $M/$n.mtx --name $n --pivot-modes a,b,c > "$d/golden.log" 2>&1; rg=$?
  if [ $n = mc2depi ]; then mkdir -p "$OUT/mc2depi_alt"; cp "$d"/{memq,compq,fact,structure,precond}.bin "$OUT/mc2depi_alt/"; timeout 7200 $B/snlu_golden --dir "$OUT/mc2depi_alt" --mtx $M/$n.mtx --name mc2depi --rhs-alt --gmres-always > "$OUT/mc2depi_alt/golden.log" 2>&1; rm -f "$OUT/mc2depi_alt"/*.bin; fi
  rm -f "$d/fact.bin" "$d/memq.bin" "$d/compq.bin"
  echo "$n plan rc=$rp golden rc=$rg $(( $(date +%s) - t0 ))s"
done
