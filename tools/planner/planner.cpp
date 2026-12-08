// planner.cpp — static planner (see planner.h), ISA_v0.1. Early update only: APPLY_GROUP(s) directly follows TRSM(s).
//
// Timeline: COMP ordinals 1..N count TRSM and APPLY_GROUP instructions in stream order (shape t: TRSM, then APPLY_GROUP if it has targets);
//   DIAG(t) is the (t+1)-th DIAGQ instruction. fu(o) = ordinal of the first COMP instruction that touches o (the first group that updates o, else TRSM(o)),
//   lu(o) = ordinal of the last one (APPLY_GROUP(o) if it exists, else TRSM(o)); lu is unique per shape. (DIAG(o) lies between the last update of o and TRSM(o).)
//   A shape occupies pool addresses during [fu, lu]; an address range can be reused by y only if the previous occupant has lu < fu(y).
// Loads are issued in (fu, shape) order, stores in lu order; a LOAD waits for the STORE read-out of the last previous occupant of its addresses
// (SR >= ordinal), a STORE waits CP >= lu, DIAG(o) waits LD >= its load ordinal and CP >= max(last update of o, TRSM of the shape R positions earlier),
// TRSM(o) waits DG >= its ordinal, APPLY_GROUP waits LD >= load ordinal of every target. Stores are emitted lazily (just before the first load that needs
// their space) so that loads can run ahead of the stores. PIVCHK instructions (unit segments) follow the last LOAD, so that they never delay a LOAD.
#include "planner.h"
#include "static_check.h"
#include "analysis/supernode/structure.h"
#include "ordering/nested_dissection_ordering.h"
#include <algorithm>
#include <chrono>
#include <deque>
#include <cstdio>
#include <cstring>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>

namespace {
using std::vector;
constexpr uint32_t NONE = 0xFFFFFFFFu;

struct Lists {
    vector<uint64_t> ptr; vector<uint32_t> idx;
    const uint32_t* b(uint32_t t) const { return idx.data() + ptr[t]; }
    const uint32_t* e(uint32_t t) const { return idx.data() + ptr[t + 1]; }
    size_t n(uint32_t t) const { return ptr[t + 1] - ptr[t]; }
};
struct Union {
    vector<uint32_t> cur, tmp;
    void add(const uint32_t* b, const uint32_t* e, bool first) {
        if (first) { cur.assign(b, e); return; }
        if (size_t(e - b) == cur.size() && std::equal(b, e, cur.begin())) return;
        tmp.clear(); std::set_union(cur.begin(), cur.end(), b, e, std::back_inserter(tmp)); cur.swap(tmp);
    }
};

// First-fit allocator over [0, n) addresses: segment tree with (prefix, suffix, best) free runs and lazy assignment.
class FreeTree {
  public:
    explicit FreeTree(uint32_t n = 0) { reset(n); }
    void reset(uint32_t n) { n_ = n; size_t sz = 4 * size_t(std::max(n, 1u)); pre_.assign(sz, 0); suf_.assign(sz, 0); best_.assign(sz, 0); lazy_.assign(sz, -1); if (n) build(1, 0, n - 1); }
    uint32_t largest_free() const { return n_ ? best_[1] : 0; }
    int64_t find(uint32_t k) { return (n_ && best_[1] >= k) ? find(1, 0, n_ - 1, k) : -1; }
    // first run of k free addresses that starts at or after `from` (next-fit)
    int64_t find_from(uint32_t from, uint32_t k) { return (n_ && from < n_ && best_[1] >= k) ? find_ge(1, 0, n_ - 1, from, k) : -1; }
    void mark(uint32_t a, uint32_t len, bool used) { assign(1, 0, n_ - 1, a, a + len - 1, used ? 1 : 0); }
  private:
    void build(int x, uint32_t l, uint32_t r) { pre_[x] = suf_[x] = best_[x] = r - l + 1; if (l == r) return; uint32_t m = (l + r) / 2; build(2 * x, l, m); build(2 * x + 1, m + 1, r); }
    void apply(int x, uint32_t l, uint32_t r, int v) { uint32_t len = r - l + 1; pre_[x] = suf_[x] = best_[x] = v ? 0 : len; lazy_[x] = v; }
    void push(int x, uint32_t l, uint32_t r) { if (lazy_[x] >= 0) { uint32_t m = (l + r) / 2; apply(2 * x, l, m, lazy_[x]); apply(2 * x + 1, m + 1, r, lazy_[x]); lazy_[x] = -1; } }
    void pull(int x, uint32_t l, uint32_t r) {
        uint32_t m = (l + r) / 2, ll = m - l + 1, lr = r - m;
        pre_[x] = pre_[2 * x] == ll ? ll + pre_[2 * x + 1] : pre_[2 * x];
        suf_[x] = suf_[2 * x + 1] == lr ? lr + suf_[2 * x] : suf_[2 * x + 1];
        best_[x] = std::max({best_[2 * x], best_[2 * x + 1], suf_[2 * x] + pre_[2 * x + 1]});
    }
    void assign(int x, uint32_t l, uint32_t r, uint32_t ql, uint32_t qr, int v) {
        if (qr < l || r < ql) return;
        if (ql <= l && r <= qr) { apply(x, l, r, v); return; }
        push(x, l, r); uint32_t m = (l + r) / 2; assign(2 * x, l, m, ql, qr, v); assign(2 * x + 1, m + 1, r, ql, qr, v); pull(x, l, r);
    }
    int64_t find(int x, uint32_t l, uint32_t r, uint32_t k) {
        if (best_[x] < k) return -1;
        if (l == r) return l;
        push(x, l, r); uint32_t m = (l + r) / 2;
        if (best_[2 * x] >= k) return find(2 * x, l, m, k);
        if (suf_[2 * x] + pre_[2 * x + 1] >= k) return int64_t(m) - suf_[2 * x] + 1;
        return find(2 * x + 1, m + 1, r, k);
    }
    int64_t find_ge(int x, uint32_t l, uint32_t r, uint32_t ql, uint32_t k) {
        if (r < ql || best_[x] < k) return -1;
        if (l >= ql) return find(x, l, r, k);
        push(x, l, r); const uint32_t m = (l + r) / 2;
        int64_t res = find_ge(2 * x, l, m, ql, k); if (res >= 0) return res;
        if (ql <= m) { const uint32_t s = std::min<uint32_t>(suf_[2 * x], m - ql + 1); if (s && s + pre_[2 * x + 1] >= k) return int64_t(m) - s + 1; }
        return find_ge(2 * x + 1, m + 1, r, ql, k);
    }
    uint32_t n_; vector<uint32_t> pre_, suf_, best_; vector<int8_t> lazy_;
};

// Free blocks with release times, for the "earliest released first" policy: address-ordered map plus a set ordered by (release time, address).
// A coalesced block carries the latest release time of its parts (a LOAD must wait for all earlier occupants).
class BlockAlloc {
  public:
    void reset(uint32_t n) { blk_.clear(); byt_.clear(); if (n) { blk_[0] = {n, 0}; byt_.insert({0, 0}); } }
    int64_t find_earliest(uint32_t n, uint32_t scan_cap = 4096) const {
        uint32_t seen = 0;
        for (auto& e : byt_) { if (blk_.at(e.second).first >= n) return e.second; if (++seen >= scan_cap) break; }
        return -1;
    }
    void carve(uint32_t a, uint32_t n) {
        auto it = blk_.upper_bound(a); --it; const uint32_t ba = it->first, len = it->second.first, t = it->second.second;
        byt_.erase({t, ba}); blk_.erase(it);
        if (a > ba) put(ba, a - ba, t);
        if (a + n < ba + len) put(a + n, ba + len - a - n, t);
    }
    void release(uint32_t a, uint32_t n, uint32_t t) {
        auto nx = blk_.lower_bound(a);
        if (nx != blk_.end() && nx->first == a + n) { n += nx->second.first; t = std::max(t, nx->second.second); byt_.erase({nx->second.second, nx->first}); blk_.erase(nx); nx = blk_.lower_bound(a); }
        if (nx != blk_.begin()) { auto pv = std::prev(nx); if (pv->first + pv->second.first == a) { a = pv->first; n += pv->second.first; t = std::max(t, pv->second.second); byt_.erase({pv->second.second, pv->first}); blk_.erase(pv); } }
        put(a, n, t);
    }
  private:
    void put(uint32_t a, uint32_t n, uint32_t t) { blk_[a] = {n, t}; byt_.insert({t, a}); }
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> blk_; std::set<std::pair<uint32_t, uint32_t>> byt_;
};

// Arm fields of the pair (s -> o) from the sorted lists R_s, C_s (SPEC 4.2 / ISA_v0 5.2).
struct Arm {
    uint32_t vmask = 0, hmask = 0, vres0 = 0, vstream = 0, v_len = 0, hstream = 0, h_len = 0; bool v = false, h = false;
    uint32_t beats() const { return (v ? v_len : 0) + (h ? h_len : 0); }
};
Arm analyse(const uint32_t* Rb, uint32_t nR, const uint32_t* Cb, uint32_t nC, uint32_t start, uint32_t end) {
    Arm a;
    const uint32_t* vr = std::lower_bound(Rb, Rb + nR, start);
    for (const uint32_t* p = vr; p != Rb + nR && *p < end; ++p) a.hmask |= 1u << (*p - start);
    a.vstream = vr - Rb; a.v_len = nR - a.vstream;
    const uint32_t* vc = std::lower_bound(Cb, Cb + nC, start);
    for (const uint32_t* q = vc; q != Cb + nC && *q < end; ++q) a.vmask |= 1u << (*q - start);
    a.vres0 = vc - Cb; a.hstream = a.vres0 + __builtin_popcount(a.vmask); a.h_len = nC - a.hstream;
    a.v = a.vmask != 0 && a.v_len > 0; a.h = a.hmask != 0 && a.h_len > 0;
    return a;
}
// Descriptor of one arm: segments (one word per run, runs split at 4095) or positions (two per word); fewer words wins, tie -> segments.
uint32_t build_desc(const vector<uint32_t>& pos, vector<uint32_t>& words) {
    words.clear(); uint32_t run = 0, start = 0; long long prev = -2; bool all16 = true;
    for (uint32_t p : pos) {
        if (p > 65535) all16 = false;
        if ((long long)p != prev + 1 || run == isa::MAX_SEG_LEN) { if (run) words.push_back(start | (run << 20)); start = p; run = 0; }
        ++run; prev = p;
    }
    if (run) words.push_back(start | (run << 20));
    const size_t pos_words = (pos.size() + 1) / 2;
    if (all16 && pos_words < words.size()) {
        words.assign(pos_words, 0);
        for (size_t k = 0; k < pos.size(); ++k) words[k / 2] |= pos[k] << (16 * (k % 2));
        return 1;
    }
    return 0;
}
struct Canon {    // canonical waits (ISA_v0.1 3.1, per stream): ascending counter, one per counter, dropped when an earlier instruction of the stream already waited >= value
    uint32_t mx[isa::NCOUNTERS] = {0, 0, 0, 0, 0};
    uint32_t make(isa::Wait* out, const uint32_t need[isa::NCOUNTERS]) {
        uint32_t n = 0;
        for (uint32_t c = 0; c < isa::NCOUNTERS; ++c) if (need[c] > mx[c]) { if (n == 2) throw std::runtime_error("planner: more than 2 waits"); out[n++] = {c, need[c]}; mx[c] = need[c]; }
        return n;
    }
};
}  // namespace

