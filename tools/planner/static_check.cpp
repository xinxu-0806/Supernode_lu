#include "static_check.h"
#include <algorithm>
#include <map>
#include <sstream>
#include <unordered_map>

namespace {
// life of a pool range: 1 loaded, 2 DIAG done (L\U of the diagonal block in place), 3 TRSM done (panels solved; may be a source and be stored)
struct Range { uint32_t addr, n_vec, w, hbm; int state = 1; };
struct Ctx {
    StaticCheckResult* r; const StaticCheckOptions* opt;
    void bad(const std::string& m) { ++r->violations; if (r->messages.size() < opt->max_messages) r->messages.push_back(m); }
};
std::string at(const char* q, uint64_t word) { std::ostringstream s; s << q << " word " << word << ": "; return s.str(); }
// canonical waits within one stream (ISA_v0.1 3.1)
struct CanonCheck {
    uint32_t mx[isa::NCOUNTERS] = {0, 0, 0, 0, 0};
    void check(Ctx& c, const char* q, uint64_t pos, const isa::Wait* w, uint32_t n) {
        for (uint32_t k = 0; k < n; ++k) {
            if (k > 0 && w[k].counter <= w[k - 1].counter) c.bad(at(q, pos) + "waits not in ascending counter order (non-canonical)");
            if (w[k].value <= mx[w[k].counter]) c.bad(at(q, pos) + "redundant wait (non-canonical)");
            mx[w[k].counter] = std::max(mx[w[k].counter], w[k].value);
        }
    }
};
}

