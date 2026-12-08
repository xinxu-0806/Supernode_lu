// Self-test for spec_check. Structures are built by hand; every expected number is derived by hand in the comments.
#undef NDEBUG
#include "spec_check.h"
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

static int checks = 0;
#define EXPECT(cond, what) do { ++checks; if (!(cond)) { std::printf("CHECK FAILED: %s  (%s:%d)\n", what, __FILE__, __LINE__); std::exit(1); } } while (0)

struct Example {   // same helper as test_row_compressed.cpp: scalar structure -> Symbolic_Matrix + SupernodePlan
    std::ostringstream out, err; Symbolic_Matrix sym; SupernodePlan plan;
    Example(std::vector<int> ptr, const std::set<std::pair<int, int>>& e) : sym(unsigned(ptr.back()), out, err) {
        const int n = ptr.back(), S = int(ptr.size()) - 1;
        sym.sym_c_ptr.assign(n + 1, 0); sym.l_col_ptr.assign(n, 0);
        for (int c = 0; c < n; ++c) { for (int r = 0; r < n; ++r) if (e.count({r, c})) { if (r == c) sym.l_col_ptr[c] = sym.sym_r_idx.size(); sym.sym_r_idx.push_back(r); } sym.sym_c_ptr[c + 1] = sym.sym_r_idx.size(); }
        sym.csr_r_ptr.assign(n + 1, 0);
        for (int r = 0; r < n; ++r) { for (int c = r + 1; c < n; ++c) if (e.count({r, c})) sym.csr_c_idx.push_back(c); sym.csr_r_ptr[r + 1] = sym.csr_c_idx.size(); }
        sym.nnz = sym.sym_r_idx.size();
        plan.ptr = ptr; for (int s = 0; s < S; ++s) plan.width.push_back(ptr[s + 1] - ptr[s]);
        plan.block_ptr.push_back(0); size_t off = 0;
        for (int s = 0; s < S; ++s) {
            for (int r = 0; r < S; ++r) { bool any = false;
                for (int c = ptr[s]; c < ptr[s + 1] && !any; ++c) for (int x = ptr[r]; x < ptr[r + 1]; ++x) if (e.count({x, c})) { any = true; break; }
                if (any) { plan.block_rows.push_back(r); plan.offsets.push_back(off); off += size_t(plan.width[r]) * plan.width[s]; } }
            plan.block_ptr.push_back(plan.block_rows.size());
        }
    }
};
static std::set<std::pair<int, int>> dense_blocks(const std::vector<int>& ptr, const std::vector<std::pair<int, int>>& blocks) {
    std::set<std::pair<int, int>> e;
    for (auto b : blocks) for (int r = ptr[b.first]; r < ptr[b.first + 1]; ++r) for (int c = ptr[b.second]; c < ptr[b.second + 1]; ++c) e.insert({r, c});
    return e;
}
static const SpecSubhead* find(const std::vector<SpecSubhead>& v, unsigned s, unsigned o) { for (auto& h : v) if (h.s == s && h.o == o) return &h; return nullptr; }
static bool eq(const std::vector<unsigned>& a, std::vector<unsigned> b) { return a == b; }
static unsigned long long violations(const SpecCheckResult& r) {
    return r.v_stream_not_in_target + r.v_hres_not_stream_prefix + r.v_hstream_derivation + r.v_vres_not_contiguous + r.v_mask_popcount + r.v_width + r.v_stream_not_suffix;
}

