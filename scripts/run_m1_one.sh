#!/usr/bin/env bash
# run_m1_one.sh NAME [stats-only]: planner (+ golden + cycle model) for one matrix, guarded (2 h, 30 GB virtual memory). Output in $M1_OUT/NAME.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); N=$1; MODE=${2:-full}
OUT=${M1_OUT:-/data/home/xuxin/supernode_lu/m1}/$N; MTX=${MATRICES:-/data/home/xuxin/supernode_lu/matrices}/$N.mtx
B=${BUILD:-$ROOT/build}; mkdir -p "$OUT"; L=$OUT/run.log; : > "$L"
ulimit -v 31457280
run() { local t0=$(date +%s); timeout 7200 "$@" >> "$L" 2>&1; local rc=$?; echo "[$(basename $1)] rc=$rc $(( $(date +%s) - t0 ))s" >> "$L"; return $rc; }
if [ "$MODE" = stats-only ]; then run $B/snlu_plan --mtx "$MTX" --name "$N" --out "$OUT" --no-fact; echo "$N plan rc=$?" ; rm -f "$OUT"/memq.bin "$OUT"/compq.bin; exit 0; fi
run $B/snlu_plan --mtx "$MTX" --name "$N" --out "$OUT" ${PLAN_FLAGS:-}; rc=$?
if [ $rc -ne 0 ]; then echo "$N plan rc=$rc"; exit 0; fi
virt=$(grep -c '^pool_allocation=virtual' "$OUT/plan_report.txt")
run $B/snlu_cycles --dir "$OUT" --name "$N" --cfg $ROOT/tools/cyclemodel/cyclemodel.cfg --deferred
if [ "$virt" = 0 ]; then run $B/snlu_golden --dir "$OUT" --mtx "$MTX" --name "$N"; fi
rm -f "$OUT/fact.bin" "$OUT/result.bin"; echo "$N done (virtual=$virt)"