StaticCheckResult static_check(const uint32_t* mem, size_t mem_words, const uint32_t* comp, size_t comp_words, const uint32_t* diag, size_t diag_words, const StaticCheckOptions& opt) {
    StaticCheckResult res; Ctx c{&res, &opt};
    using namespace isa;
    // ---------- pass 1: decode the three streams completely (field checks, canonical waits, descriptor checks) ----------
    struct MemI { MemInstr m; uint64_t pos; };
    struct CompI { bool group; TrsmInstr t; GroupHeader g; uint64_t pos; };
    struct DiagI { DiagInstr d; uint64_t pos; };
    std::vector<MemI> memv; std::vector<CompI> compv; std::vector<DiagI> diagv;
    Wait mem_end_w[2], comp_end_w[2], diag_end_w[2]; uint32_t mem_end_nw = 0, comp_end_nw = 0, diag_end_nw = 0;
    std::vector<std::pair<uint64_t, uint64_t>> hbm_ranges;   // [first unit, end unit) of every LOAD and PIVCHK: must not overlap
    {   // MEMQ
        uint64_t i = 0; CanonCheck cc; bool end = false;
        // FACT is overwritten in place (one buffer on fact_rd and fact_wr): no FACT unit may be read after it was written in the same run
        // (LOAD and PIVCHK read, STORE and PIVCHK write; a PIVCHK reads its segment before writing it). MEMQ order is enough: the check forbids every such pair.
        std::map<uint64_t, uint64_t> written;   // first unit -> end unit, disjoint
        auto overlaps = [&](uint64_t a, uint64_t b) { auto it = written.upper_bound(a); if (it != written.begin() && std::prev(it)->second > a) return true; return it != written.end() && it->first < b; };
        auto add = [&](uint64_t a, uint64_t b) {
            auto it = written.upper_bound(a); if (it != written.begin() && std::prev(it)->second >= a) { --it; a = it->first; b = std::max(b, it->second); it = written.erase(it); }
            while (it != written.end() && it->first <= b) { b = std::max(b, it->second); it = written.erase(it); }
            written[a] = b; };
        auto read_after_write = [&](uint64_t pos, const char* what, uint64_t a, uint64_t b) { if (overlaps(a, b)) { ++res.fact_reads_after_write; c.bad(at("MEMQ", pos) + what + " reads FACT units written earlier in the run"); } };
        while (i < mem_words) {
            MemInstr m; int e = dec_mem(mem + i, mem + mem_words, m);
            if (e) { c.bad(at("MEMQ", i) + err_name(e)); break; }
            cc.check(c, "MEMQ", i, m.waits, m.nwait);
            if (m.op == OP_END) { mem_end_nw = m.nwait; mem_end_w[0] = m.waits[0]; mem_end_w[1] = m.waits[1]; res.mem_words = i + m.words(); end = true; break; }
            memv.push_back({m, i}); i += m.words();
            const uint64_t shape_end = m.hbm_addr + (uint64_t(m.n_vec) * m.w * 4 + 63) / 64;
            if (m.op == MEM_LOAD) { ++res.loads; hbm_ranges.push_back({m.hbm_addr, shape_end}); read_after_write(i - m.words(), "LOAD", m.hbm_addr, shape_end); }
            else if (m.op == MEM_STORE) { ++res.stores; add(m.hbm_addr, shape_end); }
            else {
                ++res.pivchks; hbm_ranges.push_back({m.hbm_addr, m.hbm_addr + unit_seg_units(m.n_vec)});
                read_after_write(i - m.words(), "PIVCHK", m.hbm_addr, m.hbm_addr + unit_seg_units(m.n_vec)); add(m.hbm_addr, m.hbm_addr + unit_seg_units(m.n_vec));
                if (opt.fact_units && m.hbm_addr + unit_seg_units(m.n_vec) > opt.fact_units) c.bad(at("MEMQ", i - m.words()) + "PIVCHK beyond the FACT area");
            }
        }
        res.memq_bytes = 4 * res.mem_words;
        if (!end) c.bad("MEMQ: no END reached while decoding");
    }
    {   // DIAGQ
        uint64_t i = 0; CanonCheck cc; bool end = false;
        while (i < diag_words) {
            if ((diag[i] >> 28) == OP_END) {
                int e = dec_end(diag + i, diag + diag_words, diag_end_nw, diag_end_w); if (e) { c.bad(at("DIAGQ", i) + "bad END: " + err_name(e)); break; }
                cc.check(c, "DIAGQ", i, diag_end_w, diag_end_nw); res.diag_words = i + 1 + diag_end_nw; end = true; break;
            }
            DiagInstr d; int e = dec_diag(diag + i, diag + diag_words, d);
            if (e) { c.bad(at("DIAGQ", i) + "DIAG: " + err_name(e)); break; }
            cc.check(c, "DIAGQ", i, d.waits, d.nwait);
            if (!d.packed && d.dw != d.w) c.bad(at("DIAGQ", i) + "dw differs from w for a shape that is not packed");
            diagv.push_back({d, i}); ++res.diags; i += d.words();
        }
        res.diagq_bytes = 4 * res.diag_words;
        if (!end) c.bad("DIAGQ: no END reached while decoding");
    }
    {   // COMPQ
        uint64_t i = 0; CanonCheck cc; bool end = false;
        while (i < comp_words) {
            uint32_t w0 = comp[i]; uint32_t op = w0 >> 28; CompI ci{}; ci.pos = i;
            if (op == OP_END) {
                int e = dec_end(comp + i, comp + comp_words, comp_end_nw, comp_end_w); if (e) { c.bad(at("COMPQ", i) + "bad END: " + err_name(e)); break; }
                cc.check(c, "COMPQ", i, comp_end_w, comp_end_nw); end = true; i += 1 + comp_end_nw; break;
            }
            if (op == COMP_TRSM) {
                int e = dec_trsm(comp + i, comp + comp_words, ci.t); if (e) { c.bad(at("COMPQ", i) + "TRSM: " + err_name(e)); break; }
                cc.check(c, "COMPQ", i, ci.t.waits, ci.t.nwait);
                ci.group = false; res.hdr_bytes += 4 * ci.t.words(); ++res.trsms; compv.push_back(ci); i += ci.t.words(); continue;
            }
            if (op == COMP_APPLY) {
                int e = dec_group_header(comp + i, comp + comp_words, ci.g); if (e) { c.bad(at("COMPQ", i) + "APPLY_GROUP: " + err_name(e)); break; }
                cc.check(c, "COMPQ", i, ci.g.waits, ci.g.nwait);
                ci.group = true; res.hdr_bytes += 4 * ci.g.header_words(); ++res.groups;
                uint64_t j = i + ci.g.header_words(); bool dead = false;
                const uint32_t R_s = ci.g.n_col_vec - ci.g.w_s, C_s = ci.g.n_row_vec;
                for (uint32_t t = 0; t < ci.g.n_targets; ++t) {
                    TargetRec tr; int e2 = dec_target(comp + j, comp + comp_words, tr);
                    if (e2) { c.bad(at("COMPQ", j) + "target: " + err_name(e2)); dead = true; break; }
                    ++res.targets; res.subhead_bytes += 28; res.desc_bytes += 4ull * (tr.v_nw + tr.h_nw);
                    const uint32_t vpop = __builtin_popcount(tr.vmask), hpop = __builtin_popcount(tr.hmask);
                    const uint32_t wo = tr.w_o;
                    if (wo < 16 && ((tr.vmask | tr.hmask) >> wo)) c.bad(at("COMPQ", j) + "mask bit beyond w_o");
                    if (tr.vstream > R_s || tr.vres0 > C_s || tr.vres0 + vpop > C_s) c.bad(at("COMPQ", j) + "stream/resident start out of the panel lists");
                    const uint32_t v_len = tr.vstream <= R_s ? R_s - tr.vstream : 0;
                    const uint32_t hstream = tr.vres0 + vpop, h_len = hstream <= C_s ? C_s - hstream : 0;
                    if (hpop > v_len) c.bad(at("COMPQ", j) + "horizontal resident count exceeds the vertical stream");
                    const bool varm = tr.vmask != 0 && v_len > 0, harm = tr.hmask != 0 && h_len > 0;
                    if (!varm && !harm) c.bad(at("COMPQ", j) + "target without any arm");
                    if ((tr.v_nw == 0) != !varm) c.bad(at("COMPQ", j) + "v_nw does not match arm presence");
                    if ((tr.h_nw == 0) != !harm) c.bad(at("COMPQ", j) + "h_nw does not match arm presence");
                    if (!varm && tr.vtype) c.bad(at("COMPQ", j) + "absent vertical arm with type 1");
                    if (!harm && tr.htype) c.bad(at("COMPQ", j) + "absent horizontal arm with type 1");
                    if (!opt.virtual_pool && tr.o_row < tr.o_col + wo) c.bad(at("COMPQ", j) + "o_row < o_col + w_o");
                    const bool same = isa::pool_group(ci.g.pool_s) == isa::pool_group(tr.o_col);
                    if ((bool)tr.same_group != same) c.bad(at("COMPQ", j) + "same_group flag inconsistent with the pool addresses");
                    if (isa::pool_group(tr.o_col) != isa::pool_group(tr.o_row) && !opt.virtual_pool) c.bad(at("COMPQ", j) + "o_col and o_row in different groups");
                    const uint32_t colpanel = opt.virtual_pool ? 0xFFFFFu : tr.o_row - tr.o_col;     // n_col_vec_o (placeholder addresses in a virtual pool: no bound)
                    auto check_arm = [&](bool present, uint32_t type, uint32_t nw, const uint32_t* d, uint32_t len, uint32_t limit, const char* what) {
                        if (!present) return;
                        res.total_beats += len; if (tr.same_group) res.same_group_beats += len;
                        if (type == 0) {   // segments
                            uint64_t sum = 0; bool okseg = true;
                            for (uint32_t k = 0; k < nw; ++k) { uint32_t st = d[k] & 0xFFFFF, ln = d[k] >> 20; if (ln < 1) okseg = false; sum += ln; if (st + ln > limit) okseg = false; }
                            if (!okseg) c.bad(at("COMPQ", j) + what + ": segment with zero length or beyond the target panel");
                            if (sum != len) c.bad(at("COMPQ", j) + what + ": segment lengths do not add up to the stream length");
                            if (opt.deep && sum == len && okseg) {       // canonical: positions only if strictly smaller
                                bool all16 = true;
                                for (uint32_t k = 0; k < nw; ++k) { uint32_t st = d[k] & 0xFFFFF, ln = d[k] >> 20; if (st + ln - 1 > 65535) { all16 = false; break; } }
                                if (all16 && (len + 1) / 2 < nw) c.bad(at("COMPQ", j) + what + ": positions would be strictly smaller (non-canonical choice)");
                            }
                        } else {           // positions
                            if (nw != (len + 1) / 2) c.bad(at("COMPQ", j) + what + ": position word count != ceil(stream/2)");
                            bool okpos = true;
                            for (uint32_t k = 0; k < len; ++k) { uint32_t pos = (d[k / 2] >> (16 * (k % 2))) & 0xFFFF; if (pos >= limit) okpos = false; }
                            if (len % 2 && (d[nw - 1] >> 16) != 0) c.bad(at("COMPQ", j) + what + ": odd tail not zero");
                            if (!okpos) c.bad(at("COMPQ", j) + what + ": position beyond the target panel");
                            if (opt.deep) {   // segments of the same positions
                                uint64_t segs = 0; long long prev = -2; uint32_t run = 0;
                                for (uint32_t k = 0; k < len; ++k) { long long pos = (d[k / 2] >> (16 * (k % 2))) & 0xFFFF; if (pos != prev + 1 || run == 4095) { ++segs; run = 0; } ++run; prev = pos; }
                                if (segs <= nw) c.bad(at("COMPQ", j) + what + ": segments would not be larger (ties must use segments)");
                            }
                        }
                    };
                    check_arm(varm, tr.vtype, tr.v_nw, tr.vdesc, v_len, colpanel, "vertical arm");
                    check_arm(harm, tr.htype, tr.h_nw, tr.hdesc, h_len, 0xFFFFF, "horizontal arm");
                    j += tr.words();
                }
                if (dead) break;
                compv.push_back(ci); i = j; continue;
            }
            c.bad(at("COMPQ", i) + (op == COMP_RSVD_FACTOR ? "illegal opcode 0x1 (v0 FACTOR)" : "illegal opcode")); break;
        }
        res.comp_words = i; if (!end) c.bad("COMPQ: no END reached while decoding");
    }
    // FACT ranges of the LOADs and PIVCHKs must not overlap (each shape and each unit segment has its own place)
    {
        std::sort(hbm_ranges.begin(), hbm_ranges.end());
        for (size_t k = 1; k < hbm_ranges.size(); ++k) if (hbm_ranges[k].first < hbm_ranges[k - 1].second) { c.bad("FACT ranges of two LOAD / PIVCHK instructions overlap"); break; }
    }
    // pairing: the k-th TRSM and the k-th DIAG name the same shape
    {
        std::vector<const TrsmInstr*> tr; for (auto& x : compv) if (!x.group) tr.push_back(&x.t);
        if (tr.size() != diagv.size()) { res.pairing = true; c.bad("DIAG and TRSM counts differ (" + std::to_string(diagv.size()) + " vs " + std::to_string(tr.size()) + ")"); }
        for (size_t k = 0; k < std::min(tr.size(), diagv.size()); ++k)
            if (tr[k]->pool_addr != diagv[k].d.pool_addr || tr[k]->w != diagv[k].d.w) { res.pairing = true; c.bad(at("DIAGQ", diagv[k].pos) + "DIAG " + std::to_string(k + 1) + " and TRSM " + std::to_string(k + 1) + " differ in pool_addr or w"); break; }
    }
    if (res.violations && (memv.empty() && compv.empty() && diagv.empty())) return res;
    // ---------- pass 2: abstract execution (zero latency, three in-order queues) with live pool ranges ----------
    uint32_t cnt[NCOUNTERS] = {0, 0, 0, 0, 0}; size_t mi = 0, ci = 0, di = 0; uint64_t trsm_done = 0;
    std::map<uint32_t, Range> live[2]; uint64_t live_addrs = 0;
    auto overlaps = [&](uint32_t g, uint32_t off, uint32_t n) {
        auto& L = live[g]; auto it = L.lower_bound(off);
        if (it != L.end() && it->first < off + n) return true;
        if (it != L.begin()) { --it; if (it->first + it->second.n_vec > off) return true; }
        return false;
    };
    auto find_live = [&](uint32_t addr) -> Range* {
        uint32_t g = isa::pool_group(addr), off = addr & 0x7FFFF; auto& L = live[g]; auto it = L.upper_bound(off);
        if (it == L.begin()) return nullptr; --it; return (off < it->first + it->second.n_vec) ? &it->second : nullptr;
    };
    auto waits_ok = [&](const Wait* w, uint32_t n) { for (uint32_t k = 0; k < n; ++k) if (cnt[w[k].counter] < w[k].value) return false; return true; };
    // ---------- ISA_v0.2 read coverage (TASK_M0 1.1): there is no implicit drain, so every read must be covered, directly or transitively, by a wait on
    // the last writer of what it reads. Coverage of an instruction = what its queue's previous instruction covered, plus for every wait the counter value
    // itself and the coverage of the instruction that the wait refers to. Writers: LOAD (LD), DIAG (DG), TRSM / APPLY_GROUP (CP). Independent of latencies.
    struct Cov { uint32_t ld = 0, cp = 0, dg = 0; void up(const Cov& o) { ld = std::max(ld, o.ld); cp = std::max(cp, o.cp); dg = std::max(dg, o.dg); } };
    std::vector<Cov> cov_load(1), cov_store(1), cov_comp(1), cov_diag(1);   // index = 1-based ordinal of the LOAD / STORE / COMPQ instruction / DIAG
    Cov cur_m, cur_d, cur_c;
    auto cover = [&](Cov base, const Wait* w, uint32_t n) {
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t v = w[k].value;
            switch (w[k].counter) {
                case LD: base.ld = std::max(base.ld, v); if (v < cov_load.size()) base.up(cov_load[v]); break;
                case CP: base.cp = std::max(base.cp, v); if (v < cov_comp.size()) base.up(cov_comp[v]); break;
                case DG: base.dg = std::max(base.dg, v); if (v < cov_diag.size()) base.up(cov_diag[v]); break;
                default: if (v < cov_store.size()) base.up(cov_store[v]); break;   // ST, SR
            }
        }
        return base;
    };
    // last writer per vector: (queue << 30) | ordinal. Real pool: per group address. Virtual pool (placeholder addresses, one per shape): per (shape, vector index),
    // the shape identified by its placeholder at its LOAD.
    std::vector<uint32_t> lw[2] = {std::vector<uint32_t>(1u << 19, 0), std::vector<uint32_t>(1u << 19, 0)};
    std::vector<uint32_t> vshape[2] = {std::vector<uint32_t>(opt.virtual_pool ? 1u << 19 : 0, ~0u), std::vector<uint32_t>(opt.virtual_pool ? 1u << 19 : 0, ~0u)};
    std::vector<uint64_t> vbase; std::vector<uint32_t> vlw;
    std::vector<uint32_t> sbw(SRC_BUF_VECS, 0), sb_pool(SRC_BUF_VECS, ~0u), sb_vec(SRC_BUF_VECS, 0);           // source buffer: writer (TRSM ordinal), shape, vector
    enum { WL = 1, WD = 2, WC = 3 };
    auto covered = [&](uint32_t code, const Cov& cv) { const uint32_t q = code >> 30, o = code & 0x3FFFFFFFu; return q == 0 || (q == WL ? cv.ld >= o : q == WD ? cv.dg >= o : cv.cp >= o); };
    auto wname = [&](uint32_t code) { const uint32_t q = code >> 30; return std::string(q == WL ? "LOAD " : q == WD ? "DIAG " : "COMPQ instruction ") + std::to_string(code & 0x3FFFFFFFu); };
    // `base` is the pool address of the shape (its first vector), k the vector index inside the shape
    // A virtual plan issues every LOAD before every STORE, so a placeholder can be reused by a later LOAD before an earlier shape's STORE: MEMQ instructions
    // identify their shape by its FACT address (hbm_addr, unique per shape) instead; COMPQ and DIAGQ instructions run before later LOADs here (see below).
    std::unordered_map<uint32_t, uint32_t> vhbm; uint32_t force_id = ~0u;
    auto slot = [&](uint32_t base, uint32_t k) -> uint32_t& {
        if (!opt.virtual_pool) return lw[isa::pool_group(base)][((base & 0x7FFFFu) + k) & 0x7FFFFu];
        const uint32_t id = force_id != ~0u ? force_id : vshape[isa::pool_group(base)][base & 0x7FFFFu];
        static uint32_t dummy; if (id == ~0u || vbase[id] + k >= vbase[id + 1]) { dummy = 0; return dummy; }
        return vlw[vbase[id] + k];
    };
    auto rd = [&](const char* q, uint64_t pos, uint32_t base, uint32_t k, const Cov& cv) {
        const uint32_t code = slot(base, k);
        if (!covered(code, cv)) { ++res.uncovered_reads; if (res.uncovered_reads <= 3) c.bad(at(q, pos) + "reads vector " + std::to_string(k) + " of the shape at pool address " + std::to_string(base) + ", last written by " + wname(code) + ", without a covering wait"); else ++res.violations; }
    };
    auto wr = [&](uint32_t base, uint32_t k, uint32_t code) { slot(base, k) = code; };
    if (opt.virtual_pool) vbase.push_back(0);
    std::vector<uint32_t> pos_buf;
    auto expand = [&](const uint32_t* d, uint32_t nw, uint32_t type, uint32_t len) {
        pos_buf.clear();
        if (type == 0) { for (uint32_t k = 0; k < nw; ++k) { const uint32_t st = d[k] & 0xFFFFF, ln = d[k] >> 20; for (uint32_t q = 0; q < ln; ++q) pos_buf.push_back(st + q); } }
        else for (uint32_t k = 0; k < len && k / 2 < nw; ++k) pos_buf.push_back((d[k / 2] >> (16 * (k % 2))) & 0xFFFF);
    };
    uint32_t n_ld = 0;
    bool mem_end = false, comp_end = false, diag_end = false;
    // Order of the abstract execution: MEMQ, DIAGQ, COMPQ, each as far as its waits allow (exposes missing waits). With a virtual pool the MEMQ has no SR
    // waits and would run arbitrarily far ahead, reusing placeholder addresses of shapes still in use: there the MEMQ takes one step only when nothing else can.
    int mem_budget = opt.virtual_pool ? 0 : -1; bool mem_tried = false;
    while (true) {
        bool progressed = false;
        // MEMQ
        while (!mem_end && mem_budget != 0) {
            if (mem_budget > 0) --mem_budget;
            if (mi >= memv.size()) { if (waits_ok(mem_end_w, mem_end_nw)) { mem_end = true; progressed = true; } break; }
            const MemInstr& m = memv[mi].m;
            if (!waits_ok(m.waits, m.nwait)) break;
            uint32_t g = isa::pool_group(m.pool_addr), off = m.pool_addr & 0x7FFFF;
            cur_m = cover(cur_m, m.waits, m.nwait);
            if (m.op == MEM_LOAD) {
                cov_load.push_back(cur_m); ++n_ld;
                if (opt.virtual_pool) { vshape[g][off] = uint32_t(vbase.size() - 1); vhbm[m.hbm_addr] = uint32_t(vbase.size() - 1); vbase.push_back(vbase.back() + m.n_vec); vlw.resize(vbase.back(), 0); }
                for (uint32_t k = 0; k < m.n_vec; ++k) wr(m.pool_addr, k, (WL << 30) | n_ld);
            }
            else if (m.op == MEM_STORE) {
                cov_store.push_back(cur_m);
                if (opt.virtual_pool) { auto f = vhbm.find(m.hbm_addr); force_id = f == vhbm.end() ? ~0u : f->second; }
                for (uint32_t k = 0; k < m.n_vec; ++k) rd("MEMQ", memv[mi].pos, m.pool_addr, k, cur_m);
                force_id = ~0u;
            }
            if (m.op == MEM_LOAD) {
                if (!opt.virtual_pool) {
                    if (off + m.n_vec > opt.group_addrs) c.bad(at("MEMQ", memv[mi].pos) + "LOAD beyond the pool group");
                    else if (overlaps(g, off, m.n_vec)) c.bad(at("MEMQ", memv[mi].pos) + "LOAD overlaps a live pool range");
                    else { live[g][off] = Range{off, m.n_vec, m.w, m.hbm_addr}; live_addrs += m.n_vec; res.peak_addresses = std::max(res.peak_addresses, live_addrs); }
                }
                if (opt.fact_units && m.hbm_addr + (uint64_t(m.n_vec) * m.w * 4 + 63) / 64 > opt.fact_units) c.bad(at("MEMQ", memv[mi].pos) + "LOAD beyond the FACT area");
                ++cnt[LD];
            } else if (m.op == MEM_STORE) {
                if (!opt.virtual_pool) {
                    auto& L = live[g]; auto it = L.find(off);
                    if (it == L.end()) c.bad(at("MEMQ", memv[mi].pos) + "STORE of a range that is not live");
                    else {
                        if (it->second.n_vec != m.n_vec || it->second.w != m.w || it->second.hbm != m.hbm_addr) c.bad(at("MEMQ", memv[mi].pos) + "STORE fields differ from the LOAD of that range");
                        if (!opt.mem_only && it->second.state != 3) c.bad(at("MEMQ", memv[mi].pos) + "STORE before TRSM of that range");
                        live_addrs -= it->second.n_vec; L.erase(it);
                    }
                }
                ++cnt[ST]; ++cnt[SR];   // zero latency: the read-out and the write responses complete together
            }
            ++mi; progressed = true;
        }
        // DIAGQ
        while (!diag_end) {
            if (di >= diagv.size()) { if (waits_ok(diag_end_w, diag_end_nw)) { diag_end = true; progressed = true; } break; }
            const DiagI& d = diagv[di];
            if (!waits_ok(d.d.waits, d.d.nwait)) break;
            const uint64_t k = di + 1;
            if (k > opt.ring_depth && trsm_done < k - opt.ring_depth) {
                if (!res.ring_overwrite) c.bad(at("DIAGQ", d.pos) + "DIAG " + std::to_string(k) + " would overwrite ring slot " + std::to_string((k - 1) % opt.ring_depth) + " before TRSM " + std::to_string(k - opt.ring_depth) + " consumed it");
                res.ring_overwrite = true;
            }
            cur_d = cover(cur_d, d.d.waits, d.d.nwait);
            for (uint32_t q = 0; q < d.d.w; ++q) rd("DIAGQ", d.pos, d.d.pool_addr, q, cur_d);
            cov_diag.push_back(cur_d);
            for (uint32_t q = 0; q < d.d.w; ++q) wr(d.d.pool_addr, q, (WD << 30) | uint32_t(k));
            if (!opt.virtual_pool) {
                Range* r = find_live(d.d.pool_addr);
                if (!r || r->addr != (d.d.pool_addr & 0x7FFFF)) c.bad(at("DIAGQ", d.pos) + "DIAG of a shape that is not live");
                else { if (r->w != d.d.w) c.bad(at("DIAGQ", d.pos) + "DIAG width differs from the LOAD of that shape"); if (r->state != 1) c.bad(at("DIAGQ", d.pos) + "second DIAG of a shape"); r->state = 2; }
            }
            ++cnt[DG]; ++di; progressed = true;
        }
        // COMPQ
        while (!comp_end) {
            if (ci >= compv.size()) { if (waits_ok(comp_end_w, comp_end_nw)) { comp_end = true; progressed = true; } break; }
            const CompI& k = compv[ci];
            const Wait* w = k.group ? k.g.waits : k.t.waits; uint32_t nw = k.group ? k.g.nwait : k.t.nwait;
            if (!waits_ok(w, nw)) break;
            cur_c = cover(cur_c, w, nw); const uint32_t ord = uint32_t(ci + 1), wcode = (WC << 30) | ord;
            if (!k.group) {
                const uint32_t np = k.t.R + k.t.C;
                for (uint32_t q = 0; q < np; ++q) rd("COMPQ", k.pos, k.t.pool_addr, k.t.w + q, cur_c);
                for (uint32_t q = 0; q < np; ++q) wr(k.t.pool_addr, k.t.w + q, wcode);
                if (k.t.sb_en) for (uint32_t q = 0; q < np; ++q) { const uint32_t sl = sb_slot(k.t.sb_off, k.t.w + q, k.t.w); sbw[sl] = ord; sb_pool[sl] = k.t.pool_addr; sb_vec[sl] = k.t.w + q; }
            } else {
                const uint32_t np = k.g.n_col_vec - k.g.w_s + k.g.n_row_vec;
                for (uint32_t q = 0; q < np; ++q) {
                    if (!k.g.sb_en) { rd("COMPQ", k.pos, k.g.pool_s, k.g.w_s + q, cur_c); continue; }
                    const uint32_t sl = sb_slot(k.g.sb_off, k.g.w_s + q, k.g.w_s);
                    if (sb_pool[sl] != k.g.pool_s || sb_vec[sl] != k.g.w_s + q) { ++res.uncovered_reads; if (res.uncovered_reads <= 3) c.bad(at("COMPQ", k.pos) + "source-buffer slot " + std::to_string(sl) + " does not hold vector " + std::to_string(k.g.w_s + q) + " of the source"); else ++res.violations; }
                    else if (cur_c.cp < sbw[sl]) { ++res.uncovered_reads; if (res.uncovered_reads <= 3) c.bad(at("COMPQ", k.pos) + "reads source-buffer slot " + std::to_string(sl) + " written by COMPQ instruction " + std::to_string(sbw[sl]) + " without a covering wait"); else ++res.violations; }
                }
                uint64_t j = k.pos + k.g.header_words();
                const uint32_t R_s = k.g.n_col_vec - k.g.w_s;
                std::vector<std::pair<uint32_t, uint32_t>> wset;   // written (base, position): read first (read-modify-write), recorded after the whole instruction
                for (uint32_t t = 0; t < k.g.n_targets; ++t) {
                    TargetRec tr; dec_target(comp + j, comp + comp_words, tr);
                    const uint32_t vpop = __builtin_popcount(tr.vmask), v_len = tr.vstream <= R_s ? R_s - tr.vstream : 0, hstream = tr.vres0 + vpop, h_len = hstream <= k.g.n_row_vec ? k.g.n_row_vec - hstream : 0;
                    if (tr.v_nw) { expand(tr.vdesc, tr.v_nw, tr.vtype, v_len); for (uint32_t p : pos_buf) { rd("COMPQ", j, tr.o_col, p, cur_c); wset.push_back({tr.o_col, p}); } }
                    const uint32_t row0 = (tr.o_row - tr.o_col) & 0x7FFFFu;   // o's row panel starts at vector w_o + |R_o| of the shape
                    if (tr.h_nw) { expand(tr.hdesc, tr.h_nw, tr.htype, h_len); for (uint32_t p : pos_buf) { rd("COMPQ", j, tr.o_col, row0 + p, cur_c); wset.push_back({tr.o_col, row0 + p}); } }
                    j += tr.words();
                }
                for (auto& x : wset) wr(x.first, x.second, wcode);
            }
            cov_comp.push_back(cur_c);
            if (!k.group) {
                ++trsm_done;
                if (trsm_done > cnt[DG]) c.bad(at("COMPQ", k.pos) + "TRSM " + std::to_string(trsm_done) + " before DIAG " + std::to_string(trsm_done) + " completed (ring slot empty)");
                if (!opt.virtual_pool) {
                    Range* r = find_live(k.t.pool_addr);
                    if (!r || r->addr != (k.t.pool_addr & 0x7FFFF)) c.bad(at("COMPQ", k.pos) + "TRSM of a shape that is not live");
                    else {
                        if (r->n_vec != k.t.w + k.t.R + k.t.C || r->w != k.t.w) c.bad(at("COMPQ", k.pos) + "TRSM fields differ from the LOAD of that shape");
                        if (r->state != 2) c.bad(at("COMPQ", k.pos) + (r->state == 1 ? "TRSM before DIAG of the shape" : "second TRSM of a shape"));
                        r->state = 3;
                    }
                }
            } else if (!opt.virtual_pool) {
                Range* r = find_live(k.g.pool_s);
                if (!r || r->addr != (k.g.pool_s & 0x7FFFF)) c.bad(at("COMPQ", k.pos) + "APPLY_GROUP source is not live");
                else {
                    if (r->n_vec != k.g.n_col_vec + k.g.n_row_vec || r->w != k.g.w_s) c.bad(at("COMPQ", k.pos) + "APPLY_GROUP source fields differ from its LOAD");
                    if (r->hbm != k.g.hbm_s) c.bad(at("COMPQ", k.pos) + "APPLY_GROUP hbm_addr_s differs from the LOAD of the source");
                    if (r->state != 3) c.bad(at("COMPQ", k.pos) + "APPLY_GROUP before TRSM of the source");
                }
                uint64_t j = k.pos + k.g.header_words();
                for (uint32_t t = 0; t < k.g.n_targets; ++t) {
                    TargetRec tr; dec_target(comp + j, comp + comp_words, tr);
                    Range* o = find_live(tr.o_col);
                    if (!o || o->addr != (tr.o_col & 0x7FFFF)) c.bad(at("COMPQ", j) + "target is not a live shape");
                    else {
                        if (o->w != tr.w_o) c.bad(at("COMPQ", j) + "target width differs from its LOAD");
                        if (o->state != 1) c.bad(at("COMPQ", j) + "update of a shape whose DIAG has already run");
                        if (tr.o_row > tr.o_col + o->n_vec) c.bad(at("COMPQ", j) + "o_row beyond the target shape");
                    }
                    j += tr.words();
                }
            }
            ++cnt[CP]; ++ci; progressed = true;
        }
        if (mem_end && comp_end && diag_end) break;
        if (!progressed) { if (mem_budget == 0 && !mem_end && !mem_tried) { mem_budget = 1; mem_tried = true; continue; } break; }
        mem_tried = false; if (opt.virtual_pool) mem_budget = 0;
    }
    res.final_ld = cnt[LD]; res.final_st = cnt[ST]; res.final_cp = cnt[CP]; res.final_dg = cnt[DG]; res.final_sr = cnt[SR];
    if (!(mem_end && comp_end && diag_end)) {
        res.deadlock = true; std::ostringstream s;
        auto ws = [&](const Wait* w, uint32_t n) { std::string o; for (uint32_t q = 0; q < n; ++q) if (cnt[w[q].counter] < w[q].value) o += std::string(" ") + counter_name(w[q].counter) + ">=" + std::to_string(w[q].value); return o; };
        s << "deadlock: MEMQ " << (mem_end ? "reached END" : mi < memv.size() ? "stuck at word " + std::to_string(memv[mi].pos) + " waiting" + ws(memv[mi].m.waits, memv[mi].m.nwait) : "stuck at END waiting" + ws(mem_end_w, mem_end_nw));
        s << "; COMPQ " << (comp_end ? "reached END" : ci < compv.size() ? "stuck at word " + std::to_string(compv[ci].pos) + " waiting" + (compv[ci].group ? ws(compv[ci].g.waits, compv[ci].g.nwait) : ws(compv[ci].t.waits, compv[ci].t.nwait)) : "stuck at END waiting" + ws(comp_end_w, comp_end_nw));
        s << "; DIAGQ " << (diag_end ? "reached END" : di < diagv.size() ? "stuck at word " + std::to_string(diagv[di].pos) + " waiting" + ws(diagv[di].d.waits, diagv[di].d.nwait) : "stuck at END waiting" + ws(diag_end_w, diag_end_nw));
        s << "; counters LD=" << cnt[LD] << " ST=" << cnt[ST] << " CP=" << cnt[CP] << " DG=" << cnt[DG] << " SR=" << cnt[SR];
        res.deadlock_detail = s.str(); c.bad(res.deadlock_detail);
    } else {
        if (res.final_ld != res.loads || res.final_st != res.stores || res.final_sr != res.stores || res.final_cp != res.trsms + res.groups || res.final_dg != res.diags) c.bad("final counters differ from the instruction counts");
        if (!opt.virtual_pool && (!live[0].empty() || !live[1].empty())) c.bad("shapes still live at the end (missing STORE)");
        if (res.loads != res.stores || (!opt.mem_only && (res.loads != res.trsms || res.loads != res.diags)) || (opt.mem_only && (res.trsms || res.diags))) c.bad("loads, stores, DIAGs and TRSMs differ in number");
    }
    res.ok = res.violations == 0 && !res.deadlock;
    return res;
}
