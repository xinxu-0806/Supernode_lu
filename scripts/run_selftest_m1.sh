#!/usr/bin/env bash
# M-1 steps 2-4 self-tests (ISA_v0.1 since 2026-11-30): positive (test_planner, test_golden, test_cyclemodel) and negative (each mutation of a COPY of the sources must make a test FAIL).
# Usage: scripts/run_selftest_m1.sh [build_dir]  (default build/selftest_m1). Needs the third_party/hislu include dir (header + structure.cpp only).
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); B=${1:-$ROOT/build/selftest_m1}; HI=$ROOT/third_party/hislu
CXX=${CXX:-g++}; FL="-std=c++17 -O1 -fopenmp -ffp-contract=off -mno-fma -mavx512f -mavx512dq -I$HI/include"
rm -rf "$B"; mkdir -p "$B/src"; cp "$ROOT"/tools/planner/*.{h,cpp} "$ROOT"/tools/golden/*.{h,cpp} "$ROOT"/tools/cyclemodel/*.{h,cpp} "$B/src/" 2>/dev/null; sed -i "s#../planner/test_common.h#test_common.h#" "$B"/src/test_*.cpp
STRUCT=$HI/src/analysis/supernode/structure.cpp
build() {  # build <test> <dir with sources> <out>
  local d=$2; local t=$1; local srcs
  case $t in
    planner) srcs="$d/test_planner.cpp $d/planner.cpp $d/static_check.cpp $STRUCT";;
    golden) srcs="$d/test_golden.cpp $d/golden.cpp $d/planner.cpp $d/static_check.cpp $STRUCT";;
    cyclemodel) srcs="$d/test_cyclemodel.cpp $d/cyclemodel.cpp $d/planner.cpp $d/static_check.cpp $STRUCT";;
  esac
  $CXX $FL -I"$d" $srcs -o "$3" 2>"$3.err"
}
bad=0
echo "=== positive ==="
for t in planner golden cyclemodel; do
  build $t "$B/src" "$B/test_$t" || { echo "build of test_$t FAILED"; head -5 "$B/test_$t.err"; exit 2; }
  (cd "$B" && ./test_$t > "$B/pos_$t.log" 2>&1); tail -1 "$B/pos_$t.log"; grep -q "ALL CHECKS PASSED" "$B/pos_$t.log" || { echo "POSITIVE $t FAILED"; exit 1; }
done
echo; echo "=== negative: every mutation (applied to a copy) must make the named test fail ==="
mutate() {  # mutate <name> <test> <file> <sed expr>
  local name=$1 t=$2 f=$3 expr=$4 d="$B/mut_$1"; mkdir -p "$d"; cp "$B"/src/* "$d/"
  sed -i -e "$expr" "$d/$f"
  if cmp -s "$d/$f" "$B/src/$f"; then echo "[$name] MUTATION DID NOT APPLY"; bad=1; return; fi
  if ! build $t "$d" "$d/test"; then echo "[$name] mutant did not build"; head -3 "$d/test.err"; bad=1; return; fi
  (cd "$d" && ./test > run.log 2>&1); local r=$?
  if [ $r -ne 0 ] && ! grep -q "ALL CHECKS PASSED" "$d/run.log"; then echo "[$name] detected by test_$t: $(grep -m1 'CHECK FAILED' "$d/run.log")"; else echo "[$name] NOT DETECTED by test_$t"; bad=1; fi
}
# format fields (bit positions in the encoders)
mutate fmt_mem_w        planner isa.h        's|out.push_back(word0(op, nwait, (w << 20) \| n_vec));|out.push_back(word0(op, nwait, (w << 21) \| n_vec));|'
mutate fmt_target_type  planner isa.h        's|(t.vtype << 25) \| (t.htype << 26)|(t.vtype << 26) \| (t.htype << 25)|'
mutate fmt_wait_counter planner isa.h        's|return (w.counter << 29) \| w.value;|return (w.counter << 30) \| w.value;|'
mutate fmt_diag_packed  planner isa.h        's|out.push_back(dw \| (packed << 5));|out.push_back(dw \| (packed << 6));|'
mutate fmt_trsm_opcode  planner isa.h        's|out.push_back(word0(COMP_TRSM, nwait, (w << 20) \| pool));|out.push_back(word0(COMP_RSVD_FACTOR, nwait, (w << 20) \| pool));|'
# derived fields (not stored in the stream, or computed from other fields)
mutate derived_o_row    planner planner.cpp  's|: pool\[o\] + width\[o\] + nR\[o\];|: pool[o] + width[o] + nR[o] + 1;|'
mutate derived_hstream  planner planner.cpp  's|a.hstream = a.vres0 + __builtin_popcount(a.vmask);|a.hstream = a.vres0 + __builtin_popcount(a.vmask) + 1;|'
mutate derived_vstream  planner planner.cpp  's|a.vstream = vr - Rb; a.v_len = nR - a.vstream;|a.vstream = vr - Rb + 1; a.v_len = nR - a.vstream;|'
mutate golden_hstream   golden  golden.cpp   's|h.n_col_vec + tr.vres0 + __builtin_popcount(tr.vmask)|h.n_col_vec + tr.vres0 + __builtin_popcount(tr.vmask) + 1|'
# adder tree order
mutate tree_pairing     golden  fp_prims.h   's|const float a0 = add(p\[0\], p\[1\]), a1 = add(p\[2\], p\[3\])|const float a0 = add(p[0], p[8]), a1 = add(p[2], p[3])|'
mutate tree_sequential  golden  golden.cpp   's|return _mm512_add_ps(_mm512_add_ps(b0, b1), _mm512_add_ps(b2, b3));|return _mm512_add_ps(_mm512_add_ps(b0, b2), _mm512_add_ps(b1, b3));|'
mutate fma_contracted   golden  fp_prims.h   's|inline float mul(float a, float b) { volatile float r = flush(a) \* flush(b); return canon(r); }|inline float mul(float a, float b) { volatile float r = flush(a) * flush(b) + 1e-30f; return canon(r); }|'
# wait values (ISA_v0.1 section 3)
mutate wait_store_cp    planner planner.cpp  's|uint32_t need\[NCOUNTERS\] = {0, 0, lu\[x\], 0, 0};|uint32_t need[NCOUNTERS] = {0, 0, lu[x] - 1, 0, 0};|'
mutate wait_trsm_dg     planner planner.cpp  's|need_cp > c0 ? need_cp : 0, tpos\[t\], 0};|need_cp > c0 ? need_cp : 0, tpos[t] - 1, 0};|'
mutate wait_load_sr     planner planner.cpp  's|uint32_t need\[NCOUNTERS\] = {0, 0, 0, 0, ld_wait_st\[y\]};|uint32_t need[NCOUNTERS] = {0, ld_wait_st[y], 0, 0, 0};|'
mutate wait_diag_cp     planner planner.cpp  's|std::max(last_upd\[t\], ring)|ring|'
mutate wait_diag_ring   planner planner.cpp  's|const uint32_t ring = k >= R ? ford\[trsm_seq\[k - R\]\] : 0;|const uint32_t ring = k > R ? ford[trsm_seq[k - R - 1]] : 0;|'
mutate wait_diag_ld     planner planner.cpp  's|uint32_t need\[NCOUNTERS\] = {ldord\[t\], 0,|uint32_t need[NCOUNTERS] = {ldord[t] - 1, 0,|'
mutate pivchk_hbm       planner planner.cpp  's|enc_pivchk(memq, useg_n\[u\], uint32_t(useg_off64\[u\]), useg_first\[u\], w, 0);|enc_pivchk(memq, useg_n[u], uint32_t(useg_off64[u]) + 1, useg_first[u], w, 0);|'
# ISA_v0.2: explicit same-queue CP waits, source-buffer allocation, coverage check, source-buffer tags
mutate v02_no_cp_wait   planner planner.cpp  's|uint32_t need\[NCOUNTERS\] = {need_ld, 0, need_cp > c0 ? need_cp : 0, 0, 0};|uint32_t need[NCOUNTERS] = {need_ld, 0, 0, 0, 0};|'
mutate v02_cp_wait_m1   planner planner.cpp  's|uint32_t need\[NCOUNTERS\] = {need_ld, 0, need_cp > c0 ? need_cp : 0, 0, 0};|uint32_t need[NCOUNTERS] = {need_ld, 0, need_cp > c0 + 1 ? need_cp - 1 : 0, 0, 0};|'
mutate v02_sb_ring      planner planner.cpp  's|sb_ptr = (sb_ptr + np) \& (SRC_BUF_VECS - 1);|sb_ptr = 0;|'
mutate sc_coverage      planner static_check.cpp 's|if (!covered(code, cv)) {|if (false) {|'
mutate sc_sb_tag        planner static_check.cpp 's|if (sb_pool\[sl\] != k.g.pool_s \|\| sb_vec\[sl\] != k.g.w_s + q)|if (false)|'
mutate golden_sb_tag    golden  golden.cpp   's|if (sb_pool\[sl\] != h.pool_s \|\| sb_vec\[sl\] != i) {|if (false) {|'
# same-group decision
mutate same_group       planner planner.cpp  's|tr.same_group = grp\[t\] == grp\[o\];|tr.same_group = grp[t] != grp[o];|'
mutate same_group_cyc   cyclemodel cyclemodel.cpp 's|const u64 inflow = (u64)A.n \* (same ? 2 : 1), dur|const u64 inflow = (u64)A.n * (same ? 1 : 1), dur|'
# static checker (ring, pairing)
mutate sc_ring          planner static_check.cpp 's|if (k > opt.ring_depth \&\& trsm_done < k - opt.ring_depth) {|if (k > opt.ring_depth \&\& trsm_done + 1 < k - opt.ring_depth) {|'
mutate sc_pairing       planner static_check.cpp 's|if (tr\[k\]->pool_addr != diagv\[k\].d.pool_addr \|\| tr\[k\]->w != diagv\[k\].d.w)|if (false)|'
# golden (ring slots, source buffer, PIVCHK)
mutate golden_ring_slot golden  golden.cpp   's|const uint64_t k = ++n_diag; Slot\& sl = ring\[(k - 1) % ring.size()\];|const uint64_t k = ++n_diag; Slot\& sl = ring[k % ring.size()];|'
mutate golden_srcbuf    golden  golden.cpp   's|const uint32_t sl = sb_slot(f.sb_off, i, w); srcbuf\[sl\]|const uint32_t sl = sb_slot(f.sb_off, i + 1, w); srcbuf[sl]|'
mutate golden_pivchk    golden  golden.cpp   's|float p = fp::flush(p0);|float p = p0;|'
# cycle model rules
mutate cyc_cp_landing   cyclemodel cyclemodel.cpp 's|comp_end = end; cp_done.push_back(end + P.L_rmw);|comp_end = end; cp_done.push_back(end);|'
mutate cyc_hol          cyclemodel cyclemodel.cpp 's|const u64 start = std::max({mem_issue_end, dd, wait_time(m.waits, m.nwait)});|const u64 start = std::max({dd, wait_time(m.waits, m.nwait)});|'
mutate cyc_tdiag1       cyclemodel cyclemodel.cpp 's|var.tdiag == 1 ? 20 + 10ull \* w|var.tdiag == 1 ? 20 + 11ull * w|'
mutate cyc_dg_wait      cyclemodel cyclemodel.cpp 's|c == DG ? dg_done : sr_done;|c == DG ? ld_done : sr_done;|'
mutate cyc_srcbuf       cyclemodel cyclemodel.cpp 's|t.target(arms, tr.words(), eb, cg.sb_en != 0);|t.target(arms, tr.words(), eb, false);|'
mutate cyc_decode_rule  cyclemodel cyclemodel.cpp 's|if (dc > busy) { run.b.decode_stall += dc - busy; cur_end += dc - busy; }|(void)dc;|'
mutate cyc_pack_bd      cyclemodel cyclemodel.cpp 's|const uint32_t w_eff = var.pack_bd ? d.dw : d.w;|const uint32_t w_eff = d.w;|'
mutate cyc_diag_pipe    cyclemodel cyclemodel.cpp 's|diag_free = (var.diag_pipe \&\& (!var.pipe_max_w \|\| w_eff <= var.pipe_max_w)) ? ds + std::max<u64>(1, w_eff) : de;|diag_free = de;|'
mutate cyc_port         cyclemodel cyclemodel.cpp 's|extra += q.front().n;|extra += 0;|'
mutate cyc_sr           cyclemodel cyclemodel.cpp 's|sr_prev = std::max(sr_prev, start + o_op + m.n_vec);|sr_prev = std::max(sr_prev, mem_issue_end + P.hbm_lat);|'
mutate cyc_pivchk       cyclemodel cyclemodel.cpp 's|+ xfer_cycles(P.rd_bw, bytes, bytes, P.freq_mhz) + xfer_cycles(P.wr_bw, bytes, bytes, P.freq_mhz);|+ xfer_cycles(P.rd_bw, bytes, bytes, P.freq_mhz);|'
mutate cyc_lpool        cyclemodel cyclemodel.cpp 's|if (L_pool) L_rmw = L_exec + L_pool;|if (L_pool) L_rmw = L_exec + L_pool + 1;|'
# allocation policies, merging, symbolic closure
mutate nextfit_ptr      planner planner.cpp  's|nf_ptr\[c\] = uint32_t(off) + nvec\[y\];|nf_ptr[c] = 0;|'
mutate earliest_policy  planner planner.cpp  's|if (earliest) off = ba\[c\].find_earliest(nvec\[y\]);|if (earliest) off = tree[c].find(nvec[y]);|'
mutate merge_cost       planner planner.cpp  's|if (vnew - vold <= opt.merge_alpha \* vold)|if (vnew - vold < opt.merge_alpha * vold)|'
mutate no_closure       planner planner.cpp  's|        if (rep.merged) {|        if (false) {|'
mutate merge_width_cap  planner planner.cpp  's|cur.w + width\[t\] <= MAX_W;|cur.w + width[t] <= MAX_W + 1;|'
mutate planner_diag_w   planner planner.cpp  's|pack_dw = std::max(pack_dw, size);|pack_dw = pack_w;|'
mutate unit_run         planner planner.cpp  's|e - b >= std::max<uint32_t>(1, opt.unit_run_min)|e - b > std::max<uint32_t>(1, opt.unit_run_min)|'
echo
if [ $bad -eq 0 ]; then echo "ALL MUTATIONS DETECTED"; else echo "SOME MUTATIONS WERE NOT DETECTED"; fi
exit $bad
