#!/usr/bin/env bash
# Make every matrix in matrices.txt available as $MATRIX_DIR/<name>.mtx and record SHA256.
# Order per matrix: (1) already present -> skip; (2) matrices_overrides.tsv (explicit local file, copy|link);
# (3) a local source dir in $LOCAL_SOURCES whose <name>.mtx banner "% name:" equals Group/Name -> symlink;
# (4) download from https://sparse.tamu.edu/MM/<Group>/<name>.tar.gz (only if DOWNLOAD=1; uses the environment's
#     proxy settings as-is, never works around them). Failures are listed, never fatal.
# Stops (exit 2) before any download if free space on MATRIX_DIR is below MIN_FREE_GB (default 20).
# Writes matrices.manifest.tsv (tracked) and matrices.missing.txt next to matrices.txt.
# Env: MATRIX_DIR LOCAL_SOURCES(colon list) DOWNLOAD(0|1, default 1) MIN_FREE_GB
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
LIST=${1:-$ROOT/matrices.txt}
MATRIX_DIR=${MATRIX_DIR:-/data/home/xuxin/supernode_lu/matrices}
LOCAL_SOURCES=${LOCAL_SOURCES:-/data/home/xuxin/block_lu/data/paper_suite/matrices:/scratch/xuxin/host/transfer-16t-20261104-v1/paper_suite_134_16t_20261104/data/paper_suite/matrices:/data/home/xuxin/SpGEMM_hbm/paper_eval_v1/validation_matrices/TSOPF}
DOWNLOAD=${DOWNLOAD:-1}
MIN_FREE_GB=${MIN_FREE_GB:-20}
OVR=$ROOT/matrices_overrides.tsv
MAN=$ROOT/matrices.manifest.tsv
MISS=$ROOT/matrices.missing.txt
mkdir -p "$MATRIX_DIR"
banner() { sed -n 1,40p "$1" | grep -m1 '^% name:' | sed 's/^% name: *//; s/[[:space:]]*$//'; }
declare -A src_kind src_path old_kind old_src
[ -f "$ROOT/matrices.manifest.tsv" ] && while IFS=$'\t' read -r g f r k sz sha b; do old_kind[$g]=$k; old_src[$g]=$r; done < <(tail -n +2 "$ROOT/matrices.manifest.tsv")
: > "$MISS"
failed=()
while IFS= read -r line; do
  line=${line%%#*}; line=$(echo "$line" | tr -d '[:space:]'); [ -z "$line" ] && continue
  group=${line%/*}; name=${line#*/}; target=$MATRIX_DIR/$name.mtx
  if [ -e "$target" ]; then if [ -L "$target" ]; then src_kind[$line]=local-link; src_path[$line]=$(readlink -f "$target")
    else src_kind[$line]=${old_kind[$line]:-present}; src_path[$line]=${old_src[$line]:-$target}; fi
    echo "[skip ] $line exists"; continue; fi
  ov=$(awk -F'\t' -v n="$name" 'NR>1 && $1==n {print $2"\t"$3}' "$OVR" 2>/dev/null)
  if [ -n "$ov" ]; then p=${ov%%$'\t'*}; mode=${ov##*$'\t'}
    if [ -f "$p" ]; then if [ "$mode" = copy ]; then cp -p "$p" "$target"; src_kind[$line]=local-copy; else ln -s "$p" "$target"; src_kind[$line]=local-link; fi
      src_path[$line]=$p; echo "[local] $line <- $p ($mode, override)"; continue; fi
    echo "[warn ] override for $name points to a missing file: $p"; fi
  found=""
  IFS=: read -ra dirs <<< "$LOCAL_SOURCES"
  for d in "${dirs[@]}"; do c=$d/$name.mtx
    if [ -f "$c" ] && [ "$(banner "$c")" = "$line" ]; then found=$c; break; fi; done
  if [ -n "$found" ]; then ln -s "$found" "$target"; src_kind[$line]=local-link; src_path[$line]=$found; echo "[local] $line <- $found"; continue; fi
  if [ "$DOWNLOAD" != 1 ]; then echo "[miss ] $line (not found locally; download disabled)"; failed+=("$line	not found locally; download not attempted"); continue; fi
  free_gb=$(df -P --output=avail -BG "$MATRIX_DIR" | tail -1 | tr -dc '0-9')
  if [ "$free_gb" -lt "$MIN_FREE_GB" ]; then echo "STOP: only ${free_gb} GB free on $MATRIX_DIR (< $MIN_FREE_GB)"; exit 2; fi
  tmp=$(mktemp -d "$MATRIX_DIR/.dl_${name}_XXXXXX")
  code=$(curl -sS -L --max-time 1800 -o "$tmp/$name.tar.gz" -w '%{http_code}' "https://sparse.tamu.edu/MM/$group/$name.tar.gz" 2>"$tmp/err"); 
  if [ "$code" = 200 ] && tar -xzf "$tmp/$name.tar.gz" -C "$tmp" 2>>"$tmp/err" && [ -f "$tmp/$name/$name.mtx" ]; then
    mv "$tmp/$name/$name.mtx" "$target"; src_kind[$line]=download; src_path[$line]="https://sparse.tamu.edu/MM/$group/$name.tar.gz"; echo "[down ] $line"
  else failed+=("$line	download failed (HTTP $code) $(tr '\n' ' ' < "$tmp/err")"); echo "[fail ] $line HTTP $code"; fi
  rm -rf "$tmp"
done < "$LIST"
# manifest (sha256 reused when the file is unchanged)
declare -A old
[ -f "$MAN" ] && while IFS=$'\t' read -r g f r k sz sha b; do old["$g|$sz"]=$sha; done < <(tail -n +2 "$MAN")
printf 'group_name\tfile\tresolved_source\tsource_kind\tsize_bytes\tsha256\tbanner_name\n' > "$MAN.new"
while IFS= read -r line; do
  line=${line%%#*}; line=$(echo "$line" | tr -d '[:space:]'); [ -z "$line" ] && continue
  name=${line#*/}; target=$MATRIX_DIR/$name.mtx; [ -e "$target" ] || continue
  real=$(readlink -f "$target"); size=$(stat -c %s "$real")
  sha=${old["$line|$size"]:-}; [ -z "$sha" ] && sha=$(sha256sum "$real" | cut -d' ' -f1)
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$line" "$target" "${src_path[$line]:-$real}" "${src_kind[$line]:-present}" "$size" "$sha" "$(banner "$real")" >> "$MAN.new"
done < "$LIST"
mv "$MAN.new" "$MAN"
printf '%s\n' "${failed[@]:-}" | sed '/^$/d' > "$MISS"
echo "present: $(($(wc -l < "$MAN")-1))   missing/failed: $(wc -l < "$MISS")  (see matrices.manifest.tsv, matrices.missing.txt)"