PlanReport run_planner(const PlanInput& in, const PlanOptions& opt, PlanArtifacts* art) {
    using namespace isa;
    auto t_start = std::chrono::steady_clock::now();
    if (!in.plan || !in.sym) throw std::runtime_error("planner: plan and sym are required");
    const SupernodePlan& plan = *in.plan; const Symbolic_Matrix& sym = *in.sym;
    PlanReport rep; rep.n = in.n; rep.nnz_LU = sym.nnz;
    const uint32_t S0 = plan.width.size(); rep.supernodes_hislu = S0; rep.factors_before = S0;
    if (opt.pack_max_width > MAX_W) throw std::runtime_error("planner: pack width above 16");
    if (opt.ring_depth < 1 || opt.ring_depth > 64) throw std::runtime_error("planner: INV_RING_DEPTH must be 1..64");

    // ---------------- shapes: HiSLU supernodes, small BTF blocks packed ----------------
    vector<uint32_t> bb = in.btf_bounds; if (bb.size() < 2) bb = {0, in.n};
    struct Shape { uint32_t first, w; int64_t old; bool packed; uint32_t dw; };   // dw: width of the largest diagonal block (packs: the largest BTF block in the pack; otherwise w)
    vector<Shape> shp; vector<uint32_t> old2new(S0, NONE);
    vector<uint32_t> useg_first, useg_n;             // I1 unit segments (consecutive columns of a run of 1x1 BTF blocks; split at 2^20 - 1)
    {
        // I1: 1x1 BTF blocks that belong to a run of at least unit_run_min consecutive 1x1 blocks go to the batch pivot check
        vector<char> unit_batch(bb.size(), 0);
        if (opt.unit_btf_batch)
            for (size_t b = 0; b + 1 < bb.size(); ) {
                size_t e = b; while (e + 1 < bb.size() && bb[e + 1] - bb[e] == 1) ++e;
                if (e > b && e - b >= std::max<uint32_t>(1, opt.unit_run_min)) for (size_t q = b; q < e; ++q) unit_batch[q] = 1;
                b = e > b ? e : b + 1;
            }
        uint32_t s = 0, pack_first = 0, pack_w = 0, pack_dw = 0;
        auto flush = [&]() { if (pack_w) { shp.push_back({pack_first, pack_w, -1, true, pack_dw}); ++rep.packs; pack_w = 0; pack_dw = 0; } };
        for (size_t b = 0; b + 1 < bb.size(); ++b) {
            const uint32_t size = bb[b + 1] - bb[b]; ++rep.blocks_btf;
            const bool small = size <= opt.pack_max_block; rep.blocks_small += small; rep.blocks_size1 += size == 1;
            const uint32_t s_lo = s;
            while (s < S0 && uint32_t(plan.ptr[s]) < bb[b + 1]) { if (uint32_t(plan.ptr[s + 1]) > bb[b + 1] || uint32_t(plan.ptr[s]) < bb[b]) throw std::runtime_error("planner: a HiSLU supernode spans a BTF block boundary"); ++s; }
            if (unit_batch[b]) {   // I1: a 1x1 block handled by PIVCHK, not by DIAG / TRSM
                flush(); ++rep.unit_blocks;
                if (!useg_n.empty() && useg_first.back() + useg_n.back() == bb[b] && useg_n.back() < MAX20) ++useg_n.back(); else { useg_first.push_back(bb[b]); useg_n.push_back(1); }
                continue;
            }
            if (opt.pack_btf && small) {
                if (pack_w + size > opt.pack_max_width) flush();
                if (!pack_w) pack_first = bb[b];
                pack_w += size; pack_dw = std::max(pack_dw, size); ++rep.blocks_packed;
            } else {
                flush();
                for (uint32_t q = s_lo; q < s; ++q) { old2new[q] = shp.size(); shp.push_back({uint32_t(plan.ptr[q]), uint32_t(plan.width[q]), q, false, uint32_t(plan.width[q])}); }
            }
        }
        flush();
        if (s != S0) throw std::runtime_error("planner: supernodes outside the BTF block range");
    }
    uint32_t T = shp.size();
    vector<uint32_t> first(T), width(T);
    for (uint32_t t = 0; t < T; ++t) { first[t] = shp[t].first; width[t] = shp[t].w; }

    // ---------------- R_o, C_o ----------------
    Lists R, C; R.ptr.assign(T + 1, 0); C.ptr.assign(T + 1, 0);
    {
        Union un;
        for (uint32_t t = 0; t < T; ++t) {
            if (!shp[t].packed) {
                const uint32_t f = first[t], l = f + width[t];
                bool fl = true;
                for (uint32_t c = f; c < l; ++c) {
                    const uint32_t* b = sym.sym_r_idx.data() + sym.l_col_ptr[c] + 1; const uint32_t* e = sym.sym_r_idx.data() + sym.sym_c_ptr[c + 1];
                    un.add(std::lower_bound(b, e, l), e, fl); fl = false;
                }
                R.idx.insert(R.idx.end(), un.cur.begin(), un.cur.end());
                fl = true;
                for (uint32_t r = f; r < l; ++r) {
                    const uint32_t* b = sym.csr_c_idx.data() + (sym.csr_diag_ptr.empty() ? sym.csr_r_ptr[r] : sym.csr_diag_ptr[r] + 1); const uint32_t* e = sym.csr_c_idx.data() + sym.csr_r_ptr[r + 1];
                    un.add(std::lower_bound(b, e, l), e, fl); fl = false;
                }
                C.idx.insert(C.idx.end(), un.cur.begin(), un.cur.end());
            }
            R.ptr[t + 1] = R.idx.size(); C.ptr[t + 1] = C.idx.size();
        }
    }
    for (uint32_t t = 0; t < T; ++t) rep.stored_elements_premerge += uint64_t(width[t] + R.n(t) + C.n(t)) * width[t];
    vector<char> cross_of;   // per shape after the merge: it joined two ND regions
    // ---------------- relaxed merge of a child into its adjacent parent (opt.merge_alpha >= 0) ----------------
    // With opt.merge_siblings, two adjacent leaves (no shape updates them) with contiguous columns may also merge (I2).
    if (opt.merge_alpha >= 0) {
        vector<char> leaf(T, 1);
        if (opt.merge_siblings) {
            vector<uint32_t> cs(in.n, NONE); for (uint32_t t = 0; t < T; ++t) for (uint32_t c = first[t]; c < first[t] + width[t]; ++c) cs[c] = t;
            for (uint32_t t = 0; t < T; ++t) { for (const uint32_t* q = R.b(t); q != R.e(t); ++q) if (cs[*q] != NONE) leaf[cs[*q]] = 0; for (const uint32_t* q = C.b(t); q != C.e(t); ++q) if (cs[*q] != NONE) leaf[cs[*q]] = 0; }
        }
        bool cur_leaf = false;
        vector<Shape> nshp; Lists NR, NC; NR.ptr.assign(1, 0); NC.ptr.assign(1, 0);
        vector<uint32_t> cr, cc, tr_, tc_, mr, mc; Shape cur{0, 0, -1, false}; bool have = false, cur_merged = false, cur_cross = false; vector<char> grown;
        const auto& nreg = hislu_nested_node_to_region(); auto reg = [&](uint32_t col) { return col < nreg.size() ? nreg[col] : -1; };
        auto emit = [&]() { nshp.push_back(cur); grown.push_back(cur_merged); cross_of.push_back(cur_cross); cur_merged = false; cur_cross = false; NR.idx.insert(NR.idx.end(), cr.begin(), cr.end()); NR.ptr.push_back(NR.idx.size()); NC.idx.insert(NC.idx.end(), cc.begin(), cc.end()); NC.ptr.push_back(NC.idx.size()); have = false; };
        for (uint32_t t = 0; t < T; ++t) {
            if (shp[t].packed) { if (have) emit(); cr.clear(); cc.clear(); cur = shp[t]; have = true; emit(); continue; }
            tr_.assign(R.b(t), R.e(t)); tc_.assign(C.b(t), C.e(t));
            if (have) {
                const uint32_t qf = first[t], qe = qf + width[t];
                const bool parent = !cr.empty() && cr[0] >= qf && cr[0] < qe && cur.first + cur.w == qf && cur.w + width[t] <= MAX_W;
                const bool sibling = opt.merge_siblings && cur_leaf && leaf[t] && cur.first + cur.w == qf && cur.w + width[t] <= MAX_W;
                const bool cross = reg(cur.first) != reg(qf);
                if ((parent || sibling) && !(cross && opt.merge_same_region)) {
                    mr.clear(); mc.clear();
                    std::set_union(std::lower_bound(cr.begin(), cr.end(), qe), cr.end(), tr_.begin(), tr_.end(), std::back_inserter(mr));
                    std::set_union(std::lower_bound(cc.begin(), cc.end(), qe), cc.end(), tc_.begin(), tc_.end(), std::back_inserter(mc));
                    const double vold = double(cur.w + cr.size() + cc.size()) * cur.w + double(width[t] + tr_.size() + tc_.size()) * width[t];
                    const double vnew = double(cur.w + width[t] + mr.size() + mc.size()) * (cur.w + width[t]);
                    if (vnew - vold <= opt.merge_alpha * vold) { cur.w += width[t]; cur.dw = cur.w; cr.swap(mr); cc.swap(mc); ++rep.merged; if (!parent) ++rep.merged_siblings; cur_merged = true; if (cross) { cur_cross = true; ++rep.merged_cross; } cur_leaf = cur_leaf && leaf[t] && !parent; continue; }
                }
                emit();
            }
            cur = shp[t]; cr = tr_; cc = tc_; have = true; cur_leaf = leaf[t];
        }
        if (have) emit();
        shp.swap(nshp); R = std::move(NR); C = std::move(NC); T = shp.size();
        first.assign(T, 0); width.assign(T, 0); for (uint32_t t = 0; t < T; ++t) { first[t] = shp[t].first; width[t] = shp[t].w; }
        // Symbolic closure. A merged shape is a dense block, so L(r, child part) * U(parent part, c) creates fill (r, c) that the HiSLU structure of the
        // original partition does not have. Supernodal fill rule (the same rule the APPLY arms use): if C_s meets cols(o), every row of R_s >= end(o) is in R_o;
        // if R_s meets rows(o), every column of C_s >= end(o) is in C_o. Shapes whose lists equal the union of their parts already satisfy it for every
        // target (the original structure is closed), so only merged shapes and shapes that received new fill ("dirty") propagate, in increasing order.
        if (rep.merged) {
            vector<uint32_t> col_shape(in.n); for (uint32_t t = 0; t < T; ++t) for (uint32_t c = first[t]; c < first[t] + width[t]; ++c) col_shape[c] = t;
            vector<vector<uint32_t>> addR(T), addC(T); vector<char> dirty(grown.begin(), grown.end());
            Lists FR, FC; FR.ptr.assign(1, 0); FC.ptr.assign(1, 0); vector<uint32_t> tmp, rl, cl;
            auto compact = [&](vector<uint32_t>& v) { std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end()); };
            for (uint32_t t = 0; t < T; ++t) {
                rl.assign(R.b(t), R.e(t)); cl.assign(C.b(t), C.e(t));
                if (!addR[t].empty()) { compact(addR[t]); tmp.clear(); std::set_union(rl.begin(), rl.end(), addR[t].begin(), addR[t].end(), std::back_inserter(tmp)); if (tmp.size() != rl.size()) { dirty[t] = 1; rep.closure_fill += uint64_t(tmp.size() - rl.size()) * width[t]; } rl.swap(tmp); vector<uint32_t>().swap(addR[t]); }
                if (!addC[t].empty()) { compact(addC[t]); tmp.clear(); std::set_union(cl.begin(), cl.end(), addC[t].begin(), addC[t].end(), std::back_inserter(tmp)); if (tmp.size() != cl.size()) { dirty[t] = 1; rep.closure_fill += uint64_t(tmp.size() - cl.size()) * width[t]; } cl.swap(tmp); vector<uint32_t>().swap(addC[t]); }
                FR.idx.insert(FR.idx.end(), rl.begin(), rl.end()); FR.ptr.push_back(FR.idx.size()); FC.idx.insert(FC.idx.end(), cl.begin(), cl.end()); FC.ptr.push_back(FC.idx.size());
                if (!dirty[t] || shp[t].packed) continue;
                ++rep.closure_sources;
                // owners met by the rows (horizontal condition) and by the columns (vertical condition)
                size_t i = 0;
                while (i < rl.size()) { const uint32_t o = col_shape[rl[i]], e = first[o] + width[o]; size_t j = i; while (j < rl.size() && rl[j] < e) ++j;
                    auto cs = std::lower_bound(cl.begin(), cl.end(), e); addC[o].insert(addC[o].end(), cs, cl.end()); i = j;
                    if (addC[o].size() > 4 * (C.n(o) + 1024)) { compact(addC[o]); } }
                i = 0;
                while (i < cl.size()) { const uint32_t o = col_shape[cl[i]], e = first[o] + width[o]; size_t j = i; while (j < cl.size() && cl[j] < e) ++j;
                    auto rs = std::lower_bound(rl.begin(), rl.end(), e); addR[o].insert(addR[o].end(), rs, rl.end()); i = j;
                    if (addR[o].size() > 4 * (R.n(o) + 1024)) { compact(addR[o]); } }
            }
            R = std::move(FR); C = std::move(FC);
        }
    }
    rep.supernodes = T; rep.factors_after = T;
    vector<uint32_t> nvec(T), nR(T), nC(T);
    for (uint32_t t = 0; t < T; ++t) { nR[t] = R.n(t); nC[t] = C.n(t); nvec[t] = width[t] + nR[t] + nC[t]; rep.max_nvec = std::max<uint64_t>(rep.max_nvec, nvec[t]); if (nvec[t] > MAX20) throw std::runtime_error("planner: n_vec >= 2^20"); }
    vector<uint64_t> fact_off64(T + 1, 0);       // 64-byte units; the unit segments follow the shapes
    for (uint32_t t = 0; t < T; ++t) fact_off64[t + 1] = fact_off64[t] + (uint64_t(nvec[t]) * width[t] * 4 + 63) / 64;
    const uint32_t U = useg_n.size(); vector<uint64_t> useg_off64(U + 1, fact_off64[T]);
    for (uint32_t u = 0; u < U; ++u) useg_off64[u + 1] = useg_off64[u] + unit_seg_units(useg_n[u]);
    rep.unit_segments = U; rep.pivchks = U;
    rep.fact_bytes = useg_off64[U] * 64;
    if (useg_off64[U] > 0xFFFFFFFFull) throw std::runtime_error("planner: FACT beyond 2^32 units");
    for (uint32_t t = 0; t < T; ++t) rep.stored_elements += uint64_t(nvec[t]) * width[t];
    vector<uint32_t> fact_off(T); for (uint32_t t = 0; t < T; ++t) { if (fact_off64[t] > 0xFFFFFFFFull) throw std::runtime_error("planner: FACT beyond 2^32 units"); fact_off[t] = fact_off64[t]; }

    // ---------------- pairs: targets of every source, arm presence, inflow beats ----------------
    vector<uint64_t> tptr(T + 1, 0); vector<uint32_t> tgt, tbeats, tpre;   // tpre: resident rows of the pair's arms (order_mode 4 costs)
    {
        vector<uint32_t> col_shape(in.n); for (uint32_t t = 0; t < T; ++t) for (uint32_t c = first[t]; c < first[t] + width[t]; ++c) col_shape[c] = t;
        vector<uint32_t> owners;
        for (uint32_t t = 0; t < T; ++t) {
            if (!shp[t].packed) {
                owners.clear(); uint32_t last = NONE;
                for (const uint32_t* p = R.b(t); p != R.e(t); ++p) { const uint32_t o = col_shape[*p]; if (o != last) { owners.push_back(o); last = o; } }
                last = NONE;
                for (const uint32_t* p = C.b(t); p != C.e(t); ++p) { const uint32_t o = col_shape[*p]; if (o != last) { owners.push_back(o); last = o; } }
                std::sort(owners.begin(), owners.end()); owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
                for (uint32_t o : owners) {
                    if (shp[o].packed) throw std::runtime_error("planner: a packed supernode is coupled to a non-packed one");
                    Arm a = analyse(R.b(t), nR[t], C.b(t), nC[t], first[o], first[o] + width[o]);
                    if (!a.v && !a.h) continue;
                    tgt.push_back(o); tbeats.push_back(a.beats()); tpre.push_back((a.v ? __builtin_popcount(a.vmask) : 0) + (a.h ? __builtin_popcount(a.hmask) : 0)); ++rep.targets; rep.arms_v += a.v; rep.arms_h += a.h; rep.inflow_beats += a.beats();
                }
            }
            tptr[t + 1] = tgt.size();
        }
    }
    if (opt.test_no_groups) { std::fill(tptr.begin(), tptr.end(), 0); tgt.clear(); tbeats.clear(); tpre.clear(); rep.targets = rep.arms_v = rep.arms_h = rep.inflow_beats = 0; }
    rep.groups = 0; for (uint32_t t = 0; t < T; ++t) rep.groups += tptr[t + 1] > tptr[t];

    // ---------------- COMPQ order (ISA_v0.2) ----------------
    // Naive (M0): TRSM(t), APPLY_GROUP(t) for t ascending. With interleave_window > 0 (M0b study, TASK_M0 1.3): after a TRSM(s) that has a group, the
    // following unplaced instructions (at most interleave_window of them) that do not depend on anything still unplaced in front of them are moved in front
    // of APPLY_GROUP(s) until their estimated array cycles cover interleave_lat: a TRSM(o) once every update of o is placed, an APPLY_GROUP(s') once TRSM(s')
    // is placed. Moving a group in front of another group that updates the same target changes the order of that target's updates (allowed, TASK_M0 1.3).
    struct Item { uint32_t s; bool group; uint8_t part = 0; };   // part (order_mode 3): 0 every target of s, 1 the targets of the next level, 2 the others
    vector<uint8_t> epart(tgt.size(), 0);   // order_mode 3: the part of every update s -> o (1 urgent, 2 later)
    vector<Item> order; order.reserve(2 * size_t(T));
    {
        vector<Item> naive; naive.reserve(2 * size_t(T));
        if (opt.order_mode == 0 || opt.order_mode > 4) for (uint32_t t = 0; t < T; ++t) { naive.push_back({t, false}); if (tptr[t + 1] > tptr[t]) naive.push_back({t, true}); }
        else {
            // Experiment K: level(o) = 1 + max level(s) over the shapes s that update o (0 without a source); every source precedes its targets (s < o).
            // Mode 1: for each level, all its TRSMs, then all its APPLY_GROUPs, by shape index. Mode 2: the same inside blocks of consecutive shapes, cut
            // bottom-up (in shape order) so that a block's estimated pool footprint (its shapes plus the targets outside it that it updates) stays within
            // POOL_ADDR (90 %, room for fragmentation); levels count sources inside the block only (earlier blocks are complete); blocks in shape order.
            vector<uint32_t> blk_start{0};
            if (opt.order_mode >= 2) {
                const uint64_t cap = uint64_t(double(opt.pool_addrs) * opt.order_block_frac); rep.order_block_frac = opt.order_block_frac; uint64_t foot = 0; vector<uint32_t> seen(T, NONE); uint32_t b = 0;
                for (uint32_t t = 0; t < T; ++t) {
                    uint64_t add = seen[t] == b ? 0 : nvec[t];   // t may already be counted as an outside target of this block
                    for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) if (seen[tgt[q]] != b) add += nvec[tgt[q]];
                    if (foot && foot + add > cap) { blk_start.push_back(t); ++b; foot = 0; add = nvec[t]; for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) add += nvec[tgt[q]]; }
                    seen[t] = b; for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) seen[tgt[q]] = b;
                    foot += add;
                }
            }
            blk_start.push_back(T); rep.order_blocks = blk_start.size() - 1;
            vector<uint32_t> level(T, 0);
            // order_mode 4: list-schedule state across blocks (see PlanOptions::ls_*)
            typedef uint64_t u64; const u64 NOT = ~0ull;
            vector<uint32_t> upd_left(T, 0); vector<u64> upd_land(T, 0), dg_done(T, NOT), cp_land(T, NOT), blD(T, 0), blG(T, 0);
            vector<u64> dseq_land;   // cp_land of the TRSM of every DIAG in DIAG order (ring)
            u64 t_arr = 0, t_dg = 0; size_t n_trsm = 0; vector<uint32_t> dseq;
            auto dD = [&](uint32_t t) -> u64 { const u64 w = width[t]; return (w == 1 && opt.ls_T_diag_w1 ? opt.ls_T_diag_w1 : (opt.ls_T_diag_base + opt.ls_T_diag_per_w * w + opt.ls_T_diag_sq * w * w) / opt.ls_T_diag_den) + opt.ls_O_diag; };
            auto dT = [&](uint32_t t) -> u64 { return opt.ls_O_op + 2ull * width[t] + nR[t] + nC[t]; };
            auto dGq = [&](uint64_t q) -> u64 { return u64(tpre[q]) + tbeats[q] + opt.ls_O_tgt; };
            if (opt.order_mode == 4) {
                for (uint32_t t = 0; t < T; ++t) for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) ++upd_left[tgt[q]];
                for (uint32_t t = T; t-- > 0; ) {   // bottom levels (targets come after their sources)
                    u64 g = 0, mx = 0; for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) { g += dGq(q); mx = std::max(mx, blD[tgt[q]]); }
                    if (tptr[t + 1] > tptr[t]) blG[t] = opt.ls_O_op + g + opt.ls_L_rmw + mx;
                    blD[t] = dD(t) + opt.ls_dg_lat + dT(t) + opt.ls_L_rmw + blG[t];
                }
            }
            for (size_t bi = 0; bi + 1 < blk_start.size(); ++bi) {
                const uint32_t b0 = blk_start[bi], b1 = blk_start[bi + 1]; uint32_t maxl = 0;
                for (uint32_t t = b0; t < b1; ++t) level[t] = 0;
                for (uint32_t t = b0; t < b1; ++t) for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) { const uint32_t o = tgt[q]; if (o < b1) level[o] = std::max(level[o], level[t] + 1); }
                for (uint32_t t = b0; t < b1; ++t) maxl = std::max(maxl, level[t]);
                rep.levels = std::max<uint64_t>(rep.levels, maxl + 1);
                vector<vector<uint32_t>> byl(maxl + 1); for (uint32_t t = b0; t < b1; ++t) byl[level[t]].push_back(t);
                if (opt.order_mode == 4) {
                    // candidates: DIAG (updates all placed) by (ready time, priority); array: groups whose TRSM is placed
                    typedef std::pair<u64, uint32_t> PT;   // (key, shape)
                    std::priority_queue<PT, vector<PT>, std::greater<PT>> dpend, gpend;   // by ready time
                    std::priority_queue<PT> dready, gready;                               // by priority
                    for (uint32_t t = b0; t < b1; ++t) if (upd_left[t] == 0) dpend.push({upd_land[t], t});
                    size_t placed = 0; const size_t need = [&]{ size_t n = 0; for (uint32_t t = b0; t < b1; ++t) n += 1 + (tptr[t + 1] > tptr[t]); return n; }();
                    const size_t dseq0 = dseq.size(); size_t tnext = dseq0; const uint32_t R = opt.ring_depth;
                    while (placed < need) {
                        // move candidates that are ready by the unit's / array's free time
                        const u64 dnow = t_dg > opt.ls_diag_overlap ? t_dg - opt.ls_diag_overlap : 0;
                        while (!dpend.empty() && dpend.top().first <= dnow) { dready.push({blD[dpend.top().second], dpend.top().second}); dpend.pop(); }
                        while (!gpend.empty() && gpend.top().first <= t_arr) { gready.push({blG[gpend.top().second], gpend.top().second}); gpend.pop(); }
                        const bool ring_ok = dseq.size() < R || n_trsm + R > dseq.size();
                        const bool dcand = ring_ok && (!dready.empty() || !dpend.empty());
                        const bool tcand = tnext < dseq.size();
                        const bool acand = tcand || !gready.empty() || !gpend.empty();
                        if (dcand && (!acand || dnow <= t_arr)) {   // ---- next DIAG
                            uint32_t s;
                            if (!dready.empty()) { s = dready.top().second; dready.pop(); } else { s = dpend.top().second; dpend.pop(); }
                            u64 st = std::max(dnow, upd_land[s]); if (dseq.size() >= R) st = std::max(st, dseq_land[dseq.size() - R]);
                            dg_done[s] = st + dD(s); t_dg = dg_done[s]; dseq.push_back(s); dseq_land.push_back(NOT);
                            continue;
                        }
                        if (!acand) throw std::runtime_error("planner: order_mode 4 has nothing to schedule");
                        // ---- next COMPQ item: the next TRSM (DIAG order) or a group; ready ones by priority, else the earliest
                        const uint32_t ts = tcand ? dseq[tnext] : NONE; const u64 tready = tcand ? dg_done[ts] + opt.ls_dg_lat : NOT;
                        bool take_trsm;
                        if (tcand && tready <= t_arr) take_trsm = gready.empty() || blD[ts] - dD(ts) >= gready.top().first;
                        else if (!gready.empty()) take_trsm = false;
                        else take_trsm = tcand && (gpend.empty() || tready <= gpend.top().first);
                        if (take_trsm) {
                            const u64 st = std::max(t_arr, tready); t_arr = st + dT(ts); cp_land[ts] = t_arr + opt.ls_L_rmw; dseq_land[tnext] = cp_land[ts]; ++tnext; ++n_trsm;
                            naive.push_back({ts, false}); ++placed;
                            if (tptr[ts + 1] > tptr[ts]) gpend.push({cp_land[ts], ts});
                        } else {
                            uint32_t s; if (!gready.empty()) { s = gready.top().second; gready.pop(); } else { s = gpend.top().second; gpend.pop(); }
                            u64 t = std::max(t_arr, cp_land[s]) + opt.ls_O_op;
                            for (uint64_t q = tptr[s]; q < tptr[s + 1]; ++q) { t += dGq(q); const uint32_t o = tgt[q]; upd_land[o] = std::max(upd_land[o], t + opt.ls_L_rmw);
                                if (--upd_left[o] == 0 && o >= b0 && o < b1) dpend.push({upd_land[o], o}); }
                            t_arr = t; naive.push_back({s, true}); ++placed;
                        }
                    }
                }
                else if (opt.order_mode != 3) { for (auto& L : byl) { for (uint32_t t : L) naive.push_back({t, false}); for (uint32_t t : L) if (tptr[t + 1] > tptr[t]) naive.push_back({t, true}); } }
                else {   // mode 3 (opt1, CP latency): per level, the TRSMs, then the groups' updates of the next level's shapes (their DIAGs wait only for these),
                         // then the remaining updates (later levels, later blocks) as separate APPLY_GROUPs of the same sources
                    for (uint32_t L = 0; L <= maxl; ++L) {
                        for (uint32_t t : byl[L]) naive.push_back({t, false});
                        for (int part = 1; part <= 2; ++part)
                            for (uint32_t t : byl[L]) {
                                bool any = false;
                                for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) { const uint32_t o = tgt[q]; const uint8_t pp = (o < b1 && level[o] == L + 1) ? 1 : 2; epart[q] = pp; any = any || pp == part; }
                                if (any) naive.push_back({t, true, uint8_t(part)});
                            }
                    }
                }
            }
        }
        if (!opt.interleave_window || opt.order_mode == 3) order = naive;
        else {
            const size_t M = naive.size(), END = M; vector<size_t> nxt(M), prv(M);
            for (size_t i = 0; i < M; ++i) { nxt[i] = i + 1; prv[i] = i ? i - 1 : END; }
            size_t head = M ? 0 : END;
            vector<uint32_t> upd_left(T, 0); vector<char> tplaced(T, 0);
            for (uint32_t t = 0; t < T; ++t) for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) ++upd_left[tgt[q]];
            auto cost = [&](const Item& y) -> int64_t { if (!y.group) return int64_t(nR[y.s]) + nC[y.s] + 1; int64_t c = 1; for (uint64_t q = tptr[y.s]; q < tptr[y.s + 1]; ++q) c += tbeats[q]; return c; };
            auto place = [&](size_t i) {
                if (prv[i] != END) nxt[prv[i]] = nxt[i]; else head = nxt[i];
                if (nxt[i] != END) prv[nxt[i]] = prv[i];
                order.push_back(naive[i]);
                if (naive[i].group) { for (uint64_t q = tptr[naive[i].s]; q < tptr[naive[i].s + 1]; ++q) --upd_left[tgt[q]]; } else tplaced[naive[i].s] = 1;
            };
            while (head != END) {
                const size_t i = head; const Item it = naive[i]; place(i);
                if (it.group || tptr[it.s + 1] == tptr[it.s]) continue;
                int64_t budget = opt.interleave_lat; uint32_t seen = 0;
                for (size_t j = head; j != END && seen < opt.interleave_window && budget > 0; ) {
                    ++seen; const Item y = naive[j]; const size_t jn = nxt[j];
                    const bool ok = y.group ? (tplaced[y.s] && y.s != it.s) : upd_left[y.s] == 0;
                    if (ok) { place(j); budget -= cost(y); ++rep.hoisted; }
                    j = jn;
                }
            }
        }
    }
    // ---------------- ordinals ----------------
    vector<uint32_t> ford(T), gord(T, 0), fu(T), lu(T), tpos(T), trsm_seq; trsm_seq.reserve(T);   // ford / gord: COMP ordinals (CP values); tpos: 1-based TRSM (= DIAG) index
    uint32_t N = 0;
    vector<uint32_t> eord(tgt.size(), 0);   // CP ordinal of the APPLY_GROUP that carries the update s -> o
    for (const Item& it : order) { ++N; if (it.group) { gord[it.s] = std::max(gord[it.s], N); for (uint64_t q = tptr[it.s]; q < tptr[it.s + 1]; ++q) if (it.part == 0 || epart[q] == it.part) eord[q] = N; }
                                         else { ford[it.s] = N; trsm_seq.push_back(it.s); tpos[it.s] = trsm_seq.size(); } }
    if (opt.order_mode == 3) { rep.groups = 0; for (const Item& it : order) rep.groups += it.group; }
    rep.comps = N; rep.diags = T;
    for (uint32_t t = 0; t < T; ++t) { fu[t] = ford[t]; lu[t] = gord[t] ? gord[t] : ford[t]; }
    for (uint32_t t = 0; t < T; ++t) for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) fu[tgt[q]] = std::min(fu[tgt[q]], eord[q]);
    vector<uint32_t> lu_owner(N + 2, NONE), stord(T), store_order; store_order.reserve(T);
    for (uint32_t t = 0; t < T; ++t) { if (lu_owner[lu[t]] != NONE) throw std::runtime_error("planner: two shapes with the same last use"); lu_owner[lu[t]] = t; }
    for (uint32_t c = 1; c <= N; ++c) if (lu_owner[c] != NONE) { store_order.push_back(lu_owner[c]); stord[lu_owner[c]] = store_order.size(); }
    vector<uint32_t> load_order(T), ldord(T);
    {
        vector<uint64_t> keys(T); for (uint32_t t = 0; t < T; ++t) keys[t] = (uint64_t(fu[t]) << 32) | t;
        std::sort(keys.begin(), keys.end());
        for (uint32_t k = 0; k < T; ++k) { load_order[k] = uint32_t(keys[k]); ldord[load_order[k]] = k + 1; }
    }
    // reverse adjacency (sources of every target)
    vector<uint64_t> rptr(T + 2, 0); vector<uint32_t> rsrc(tgt.size()), ridx(tgt.size());
    for (uint32_t o : tgt) ++rptr[o + 2];
    for (uint32_t t = 0; t < T; ++t) rptr[t + 2] += rptr[t + 1];
    for (uint32_t t = 0; t < T; ++t) for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) { uint64_t d = rptr[tgt[q] + 1]++; rsrc[d] = t; ridx[d] = q; }

    // ---------------- pool allocation ----------------
    const uint32_t group_cap = opt.pool_addrs / 2;
    vector<uint32_t> pool(T, 0), ld_wait_st(T, 0); vector<int8_t> grp(T, -1);   // ld_wait_st: STORE ordinal whose read-out (SR) the LOAD waits for
    bool virt = opt.force_virtual_pool; PlanOptions::AllocPolicy policy = opt.alloc_policy;
    auto allocate = [&](bool virtual_mode, std::string& failure) -> bool {
        std::fill(grp.begin(), grp.end(), -1); std::fill(ld_wait_st.begin(), ld_wait_st.end(), 0);
        FreeTree tree[2]; BlockAlloc ba[2]; vector<uint32_t> last_store[2];
        if (!virtual_mode) for (int g = 0; g < 2; ++g) { tree[g].reset(group_cap); ba[g].reset(group_cap); last_store[g].assign(group_cap, 0); }
        const bool earliest = policy == PlanOptions::EARLIEST_FREED;
        vector<char> alive(T, 0); uint64_t live = 0; uint32_t exp_next = 1; rep.peak_addresses = 0; uint32_t vcount[2] = {0, 0}, nf_ptr[2] = {0, 0};
        // virtual pool: one placeholder address per shape, from a first-in first-out free list per group (a placeholder freed at a shape's last use is reused
        // as late as possible), so that shapes in use at the same time never share a placeholder (needed by the static check, which identifies shapes by it)
        std::deque<uint32_t> vfree[2]; if (virtual_mode) for (int g2 = 0; g2 < 2; ++g2) for (uint32_t a = 0; a < (1u << 19); ++a) vfree[g2].push_back(a);
        for (uint32_t k = 0; k < T; ++k) {
            const uint32_t y = load_order[k];
            for (; exp_next < fu[y]; ++exp_next) {
                const uint32_t x = lu_owner[exp_next];
                if (x != NONE && alive[x]) { alive[x] = 0; live -= nvec[x]; if (!virtual_mode) { tree[grp[x]].mark(pool[x] & 0x7FFFF, nvec[x], false); if (earliest) ba[grp[x]].release(pool[x] & 0x7FFFF, nvec[x], lu[x]); } else vfree[grp[x]].push_back(pool[x] & 0x7FFFF); }
            }
            uint64_t cost[2] = {0, 0};
            for (uint64_t q = rptr[y]; q < rptr[y + 1]; ++q) { const uint32_t s = rsrc[q]; if (alive[s]) cost[grp[s]] += tbeats[ridx[q]]; }
            for (uint64_t q = tptr[y]; q < tptr[y + 1]; ++q) { const uint32_t o = tgt[q]; if (alive[o]) cost[grp[o]] += tbeats[q]; }
            const int pref = cost[0] <= cost[1] ? 0 : 1;
            int g = -1; int64_t off = 0;
            if (virtual_mode) {
                g = pref; if (vfree[g].empty()) g = 1 - pref;
                if (!vfree[g].empty()) { off = vfree[g].front(); vfree[g].pop_front(); }
                else { g = pref; off = vcount[g] & 0x7FFFF; rep.virtual_aliased = true; }   // more than 2^20 shapes in use at once: placeholders repeat (estimate only, not representable)
                ++vcount[g];
            }
            else for (int c : {pref, 1 - pref}) {
                if (earliest) off = ba[c].find_earliest(nvec[y]);
                else if (policy == PlanOptions::NEXT_FIT) off = tree[c].find_from(nf_ptr[c], nvec[y]);
                else off = tree[c].find(nvec[y]);
                if (off < 0 && policy != PlanOptions::FIRST_FIT) off = tree[c].find(nvec[y]);          // this allocation falls back to the lowest free address
                if (off >= 0) { g = c; nf_ptr[c] = uint32_t(off) + nvec[y]; if (earliest) ba[c].carve(uint32_t(off), nvec[y]); break; }
            }
            if (g < 0) {
                char b[256]; std::snprintf(b, sizeof b, "no room for shape %u (n_vec %u, load #%u) in either pool group (largest free run %u / %u of %u, live %llu)", y, nvec[y], k + 1,
                                           tree[0].largest_free(), tree[1].largest_free(), group_cap, (unsigned long long)live);
                failure = b; return false;
            }
            grp[y] = g; pool[y] = (uint32_t(g) << 19) | uint32_t(off); alive[y] = 1; live += nvec[y]; rep.peak_addresses = std::max(rep.peak_addresses, live);
            if (!virtual_mode) {
                tree[g].mark(off, nvec[y], true);
                uint32_t mx = 0; for (uint32_t a = 0; a < nvec[y]; ++a) { mx = std::max(mx, last_store[g][off + a]); last_store[g][off + a] = stord[y]; }
                ld_wait_st[y] = mx;
            }
        }
        return true;
    };
    std::string failure;
    bool fits = allocate(virt, failure);
    if (!fits && !virt && policy != PlanOptions::FIRST_FIT) {   // the whole plan falls back to first-fit when the chosen policy does not fit
        rep.policy_failure = failure; policy = PlanOptions::FIRST_FIT; failure.clear(); fits = allocate(false, failure);
    }
    rep.policy_used = policy == PlanOptions::FIRST_FIT ? "first-fit" : policy == PlanOptions::NEXT_FIT ? "next-fit" : "earliest-freed";
    if (!fits) {
        rep.pool_failure = failure;
        if (!opt.virtual_fallback) { rep.pool_fit = false; rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count(); return rep; }
        virt = true; std::string f2; allocate(true, f2);
    }
    if ((opt.order_mode == 2 || opt.order_mode == 4) && virt && !opt.force_virtual_pool && opt.order_block_frac > 0.1) {   // experiment K (b): cut smaller blocks until the plan fits
        PlanOptions o2 = opt; o2.order_block_frac *= 0.7; return run_planner(in, o2, art);
    }
    rep.virtual_pool = virt; rep.pool_fit = !virt;
    if (virt && rep.pool_failure.empty()) rep.pool_failure = "virtual pool requested";

    // ---------------- MEMQ ----------------
    // Coverage (ISA_v0.2 static rule): cov_* = the CP value an instruction is guaranteed to see when it starts, through its own waits, the in-order queue and
    // the waits of the instructions it waits for. A COMPQ read whose last writer is already covered needs no CP wait of its own.
    vector<uint32_t> cov_load(T + 1, 0), cov_diag(T + 1, 0);   // per LOAD ordinal / per DIAG index (1-based)
    vector<uint32_t> memq; memq.reserve(size_t(T) * 14 + 16);
    {
        const uint64_t lead = opt.store_lead >= 0 ? uint64_t(opt.store_lead) : opt.order_mode == 4 ? 128 : 0;
        uint32_t st_done = 0; Canon canon; Wait w[2]; uint32_t cov = 0;   // cov: CP value guaranteed before the current MEMQ instruction starts (in-order queue)
        auto emit_store = [&]() { const uint32_t x = store_order[st_done++]; uint32_t need[NCOUNTERS] = {0, 0, lu[x], 0, 0}; uint32_t nw = canon.make(w, need); enc_mem(memq, MEM_STORE, width[x], nvec[x], fact_off[x], pool[x], w, nw); cov = std::max(cov, lu[x]); };
        for (uint32_t k = 0; k < T; ++k) {
            const uint32_t y = load_order[k];
            while (st_done < ld_wait_st[y]) emit_store();
            if (lead) while (st_done < T && uint64_t(lu[store_order[st_done]]) + lead <= fu[y]) emit_store();
            cov_load[k + 1] = cov;
            uint32_t need[NCOUNTERS] = {0, 0, 0, 0, ld_wait_st[y]}; uint32_t nw = canon.make(w, need);
            enc_mem(memq, MEM_LOAD, width[y], nvec[y], fact_off[y], pool[y], w, nw);
        }
        for (uint32_t u = 0; u < U; ++u) enc_pivchk(memq, useg_n[u], uint32_t(useg_off64[u]), useg_first[u], w, 0);   // after the last LOAD: never delays a LOAD
        while (st_done < T) emit_store();
        memq.push_back(0);
        rep.loads = T; rep.stores = T;
    }
    // ---------------- DIAGQ (in TRSM order; DIAG k pairs with TRSM k) ----------------
    vector<uint32_t> diagq; diagq.reserve(size_t(T) * 5 + 16);
    {
        vector<uint32_t> last_upd(T, 0);              // CP ordinal of the last APPLY_GROUP that updates t
        for (uint32_t t = 0; t < T; ++t) for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) last_upd[tgt[q]] = std::max(last_upd[tgt[q]], eord[q]);
        Canon canon; Wait w[2]; const uint32_t R = opt.ring_depth;
        for (uint32_t k = 0; k < T; ++k) {
            const uint32_t t = trsm_seq[k];
            const uint32_t ring = k >= R ? ford[trsm_seq[k - R]] : 0;   // the slot of DIAG k+1 was used by DIAG k+1-R; TRSM k+1-R must have consumed it
            const uint32_t need_cp = std::max(last_upd[t], ring);
            uint32_t need[NCOUNTERS] = {ldord[t], 0, need_cp, 0, 0}; uint32_t nw = canon.make(w, need);
            enc_diag(diagq, width[t], pool[t], first[t], shp[t].dw, shp[t].packed ? 1 : 0, w, nw);
            cov_diag[k + 1] = std::max({cov_diag[k], need_cp, cov_load[ldord[t]]});
        }
        diagq.push_back(0);
    }
    // ---------------- COMPQ ----------------
    // CP waits (ISA_v0.2 1.1): no implicit drain. For every instruction, need = the last COMPQ writer of anything it reads (vectors of the pool and slots of
    // the source buffer); the wait is written only when need exceeds what the instruction already covers (in-order queue, DG -> DIAG, LD -> LOAD).
    vector<uint32_t> tids; tids.reserve(tgt.size());
    vector<uint32_t> compq; compq.reserve(size_t(T) * 7 + tgt.size() * 8 + 16);
    {
        vector<uint64_t> vbase(T + 1, 0); for (uint32_t t = 0; t < T; ++t) vbase[t + 1] = vbase[t] + nvec[t];
        vector<uint32_t> lastw(vbase[T], 0);          // last COMPQ writer (ordinal) of every vector of every shape
        vector<uint32_t> sb_of(T, 0); vector<char> sb_on(T, 0);
        struct Region { uint32_t s, off, len; }; vector<Region> inflight; uint32_t sb_ptr = 0;   // source-buffer regions written by a TRSM whose group is not issued yet
        const uint32_t SB = opt.sb_vecs;
        auto overlap = [SB](uint32_t a0, uint32_t al, uint32_t b0, uint32_t bl) { for (uint32_t k = 0; k < al; ++k) { const uint32_t x = (a0 + k) % SB; if ((x + SB - b0) % SB < bl) return true; } return false; };
        Canon canon; Wait w[2]; vector<uint32_t> vpos, hpos, vw, hw, tbuf; uint32_t cov = 0, ord = 0;
        for (const Item& it : order) {
            ++ord; const uint32_t t = it.s;
            if (!it.group) {
                uint32_t need_cp = 0; for (uint64_t v = vbase[t] + width[t]; v < vbase[t + 1]; ++v) need_cp = std::max(need_cp, lastw[v]);
                const uint32_t c0 = std::max(cov, cov_diag[tpos[t]]);
                uint32_t need[NCOUNTERS] = {0, 0, need_cp > c0 ? need_cp : 0, tpos[t], 0}; uint32_t nw = canon.make(w, need);
                const uint32_t np = nR[t] + nC[t];
                if (gord[t] && np >= 1 && np > SB && !opt.test_no_srcbuf) ++rep.sb_off_big;
                if (gord[t] && np >= 1 && np <= SB && !opt.test_no_srcbuf) {
                    auto fits = [&](uint32_t at) { for (const Region& r : inflight) if (overlap(at, np, r.off, r.len)) return false; return true; };
                    bool free = fits(sb_ptr); uint32_t at = sb_ptr;
                    if (!free && opt.sb_policy == 1) for (const Region& r : inflight) { const uint32_t c = (r.off + r.len) % SB; if (fits(c)) { free = true; at = c; break; } }
                    if (free) { sb_on[t] = 1; sb_of[t] = at; inflight.push_back({t, at, np}); sb_ptr = (at + np) % SB; ++rep.sb_enabled; } else ++rep.sb_off_busy;
                }
                enc_trsm(compq, width[t], pool[t], nR[t], nC[t], sb_word(sb_of[t] & (SRC_BUF_VECS - 1), sb_on[t]), w, nw);
                if (need[CP]) ++rep.cp_waits_comp;
                cov = std::max(c0, need_cp);
                for (uint64_t v = vbase[t] + width[t]; v < vbase[t + 1]; ++v) lastw[v] = ord;
                continue;
            }
            auto inpart = [&](uint64_t q) { return it.part == 0 || epart[q] == it.part; };
            uint32_t need_ld = ldord[t]; uint32_t ntg_part = 0;
            for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) if (inpart(q)) { need_ld = std::max(need_ld, ldord[tgt[q]]); ++ntg_part; }
            uint32_t need_cp = 0; for (uint64_t v = vbase[t] + width[t]; v < vbase[t + 1]; ++v) need_cp = std::max(need_cp, lastw[v]);   // the source's panels (TRSM(t))
            tbuf.clear(); vector<uint64_t> written;
            for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) {
                if (!inpart(q)) continue;
                const uint32_t o = tgt[q]; const uint32_t start = first[o], end = start + width[o];
                Arm a = analyse(R.b(t), nR[t], C.b(t), nC[t], start, end);
                TargetRec tr; tr.o_col = pool[o]; tr.w_o = width[o];
                tr.o_row = virt ? ((pool[o] & 0x80000u) | ((pool[o] + width[o] + nR[o]) & 0x7FFFFu)) : pool[o] + width[o] + nR[o]; tr.same_group = grp[t] == grp[o];
                tr.vmask = a.vmask; tr.hmask = a.hmask; tr.vres0 = a.vres0; tr.vstream = a.vstream;
                vw.clear(); hw.clear();
                if (a.v) {
                    vpos.clear(); const uint32_t* tb = R.b(o); const uint32_t* te = R.e(o); const uint32_t* hint = tb;
                    for (const uint32_t* p = R.b(t) + a.vstream; p != R.e(t); ++p) {
                        if (*p < end) vpos.push_back(*p - start);
                        else { hint = std::lower_bound(hint, te, *p); if (hint == te || *hint != *p) throw std::runtime_error("planner: a vertical stream row is missing from the target"); vpos.push_back(width[o] + (hint - tb)); }
                    }
                    tr.vtype = build_desc(vpos, vw);
                    for (uint32_t p : vpos) { need_cp = std::max(need_cp, lastw[vbase[o] + p]); written.push_back(vbase[o] + p); }
                }
                if (a.h) {
                    hpos.clear(); const uint32_t* tb = C.b(o); const uint32_t* te = C.e(o); const uint32_t* hint = tb;
                    for (const uint32_t* p = C.b(t) + a.hstream; p != C.e(t); ++p) {
                        hint = std::lower_bound(hint, te, *p); if (hint == te || *hint != *p) throw std::runtime_error("planner: a horizontal stream column is missing from the target");
                        hpos.push_back(hint - tb);
                    }
                    tr.htype = build_desc(hpos, hw);
                    for (uint32_t p : hpos) { const uint64_t v = vbase[o] + width[o] + nR[o] + p; need_cp = std::max(need_cp, lastw[v]); written.push_back(v); }
                }
                tr.v_nw = vw.size(); tr.h_nw = hw.size();
                enc_target(tbuf, tr, vw.data(), hw.data()); tids.push_back(o);
            }
            const uint32_t c0 = std::max(cov, cov_load[need_ld]);
            uint32_t need[NCOUNTERS] = {need_ld, 0, need_cp > c0 ? need_cp : 0, 0, 0}; uint32_t nw = canon.make(w, need);
            enc_group_header(compq, width[t], pool[t], width[t] + nR[t], nC[t], ntg_part, fact_off[t], sb_word(sb_of[t] & (SRC_BUF_VECS - 1), sb_on[t]), w, nw);
            compq.insert(compq.end(), tbuf.begin(), tbuf.end());
            { uint64_t b = 0; for (uint64_t q = tptr[t]; q < tptr[t + 1]; ++q) if (inpart(q)) b += tbeats[q]; (sb_on[t] ? rep.sb_beats : rep.pool_src_beats) += b; }
            if (need[CP]) ++rep.cp_waits_comp;
            cov = std::max(c0, need_cp);
            for (uint64_t v : written) lastw[v] = ord;
            if (ord == gord[t]) for (size_t k = 0; k < inflight.size(); ++k) if (inflight[k].s == t) { inflight.erase(inflight.begin() + k); break; }   // the source buffer region is free after the last group of t
        }
        compq.push_back(0);
    }
    // pad the streams to whole 64-byte bursts
    const uint64_t mem_words_used = memq.size(), comp_words_used = compq.size(), diag_words_used = diagq.size();
    while (memq.size() % 16) memq.push_back(0);
    while (compq.size() % 16) compq.push_back(0);
    while (diagq.size() % 16) diagq.push_back(0);
    rep.mem_bytes = 4ull * memq.size(); rep.comp_bytes = 4ull * compq.size(); rep.diag_bytes = 4ull * diagq.size();
    rep.total_bytes = rep.fact_bytes + rep.mem_bytes + rep.comp_bytes + rep.diag_bytes; rep.fits_7_5 = rep.total_bytes <= (15ull << 29);

    // ---------------- static checks ----------------
    if (opt.run_static_check) {
        StaticCheckOptions so; so.group_addrs = group_cap; so.virtual_pool = virt; so.fact_units = useg_off64[U]; so.ring_depth = opt.ring_depth;
        StaticCheckResult sr = static_check(memq.data(), mem_words_used, compq.data(), comp_words_used, diagq.data(), diag_words_used, so);
        rep.static_ok = sr.ok; rep.deadlock = sr.deadlock; rep.static_violations = sr.violations; rep.static_fact_reads_after_write = sr.fact_reads_after_write; if (!sr.messages.empty()) rep.static_first_message = sr.messages[0];
        rep.final_ld = sr.final_ld; rep.final_st = sr.final_st; rep.final_cp = sr.final_cp; rep.final_dg = sr.final_dg; rep.final_sr = sr.final_sr;
        rep.comp_hdr_bytes = sr.hdr_bytes; rep.comp_sub_bytes = sr.subhead_bytes; rep.comp_desc_bytes = sr.desc_bytes;
        rep.comp_pad_bytes = rep.comp_bytes - sr.hdr_bytes - sr.subhead_bytes - sr.desc_bytes;
        rep.same_group_beats = sr.same_group_beats; rep.total_beats = sr.total_beats;
        if (sr.groups != rep.groups || sr.targets != rep.targets || sr.trsms != T || sr.diags != T || sr.pivchks != U) { rep.static_ok = false; ++rep.static_violations; rep.static_first_message = "planner counts differ from the decoded streams"; }
    }

    // ---------------- FACT image ----------------
    vector<uint8_t> fact;
    if (in.entries && !virt) {
        fact.assign(rep.fact_bytes, 0);
        vector<uint32_t> col_shape(in.n, NONE), col_unit(in.n, NONE);
        for (uint32_t t = 0; t < T; ++t) for (uint32_t c = first[t]; c < first[t] + width[t]; ++c) col_shape[c] = t;
        for (uint32_t u = 0; u < U; ++u) for (uint32_t c = useg_first[u]; c < useg_first[u] + useg_n[u]; ++c) col_unit[c] = u;
        for (const Entry& e : *in.entries) {
            if (col_unit[e.i] != NONE || col_unit[e.j] != NONE) {   // a 1x1 BTF block of a unit segment: only its diagonal entry exists
                const uint32_t u = col_unit[e.j];
                if (e.i != e.j || u == NONE) { ++rep.scatter_missing; continue; }
                const float f = float(e.v); std::memcpy(&fact[useg_off64[u] * 64 + uint64_t(e.j - useg_first[u]) * 4], &f, 4); continue;
            }
            const uint32_t a = col_shape[e.i], b = col_shape[e.j]; uint32_t sh; uint64_t vec, el;
            if (a == b) { sh = a; vec = e.i - first[a]; el = e.j - first[a]; }
            else if (e.i > e.j) { sh = b; const uint32_t* p = std::lower_bound(R.b(b), R.e(b), e.i); if (p == R.e(b) || *p != e.i) { ++rep.scatter_missing; continue; } vec = width[b] + (p - R.b(b)); el = e.j - first[b]; }
            else { sh = a; const uint32_t* p = std::lower_bound(C.b(a), C.e(a), e.j); if (p == C.e(a) || *p != e.j) { ++rep.scatter_missing; continue; } vec = width[a] + nR[a] + (p - C.b(a)); el = e.i - first[a]; }
            const float f = float(e.v);
            std::memcpy(&fact[fact_off64[sh] * 64 + (vec * width[sh] + el) * 4], &f, 4);
        }
    }

    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
    // ---------------- output ----------------
    auto dump = [&](const std::string& name, const void* p, size_t bytes) { FILE* f = std::fopen((opt.out_dir + "/" + name).c_str(), "wb"); if (!f) throw std::runtime_error("cannot write " + name); std::fwrite(p, 1, bytes, f); std::fclose(f); };
    if (!opt.out_dir.empty()) {
        dump("target_ids.bin", tids.data(), tids.size() * 4);   // shape index of the target of every target record, in COMPQ order (cycle model: deferred estimates)
        dump("memq.bin", memq.data(), memq.size() * 4); dump("compq.bin", compq.data(), compq.size() * 4); dump("diagq.bin", diagq.data(), diagq.size() * 4);
        isa::Regs regs; regs.pool_group_addrs = group_cap; regs.inv_ring_depth = opt.ring_depth;
        if (!regs.save(opt.out_dir + "/isa_regs.txt")) throw std::runtime_error("cannot write isa_regs.txt");
        if (!fact.empty()) dump("fact.bin", fact.data(), fact.size());
        vector<uint32_t> st; st.push_back(0x54534E53u); st.push_back(T); st.push_back(in.n);
        for (uint32_t t = 0; t < T; ++t) { st.push_back(first[t]); st.push_back(width[t]); st.push_back(fact_off[t]); st.push_back(pool[t]); st.push_back(nR[t]); st.push_back(nC[t]); st.push_back(shp[t].packed); }
        for (uint32_t t = 0; t < T; ++t) { st.insert(st.end(), R.b(t), R.e(t)); st.insert(st.end(), C.b(t), C.e(t)); }
        st.push_back(0x54494E55u); st.push_back(U);   // 'UNIT' trailer: unit segments (first column, count, FACT offset)
        for (uint32_t u = 0; u < U; ++u) { st.push_back(useg_first[u]); st.push_back(useg_n[u]); st.push_back(uint32_t(useg_off64[u])); }
        dump("structure.bin", st.data(), st.size() * 4);
    }
    if (art) {
        art->memq = std::move(memq); art->compq = std::move(compq); art->diagq = std::move(diagq); art->fact = std::move(fact);
        art->unit_first = useg_first; art->unit_n = useg_n; art->unit_off.assign(U, 0); for (uint32_t u = 0; u < U; ++u) art->unit_off[u] = uint32_t(useg_off64[u]);
        art->first = first; art->width = width; art->fact_off = fact_off; art->pool_addr = pool; art->R_len = nR; art->C_len = nC;
        art->packed.assign(T, 0); for (uint32_t t = 0; t < T; ++t) art->packed[t] = shp[t].packed;
        art->merged_cross.assign(T, 0); for (uint32_t t = 0; t < T && t < cross_of.size(); ++t) art->merged_cross[t] = cross_of[t];
        art->diag_w.assign(T, 0); for (uint32_t t = 0; t < T; ++t) art->diag_w[t] = shp[t].dw;
        art->pair_ptr = tptr; art->pair_tgt = tgt; art->pair_beats = tbeats; art->pair_pre = tpre;
        art->target_ids = tids; art->ldord = ldord; art->stord = stord; art->ford = ford; art->gord = gord;
    }
    return rep;
}
