// snlu_mc — M1 model study (2026-12-06): K clusters, each with its own diagonal unit, array, MemLoad and MemStore, simulated with the board-calibrated step costs
// of the cycle model (cyc::Params from a cfg, e.g. tools/cyclemodel/m0_kernel_board_opt_mem.cfg). Planner and model only, no hardware.
//   Assignment: supernodes go to clusters by subtree of the update graph (parent = smallest target); the owner cluster of a target does every update to it.
//   A source used by another cluster is published by its STORE (issued as soon as its TRSM has landed); the consumer cluster fetches the L-shape from HBM at the
//   cross-group bandwidth (--xbw GB/s per port, measured 2.7-4.8 with several ports crossing at once) into its own pool, applies the group, frees it.
//   Every cluster schedules like planner order_mode 4 (list schedule, longest remaining path first; DIAG order = TRSM order, inverse ring R).
//   --array 8: 8x8 array (supernode width <= 8 from the preprocessing; an arm with P resident rows streams ceil(P / 8) times).
//   --top rr: the supernodes above the subtrees (top separators) go to the clusters in turn (default: to the cluster of their heaviest child).
//   --arrays 16,8,8: one array size per cluster (sets K); the widest array is the big cluster: supernodes of width >= --wide (8) and the top separators go there,
//   the subtrees to the small clusters. Pool: 576 URAM in total (512 addresses each); equal clusters split it evenly, a big cluster gets half, the small ones the rest.
//   --blocks: every cluster cuts its own supernodes (index order) into blocks whose footprint (the block's shapes and their local targets) fits 90% of its pool,
//   and starts a block's DIAGs and LOADs once the previous block's TRSMs are done (as the K=1 planner's mode 2 / 4 blocks). A shape larger than its pool: needs M2.
//   --xblocks (with --blocks): the block footprint also counts the sources fetched from other clusters for the block's shapes; a cross-cluster group is split
//   by target block (each part fetches its source again), and a LOAD asked for by another cluster waits for its target's block.
//   --passes1: arms never stream twice (to measure the two-pass cost of an 8x8 array); --wide16: 8x8 clusters keep the 16-wide supernodes (DIAG, TRSM panels
//   and arms of a supernode wider than the array take ceil(w / array) passes). lb_cpath: longest dependence path with the step costs, no unit sharing.
//   --uram U: the pool of each of K equal clusters from a total URAM budget U (link6 uses 584 = 60.8%): (U - 8K) / K URAM of 512 addresses.
//   --pack: HiSLU-style packing of ready narrow APPLY groups into one instruction (see the array unit); --no-cross-merge: the planner's relaxed merge stays
//   inside one ND region (PlanOptions::merge_same_region). Also printed: width distribution (count, work share), cross-region merges and their work share.
//   Hypotheses (M1 study 2026-12-07): --diag-units N per cluster (the unit free first; --diag-rr: in turn, 2026-12-08), --diag-fast4 (T_diag halved for w <= 4), --w1-scalar (APPLY groups of width-1 sources on a
//   scalar path beside the array, no instruction / target overhead), --pack-limited (packing, but the packed groups share the inflow), --resdb (resident rows
//   double-buffered: an arm takes max(rows, inflow)).
// Usage: snlu_mc --mtx FILE --name N --cfg CFG [--K k (1)] [--array 16|8] [--arrays LIST] [--top heavy|rr] [--wide 8] [--blocks] [--xbw 2.7] [--ring 8] [--out FILE]
// Output: one block of key=value lines (total cycles, per-cluster busy cycles and pool address peaks, cross-cluster traffic).
#include <deque>
#include "preprocess.h"
#include "ordering/worker_pool.h"
#include "cyclemodel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <queue>
#include <string>
#include <vector>
using std::vector; typedef uint64_t u64;

