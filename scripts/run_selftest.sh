#!/usr/bin/env bash
# Build and run tools/stats/test_stats (positive self-test), then the negative self-test:
# each mutation of fpga_plan_stats.cpp is applied to a COPY, must change the file, and must make
# test_stats FAIL. The original source is never modified.
# Usage: scripts/run_selftest.sh [build_dir]     (default: build/selftest)
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/build/selftest}
HI=$ROOT/third_party/hislu
S=$ROOT/tools/stats
CXX=${CXX:-g++}
mkdir -p "$B"
build() {  # build <fpga_plan_stats.cpp path> <out binary>
  "$CXX" -std=c++17 -O1 -g -fopenmp -I"$HI/include" -I"$S" "$S/test_stats.cpp" "$1" \
      "$HI/src/analysis/supernode/structure.cpp" -o "$2"
}
run() { ( cd "$B/run" && "$1" ); }
rm -rf "$B/run"; mkdir -p "$B/run"
echo "=== positive self-test (original source) ==="
build "$S/fpga_plan_stats.cpp" "$B/test_stats" || { echo "BUILD FAILED"; exit 2; }
run "$B/test_stats" > "$B/positive.log" 2>&1; rc=$?
tail -4 "$B/positive.log"
[ $rc -eq 0 ] && grep -q "ALL CHECKS PASSED" "$B/positive.log" || { echo "POSITIVE SELF-TEST FAILED (rc=$rc)"; exit 1; }

echo; echo "=== negative self-test (mutations on a copy; each must make test_stats fail) ==="
bad=0
mutate() {  # mutate <name> <sed expression>
  local name=$1 expr=$2 src="$B/mut_$1.cpp"
  sed -e "$expr" "$S/fpga_plan_stats.cpp" > "$src"
  if cmp -s "$src" "$S/fpga_plan_stats.cpp"; then echo "[$name] MUTATION DID NOT APPLY"; bad=1; return; fi
  echo "[$name] diff:"; diff "$S/fpga_plan_stats.cpp" "$src" | grep '^[<>]' | sed 's/^/    /'
  rm -rf "$B/run"; mkdir -p "$B/run"
  if ! build "$src" "$B/test_mut_$name"; then echo "[$name] mutant failed to build"; bad=1; return; fi
  run "$B/test_mut_$name" > "$B/mut_$name.log" 2>&1; local r=$?
  if [ $r -ne 0 ] && ! grep -q "ALL CHECKS PASSED" "$B/mut_$name.log"; then
    echo "[$name] self-test FAILED as expected (rc=$r): $(grep -m1 -E 'CHECK FAILED|Assertion' "$B/mut_$name.log")"
  else echo "[$name] SELF-TEST STILL PASSED -> the test does not cover this"; bad=1; fi
}
mutate update_macs   's|update_macs\[s\] = double(lrows\[s\]) \* ucols\[s\] \* w;|update_macs[s] = double(lrows[s]) * ucols[s] * (w + 1);|'
mutate E_formula     's|E += (long long)lrows\[s\] \* ucols\[s\];|E += (long long)lrows[s] * lrows[s];|'
mutate active_end    's|live_delta\[o + 1\] -= lshape\[o\];|live_delta[o] -= lshape[o];|'
mutate first_update  's|first_update\[o\] = std::min(first_update\[o\], s);|first_update[o] = o;|'
mutate lshape_row    's|max_u\[s\] = j; lshape\[s\] += (long long)w \* plan.width\[j\];|max_u[s] = j;|'
mutate bucket_edge   's|w < 2 ? 0 : w < 4 ? 1|w < 2 ? 0 : w < 3 ? 1|'
mutate count_unupdated 's|if (in_groups\[o\] > 0) { live_delta|if (true) { live_delta|'
mutate pad_ratio     's|meta.nnz_LU ? double(V) / meta.nnz_LU : 0.0|meta.nnz_LU ? double(V - meta.nnz_LU) / V : 0.0|'
mutate top_depth     's|regions\[r\].depth > 1|regions[r].depth > 0|'
[ $bad -eq 0 ] && echo "NEGATIVE SELF-TEST OK: all mutations detected" || { echo "NEGATIVE SELF-TEST PROBLEM"; exit 1; }