int main() {
    SpecCheckMeta meta;
    // ---- 7x7 (DESIGN_v0 section 5, corrected): widths 2,1,2,2; block columns S0 {0,2,3}, S1 {1,2}, S2 {0,1,2,3}, S3 {0,2,3}; blocks full. ----
    //  Lists (global indices): R_0 = {3,4,5,6}, C_0 = {3,4,5,6}; R_1 = C_1 = {3,4}; R_2 = C_2 = {5,6}; S3 has none.
    //  Pairs (4): S0->S2, S0->S3, S1->S2, S2->S3. Groups (sources with a target): S0, S1, S2 = 3. Vertical arms 4; horizontal arms with a stream: 1 (S0->S2).
    //  Resident-non-zero arms with an empty stream (SPEC 4.2 is silent): L(S3,S0) in S0->S3, L(S2,S1) in S1->S2, L(S3,S2) in S2->S3 = 3.
    //  S0->S2 (o = S2: cols/rows 3,4; end 5): vmask = bits for columns 3,4 in C_0 = 0b11; hmask = rows 3,4 in R_0 = 0b11;
    //    vertical resident start = index of column 3 in C_0 = 0; vertical stream = rows >= 3 = all of R_0: start 0, length 4;
    //    horizontal resident start (actual) = 0 = vertical stream start; horizontal stream = columns >= 5: start 2, length 2;
    //    derived horizontal stream start = 0 + popcount(0b11) = 2. Target positions: rows 3,4 -> diagonal 0,1; rows 5,6 -> 2 + {0,1} = 2,3: [0,1,2,3]; columns 5,6 -> C_2 = {5,6}: [0,1].
    //  S0->S3 (o = S3: 5,6; end 7): masks 0b11, 0b11; vertical resident start = index of column 5 in C_0 = 2; vertical stream start 2, length 2;
    //    horizontal stream = columns >= 7: start 4 (the end), length 0; derived = 2 + 2 = 4. positions [0,1].
    //  S1->S2: s = S1 (w1), R_1 = C_1 = {3,4}: masks 0b11; vertical resident start 0; stream start 0, length 2; horizontal stream start 2 (end), derived 0 + 2 = 2. positions [0,1].
    //  S2->S3: R_2 = C_2 = {5,6}: masks 0b11; resident start 0; stream start 0, length 2; horizontal stream start 2; positions [0,1].
    //  SPEC 5.4 payload: S0->S2 vertical [0,1,2,3] = one segment word (4 bytes) vs positions 2 words (8); horizontal [0,1]: segment 4 vs positions 4 (tie -> segment);
    //  the other three arms [0,1]: 4 vs 4 -> segment. Best = 5 * 4 = 20 bytes (seg total 20, position total 8+4+4+4+4 = 24), all 5 arms choose segments.
    //  FACT: n_vec = w + |R| + |C|: S0 2+4+4 = 10, S1 1+2+2 = 5, S2 2+2+2 = 6, S3 2; bytes n_vec*w*4 = 80, 20, 48, 16 = 164 (= V_row*4);
    //  aligned to 64 bytes: 128 + 64 + 64 + 64 = 320. Largest L shape 10 addresses.
    //  Address-based active set: updated owners S2 on [0,2] (6 addresses) and S3 on [0,3] (2): live 8 at steps 0..2 -> peak 8 at step 0;
    //  with the never-updated shape being factored: step 0 adds S0 (10) = 18, step 1 adds S1 (5) = 13 -> 18.
    {
        std::vector<int> ptr{0, 2, 3, 5, 7};
        Example x(ptr, dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}}));
        std::vector<SpecSubhead> f;
        auto r = hislu_spec_check(x.plan, x.sym, nullptr, meta, &f);
        EXPECT(r.done && r.supernodes == 4 && r.groups == 3 && r.pairs == 4 && r.arms_v == 4 && r.arms_h == 1, "7x7 groups, pairs, arms");
        EXPECT(r.arms_empty_stream == 3, "7x7 arms with a non-zero resident matrix and an empty stream");
        EXPECT(violations(r) == 0, "7x7 no violations of the SPEC assumptions");
        const SpecSubhead* a = find(f, 0, 2); const SpecSubhead* b = find(f, 0, 3); const SpecSubhead* c = find(f, 1, 2); const SpecSubhead* d = find(f, 2, 3);
        EXPECT(a && b && c && d && f.size() == 4, "7x7 four sub-heads");
        EXPECT(a->vmask == 3 && a->hmask == 3 && a->vres0 == 0 && a->vstream == 0 && a->vstream_len == 4 && a->hres0 == 0 && a->hstream == 2 && a->hstream_len == 2, "7x7 S0->S2 fields");
        EXPECT(a->derived_hres0 == 0 && a->derived_hstream == 2, "7x7 S0->S2 derived fields");
        EXPECT(eq(a->vpos, {0, 1, 2, 3}) && eq(a->hpos, {0, 1}), "7x7 S0->S2 target positions");
        EXPECT(b->vmask == 3 && b->hmask == 3 && b->vres0 == 2 && b->vstream == 2 && b->vstream_len == 2 && b->hstream == 4 && b->hstream_len == 0 && b->derived_hstream == 4 && !b->horizontal, "7x7 S0->S3 fields");
        EXPECT(eq(b->vpos, {0, 1}) && b->hpos.empty(), "7x7 S0->S3 target positions");
        EXPECT(c->vmask == 3 && c->vres0 == 0 && c->vstream == 0 && c->vstream_len == 2 && c->hstream == 2 && c->derived_hstream == 2 && eq(c->vpos, {0, 1}), "7x7 S1->S2 fields");
        EXPECT(d->vmask == 3 && d->vres0 == 0 && d->vstream == 0 && d->vstream_len == 2 && d->hstream == 2 && d->derived_hstream == 2 && eq(d->vpos, {0, 1}), "7x7 S2->S3 fields");
        EXPECT(r.desc_seg_bytes == 20 && r.desc_pos_bytes == 24 && r.desc_best_bytes == 20 && r.arms_seg_chosen == 5 && r.arms_pos_chosen == 0, "7x7 SPEC 5.4 payload bytes");
        EXPECT(r.fact_bytes_packed == 164 && r.fact_bytes_aligned == 320 && r.max_nvec == 10, "7x7 FACT bytes and largest shape");
        EXPECT(r.peak_addr_updated == 8 && r.peak_addr_step == 0 && r.peak_addr_with_transient == 18, "7x7 address-based active-set peak");
        EXPECT(r.arms_pos_over_65535 == 0 && r.shapes_over_pool == 0, "7x7 no 16-bit position or pool overflow");
        //  Pool-capacity supplement at the peak moment (step 0, 18 addresses: S2 6 + S3 2 live, S0 10 being factored; all widths 2):
        //  (a) elements: (6+2+10) vectors * 2 * 4 bytes = 144; (b) 18 * 64 = 1152; (c) all 18 addresses belong to shapes of width <= 4;
        //  (d) floor(16/2) = 8 vectors per address: ceil(6/8) + ceil(2/8) + ceil(10/8) = 1 + 1 + 2 = 4 addresses (also the peak of the packed measure: step 1 has 1+1+1 = 3).
        EXPECT(r.peak_step_transient == 0 && r.peak_elem_bytes == 144 && r.peak_addr_bytes == 1152 && r.peak_addr_w4 == 18, "7x7 peak moment (a), (b), (c)");
        EXPECT(r.packed_at_peak_step == 4 && r.packed_peak == 4 && r.packed_peak_step == 0, "7x7 peak moment (d)");
    }
    // ---- 5x5: widths 2,3, full blocks. R_0 = C_0 = {2,3,4}. One pair S0->S1 (o: 2..4, w 3): masks 0b111, vertical resident start 0, stream start 0 length 3,
    //  horizontal stream start 3 (end) length 0 (derived 0 + 3); positions [0,1,2] (one segment word, 4 bytes, vs 2 words = 8). Empty-stream resident: L(S1,S0). FACT: n_vec S0 = 2+3+3 = 8, S1 = 3 -> 64+36 = 100 = V_row*4. ----
    {
        std::vector<int> ptr{0, 2, 5};
        Example x(ptr, dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}}));
        std::vector<SpecSubhead> f;
        auto r = hislu_spec_check(x.plan, x.sym, nullptr, meta, &f);
        EXPECT(r.pairs == 1 && r.arms_v == 1 && r.arms_h == 0 && r.arms_empty_stream == 1 && violations(r) == 0, "5x5 counts and no violations");
        EXPECT(f.size() == 1 && f[0].vmask == 7 && f[0].hmask == 7 && f[0].vres0 == 0 && f[0].vstream == 0 && f[0].vstream_len == 3 && f[0].hstream == 3 && f[0].derived_hstream == 3 && eq(f[0].vpos, {0, 1, 2}), "5x5 sub-head fields");
        EXPECT(r.desc_best_bytes == 4 && r.desc_pos_bytes == 8 && r.fact_bytes_packed == 100, "5x5 payload and FACT bytes");
        EXPECT(r.fact_bytes_aligned == 64 + 64 && r.max_nvec == 8, "5x5 aligned FACT (64 + 36 -> 128) and largest shape");
    }
    // ---- an example that VIOLATES the fill closure (to prove the checker reports violations): n = 6, widths 2,2,2.
    //  S0: L rows {2,4}, U cols {2}; S1: diagonal only (its panel misses row 4); S2: diagonal. APPLY(S0->S1): vertical stream rows {2,4}; row 4 is not in S1's panel -> 1 violation. ----
    {
        std::set<std::pair<int, int>> e;
        for (int b = 0; b < 3; ++b) for (int r = 2 * b; r < 2 * b + 2; ++r) for (int c = 2 * b; c < 2 * b + 2; ++c) e.insert({r, c});
        for (int c : {0, 1}) { e.insert({2, c}); e.insert({4, c}); }
        for (int r : {0, 1}) e.insert({r, 2});
        Example x({0, 2, 4, 6}, e);
        auto r = hislu_spec_check(x.plan, x.sym, nullptr, meta, nullptr);
        EXPECT(r.v_stream_not_in_target == 1, "a stream row missing from the target panel is reported (1 violation)");
    }
    // ---- chain: S0 updates only S1, S1 updates only S2 (n = 6, widths 2,2,2); the address peak is at a later step. ----
    //  L: cols 0,1 rows {2,3}; cols 2,3 rows {4,5}. U: rows 0,1 cols {2,3}; rows 2,3 cols {4,5}. R_0 = C_0 = {2,3}, R_1 = C_1 = {4,5}.
    //  n_vec: S0 2+2+2 = 6, S1 6, S2 2. Updated owners: S1 on [0,1] (6 addresses), S2 on [1,2] (2): live t0 6, t1 6+2 = 8, t2 2 -> peak 8 at step 1.
    //  With the never-updated S0 being factored at step 0: 6 + 6 = 12 -> 12. Groups 2, pairs 2.
    {
        std::set<std::pair<int, int>> e;
        for (int b = 0; b < 3; ++b) for (int r = 2 * b; r < 2 * b + 2; ++r) for (int c = 2 * b; c < 2 * b + 2; ++c) e.insert({r, c});
        for (int c : {0, 1}) { e.insert({2, c}); e.insert({3, c}); }
        for (int c : {2, 3}) { e.insert({4, c}); e.insert({5, c}); }
        for (int r : {0, 1}) { e.insert({r, 2}); e.insert({r, 3}); }
        for (int r : {2, 3}) { e.insert({r, 4}); e.insert({r, 5}); }
        Example x({0, 2, 4, 6}, e);
        auto r = hislu_spec_check(x.plan, x.sym, nullptr, meta, nullptr);
        EXPECT(r.groups == 2 && r.pairs == 2 && violations(r) == 0, "chain: groups, pairs, no violations");
        EXPECT(r.peak_addr_updated == 8 && r.peak_addr_step == 1 && r.peak_addr_with_transient == 12, "chain: address-based peak at step 1 (8) and with the transient shape (12)");
        // FACT: n_vec*w*4 = 48, 48, 16 -> packed 112; aligned 64 + 64 + 64 = 192
        EXPECT(r.fact_bytes_packed == 112 && r.fact_bytes_aligned == 192, "chain: FACT bytes");
        //  Peak moment step 0: S1 (6 addresses, w2) + S0 being factored (6, w2): (a) 12 * 2 * 4 = 96; (b) 12 * 64 = 768; (c) 12 of 12; (d) 8 vectors per address: 1 + 1 = 2.
        EXPECT(r.peak_step_transient == 0 && r.peak_elem_bytes == 96 && r.peak_addr_bytes == 768 && r.peak_addr_w4 == 12 && r.packed_at_peak_step == 2 && r.packed_peak == 2, "chain: peak moment");
    }
    // ---- lower-only source: n = 4, widths 2,2; S0 has L(S1,S0) but no U(S0,S1): no APPLY target, so no group. ----
    {
        std::set<std::pair<int, int>> e = dense_blocks({0, 2, 4}, {{0, 0}, {1, 1}});
        for (int c : {0, 1}) { e.insert({2, c}); e.insert({3, c}); }
        Example x({0, 2, 4}, e);
        auto r = hislu_spec_check(x.plan, x.sym, nullptr, meta, nullptr);
        EXPECT(r.pairs == 0 && r.groups == 0 && r.arms_v == 0 && r.arms_h == 0, "lower-only source has no target and no group");
    }
    // ---- mixed widths: n = 7, widths 5 and 2, full blocks. R_0 = C_0 = {5,6}: n_vec S0 = 5 + 2 + 2 = 9 (w 5), S1 = 2 (w 2). One pair S0->S1.
    //  Peak moment step 0: S1 live (2 addresses) + S0 being factored (9): 11 addresses. (a) (2*2 + 9*5) * 4 = 196 bytes; (b) 11 * 64 = 704;
    //  (c) only S1 has width <= 4: 2 of 11 addresses; (d) S1: 8 vectors per address -> 1; S0: floor(16/5) = 3 per address -> ceil(9/3) = 3: total 4 (also the packed peak).
    {
        std::vector<int> ptr{0, 5, 7};
        Example x(ptr, dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}}));
        auto r = hislu_spec_check(x.plan, x.sym, nullptr, meta, nullptr);
        EXPECT(r.pairs == 1 && r.peak_addr_with_transient == 11 && r.peak_step_transient == 0, "mixed widths: 11 addresses at step 0");
        EXPECT(r.peak_elem_bytes == 196 && r.peak_addr_bytes == 704 && r.peak_addr_w4 == 2, "mixed widths: (a), (b), (c)");
        EXPECT(r.packed_at_peak_step == 4 && r.packed_peak == 4 && r.packed_peak_step == 0, "mixed widths: (d)");
    }
    // ---- width boundary: n = 9, widths 4 and 5, full blocks. R_0 = C_0 = {4..8}: n_vec S0 = 4 + 5 + 5 = 14 (w 4), S1 = 5 (w 5). One pair S0->S1.
    //  Peak moment step 0: S1 live (5) + S0 being factored (14) = 19 addresses. (a) (5*5 + 14*4) * 4 = 324 bytes; (b) 19 * 64 = 1216;
    //  (c) width <= 4 includes w = 4: S0's 14 of 19 addresses; (d) S1: floor(16/5) = 3 per address -> ceil(5/3) = 2; S0: floor(16/4) = 4 -> ceil(14/4) = 4: total 6.
    {
        std::vector<int> ptr{0, 4, 9};
        Example x(ptr, dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}}));
        auto r = hislu_spec_check(x.plan, x.sym, nullptr, meta, nullptr);
        EXPECT(r.pairs == 1 && r.peak_addr_with_transient == 19 && r.peak_step_transient == 0, "width boundary: 19 addresses at step 0");
        EXPECT(r.peak_elem_bytes == 324 && r.peak_addr_bytes == 1216 && r.peak_addr_w4 == 14, "width boundary: (a), (b), (c) with w = 4 counted");
        EXPECT(r.packed_at_peak_step == 6 && r.packed_peak == 6 && r.packed_peak_step == 0, "width boundary: (d)");
    }
    std::printf("%d spec-check checks passed\nALL SPEC-CHECK CHECKS PASSED\n", checks);
}