namespace {
const u64 NOT = ~0ull;
struct Unit {   // one unit: pending candidates by ready time, ready candidates by priority
    typedef std::pair<u64, uint64_t> PT;   // (key, item)
    std::priority_queue<PT, vector<PT>, std::greater<PT>> pend; std::priority_queue<PT> rdy; u64 free_at = 0;
};
}

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--hislu-nd-worker") == 0) return metis_worker_main();
    constexpr uint64_t kSbVecs = 4096;   // --fetch-sb: source-buffer vectors per cluster
    std::string mtx, name, cfg, out, arrays, top_mode = "heavy"; uint32_t K = 1, A = 16, R = 8, wide = 8; double xbw = 2.7; bool blocks = false, xblocks = false, passes1 = false, wide16 = false, pack = false, nocross = false, fast4 = false, w1s = false, packlim = false, resdb = false, diag_rr = false, fetch_sb = false, sb_share = false; u64 cap_all = 0, own_res = 0; uint32_t diag_units = 1; uint32_t uram = 0;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i];
        if (a == "--mtx" && i + 1 < argc) mtx = argv[++i]; else if (a == "--name" && i + 1 < argc) name = argv[++i]; else if (a == "--cfg" && i + 1 < argc) cfg = argv[++i];
        else if (a == "--K" && i + 1 < argc) K = std::atoi(argv[++i]); else if (a == "--array" && i + 1 < argc) A = std::atoi(argv[++i]); else if (a == "--xbw" && i + 1 < argc) xbw = std::atof(argv[++i]);
        else if (a == "--ring" && i + 1 < argc) R = std::atoi(argv[++i]); else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--arrays" && i + 1 < argc) arrays = argv[++i]; else if (a == "--top" && i + 1 < argc) top_mode = argv[++i]; else if (a == "--wide" && i + 1 < argc) wide = std::atoi(argv[++i]);
        else if (a == "--blocks") blocks = true; else if (a == "--xblocks") blocks = xblocks = true; else if (a == "--passes1") passes1 = true; else if (a == "--wide16") wide16 = true; else if (a == "--pack") pack = true; else if (a == "--pack-limited") pack = packlim = true; else if (a == "--diag-fast4") fast4 = true; else if (a == "--w1-scalar") w1s = true; else if (a == "--resdb") resdb = true;
        else if (a == "--diag-units" && i + 1 < argc) diag_units = std::atoi(argv[++i]); else if (a == "--no-cross-merge") nocross = true; else if (a == "--diag-rr") diag_rr = true; else if (a == "--fetch-sb") fetch_sb = true; else if (a == "--sb-share") { sb_share = true; fetch_sb = true; } else if (a == "--sb-own-limit" && i + 1 < argc) own_res = std::atoll(argv[++i]); else if (a == "--cap" && i + 1 < argc) cap_all = std::atoll(argv[++i]); else if (a == "--uram" && i + 1 < argc) uram = std::atoi(argv[++i]);
        else { std::fprintf(stderr, "unknown argument %s\n", argv[i]); return 1; } }
    if (mtx.empty() || cfg.empty() || K < 1) { std::fprintf(stderr, "usage: snlu_mc --mtx F --name N --cfg CFG [--K k] [--array 16|8] [--xbw GBps]\n"); return 1; }
    cyc::Params p; std::string err; if (!p.load(cfg, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    vector<uint32_t> arr;   // array size per cluster
    if (!arrays.empty()) { size_t b = 0; while (b <= arrays.size()) { size_t e = arrays.find(',', b); if (e == std::string::npos) e = arrays.size(); arr.push_back(std::atoi(arrays.substr(b, e - b).c_str())); b = e + 1; } K = arr.size(); A = *std::max_element(arr.begin(), arr.end()); }
    else arr.assign(K, A);
    const bool hetero = *std::min_element(arr.begin(), arr.end()) != A; const uint32_t big = std::max_element(arr.begin(), arr.end()) - arr.begin();
    vector<u64> cap(K); for (uint32_t c = 0; c < K; ++c) cap[c] = hetero ? (c == big ? 288 : 288 / (K - 1)) * 512ull : 576ull / K * 512;
    if (uram && !hetero) for (uint32_t c = 0; c < K; ++c) cap[c] = u64((uram - 8 * K) / K) * 512;   // --uram U: the kernel's URAM (pool + 8 per cluster for the source buffer), equal clusters
    if (cap_all) for (uint32_t c = 0; c < K; ++c) cap[c] = cap_all;   // --cap N: pool addresses per cluster (SPEC_M1 3.2: 256-bit vectors, 139,264)
    PreOptions pro; pro.want_entries = false; if (A == 8 && !wide16) pro.width = 8;
    Preprocessed pre; if (int rc = preprocess_matrix(mtx, pro, pre)) { std::fprintf(stderr, "%s: %s\n", name.c_str(), pre.status_text.c_str()); return rc; }
    PlanInput in; in.n = pre.A.n; in.sym = pre.sym.get(); in.plan = &pre.plan; in.btf_bounds = pre.bounds; in.entries = nullptr;
    PlanOptions po; po.run_static_check = false; po.merge_same_region = nocross; po.force_virtual_pool = true; po.virtual_fallback = true; if (A == 8 && !wide16) po.pack_max_width = 8;
    PlanArtifacts art; PlanReport rep = run_planner(in, po, &art);
    const uint32_t T = art.width.size(); const auto& w = art.width; const auto& nR = art.R_len; const auto& nC = art.C_len;
    const auto& pp = art.pair_ptr; const auto& pt = art.pair_tgt; const auto& pb = art.pair_beats; const auto& pr = art.pair_pre;
    vector<uint32_t> nvec(T); for (uint32_t t = 0; t < T; ++t) nvec[t] = w[t] + nR[t] + nC[t];
    // ---- step costs (board-calibrated cycle model) ----
    auto sc = [&](uint32_t ws) { return p.stream_cost + p.stream_cost_w * ws; };
    vector<uint32_t> cl(T, 0);
    auto wp = [&](uint32_t t) -> u64 { const uint32_t a = arr[cl[t]]; return w[t] > a ? (w[t] + a - 1) / a : 1; };   // passes of a supernode wider than its cluster's array
    auto dD = [&](uint32_t t) -> u64 { return ((fast4 && w[t] <= 4 ? p.t_diag(w[t]) / 2 : p.t_diag(w[t])) + p.O_diag) * wp(t); };
    auto dT = [&](uint32_t t) -> u64 { return p.base_O_op + (p.preload_serial ? 2ull * w[t] : 0) + (u64)std::ceil(sc(w[t]) * (double(nR[t]) + nC[t])) * wp(t); };
    auto passes = [&](uint32_t P, uint32_t a) -> u64 { return passes1 || a >= 16 ? 1 : std::max<u64>(1, (P + a - 1) / a); };
    auto dArm = [&](uint64_t q, uint32_t s) -> u64 { const u64 ps = passes(pr[q], arr[cl[pt[q]]]); const u64 pre = (u64)std::ceil(pr[q] / p.preload_rate), in = (u64)std::ceil(pb[q] * sc(w[s])) * ps;
        return (resdb ? std::max(pre, in) : pre + in) + p.O_tgt; };   // --resdb: the resident rows load while the stream flows
    auto ld_occ = [&](u64 n) -> u64 { return p.mem_serial && p.ld_occ_fixed >= 0 ? u64(p.ld_occ_fixed) + (u64)std::ceil(p.occ_per_vec * n) : p.L_ld_fixed + (u64)std::ceil(p.ld_per_vec * n); };
    auto ld_lat = [&](u64 n) -> u64 { return p.L_ld_fixed + (u64)std::ceil(p.ld_per_vec * n); };
    auto st_lat = [&](u64 n) -> u64 { return p.L_st_fixed + (u64)std::ceil(p.st_per_vec * n); };
    const double xbpc = xbw * 1e9 / (p.freq_mhz * 1e6);   // cross-group bytes per cycle per port
    // ---- update graph, subtrees, assignment ----
    vector<uint32_t> parent(T, ~0u); vector<vector<uint64_t>> into(T);   // pairs into each target
    for (uint32_t s = 0; s < T; ++s) for (uint64_t q = pp[s]; q < pp[s + 1]; ++q) { parent[s] = std::min(parent[s], pt[q]); into[pt[q]].push_back(q); }
    vector<uint32_t> src_of(pt.size()); for (uint32_t s = 0; s < T; ++s) for (uint64_t q = pp[s]; q < pp[s + 1]; ++q) src_of[q] = s;
    vector<double> wt(T), sub(T); for (uint32_t t = 0; t < T; ++t) { double g = 0; for (uint64_t q = pp[t]; q < pp[t + 1]; ++q) g += dArm(q, t); wt[t] = dD(t) + dT(t) + g; sub[t] = wt[t]; }
    for (uint32_t t = 0; t < T; ++t) if (parent[t] != ~0u) sub[parent[t]] += sub[t];   // parent > t: children are summed before their parent is read
    vector<vector<uint32_t>> kids(T); vector<uint32_t> roots; for (uint32_t t = 0; t < T; ++t) (parent[t] == ~0u ? roots : kids[parent[t]]).push_back(t);
    if (K > 1) {
        double total = 0; for (uint32_t r : roots) total += sub[r];
        std::priority_queue<std::pair<double, uint32_t>> pieces; for (uint32_t r : roots) pieces.push({sub[r], r});
        vector<char> top(T, 0); vector<uint32_t> fin;
        while (!pieces.empty() && pieces.top().first > total / (8.0 * K)) { const uint32_t x = pieces.top().second; pieces.pop(); if (kids[x].empty()) { fin.push_back(x); continue; } top[x] = 1; for (uint32_t c : kids[x]) pieces.push({sub[c], c}); }
        while (!pieces.empty()) { fin.push_back(pieces.top().second); pieces.pop(); }
        std::sort(fin.begin(), fin.end(), [&](uint32_t a, uint32_t b) { return sub[a] > sub[b]; });
        vector<double> load(K, 0); vector<uint32_t> piece_cl(T, ~0u);
        if (hetero) load[big] = 1e300;   // the subtrees go to the small clusters
        for (uint32_t x : fin) { const uint32_t c = std::min_element(load.begin(), load.end()) - load.begin(); load[c] += sub[x]; piece_cl[x] = c; }
        // every node: the cluster of its piece; a top node (split above the pieces): the cluster of its heaviest child (bottom-up: children come first)
        vector<char> done(T, 0);
        std::function<void(uint32_t, uint32_t)> mark = [&](uint32_t x, uint32_t c) { cl[x] = c; done[x] = 1; for (uint32_t k : kids[x]) mark(k, c); };
        for (uint32_t x : fin) mark(x, piece_cl[x]);
        uint32_t rr = 0;
        for (uint32_t t = 0; t < T; ++t) if (top[t]) {
            if (hetero) cl[t] = big;
            else if (top_mode == "rr") cl[t] = rr++ % K;
            else { uint32_t best = ~0u; double bw = -1; for (uint32_t k : kids[t]) if (sub[k] > bw) { bw = sub[k]; best = k; } cl[t] = cl[best]; } }
        if (hetero) for (uint32_t t = 0; t < T; ++t) if (w[t] >= wide) cl[t] = big;
    }
    // ---- bottom levels (priorities) ----
    vector<u64> blD(T, 0), blG(T, 0);
    for (uint32_t t = T; t-- > 0; ) { u64 g = 0, mx = 0; for (uint64_t q = pp[t]; q < pp[t + 1]; ++q) { g += dArm(q, t); mx = std::max(mx, blD[pt[q]]); }
        if (pp[t + 1] > pp[t]) blG[t] = p.base_O_op + g + p.L_rmw + mx; blD[t] = dD(t) + dT(t) + p.L_rmw + blG[t]; }
    // ---- pool blocks per cluster (--blocks; otherwise one block per cluster) ----
    vector<uint32_t> blk(T, 0), cur_blk(K, 0); vector<vector<uint32_t>> blk_left(K); vector<vector<vector<uint32_t>>> dfr_diag(K), dfr_load(K); vector<u64> too_big(K, 0), nblk(K, 1);
    for (uint32_t c = 0; c < K; ++c) {
        uint32_t b = 0;
        if (blocks) { vector<uint32_t> seen(T, ~0u), seen_src(T, ~0u); u64 foot = 0; const u64 lim = u64(0.9 * cap[c]);
            for (uint32_t t = 0; t < T; ++t) { if (cl[t] != c) continue;
                auto add_of = [&]() { u64 a = seen[t] == b ? 0 : nvec[t]; for (uint64_t q = pp[t]; q < pp[t + 1]; ++q) { const uint32_t o = pt[q]; if (cl[o] == c && seen[o] != b) a += nvec[o]; }
                    if (xblocks) for (uint64_t q : into[t]) { const uint32_t r = src_of[q]; if (cl[r] != c && seen_src[r] != b && !(fetch_sb && nvec[r] <= kSbVecs)) a += nvec[r]; }   // sources fetched for t (--fetch-sb: into the source buffer)
                    return a; };
                u64 add = add_of(); if (foot && foot + add > lim) { ++b; foot = 0; add = add_of(); }
                if (nvec[t] > cap[c]) ++too_big[c];
                seen[t] = b; for (uint64_t q = pp[t]; q < pp[t + 1]; ++q) if (cl[pt[q]] == c) seen[pt[q]] = b;
                if (xblocks) for (uint64_t q : into[t]) if (cl[src_of[q]] != c) seen_src[src_of[q]] = b;
                foot += add; blk[t] = b; } }
        nblk[c] = b + 1; blk_left[c].assign(b + 1, 0); dfr_diag[c].resize(b + 1); dfr_load[c].resize(b + 1); }
    for (uint32_t t = 0; t < T; ++t) ++blk_left[cl[t]][blk[t]];
    // ---- groups: (source s, cluster c) with the targets of s owned by c; with --xblocks a cross-cluster group per target block ----
    struct Group { uint32_t s, c; vector<uint64_t> q; uint32_t unloaded = 0; u64 src_ready = NOT; bool pushed = false, registered = false; u64 end = 0; };
    vector<Group> G; vector<vector<uint32_t>> groups_of(T), wait_on(T);   // groups of a source; groups waiting for a target's LOAD
    for (uint32_t s = 0; s < T; ++s) { std::map<std::pair<uint32_t, uint32_t>, int> gi;
        for (uint64_t q = pp[s]; q < pp[s + 1]; ++q) { const uint32_t c = cl[pt[q]]; const std::pair<uint32_t, uint32_t> key{c, xblocks && c != cl[s] ? blk[pt[q]] : 0u};
            auto f = gi.find(key); int g; if (f == gi.end()) { g = G.size(); gi[key] = g; G.push_back({s, c, {}, 0, NOT, false, false, 0}); groups_of[s].push_back(g); } else g = f->second; G[g].q.push_back(q); } }
    // ---- simulation state ----
    struct Cl { Unit dg, ar, ld, st, sc; vector<u64> dfree; u64 busy_sc = 0; vector<uint32_t> dseq; vector<u64> dland; size_t tnext = 0, ntrsm = 0; vector<uint32_t> leaves; size_t leaf_next = 0, leaves_wait = 0;
                u64 busy_dg = 0, busy_ar = 0, busy_ld = 0, busy_st = 0, fetch_bytes = 0, fetches = 0, instr_groups = 0, packed_extra = 0; vector<std::pair<u64, int64_t>> pool_ev;
                int64_t live = 0, live_sb = 0; u64 overflow = 0, sb_fetch = 0, sb_fetch_miss = 0, sb_own = 0, sb_own_miss = 0, w3 = 0, nfetch_w = 0, wany = 0, wk1 = 0, wk2 = 0; std::priority_queue<std::pair<u64, int64_t>, vector<std::pair<u64, int64_t>>, std::greater<std::pair<u64, int64_t>>> frees_sb; std::priority_queue<std::pair<u64, int64_t>, vector<std::pair<u64, int64_t>>, std::greater<std::pair<u64, int64_t>>> frees; };
    vector<Cl> C(K); for (auto& c : C) c.dfree.assign(std::max<uint32_t>(1, diag_units), 0);
    vector<char> in_sb(G.size(), 0);   // --fetch-sb: which fetched copies are in the source buffer
    vector<uint32_t> upd_left(T, 0); vector<u64> upd_land(T, 0), loaded(T, NOT), dg_done(T, NOT), cp_land(T, NOT), st_done(T, NOT), last_local(T, 0);
    vector<char> load_req(T, 0), freed(T, 0); vector<uint32_t> local_left(T, 0);
    // pool capacity: a LOAD / FETCH starts once the addresses freed by then make room (as a LOAD waits for the read-out of the previous occupant); with nothing left
    // to free it starts anyway and counts an overflow (the cluster's pool cannot hold the plan: M2)
    int last_kinds = 0; constexpr int64_t kNMask = (int64_t(1) << 40) - 1; vector<std::deque<std::pair<int64_t, int>>> avail(K); vector<int64_t> fresh(K); for (uint32_t c = 0; c < K; ++c) fresh[c] = cap[c]; vector<char> own_sb(T, 0);
    auto sb_room = [&](uint32_t c, u64 now, u64 n, u64 lim) { auto& x = C[c]; while (!x.frees_sb.empty() && x.frees_sb.top().first <= now) { x.live_sb -= x.frees_sb.top().second; x.frees_sb.pop(); } return x.live_sb + int64_t(n) <= int64_t(lim); };
    auto admit = [&](uint32_t c, u64 now, u64 n) -> u64 { auto& x = C[c]; u64 st = now;
        for (;;) { while (!x.frees.empty() && x.frees.top().first <= st) { const int64_t v_ = x.frees.top().second; x.live -= v_ & kNMask; avail[c].push_back({v_ & kNMask, int(v_ >> 40)}); x.frees.pop(); }
            if (x.live + int64_t(n) <= int64_t(cap[c])) break; if (x.frees.empty()) { ++x.overflow; break; } st = x.frees.top().first; }
        // wait statistics (SPEC_M1 5.3): the frees this allocation had to wait for, by kind (own shape: SR; fetched copy: CP)
        // which earlier occupants' space this allocation reuses: a FIFO allocator proxy (never-used space first, then the space freed earliest)
        last_kinds = 0; { int64_t need = n; const int64_t f_ = std::min<int64_t>(fresh[c], need); fresh[c] -= f_; need -= f_;
            while (need > 0 && !avail[c].empty()) { auto& ch = avail[c].front(); last_kinds |= ch.second; const int64_t t_ = std::min(need, ch.first); ch.first -= t_; need -= t_; if (ch.first == 0) avail[c].pop_front(); } }
        x.live += n; x.pool_ev.push_back({st, int64_t(n)}); return st; };
    // --fetch-sb (SPEC_M1 5.3): a fetched source of <= kSbVecs vectors goes into the source buffer (its own capacity, freed after its last APPLY) instead of the pool
    auto admit_sb = [&](uint32_t c, u64 now, u64 n) -> u64 { auto& x = C[c]; u64 st = now;
        for (;;) { while (!x.frees_sb.empty() && x.frees_sb.top().first <= st) { x.live_sb -= x.frees_sb.top().second; x.frees_sb.pop(); }
            if (x.live_sb + int64_t(n) <= int64_t(kSbVecs) || x.frees_sb.empty()) break; st = x.frees_sb.top().first; }
        x.live_sb += n; return st; };
    auto add_free = [&](uint32_t c, u64 t, u64 n, int kind = 1) { C[c].frees.push({t, int64_t(n) | (int64_t(kind) << 40)}); C[c].pool_ev.push_back({t, -int64_t(n)}); };
    auto try_free = [&](uint32_t t) { if (!freed[t] && st_done[t] != NOT && local_left[t] == 0) { freed[t] = 1; add_free(cl[t], std::max(st_done[t], last_local[t]), nvec[t], 1); } };
    for (uint32_t t = 0; t < T; ++t) upd_left[t] = into[t].size();
    for (size_t g = 0; g < G.size(); ++g) if (G[g].c == cl[G[g].s]) ++local_left[G[g].s];
    // items: kind in the top bits: 0 DIAG t, 1 TRSM (array), 2 group g (array), 3 LOAD t, 4 FETCH g, 5 STORE t
    auto item = [](uint64_t kind, uint64_t x) { return (kind << 56) | x; };
    auto prio_item = [&](uint64_t it) -> u64 { const uint64_t k = it >> 56, x = it & ((1ull << 56) - 1);
        switch (k) { case 0: return blD[x]; case 1: return blD[x] - dD(x); case 2: return blG[G[x].s]; case 3: return blD[x]; case 4: return blG[G[x].s]; default: return blG[x]; } };
    auto request_load = [&](uint32_t t, bool local) { const uint32_t c = cl[t];
        if (load_req[t] == 1 || (load_req[t] == 2 && !local)) return;   // deferred (2) and now asked by its own cluster: load it now
        // without --xblocks no block gate for a LOAD asked by another cluster: such a group waits for all its targets, some may lie in this cluster's next block
        // (deadlock); with --xblocks the cross-cluster groups are split by target block, so the gate is safe. The capacity is enforced at the LOAD (admit) anyway.
        if (load_req[t] == 0 && xblocks && !local && blk[t] > cur_blk[c]) { dfr_load[c][blk[t]].push_back(t); load_req[t] = 2; return; }
        load_req[t] = 1; C[c].ld.pend.push({0, item(3, t)}); };
    for (uint32_t t = 0; t < T; ++t) if (into[t].empty()) C[cl[t]].leaves.push_back(t);
    for (auto& c : C) { std::sort(c.leaves.begin(), c.leaves.end(), [&](uint32_t a, uint32_t b) { return blk[a] != blk[b] ? blk[a] < blk[b] : blD[a] > blD[b]; }); }
    auto feed_leaves = [&](Cl& c) { while (c.leaves_wait < 8 && c.leaf_next < c.leaves.size() && blk[c.leaves[c.leaf_next]] <= cur_blk[&c - &C[0]]) { request_load(c.leaves[c.leaf_next++], true); ++c.leaves_wait; } };
    for (auto& c : C) feed_leaves(c);
    auto group_try = [&](uint32_t g) { Group& x = G[g]; if (x.pushed || x.src_ready == NOT) return;
        if (!x.registered) { x.registered = true; for (uint64_t q : x.q) if (loaded[pt[q]] == NOT) { ++x.unloaded; wait_on[pt[q]].push_back(g); } }
        if (x.unloaded) return; u64 r = x.src_ready; for (uint64_t q : x.q) r = std::max(r, loaded[pt[q]]); x.pushed = true; (w1s && w[x.s] == 1 ? C[x.c].sc : C[x.c].ar).pend.push({r, item(2, g)}); };
    auto diag_try = [&](uint32_t t) { if (upd_left[t] == 0 && loaded[t] != NOT) { const uint32_t c = cl[t];
        if (blk[t] > cur_blk[c]) dfr_diag[c][blk[t]].push_back(t); else C[c].dg.pend.push({std::max(upd_land[t], loaded[t]), item(0, t)}); } };
    auto block_done = [&](uint32_t c) {   // advance past finished blocks: their deferred DIAGs and LOADs, and the leaves of the new block
        while (cur_blk[c] + 1 < nblk[c] && blk_left[c][cur_blk[c]] == 0) { const uint32_t b = ++cur_blk[c];
            for (uint32_t t : dfr_diag[c][b]) C[c].dg.pend.push({std::max(upd_land[t], loaded[t]), item(0, t)});
            for (uint32_t t : dfr_load[c][b]) if (load_req[t] == 2) request_load(t, true);
            dfr_diag[c][b].clear(); dfr_load[c][b].clear(); feed_leaves(C[c]); } };
    size_t done_items = 0; const size_t need_items = size_t(T) * 4 + G.size() + [&]{ size_t n = 0; for (auto& x : G) n += x.c != cl[x.s]; return n; }();
    u64 end_all = 0;
    while (done_items < need_items) {
        // the unit that can act first
        int bc = -1, bu = -1; u64 bnow = NOT;
        for (uint32_t c = 0; c < K; ++c) { Unit* us[5] = {&C[c].dg, &C[c].ar, &C[c].ld, &C[c].st, &C[c].sc};
            for (int u = 0; u < 5; ++u) { Unit& x = *us[u];
                if (u == 0) { const bool ring_ok = C[c].dseq.size() < R || C[c].ntrsm + R > C[c].dseq.size(); if (!ring_ok) continue; }
                u64 now = NOT;
                if (u == 1 && C[c].tnext < C[c].dseq.size()) now = std::max(x.free_at, dg_done[C[c].dseq[C[c].tnext]]);
                if (!x.rdy.empty()) now = std::min(now, x.free_at); else if (!x.pend.empty()) now = std::min(now, std::max(x.free_at, x.pend.top().first));
                if (now < bnow) { bnow = now; bc = c; bu = u; } } }
        if (bc < 0) { std::fprintf(stderr, "%s: deadlock in the multi-cluster simulation (%zu of %zu items)\n", name.c_str(), done_items, need_items);
            for (uint32_t k = 0; k < K; ++k) std::fprintf(stderr, "  c%u: block %u of %llu, left %u, dseq %zu trsm %zu, rdy/pend dg %zu/%zu ar %zu/%zu ld %zu/%zu st %zu/%zu\n", k, cur_blk[k], (unsigned long long)nblk[k], blk_left[k][cur_blk[k]],
                C[k].dseq.size(), C[k].ntrsm, C[k].dg.rdy.size(), C[k].dg.pend.size(), C[k].ar.rdy.size(), C[k].ar.pend.size(), C[k].ld.rdy.size(), C[k].ld.pend.size(), C[k].st.rdy.size(), C[k].st.pend.size());
            int shown = 0; for (uint32_t t = 0; t < T && shown < 6; ++t) if (dg_done[t] == NOT && blk[t] <= cur_blk[cl[t]]) { ++shown;
                std::fprintf(stderr, "  stuck t=%u c%u blk %u upd_left %u loaded %d load_req %d\n", t, cl[t], blk[t], upd_left[t], loaded[t] != NOT, (int)load_req[t]);
                for (uint64_t q : into[t]) { const uint32_t r = src_of[q]; if (cp_land[r] == NOT) std::fprintf(stderr, "    src %u c%u blk %u dg %d trsm %d\n", r, cl[r], blk[r], dg_done[r] != NOT, cp_land[r] != NOT);
                    else for (uint32_t g : groups_of[r]) for (uint64_t q2 : G[g].q) if (q2 == q) { const Group& x = G[g];
                        std::fprintf(stderr, "    group of src %u (c%u) -> c%u: pushed %d src_ready %d registered %d unloaded %u st_done %d targets:", r, cl[r], x.c, x.pushed, x.src_ready != NOT, x.registered, x.unloaded, st_done[r] != NOT);
                        for (uint64_t q3 : x.q) std::fprintf(stderr, " %u(blk %u ld %d req %d)", pt[q3], blk[pt[q3]], loaded[pt[q3]] != NOT, (int)load_req[pt[q3]]); std::fprintf(stderr, "\n"); } } }
            return 2; }
        Cl& c = C[bc]; Unit* us[5] = {&c.dg, &c.ar, &c.ld, &c.st, &c.sc}; Unit& U = *us[bu];
        while (!U.pend.empty() && U.pend.top().first <= bnow) { const uint64_t it = U.pend.top().second; U.pend.pop(); U.rdy.push({prio_item(it), it}); }
        if (bu == 0) {   // DIAG
            const uint32_t t = U.rdy.top().second & ((1ull << 56) - 1); U.rdy.pop();
            const size_t du = diag_rr ? c.dseq.size() % c.dfree.size() : size_t(std::min_element(c.dfree.begin(), c.dfree.end()) - c.dfree.begin());   // --diag-units: the unit free first; --diag-rr: in turn
            const u64 dnow = c.dfree[du] > p.T_diag_overlap ? c.dfree[du] - p.T_diag_overlap : 0; u64 st = std::max({dnow, upd_land[t], loaded[t]});
            if (c.dseq.size() >= R) st = std::max(st, c.dland[c.dseq.size() - R]);
            dg_done[t] = st + dD(t); c.dfree[du] = dg_done[t]; U.free_at = diag_rr ? c.dfree[(c.dseq.size() + 1) % c.dfree.size()] : *std::min_element(c.dfree.begin(), c.dfree.end()); c.busy_dg += dD(t); c.dseq.push_back(t); c.dland.push_back(NOT); ++done_items;
            if (into[t].empty()) { --c.leaves_wait; feed_leaves(c); }
            for (uint64_t q = pp[t]; q < pp[t + 1]; ++q) request_load(pt[q], cl[pt[q]] == cl[t]);   // targets of t: loaded before its updates arrive
            continue;
        }
        if (bu == 1) {   // array: the next TRSM in DIAG order or a ready group
            const bool tc = c.tnext < c.dseq.size(); const uint32_t ts = tc ? c.dseq[c.tnext] : 0; const u64 tready = tc ? dg_done[ts] : NOT;
            const bool take_t = tc && tready <= bnow && (U.rdy.empty() || blD[ts] - dD(ts) >= U.rdy.top().first);
            if (take_t) {
                const u64 st = std::max(U.free_at, tready); U.free_at = st + dT(ts); c.busy_ar += dT(ts); cp_land[ts] = U.free_at + p.L_rmw; c.dland[c.tnext] = cp_land[ts]; ++c.tnext; ++c.ntrsm; ++done_items;
                c.st.pend.push({cp_land[ts], item(5, ts)}); --blk_left[bc][blk[ts]]; block_done(bc);
                if (sb_share && local_left[ts] > 0) { const u64 lim = own_res ? own_res : kSbVecs; if (nvec[ts] <= kSbVecs && sb_room(bc, st, nvec[ts], lim)) { C[bc].live_sb += nvec[ts]; own_sb[ts] = 1; ++c.sb_own; } else ++c.sb_own_miss; }
                for (uint32_t g : groups_of[ts]) if (G[g].c == cl[ts]) { G[g].src_ready = cp_land[ts]; group_try(g); }
            } else {
                const uint32_t g0 = U.rdy.top().second & ((1ull << 56) - 1); U.rdy.pop();
                // --pack (HiSLU: one thread block, several tasks): ready narrow groups (source width <= array / 2) with disjoint targets and widths summing to
                // at most the array share one instruction: one O_op, side by side on the array, the instruction lasts as long as its longest group
                vector<uint32_t> sel{g0}; const uint32_t aw = arr[bc];
                if (pack && 2 * w[G[g0].s] <= aw) {
                    uint32_t used = w[G[g0].s]; vector<uint32_t> tg; for (uint64_t q : G[g0].q) tg.push_back(pt[q]);
                    vector<Unit::PT> held;
                    for (int k = 0; k < 16 && !U.rdy.empty() && used < aw; ++k) { const Unit::PT x = U.rdy.top(); U.rdy.pop(); const uint32_t g2 = x.second & ((1ull << 56) - 1);
                        bool ok = 2 * w[G[g2].s] <= aw && used + w[G[g2].s] <= aw;
                        if (ok) for (uint64_t q : G[g2].q) if (std::find(tg.begin(), tg.end(), pt[q]) != tg.end()) { ok = false; break; }
                        if (ok) { sel.push_back(g2); used += w[G[g2].s]; for (uint64_t q : G[g2].q) tg.push_back(pt[q]); } else held.push_back(x); }
                    for (auto& x : held) U.rdy.push(x);
                }
                u64 st0 = U.free_at; for (uint32_t g : sel) { st0 = std::max(st0, G[g].src_ready); for (uint64_t q : G[g].q) st0 = std::max(st0, loaded[pt[q]]); }
                u64 tend = st0 + p.base_O_op;
                u64 tseq = st0 + p.base_O_op;   // --pack-limited: the packed groups share the inflow (one after the other), only the instruction overhead is saved
                for (uint32_t g : sel) { Group& x = G[g]; u64 t = packlim ? tseq : st0 + p.base_O_op;
                    for (uint64_t q : x.q) { t += dArm(q, x.s); const uint32_t o = pt[q]; upd_land[o] = std::max(upd_land[o], t + p.L_rmw); if (--upd_left[o] == 0) diag_try(o); }
                    tend = std::max(tend, t); tseq = t; x.end = t + p.L_rmw; ++done_items;
                    if (x.c == cl[x.s]) { last_local[x.s] = std::max(last_local[x.s], x.end); --local_left[x.s]; if (local_left[x.s] == 0 && own_sb[x.s]) C[cl[x.s]].frees_sb.push({last_local[x.s], int64_t(nvec[x.s])}); try_free(x.s); }
                    else if (in_sb[g]) C[bc].frees_sb.push({x.end, int64_t(nvec[x.s])}); else add_free(bc, x.end, nvec[x.s], 2); }   // the fetched copy is freed
                c.busy_ar += tend - st0; U.free_at = tend; ++c.instr_groups; c.packed_extra += sel.size() - 1;
            }
            continue;
        }
        if (bu == 4) {   // --w1-scalar: an APPLY group of a width-1 source on its own scalar path, beside the array, without instruction / target overhead
            const uint32_t g = U.rdy.top().second & ((1ull << 56) - 1); U.rdy.pop(); Group& x = G[g];
            u64 t = std::max(U.free_at, x.src_ready); for (uint64_t q : x.q) t = std::max(t, loaded[pt[q]]); const u64 st0 = t;
            for (uint64_t q : x.q) { t += dArm(q, x.s) - p.O_tgt; const uint32_t o = pt[q]; upd_land[o] = std::max(upd_land[o], t + p.L_rmw); if (--upd_left[o] == 0) diag_try(o); }
            c.busy_sc += t - st0; U.free_at = t; x.end = t + p.L_rmw; ++done_items;
            if (x.c == cl[x.s]) { last_local[x.s] = std::max(last_local[x.s], x.end); --local_left[x.s]; if (local_left[x.s] == 0 && own_sb[x.s]) C[cl[x.s]].frees_sb.push({last_local[x.s], int64_t(nvec[x.s])}); try_free(x.s); } else if (in_sb[g]) C[bc].frees_sb.push({x.end, int64_t(nvec[x.s])}); else add_free(bc, x.end, nvec[x.s], 2);
            continue;
        }
        if (bu == 2) {   // MemLoad: LOAD of an own shape or FETCH of a remote source
            const uint64_t it = U.rdy.top().second; U.rdy.pop(); const uint64_t k = it >> 56, x = it & ((1ull << 56) - 1); ++done_items;
            if (k == 3) { const uint32_t t = x; const u64 st = admit(bc, std::max(U.free_at, bnow), nvec[t]); U.free_at = st + ld_occ(nvec[t]); c.busy_ld += ld_occ(nvec[t]); loaded[t] = st + ld_lat(nvec[t]);
                diag_try(t);
                for (uint32_t g : wait_on[t]) { if (--G[g].unloaded == 0) group_try(g); } wait_on[t].clear(); }
            else { Group& gx = G[x]; const u64 bytes = u64(nvec[gx.s]) * w[gx.s] * 4; const u64 xf = (u64)std::ceil(bytes / xbpc);
                bool sbx = fetch_sb && nvec[gx.s] <= kSbVecs; const u64 now0 = std::max(U.free_at, bnow);
                if (sbx && sb_share) { if (sb_room(bc, now0, nvec[gx.s], kSbVecs)) ++c.sb_fetch; else { sbx = false; ++c.sb_fetch_miss; } }
                in_sb[x] = sbx; last_kinds = 0;
                const u64 st = sbx ? (sb_share ? (C[bc].live_sb += nvec[gx.s], now0) : admit_sb(bc, now0, nvec[gx.s])) : admit(bc, now0, nvec[gx.s]);
                ++c.nfetch_w; if (!sbx && last_kinds == 3) ++c.w3; if (!sbx && last_kinds) { ++c.wany; if (last_kinds & 1) ++c.wk1; if (last_kinds & 2) ++c.wk2; }   // remote ST + SR + CP: three waits
                const u64 occ = std::max<u64>(ld_occ(nvec[gx.s]), (p.ld_occ_fixed >= 0 ? p.ld_occ_fixed : p.L_ld_fixed) + xf);
                U.free_at = st + occ; c.busy_ld += occ; c.fetch_bytes += bytes; ++c.fetches;
                gx.src_ready = st + std::max<u64>(ld_lat(nvec[gx.s]), p.L_ld_fixed + xf); group_try(x); }
            continue;
        }
        {   // MemStore: STORE (publishes the source to the other clusters)
            const uint32_t t = U.rdy.top().second & ((1ull << 56) - 1); U.rdy.pop(); const u64 st = std::max(U.free_at, bnow); U.free_at = st + st_lat(nvec[t]); c.busy_st += st_lat(nvec[t]);
            st_done[t] = U.free_at; end_all = std::max(end_all, st_done[t]); ++done_items; try_free(t);
            for (uint32_t g : groups_of[t]) if (G[g].c != cl[t]) C[G[g].c].ld.pend.push({st_done[t], item(4, g)});
        }
    }
    for (uint32_t t = 0; t < T; ++t) end_all = std::max({end_all, dg_done[t], cp_land[t]});
    for (auto& x : G) end_all = std::max(end_all, x.end);
    // longest dependence path with the step costs (no unit sharing): DIAG after the updates, TRSM, groups (a cross-cluster one after STORE + fetch), arms in order
    u64 lb_cpath = 0; { vector<u64> upd(T, 0);
        for (uint32_t t = 0; t < T; ++t) { const u64 cp = upd[t] + dD(t) + dT(t) + p.L_rmw; lb_cpath = std::max(lb_cpath, cp);
            for (uint32_t g : groups_of[t]) { const Group& x = G[g]; u64 a = cp + p.base_O_op;
                if (x.c != cl[t]) a += st_lat(nvec[t]) + std::max<u64>(ld_lat(nvec[t]), p.L_ld_fixed + (u64)std::ceil(u64(nvec[t]) * w[t] * 4 / xbpc));
                for (uint64_t q : x.q) { a += dArm(q, t); upd[pt[q]] = std::max(upd[pt[q]], a + p.L_rmw); lb_cpath = std::max(lb_cpath, a + p.L_rmw); } } } }
    std::string o; auto kv = [&](const std::string& k, const std::string& v) { o += k + "=" + v + "\n"; }; auto u = [](unsigned long long v) { return std::to_string(v); };
    kv("matrix", name); kv("K", u(K)); kv("array", u(A)); kv("xbw_gbps", std::to_string(xbw)); kv("supernodes", u(T)); kv("pairs", u(pt.size())); kv("groups", u(G.size())); kv("total", u(end_all));
    u64 cross = 0;
    for (uint32_t k = 0; k < K; ++k) { auto& ev = C[k].pool_ev; std::sort(ev.begin(), ev.end(), [](const std::pair<u64, int64_t>& a, const std::pair<u64, int64_t>& b) { return a.first != b.first ? a.first < b.first : a.second < b.second; });
        int64_t cur = 0, peak = 0; for (auto& e : ev) { cur += e.second; peak = std::max(peak, cur); }
        uint32_t ns = 0; double wsum = 0; for (uint32_t t = 0; t < T; ++t) if (cl[t] == k) { ++ns; wsum += wt[t]; }
        const std::string pfx = "c" + std::to_string(k) + ".";
        kv(pfx + "supernodes", u(ns)); kv(pfx + "work", u((u64)wsum)); kv(pfx + "busy_diag", u(C[k].busy_dg)); kv(pfx + "busy_array", u(C[k].busy_ar)); kv(pfx + "busy_load", u(C[k].busy_ld)); kv(pfx + "busy_store", u(C[k].busy_st));
        kv(pfx + "fetches", u(C[k].fetches)); kv(pfx + "fetch_bytes", u(C[k].fetch_bytes)); kv(pfx + "pool_peak", u((u64)peak)); kv(pfx + "pool_cap", u(cap[k])); kv(pfx + "blocks", u(nblk[k])); kv(pfx + "too_big", u(too_big[k])); kv(pfx + "overflow", u(C[k].overflow)); kv(pfx + "array", u(arr[k])); kv(pfx + "sb_fetch", u(C[k].sb_fetch)); kv(pfx + "sb_fetch_miss", u(C[k].sb_fetch_miss)); kv(pfx + "sb_own", u(C[k].sb_own)); kv(pfx + "sb_own_miss", u(C[k].sb_own_miss)); kv(pfx + "fetch_w3", u(C[k].w3)); kv(pfx + "fetches_w", u(C[k].nfetch_w)); kv(pfx + "fetch_waited", u(C[k].wany)); kv(pfx + "fetch_wait_sr", u(C[k].wk1)); kv(pfx + "fetch_wait_cp", u(C[k].wk2)); cross += C[k].fetch_bytes; }
    kv("cross_bytes", u(cross)); kv("lb_cpath", u(lb_cpath));
    { u64 ig = 0, pe = 0; for (auto& x : C) { ig += x.instr_groups; pe += x.packed_extra; } kv("group_instructions", u(ig)); kv("groups_packed_away", u(pe)); kv("trsms", u(T)); }
    { double wa = 0, wx = 0; vector<double> ww(17, 0); vector<u64> nw(17, 0); for (uint32_t t = 0; t < T; ++t) { wa += wt[t]; if (t < art.merged_cross.size() && art.merged_cross[t]) wx += wt[t]; ww[std::min<uint32_t>(w[t], 16)] += wt[t]; ++nw[std::min<uint32_t>(w[t], 16)]; }
      kv("merged", u(rep.merged)); kv("merged_cross", u(rep.merged_cross)); kv("merged_cross_work_share", std::to_string(wa > 0 ? wx / wa : 0));
      for (int k = 1; k <= 16; ++k) if (nw[k]) { kv("width" + std::to_string(k) + ".count", u(nw[k])); kv("width" + std::to_string(k) + ".work_share", std::to_string(ww[k] / wa)); } } kv("plan_supernodes_report", u(rep.supernodes));
    if (!out.empty()) { FILE* f = std::fopen(out.c_str(), "w"); if (f) { std::fputs(o.c_str(), f); std::fclose(f); } }
    std::fputs(o.c_str(), stdout);
    return 0;
}