echo; echo "=== row-compressed statistics (Task 00b): positive self-test ==="
RCSRC=$S/row_compressed_stats.cpp
build_rc() {  # build_rc <row_compressed_stats.cpp path> <out binary>
  "$CXX" -std=c++17 -O1 -g -fopenmp -I"$HI/include" -I"$S" "$S/test_row_compressed.cpp" "$1" \
      "$HI/src/analysis/supernode/structure.cpp" -o "$2"
}
rm -rf "$B/run"; mkdir -p "$B/run"
build_rc "$RCSRC" "$B/test_row_compressed" || { echo "BUILD FAILED"; exit 2; }
run "$B/test_row_compressed" > "$B/positive_rc.log" 2>&1; rc=$?
tail -2 "$B/positive_rc.log"
[ $rc -eq 0 ] && grep -q "ALL ROW-COMPRESSED CHECKS PASSED" "$B/positive_rc.log" || { echo "ROW-COMPRESSED POSITIVE SELF-TEST FAILED (rc=$rc)"; exit 1; }
echo; echo "=== row-compressed: negative self-test (mutations on a copy) ==="
badrc=0
mutate_rc() {  # mutate_rc <name> <sed expression>
  local name=$1 expr=$2 src="$B/mutrc_$1.cpp"
  sed -e "$expr" "$RCSRC" > "$src"
  if cmp -s "$src" "$RCSRC"; then echo "[$name] MUTATION DID NOT APPLY"; badrc=1; return; fi
  echo "[$name] diff:"; diff "$RCSRC" "$src" | grep '^[<>]' | sed 's/^/    /'
  rm -rf "$B/run"; mkdir -p "$B/run"
  if ! build_rc "$src" "$B/test_rc_mut_$name"; then echo "[$name] mutant failed to build"; badrc=1; return; fi
  run "$B/test_rc_mut_$name" > "$B/mutrc_$name.log" 2>&1; local r=$?
  if [ $r -ne 0 ] && ! grep -q "ALL ROW-COMPRESSED CHECKS PASSED" "$B/mutrc_$name.log"; then
    echo "[$name] self-test FAILED as expected (rc=$r): $(grep -m1 -E 'CHECK FAILED|Assertion' "$B/mutrc_$name.log")"
  else echo "[$name] SELF-TEST STILL PASSED -> the test does not cover this"; badrc=1; fi
}
mutate_rc vrow_formula   's|res.V_row += (w + (long long)L.size(s) + (long long)U.size(s)) \* w;|res.V_row += ((long long)L.size(s) + (long long)U.size(s)) * w;|'
mutate_rc row_break      '0,/if (pos != prev + 1) {/s//if (pos != prev) {/'
mutate_rc col_break      '0,/if (pos != prev + 1) {/! s/if (pos != prev + 1) {/if (pos < prev) {/'
mutate_rc block_break    's|if (pos != pv + 1) ++rb;|if (pos != pv) ++rb;|'
mutate_rc row_union      's|std::set_union(cur.begin(), cur.end(), b, e, std::back_inserter(tmp));|tmp.assign(cur.begin(), cur.end());|'
mutate_rc percentile     's|std::ceil(p \* double(n) - 1e-9)|std::floor(p * double(n))|'
mutate_rc bytes_x8       's|ss\[k\]->total \* 8, ss\[k\]->mean|ss[k]->total * 4, ss[k]->mean|'
mutate_rc vert_needs_U   's|const bool vert = o_in_U \&\& lbeg != le \&\& max_l >= o;|const bool vert = lbeg != le \&\& max_l >= o;|'
mutate_rc horz_needs_L   's|const bool horz = o_in_L \&\& ubeg != ue \&\& max_u > o;|const bool horz = ubeg != ue \&\& max_u > o;|'
mutate_rc diag_position  's|pos = (long long)\*p - plan.ptr\[o\];|pos = (long long)*p - plan.ptr[o] + 1;|'
mutate_rc e_row          's|res.E_row += (unsigned long long)L.size(s) \* U.size(s);|res.E_row += (unsigned long long)L.size(s);|'
mutate_rc macs_row       's|res.macs_row += (unsigned long long)L.size(s) \* U.size(s) \* plan.width\[s\];|res.macs_row += (unsigned long long)L.size(s) * U.size(s);|'
mutate_rc encB_src_limit 's|(unsigned long long)src <= meta.b_src_max|(unsigned long long)src < meta.b_src_max|'
mutate_rc encB_len_limit 's|(unsigned long long)len <= meta.b_len_max|(unsigned long long)len < meta.b_len_max|'
mutate_rc encC_limit     's|if ((unsigned long long)pos > meta.c_pos_max) { ++entC32;|if ((unsigned long long)pos >= meta.c_pos_max) { ++entC32;|'
mutate_rc encD_16        's|res.encD = 16 \* applies + res.encD_tables;|res.encD = 8 * applies + res.encD_tables;|'
mutate_rc peak_interval  's|de\[first_update\[o\]\] += (w + tab) \* w; de\[o + 1\] -= (w + tab) \* w;|de[first_update[o]] += (w + tab) * w; de[o] -= (w + tab) * w;|'
mutate_rc tables_interval 's|dt\[first_update\[o\]\] += tab; dt\[o + 1\] -= tab;|dt[first_update[o]] += tab; dt[o] -= tab;|'
mutate_rc first_update_rc 's|if (first_update\[o\] == ~0u) first_update\[o\] = s;|if (first_update[o] == ~0u) first_update[o] = o;|'
mutate_rc E_tie_rule     's|if (armB <= armC) { ++arms_B;|if (armB < armC) { ++arms_B;|'
mutate_rc E_tag_byte     's|{ ++arms_B; encE += armB + 1; }|{ ++arms_B; encE += armB; }|'
mutate_rc E_choose_C     's|else { ++arms_C; encE += armC + 1; }|else { ++arms_C; encE += armB + 1; }|'
mutate_rc E_C_bytes      's|{ ++entC32; armC += 4; } else armC += 2;|{ ++entC32; armC += 4; } else armC += 1;|'
mutate_rc suffix_start   's|(uint32_t)plan.ptr\[o\]);|(uint32_t)plan.ptr[o + 1]);|'
[ $badrc -eq 0 ] && echo "ROW-COMPRESSED NEGATIVE SELF-TEST OK: all mutations detected" || { echo "ROW-COMPRESSED NEGATIVE SELF-TEST PROBLEM"; exit 1; }

