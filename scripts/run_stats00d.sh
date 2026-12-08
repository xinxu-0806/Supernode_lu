#!/usr/bin/env bash
# Task 00d (W=16, --rowcomp), output results/stats00d/<matrix>/<variant>/W16/:
#   main:  every matrix in matrices.txt, variant nd-denselast (BTF + dense-last c=10 + ND): mixed encoding E, spec-boundary table
#   sweep: rajat30 rajat26 FullChip psmigr_1 heart1, variants nd-dense20 (c=20), nd-dense50 (c=50), amd (pure AMD, BTF on)
# (fixed ND and c=10 for the sweep come from results/stats00c.) Small matrices JOBS at a time, big ones one at a time. Resumable.
# Env: JOBS(4) BIG_NNZ(5000000) ROWCOMP_MAX_WORK(5e10) SWEEP_ONLY(0|1) plus run_one.sh's variables.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MATRIX_DIR=${MATRIX_DIR:-/data/home/xuxin/supernode_lu/matrices}
JOBS=${JOBS:-4}; BIG_NNZ=${BIG_NNZ:-5000000}
export OUT=${OUT:-$ROOT/results/stats00d} MATRIX_DIR WIDTHS=${WIDTHS:-16}
export EXTRA_ARGS="--rowcomp --rowcomp-max-work ${ROWCOMP_MAX_WORK:-5e10}"
SWEEP="rajat30 rajat26 FullChip psmigr_1 heart1"
mkdir -p "$OUT"
small=(); big=()
add() { local entries=$1 name=$2 v=$3; if [ "${entries:-0}" -lt "$BIG_NNZ" ]; then small+=("$entries $name $v"); else big+=("$entries $name $v"); fi; }
while IFS= read -r line; do
  line=${line%%#*}; line=$(echo "$line" | tr -d '[:space:]'); [ -z "$line" ] && continue
  name=${line#*/}; f=$MATRIX_DIR/$name.mtx; [ -e "$f" ] || { echo "missing $f"; continue; }
  entries=$(awk '!/^%/{print $3; exit}' "$f")
  [ "${SWEEP_ONLY:-0}" = 1 ] || add "$entries" "$name" nd-denselast
  for sname in $SWEEP; do [ "$sname" = "$name" ] && { add "$entries" "$name" nd-dense20; add "$entries" "$name" nd-dense50; add "$entries" "$name" amd; }; done
done < "$ROOT/matrices.txt"
echo "small jobs: ${#small[@]}  big jobs: ${#big[@]}"
printf '%s\n' "${small[@]}" | sort -n | awk '{print $2, $3}' | xargs -P "$JOBS" -L1 "$ROOT/scripts/run_one.sh"
printf '%s\n' "${big[@]}" | sort -n | awk '{print $2, $3}' | xargs -P 1 -L1 "$ROOT/scripts/run_one.sh"
{ printf 'matrix\tvariant\tstatus\twall_s\tpeak_rss_gb\n'
  for d in "$OUT"/*/*/; do v=$(basename "$d"); n=$(basename "$(dirname "$d")"); [ -f "$d/run_status.txt" ] || continue
    printf '%s\t%s\t%s\t%s\t%s\n' "$n" "$v" "$(grep ^status= "$d/run_status.txt" | cut -d= -f2-)" "$(grep ^wall_s= "$d/run_status.txt" | cut -d= -f2)" "$(grep ^peak_rss_gb= "$d/run_status.txt" | cut -d= -f2)"
  done; } > "$OUT/run_log.tsv"
echo "run log: $OUT/run_log.tsv"
