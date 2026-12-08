#!/usr/bin/env bash
# Task 00b: row-compressed statistics for the core + extended sets, W = 8,16,32, using the ordering chosen in
# docs/ordering_choice.csv (smaller nnz(L+U) of nd / amd, BTF on). Output: results/stats00b/<matrix>/<variant>/W*/row_compressed*.
# Matrices without a choice (cage13) are skipped. Small matrices run JOBS at a time, big ones one at a time. Resumable.
# Env: JOBS(4) BIG_NNZ(5000000) ROWCOMP_MAX_WORK(5e10) plus run_one.sh's variables.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MATRIX_DIR=${MATRIX_DIR:-/data/home/xuxin/supernode_lu/matrices}
JOBS=${JOBS:-4}; BIG_NNZ=${BIG_NNZ:-5000000}
export OUT=${OUT:-$ROOT/results/stats00b} MATRIX_DIR
export EXTRA_ARGS="--rowcomp --rowcomp-max-work ${ROWCOMP_MAX_WORK:-5e10}"
mkdir -p "$OUT"
small=(); big=()
while IFS=, read -r matrix tier nd amd chosen ratio note; do
  [ "$matrix" = matrix ] && continue
  case $tier in core|extended) ;; *) continue;; esac
  [ -z "$chosen" ] && { echo "[skip ] $matrix: no ordering available ($note)"; continue; }
  entries=$(awk '!/^%/{print $3; exit}' "$MATRIX_DIR/$matrix.mtx")
  if [ "${entries:-0}" -lt "$BIG_NNZ" ]; then small+=("$entries $matrix $chosen"); else big+=("$entries $matrix $chosen"); fi
done < "$ROOT/docs/ordering_choice.csv"
echo "small jobs: ${#small[@]}  big jobs: ${#big[@]}"
printf '%s\n' "${small[@]}" | sort -n | awk '{print $2, $3}' | xargs -P "$JOBS" -L1 "$ROOT/scripts/run_one.sh"
printf '%s\n' "${big[@]}" | sort -n | awk '{print $2, $3}' | xargs -P 1 -L1 "$ROOT/scripts/run_one.sh"
{ printf 'matrix\tvariant\tstatus\twall_s\tpeak_rss_gb\n'
  for d in "$OUT"/*/*/; do v=$(basename "$d"); n=$(basename "$(dirname "$d")"); [ -f "$d/run_status.txt" ] || continue
    printf '%s\t%s\t%s\t%s\t%s\n' "$n" "$v" "$(grep ^status= "$d/run_status.txt" | cut -d= -f2-)" "$(grep ^wall_s= "$d/run_status.txt" | cut -d= -f2)" "$(grep ^peak_rss_gb= "$d/run_status.txt" | cut -d= -f2)"
  done; } > "$OUT/run_log.tsv"
echo "run log: $OUT/run_log.tsv"
