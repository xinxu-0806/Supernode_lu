#!/usr/bin/env bash
# Run plan_stats for one (matrix, variant) with a wall-time and memory guard.
# Usage: scripts/run_one.sh NAME VARIANT        VARIANT = nd | amd | nd-nobtf | nd-dropzeros | nd-nobtf-dropzeros | nd-denselast | nd-dense20 | nd-dense50
# Env: MATRIX_DIR OUT(default results/stats) WIDTHS(default 8,16,32) EXTRA_ARGS(extra plan_stats arguments, e.g. --rowcomp) MAX_SECONDS(7200) MAX_RSS_GB(30) OMP_NUM_THREADS(8)
# Writes $OUT/NAME/VARIANT/{W*/...,run_info.txt,run_status.txt,plan_stats.log}. Already-ok runs are skipped.
# The guard kills the whole process group (METIS workers included) when exceeded and records why.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
NAME=$1; VAR=$2
MATRIX_DIR=${MATRIX_DIR:-/data/home/xuxin/supernode_lu/matrices}
OUT=${OUT:-$ROOT/results/stats}; WIDTHS=${WIDTHS:-8,16,32}
MAX_SECONDS=${MAX_SECONDS:-7200}; MAX_RSS_GB=${MAX_RSS_GB:-30}
export OMP_NUM_THREADS=${OMP_NUM_THREADS:-8}
D=$OUT/$NAME/$VAR; mkdir -p "$D"
if grep -q '^status=ok' "$D/run_status.txt" 2>/dev/null; then echo "[done ] $NAME $VAR"; exit 0; fi
case $VAR in
  nd) ARGS="--ordering nd";; amd) ARGS="--ordering amd";;
  nd-nobtf) ARGS="--ordering nd --no-btf";; nd-dropzeros) ARGS="--ordering nd --drop-zeros";;
  nd-nobtf-dropzeros) ARGS="--ordering nd --no-btf --drop-zeros";;
  nd-denselast) ARGS="--ordering nd --dense-last";;   # c = 10
  nd-dense20) ARGS="--ordering nd --dense-last --dense-factor 20";;
  nd-dense50) ARGS="--ordering nd --dense-last --dense-factor 50";;
  *) echo "unknown variant $VAR"; exit 1;; esac
rm -rf "$D"/W* "$D/run_info.txt"
start=$(date +%s)
setsid nice -n 10 "$ROOT/build/cm/plan_stats" --mtx "$MATRIX_DIR/$NAME.mtx" --out "$D" --widths "$WIDTHS" --name "$NAME" $ARGS ${EXTRA_ARGS:-} > "$D/plan_stats.log" 2>&1 &
pid=$!; peak=0; reason=""
while kill -0 $pid 2>/dev/null; do
  sleep 2
  rss=$(ps -o rss= -g $pid 2>/dev/null | awk '{s+=$1} END{print s+0}')
  [ "$rss" -gt "$peak" ] && peak=$rss
  now=$(date +%s)
  if [ "$rss" -gt $((MAX_RSS_GB*1048576)) ]; then reason="memory > ${MAX_RSS_GB} GB"; kill -9 -- -$pid 2>/dev/null; break; fi
  if [ $((now-start)) -gt "$MAX_SECONDS" ]; then reason="time > ${MAX_SECONDS} s"; kill -9 -- -$pid 2>/dev/null; break; fi
done
wait $pid 2>/dev/null; rc=$?
wall=$(( $(date +%s) - start ))
if [ -n "$reason" ]; then st="skipped: $reason"
elif [ $rc -eq 0 ]; then st=ok
elif [ $rc -eq 3 ] || [ $rc -eq 4 ]; then st="skipped: $(grep -h -m1 '^status=' "$D/run_info.txt" 2>/dev/null | cut -d= -f2- | sed 's/^skipped: //')"
else st="error: exit $rc $(tail -n1 "$D/plan_stats.log" | tr '\t' ' ' | cut -c1-200)"; fi
printf 'status=%s\nexit_code=%s\nwall_s=%s\npeak_rss_gb=%.2f\n' "$st" "$rc" "$wall" "$(awk -v k=$peak 'BEGIN{print k/1048576}')" > "$D/run_status.txt"
echo "[$st] $NAME $VAR wall=${wall}s peak=$(awk -v k=$peak 'BEGIN{printf "%.1f", k/1048576}')GB"
