#!/usr/bin/env bash
# M-1 step 1: SPEC assumption checker (--speccheck) on every matrix in matrices.txt, variant nd-denselast (BTF + dense-last c=10 + ND), W=16.
# Output: results/statsM1/<matrix>/<variant>/W16/. Small matrices JOBS at a time, big ones one at a time. Resumable.
# Env: JOBS(4) BIG_NNZ(5000000) ROWCOMP_MAX_WORK(5e10) plus run_one.sh's variables.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MATRIX_DIR=${MATRIX_DIR:-/data/home/xuxin/supernode_lu/matrices}
JOBS=${JOBS:-4}; BIG_NNZ=${BIG_NNZ:-5000000}
export OUT=${OUT:-$ROOT/results/statsM1} MATRIX_DIR WIDTHS=${WIDTHS:-16}
export EXTRA_ARGS="--speccheck --rowcomp-max-work ${ROWCOMP_MAX_WORK:-5e10}"
mkdir -p "$OUT"
small=(); big=()
while IFS= read -r line; do
  line=${line%%#*}; line=$(echo "$line" | tr -d '[:space:]'); [ -z "$line" ] && continue
  name=${line#*/}; f=$MATRIX_DIR/$name.mtx; [ -e "$f" ] || { echo "missing $f"; continue; }
  entries=$(awk '!/^%/{print $3; exit}' "$f")
  for v in nd-denselast; do
    if [ "${entries:-0}" -lt "$BIG_NNZ" ]; then small+=("$entries $name $v"); else big+=("$entries $name $v"); fi
  done
done < "$ROOT/matrices.txt"
echo "small jobs: ${#small[@]}  big jobs: ${#big[@]}"
printf '%s\n' "${small[@]}" | sort -n | awk '{print $2, $3}' | xargs -P "$JOBS" -L1 "$ROOT/scripts/run_one.sh"
printf '%s\n' "${big[@]}" | sort -n | awk '{print $2, $3}' | xargs -P 1 -L1 "$ROOT/scripts/run_one.sh"
{ printf 'matrix\tvariant\tstatus\twall_s\tpeak_rss_gb\n'
  for d in "$OUT"/*/*/; do v=$(basename "$d"); n=$(basename "$(dirname "$d")"); [ -f "$d/run_status.txt" ] || continue
    printf '%s\t%s\t%s\t%s\t%s\n' "$n" "$v" "$(grep ^status= "$d/run_status.txt" | cut -d= -f2-)" "$(grep ^wall_s= "$d/run_status.txt" | cut -d= -f2)" "$(grep ^peak_rss_gb= "$d/run_status.txt" | cut -d= -f2)"
  done; } > "$OUT/run_log.tsv"
echo "run log: $OUT/run_log.tsv"