echo; echo "=== SPEC-assumption checker (M-1 step 1): positive self-test ==="
SCSRC=$S/spec_check.cpp
build_sc() { "$CXX" -std=c++17 -O1 -g -fopenmp -I"$HI/include" -I"$S" "$S/test_spec_check.cpp" "$1" "$HI/src/analysis/supernode/structure.cpp" -o "$2"; }
rm -rf "$B/run"; mkdir -p "$B/run"
build_sc "$SCSRC" "$B/test_spec_check" || { echo "BUILD FAILED"; exit 2; }
run "$B/test_spec_check" > "$B/positive_sc.log" 2>&1; rc=$?
tail -2 "$B/positive_sc.log"
[ $rc -eq 0 ] && grep -q "ALL SPEC-CHECK CHECKS PASSED" "$B/positive_sc.log" || { echo "SPEC-CHECK POSITIVE SELF-TEST FAILED (rc=$rc)"; exit 1; }
echo; echo "=== SPEC-assumption checker: negative self-test (mutations on a copy) ==="
badsc=0
mutate_sc() {
  local name=$1 expr=$2 src="$B/mutsc_$1.cpp"
  sed -e "$expr" "$SCSRC" > "$src"
  if cmp -s "$src" "$SCSRC"; then echo "[$name] MUTATION DID NOT APPLY"; badsc=1; return; fi
  echo "[$name] diff:"; diff "$SCSRC" "$src" | grep '^[<>]' | sed 's/^/    /'
  rm -rf "$B/run"; mkdir -p "$B/run"
  if ! build_sc "$src" "$B/test_sc_mut_$name"; then echo "[$name] mutant failed to build"; badsc=1; return; fi
  run "$B/test_sc_mut_$name" > "$B/mutsc_$name.log" 2>&1; local r=$?
  if [ $r -ne 0 ] && ! grep -q "ALL SPEC-CHECK CHECKS PASSED" "$B/mutsc_$name.log"; then
    echo "[$name] self-test FAILED as expected (rc=$r): $(grep -m1 -E 'CHECK FAILED|Assertion' "$B/mutsc_$name.log" | cut -c1-120)"
  else echo "[$name] SELF-TEST STILL PASSED -> the test does not cover this"; badsc=1; fi
}
mutate_sc derive_hstream 's|h.derived_hstream = h.vres0 + __builtin_popcount(h.vmask);|h.derived_hstream = h.vres0 + __builtin_popcount(h.vmask) + 1;|'
mutate_sc derive_hres    's|h.derived_hres0 = h.vstream; |h.derived_hres0 = h.vstream + 1; |'
mutate_sc vmask_bit      's|if (in_list(Cb, Ce, start + j)) h.vmask \|= 1u << j;|if (in_list(Cb, Ce, start + j)) h.vmask \|= 1u << (j + 1);|'
mutate_sc closure_check  's|++res.v_stream_not_in_target; pos = wo|pos = wo|'
mutate_sc empty_stream   's|if ((o_in_U \&\& !vert) \|\| (o_in_L \&\& !horz)) ++res.arms_empty_stream;||'
mutate_sc seg_tie        's|if (pos_bytes_ < seg_bytes) {|if (pos_bytes_ <= seg_bytes) {|'
mutate_sc pos_words      's|4 \* ((arm->size() + 1) / 2)|4 * (arm->size() / 2)|'
mutate_sc fact_align     's|(nvec \* plan.width\[s\] \* 4 + 63) / 64 \* 64|(nvec * plan.width[s] * 4 + 63) / 32 * 32|'
mutate_sc transient      's|const long long with_t = live + (transient ? nv\[t\] : 0);|const long long with_t = live;|'
mutate_sc peak_interval  's|d1\[first_update\[o\]\] += nv\[o\]; d1\[o + 1\] -= nv\[o\];|d1[first_update[o]] += nv[o]; d1[o] -= nv[o];|'
mutate_sc w4_limit       's|a4\[o\] = w <= 4 ? nv\[o\] : 0;|a4[o] = w < 4 ? nv[o] : 0;|'
mutate_sc packed_per     's|16 / std::max(1LL, w));|16 / std::max(1LL, w) + 1);|'
mutate_sc elem_bytes     's|el\[o\] = nv\[o\] \* w \* 4;|el[o] = nv[o] * w * 2;|'
mutate_sc addr_bytes     's|res.peak_addr_bytes = with_t \* 64;|res.peak_addr_bytes = with_t * 32;|'
mutate_sc packed_ceil    's|pk\[o\] = (nv\[o\] + per - 1) / per;|pk[o] = nv[o] / per;|'
mutate_sc group_count    's|res.groups += group_has_target;|res.groups += 1;|'
[ $badsc -eq 0 ] && echo "SPEC-CHECK NEGATIVE SELF-TEST OK: all mutations detected" || { echo "SPEC-CHECK NEGATIVE SELF-TEST PROBLEM"; exit 1; }
echo; echo "=== original source unchanged and still passing ==="
rm -rf "$B/run"; mkdir -p "$B/run"
run "$B/test_stats" 2>&1 | tail -1
rm -rf "$B/run"; mkdir -p "$B/run"; run "$B/test_row_compressed" 2>&1 | tail -1
