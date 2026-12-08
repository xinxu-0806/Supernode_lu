#!/usr/bin/env bash
# Run the statistics for every matrix in matrices.txt over all variants. Resumable.
# Small matrices (declared entries < BIG_NNZ) run JOBS at a time, big ones one at a time.
# Variants: nd, amd, nd-nobtf for all matrices; nd-dropzeros and nd-nobtf-dropzeros for the matrices listed in DROPZERO_SET.
# Env: JOBS(4) BIG_NNZ(5000000) DROPZERO_SET("ACTIVSg2000 onetone2 rajat26") plus run_one.sh's variables.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MATRIX_DIR=${MATRIX_DIR:-/data/home/xuxin/supernode_lu/matrices}
JOBS=${JOBS:-4}; BIG_NNZ=${BIG_NNZ:-5000000}
DROPZERO_SET=${DROPZERO_SET:-"ACTIVSg2000 onetone2 rajat26"}
OUT=${OUT:-$ROOT/results/stats}; export OUT MATRIX_DIR
mkdir -p "$OUT"
small=(); big=()
while IFS= read -r line; do
  line=${line%%#*}; line=$(echo "$line" | tr -d '[:space:]'); [ -z "$line" ] && continue
  name=${line#*/}; f=$MATRIX_DIR/$name.mtx; [ -e "$f" ] || { echo "missing $f"; continue; }
  entries=$(awk '!/^%/{print $3; exit}' "$f")   # size line = first non-comment line, however long the header
  [ -n "${entries:-}" ] || { echo "cannot read size line of $f"; continue; }
  vars="nd amd nd-nobtf"; for d in $DROPZERO_SET; do [ "$d" = "$name" ] && vars="$vars nd-dropzeros nd-nobtf-dropzeros"; done
  for v in $vars; do if [ "${entries:-0}" -lt "$BIG_NNZ" ]; then small+=("$entries $name $v"); else big+=("$entries $name $v"); fi; done
done < "$ROOT/matrices.txt"
echo "small jobs: ${#small[@]}  big jobs: ${#big[@]}"
printf '%s\n' "${small[@]}" | sort -n | awk '{print $2, $3}' | xargs -P "$JOBS" -L1 "$ROOT/scripts/run_one.sh"
printf '%s\n' "${big[@]}" | sort -n | awk '{print $2, $3}' | xargs -P 1 -L1 "$ROOT/scripts/run_one.sh"
# run log
{ printf 'matrix\tvariant\tstatus\twall_s\tpeak_rss_gb\n'
  for d in "$OUT"/*/*/; do v=$(basename "$d"); n=$(basename "$(dirname "$d")"); [ -f "$d/run_status.txt" ] || continue
    printf '%s\t%s\t%s\t%s\t%s\n' "$n" "$v" "$(grep ^status= "$d/run_status.txt" | cut -d= -f2-)" "$(grep ^wall_s= "$d/run_status.txt" | cut -d= -f2)" "$(grep ^peak_rss_gb= "$d/run_status.txt" | cut -d= -f2)"
  done; } > "$OUT/run_log.tsv"
echo "run log: $OUT/run_log.tsv"
