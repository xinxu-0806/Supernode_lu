#include "spec_check.h"
#include "analysis/supernode/structure.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {
struct Lists { std::vector<uint64_t> ptr; std::vector<uint32_t> idx;
    const uint32_t* b(unsigned s) const { return idx.data() + ptr[s]; }
    const uint32_t* e(unsigned s) const { return idx.data() + ptr[s + 1]; }
    size_t n(unsigned s) const { return ptr[s + 1] - ptr[s]; } };
struct Union { std::vector<uint32_t> cur, tmp;
    void add(const uint32_t* b, const uint32_t* e, bool first) {
        if (first) { cur.assign(b, e); return; }
        if (size_t(e - b) == cur.size() && std::equal(b, e, cur.begin())) return;
        tmp.clear(); std::set_union(cur.begin(), cur.end(), b, e, std::back_inserter(tmp)); cur.swap(tmp); } };
}

SpecCheckResult hislu_spec_check(const SupernodePlan& plan, const Symbolic_Matrix& a, const char* out_dir, const SpecCheckMeta& meta,
                                 std::vector<SpecSubhead>* fields) {
    SpecCheckResult res;
    const unsigned count = plan.width.size();
    res.supernodes = count;
    Lists R, C;
    R.ptr.assign(count + 1, 0); C.ptr.assign(count + 1, 0);
    Union un;
    for (unsigned s = 0; s < count; ++s) {
        const unsigned first = plan.ptr[s], last = plan.ptr[s + 1];
        bool f = true;
        for (unsigned c = first; c < last; ++c) {
            const uint32_t* b = a.sym_r_idx.data() + a.l_col_ptr[c] + 1; const uint32_t* e = a.sym_r_idx.data() + a.sym_c_ptr[c + 1];
            un.add(std::lower_bound(b, e, last), e, f); f = false;
        }
        R.idx.insert(R.idx.end(), un.cur.begin(), un.cur.end()); R.ptr[s + 1] = R.idx.size();
        f = true;
        for (unsigned r = first; r < last; ++r) {
            const uint32_t* b = a.csr_c_idx.data() + (a.csr_diag_ptr.empty() ? a.csr_r_ptr[r] : a.csr_diag_ptr[r] + 1); const uint32_t* e = a.csr_c_idx.data() + a.csr_r_ptr[r + 1];
            un.add(std::lower_bound(b, e, last), e, f); f = false;
        }
        C.idx.insert(C.idx.end(), un.cur.begin(), un.cur.end()); C.ptr[s + 1] = C.idx.size();
        const unsigned long long nvec = plan.width[s] + R.n(s) + C.n(s);
        res.max_nvec = std::max<unsigned long long>(res.max_nvec, nvec);
        res.shapes_over_pool += nvec > meta.pool_addr;
        res.v_width += plan.width[s] > 16;
        res.fact_bytes_packed += nvec * plan.width[s] * 4;
        res.fact_bytes_aligned += (nvec * plan.width[s] * 4 + 63) / 64 * 64;
    }
    BlockRows rows = transpose_blocks(plan);
    std::vector<unsigned> first_update(count, ~0u);
    auto in_list = [](const uint32_t* b, const uint32_t* e, uint32_t v) { return std::binary_search(b, e, v); };
    auto pos_bytes = [&](const std::vector<unsigned>& p) { for (unsigned x : p) if (x > 65535) return false; return true; };
    for (unsigned s = 0; s < count && res.work <= meta.max_work; ++s) {
        const unsigned* lb = plan.block_rows.data() + plan.block_ptr[s]; const unsigned* le = plan.block_rows.data() + plan.block_ptr[s + 1];
        const unsigned* lbeg = std::upper_bound(lb, le, s);
        const unsigned* ub = rows.columns.data() + rows.ptr[s]; const unsigned* ue = rows.columns.data() + rows.ptr[s + 1];
        const unsigned* ubeg = std::upper_bound(ub, ue, s);
        if (lbeg == le && ubeg == ue) continue;
        std::vector<unsigned> owners(lbeg, le); owners.insert(owners.end(), ubeg, ue);
        std::sort(owners.begin(), owners.end()); owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
        const unsigned max_l = lbeg == le ? 0 : *(le - 1), max_u = ubeg == ue ? 0 : *(ue - 1);
        const uint32_t *Rb = R.b(s), *Re = R.e(s), *Cb = C.b(s), *Ce = C.e(s);
        bool group_has_target = false;
        for (unsigned o : owners) {
            const bool o_in_L = std::binary_search(lbeg, le, o), o_in_U = std::binary_search(ubeg, ue, o);
            const bool vert = o_in_U && lbeg != le && max_l >= o, horz = o_in_L && ubeg != ue && max_u > o;
            if (!vert && !horz) continue;
            group_has_target = true; ++res.pairs;
            if (first_update[o] == ~0u) first_update[o] = s;
            SpecSubhead h; h.s = s; h.o = o; h.vertical = vert; h.horizontal = horz;
            const unsigned wo = plan.width[o], start = plan.ptr[o], end = plan.ptr[o + 1];
            // ---- fields as SPEC 5.3 defines them, computed independently from the sorted lists ----
            const uint32_t* vr = std::lower_bound(Rb, Re, (uint32_t)start);          // first row >= start(o)
            const uint32_t* hc = std::lower_bound(Cb, Ce, (uint32_t)end);            // first column >= end(o) (> last column of o)
            const uint32_t* vc = std::lower_bound(Cb, Ce, (uint32_t)start);          // first column >= start(o)
            for (unsigned j = 0; j < wo && j < 32; ++j) if (in_list(Cb, Ce, start + j)) h.vmask |= 1u << j;
            for (unsigned i = 0; i < wo && i < 32; ++i) if (in_list(Rb, Re, start + i)) h.hmask |= 1u << i;
            h.vres0 = vc - Cb; h.vstream = vr - Rb; h.vstream_len = Re - vr;
            h.hres0 = vr - Rb;                              // actual first resident row of L(o,s) is the first row >= start(o)
            h.hstream = hc - Cb; h.hstream_len = Ce - hc;
            h.derived_hres0 = h.vstream;                    // SPEC: horizontal resident start = vertical stream start
            h.derived_hstream = h.vres0 + __builtin_popcount(h.vmask);   // SPEC: vertical resident start + popcount(vertical mask)
            // ---- checks ----
            { // SPEC 5.3: the horizontal resident vectors L(o,s) are exactly the first popcount(hmask) vectors of the vertical stream
                const unsigned hc_ = __builtin_popcount(h.hmask); unsigned long long k = 0; bool ok = h.derived_hres0 == h.hres0;
                for (unsigned i = 0; i < wo; ++i) if (h.hmask >> i & 1) { if (h.vstream + k >= (unsigned long long)(Re - Rb) || Rb[h.vstream + k] != start + i) ok = false; ++k; }
                if (h.vstream + hc_ < (unsigned long long)(Re - Rb) && Rb[h.vstream + hc_] < end) ok = false;   // no further row of o's diagonal range may follow
                if (!ok) ++res.v_hres_not_stream_prefix;
            }
            if (h.derived_hstream != h.hstream) ++res.v_hstream_derivation;
            { // resident vectors of the vertical arm = C_s entries in [start, end), contiguous from vres0
                unsigned long long k = 0; bool ok = true;
                for (unsigned j = 0; j < wo; ++j) if (h.vmask >> j & 1) { if (h.vres0 + k >= (unsigned long long)(Ce - Cb) || Cb[h.vres0 + k] != start + j) ok = false; ++k; }
                if (!ok || (h.vres0 + k < (unsigned long long)(Ce - Cb) && Cb[h.vres0 + k] < end)) ++res.v_vres_not_contiguous;
            }
            if (__builtin_popcount(h.vmask) > (int)wo || __builtin_popcount(h.hmask) > (int)wo) ++res.v_mask_popcount;
            if (vert && h.vmask == 0) ++res.v_mask_popcount;       // an emitted vertical arm needs a non-zero resident matrix
            if (horz && h.hmask == 0) ++res.v_mask_popcount;
            // ---- target positions ----
            if (vert) {
                ++res.arms_v;
                const uint32_t *tb = R.b(o), *te = R.e(o); const uint32_t* hint = tb;
                for (const uint32_t* p = vr; p != Re; ++p) {
                    unsigned pos;
                    if (*p < end) pos = *p - start; else { hint = std::lower_bound(hint, te, *p); if (hint == te || *hint != *p) ++res.v_stream_not_in_target; pos = wo + (hint - tb); }
                    h.vpos.push_back(pos);
                }
                res.work += Re - vr;
            }
            // a resident matrix that is non-zero but whose arm is not emitted because its stream is empty (SPEC 4.2 only says "M all zero: not emitted")
            if ((o_in_U && !vert) || (o_in_L && !horz)) ++res.arms_empty_stream;
            if (horz) {
                {
                    ++res.arms_h;
                    const uint32_t *tb = C.b(o), *te = C.e(o); const uint32_t* hint = tb;
                    for (const uint32_t* p = hc; p != Ce; ++p) { hint = std::lower_bound(hint, te, *p); if (hint == te || *hint != *p) ++res.v_stream_not_in_target; h.hpos.push_back(hint - tb); }
                    res.work += Ce - hc;
                }
            }
            // ---- SPEC 5.4 descriptor bytes, per arm: segment words (target start 20 bits, length 12 bits, split at 4095) vs 16-bit positions ----
            for (const std::vector<unsigned>* arm : {&h.vpos, &h.hpos}) {
                if (arm->empty()) continue;
                unsigned long long segs = 0; long long prev = -2, len = 0;
                for (unsigned x : *arm) { if ((long long)x != prev + 1 || len == 4095) { ++segs; len = 0; } ++len; prev = x; }
                const unsigned long long seg_bytes = 4 * segs, pos_bytes_ = pos_bytes(*arm) ? 4 * ((arm->size() + 1) / 2) : ~0ull;
                if (!pos_bytes(*arm)) ++res.arms_pos_over_65535;
                res.desc_seg_bytes += seg_bytes; res.desc_pos_bytes += pos_bytes_ == ~0ull ? seg_bytes : pos_bytes_;
                if (pos_bytes_ < seg_bytes) { res.desc_best_bytes += pos_bytes_; ++res.arms_pos_chosen; } else { res.desc_best_bytes += seg_bytes; ++res.arms_seg_chosen; }
            }
            if (fields) fields->push_back(h);
            // stream "to the end of the list": by construction the stream runs from its start to the end; verify the lengths add up
            if (h.vstream + h.vstream_len != (unsigned long long)(Re - Rb) || h.hstream + h.hstream_len != (unsigned long long)(Ce - Cb)) ++res.v_stream_not_suffix;
        }
        res.groups += group_has_target;
    }
    res.done = res.work <= meta.max_work;
    // ---- address-based active set (SPEC 3.3) ----
    if (res.done) {
        std::vector<long long> d1(count + 1, 0), de(count + 1, 0), d4(count + 1, 0), dp(count + 1, 0);
        std::vector<long long> nv(count), el(count), a4(count), pk(count);
        for (unsigned o = 0; o < count; ++o) {
            const long long w = plan.width[o];
            nv[o] = w + (long long)R.n(o) + (long long)C.n(o);
            el[o] = nv[o] * w * 4;
            a4[o] = w <= 4 ? nv[o] : 0;
            const long long per = std::max(1LL, 16 / std::max(1LL, w));     // vectors per address when packing floor(16/w)
            pk[o] = (nv[o] + per - 1) / per;
        }
        for (unsigned o = 0; o < count; ++o) if (first_update[o] != ~0u) {
            d1[first_update[o]] += nv[o]; d1[o + 1] -= nv[o]; de[first_update[o]] += el[o]; de[o + 1] -= el[o];
            d4[first_update[o]] += a4[o]; d4[o + 1] -= a4[o]; dp[first_update[o]] += pk[o]; dp[o + 1] -= pk[o];
        }
        long long live = 0, lel = 0, l4 = 0, lp = 0, p1 = 0, p2 = 0, pp = 0; unsigned ps = 0, pts = 0, pps = 0;
        for (unsigned t = 0; t < count; ++t) {
            live += d1[t]; lel += de[t]; l4 += d4[t]; lp += dp[t];
            if (live > p1) { p1 = live; ps = t; }
            const bool transient = first_update[t] == ~0u;
            const long long with_t = live + (transient ? nv[t] : 0);
            if (with_t > p2) {
                p2 = with_t; pts = t;
                res.peak_elem_bytes = lel + (transient ? el[t] : 0); res.peak_addr_bytes = with_t * 64;
                res.peak_addr_w4 = l4 + (transient ? a4[t] : 0); res.packed_at_peak_step = lp + (transient ? pk[t] : 0);
            }
            const long long packed_t = lp + (transient ? pk[t] : 0);
            if (packed_t > pp) { pp = packed_t; pps = t; }
        }
        res.peak_addr_updated = p1; res.peak_addr_with_transient = p2; res.peak_addr_step = ps; res.peak_step_transient = pts;
        res.packed_peak = pp; res.packed_peak_step = pps;
    }
    if (out_dir) {
        const std::string dir(out_dir);
        FILE* f = std::fopen((dir + "/spec_check.csv").c_str(), "w");
        if (f) {
            std::fprintf(f, "matrix,ordering,W,done,supernodes,groups,pairs,arms_v,arms_h,arms_empty_stream,v_stream_not_in_target,v_hres_not_stream_prefix,v_hstream_derivation,"
                            "v_vres_not_contiguous,v_mask_popcount,v_width,v_stream_not_suffix,arms_pos_over_65535,max_nvec,shapes_over_pool,desc_seg_bytes,desc_pos_bytes,desc_best_bytes,"
                            "arms_pos_chosen,arms_seg_chosen,fact_bytes_packed,fact_bytes_aligned,peak_addr_updated,peak_addr_with_transient,peak_addr_step,pool_addr,"
                            "peak_step_transient,peak_elem_bytes,peak_addr_bytes,peak_addr_w4,packed_at_peak_step,packed_peak,packed_peak_step\n");
            std::fprintf(f, "%s,%s,%d,%d,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%u,%llu,%u,%llu,%llu,%llu,%llu,%llu,%u\n",
                         meta.matrix.c_str(), meta.ordering.c_str(), meta.width, res.done ? 1 : 0, res.supernodes, res.groups, res.pairs, res.arms_v, res.arms_h, res.arms_empty_stream,
                         res.v_stream_not_in_target, res.v_hres_not_stream_prefix, res.v_hstream_derivation, res.v_vres_not_contiguous, res.v_mask_popcount, res.v_width, res.v_stream_not_suffix,
                         res.arms_pos_over_65535, res.max_nvec, res.shapes_over_pool, res.desc_seg_bytes, res.desc_pos_bytes, res.desc_best_bytes, res.arms_pos_chosen, res.arms_seg_chosen,
                         res.fact_bytes_packed, res.fact_bytes_aligned, res.peak_addr_updated, res.peak_addr_with_transient, res.peak_addr_step, meta.pool_addr,
                         res.peak_step_transient, res.peak_elem_bytes, res.peak_addr_bytes, res.peak_addr_w4, res.packed_at_peak_step, res.packed_peak, res.packed_peak_step);
            std::fclose(f);
        }
    }
    return res;
}
