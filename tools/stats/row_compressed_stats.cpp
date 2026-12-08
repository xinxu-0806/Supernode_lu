#include "row_compressed_stats.h"
#include "analysis/supernode/structure.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

namespace {
inline double V_row_f(const RowCompressedResult& r) { return double(r.V_row); }
// Flat per-supernode sorted lists.
struct Lists {
    std::vector<uint64_t> ptr;
    std::vector<uint32_t> idx;
    const uint32_t* begin(unsigned s) const { return idx.data() + ptr[s]; }
    const uint32_t* end(unsigned s) const { return idx.data() + ptr[s + 1]; }
    size_t size(unsigned s) const { return ptr[s + 1] - ptr[s]; }
};
// Union of sorted lists (one per scalar column / row of the supernode), kept sorted and distinct.
struct Union {
    std::vector<uint32_t> cur, tmp;
    void reset() { cur.clear(); }
    void add(const uint32_t* b, const uint32_t* e, bool first) {
        if (first) { cur.assign(b, e); return; }
        if (size_t(e - b) == cur.size() && std::equal(b, e, cur.begin())) return;  // identical tails are the common case
        tmp.clear();
        std::set_union(cur.begin(), cur.end(), b, e, std::back_inserter(tmp));
        cur.swap(tmp);
    }
};
// segments = 1 + number of adjacent source entries whose target positions are not consecutive; 0 for an empty stream.
struct Runs {
    unsigned long long segs = 0, work = 0;
};
unsigned long long percentile(const std::map<unsigned long long, unsigned long long>& hist, unsigned long long n, double p) {
    if (!n) return 0;
    const unsigned long long rank = (unsigned long long)std::ceil(p * double(n) - 1e-9);  // nearest rank, 1-based
    unsigned long long cum = 0;
    for (const auto& kv : hist) { cum += kv.second; if (cum >= std::max(1ull, rank)) return kv.first; }
    return hist.rbegin()->first;
}
}  // namespace

RowCompressedResult hislu_row_compressed_stats(const SupernodePlan& plan, const Symbolic_Matrix& a, const char* out_dir,
                                               const RowCompressedMeta& meta) {
    RowCompressedResult res;
    const unsigned count = plan.width.size();
    // ---- V (padded blocks) ----
    for (unsigned s = 0; s < count; ++s)
        for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q) res.V += (long long)plan.width[plan.block_rows[q]] * plan.width[s];
    // ---- Lrows_s, Ucols_s ----
    Lists L, U;
    L.ptr.assign(count + 1, 0); U.ptr.assign(count + 1, 0);
    Union un;
    for (unsigned s = 0; s < count; ++s) {
        const unsigned first = plan.ptr[s], last = plan.ptr[s + 1];
        un.reset();
        bool firstc = true;
        for (unsigned c = first; c < last; ++c) {  // L: rows below the diagonal block, from the scalar columns
            const uint32_t* b = a.sym_r_idx.data() + a.l_col_ptr[c] + 1;
            const uint32_t* e = a.sym_r_idx.data() + a.sym_c_ptr[c + 1];
            b = std::lower_bound(b, e, last);
            un.add(b, e, firstc); firstc = false;
        }
        L.idx.insert(L.idx.end(), un.cur.begin(), un.cur.end()); L.ptr[s + 1] = L.idx.size();
        un.reset(); firstc = true;
        for (unsigned r = first; r < last; ++r) {  // U: columns right of the diagonal block, from the scalar rows
            const uint32_t* b = a.csr_c_idx.data() + (a.csr_diag_ptr.empty() ? a.csr_r_ptr[r] : a.csr_diag_ptr[r] + 1);
            const uint32_t* e = a.csr_c_idx.data() + a.csr_r_ptr[r + 1];
            b = std::lower_bound(b, e, last);
            un.add(b, e, firstc); firstc = false;
        }
        U.idx.insert(U.idx.end(), un.cur.begin(), un.cur.end()); U.ptr[s + 1] = U.idx.size();
    }
    for (unsigned s = 0; s < count; ++s) {
        const long long w = plan.width[s];
        res.V_row += (w + (long long)L.size(s) + (long long)U.size(s)) * w;
    }
    // ---- segments ----
    BlockRows rows = transpose_blocks(plan);   // rows of block (r, j): columns j for row r, ascending
    for (unsigned s = 0; s < count; ++s) {     // E and update MACs: padded blocks and row-compressed
        unsigned long long lb = 0, ub = 0;
        for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q) if (plan.block_rows[q] > s) lb += plan.width[plan.block_rows[q]];
        for (unsigned q = rows.ptr[s]; q < rows.ptr[s + 1]; ++q) if (rows.columns[q] > s) ub += plan.width[rows.columns[q]];
        res.E += lb * ub; res.macs += lb * ub * plan.width[s];
        res.E_row += (unsigned long long)L.size(s) * U.size(s); res.macs_row += (unsigned long long)L.size(s) * U.size(s) * plan.width[s];
    }
    std::vector<unsigned> first_update(count, ~0u);
    unsigned long long b_small = 0, b_large = 0, entC = 0, entC32 = 0;
    unsigned long long armB = 0, armC = 0, encE = 0, arms = 0, arms_B = 0, arms_C = 0;   // per-arm accumulators for the mixed encoding E
    auto emit = [&](long long src, long long tgt, long long len) {
        if ((unsigned long long)src <= meta.b_src_max && (unsigned long long)tgt <= meta.b_tgt_max && (unsigned long long)len <= meta.b_len_max) { ++b_small; armB += 4; } else { ++b_large; armB += 8; }
    };
    auto finish_arm = [&](unsigned long long entries) {
        if (!entries) return;   // empty stream: no arm
        ++arms;
        if (armB <= armC) { ++arms_B; encE += armB + 1; } else { ++arms_C; encE += armC + 1; }
    };
    std::map<unsigned long long, unsigned long long> hist_c, hist_b;
    unsigned long long applies = 0;
    double work = 0;
    auto has = [](const unsigned* b, const unsigned* e, unsigned v) { return std::binary_search(b, e, v); };
    bool aborted = false;
    for (unsigned s = 0; s < count && !aborted; ++s) {
        const unsigned* lb = plan.block_rows.data() + plan.block_ptr[s];       // block rows of column s (U blocks, diag, L blocks)
        const unsigned* le = plan.block_rows.data() + plan.block_ptr[s + 1];
        const unsigned* lbeg = std::upper_bound(lb, le, s);                    // L blocks: rows > s
        const unsigned* ub = rows.columns.data() + rows.ptr[s];                // block columns of row s
        const unsigned* ue = rows.columns.data() + rows.ptr[s + 1];
        const unsigned* ubeg = std::upper_bound(ub, ue, s);                    // U blocks: columns > s
        if (lbeg == le && ubeg == ue) continue;
        std::vector<unsigned> owners(lbeg, le);
        owners.insert(owners.end(), ubeg, ue);
        std::sort(owners.begin(), owners.end());
        owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
        const unsigned max_l = lbeg == le ? 0 : *(le - 1), max_u = ubeg == ue ? 0 : *(ue - 1);
        for (unsigned o : owners) {
            const bool o_in_L = has(lbeg, le, o), o_in_U = has(ubeg, ue, o);
            // owner iff (U(s,o) and some L row >= o) or (L(o,s) and some U column > o)
            const bool vert = o_in_U && lbeg != le && max_l >= o;
            const bool horz = o_in_L && ubeg != ue && max_u > o;
            if (!vert && !horz) continue;
            unsigned long long rc = 0, cc = 0, rb = 0, cb = 0;
            // -- compressed, vertical arm: rows of Lrows_s >= ptr[o] -> positions in [diag rows of o | Lrows_o]
            if (vert) {
                const uint32_t* sb = std::lower_bound(L.begin(s), L.end(s), (uint32_t)plan.ptr[o]);
                const uint32_t* se = L.end(s);
                const uint32_t *tb = L.begin(o), *te = L.end(o);
                const unsigned w_o = plan.width[o], diag_end = plan.ptr[o + 1];
                long long prev = -2; const uint32_t* hint = tb;
                long long run_src = 0, run_tgt = 0, run_len = 0;
                armB = 0; armC = 0;
                for (const uint32_t* p = sb; p != se; ++p) {
                    long long pos;
                    if (*p < diag_end) pos = (long long)*p - plan.ptr[o];
                    else { hint = std::lower_bound(hint, te, *p); pos = w_o + (hint - tb); if (hint == te || *hint != *p) ++res.unmapped; }
                    ++entC; if ((unsigned long long)pos > meta.c_pos_max) { ++entC32; armC += 4; } else armC += 2;
                    if (pos != prev + 1) {
                        if (run_len) emit(run_src, run_tgt, run_len);
                        ++rc; run_src = (long long)plan.width[s] + (p - L.begin(s)); run_tgt = pos; run_len = 1;
                    } else ++run_len;
                    prev = pos;
                }
                if (run_len) emit(run_src, run_tgt, run_len);
                finish_arm((unsigned long long)(se - sb));
                work += double(se - sb);
                // -- block storage, vertical arm: padded blocks r >= o of column s -> blocks r >= o of column o
                const unsigned* sbb = std::lower_bound(lb, le, o);   // blocks r >= o (includes L(o,s))
                const unsigned* tbb = plan.block_rows.data() + plan.block_ptr[o];
                const unsigned* tee = plan.block_rows.data() + plan.block_ptr[o + 1];
                tbb = std::lower_bound(tbb, tee, o);
                long long pv = -2; const unsigned* th = tbb;
                for (const unsigned* p = sbb; p != le; ++p) {
                    th = std::lower_bound(th, tee, *p);
                    if (th == tee || *th != *p) ++res.unmapped;
                    const long long pos = th - tbb;
                    if (pos != pv + 1) ++rb;
                    pv = pos;
                }
                work += double(le - sbb);
            }
            // -- horizontal arm: columns of Ucols_s >= ptr[o+1] -> positions in Ucols_o
            if (horz) {
                const uint32_t* sb = std::lower_bound(U.begin(s), U.end(s), (uint32_t)plan.ptr[o + 1]);
                const uint32_t* se = U.end(s);
                const uint32_t *tb = U.begin(o), *te = U.end(o);
                long long prev = -2; const uint32_t* hint = tb;
                long long run_src = 0, run_tgt = 0, run_len = 0;
                armB = 0; armC = 0;
                for (const uint32_t* p = sb; p != se; ++p) {
                    hint = std::lower_bound(hint, te, *p);
                    if (hint == te || *hint != *p) ++res.unmapped;
                    const long long pos = hint - tb;
                    ++entC; if ((unsigned long long)pos > meta.c_pos_max) { ++entC32; armC += 4; } else armC += 2;
                    if (pos != prev + 1) {
                        if (run_len) emit(run_src, run_tgt, run_len);
                        ++cc; run_src = p - U.begin(s); run_tgt = pos; run_len = 1;
                    } else ++run_len;
                    prev = pos;
                }
                if (run_len) emit(run_src, run_tgt, run_len);
                finish_arm((unsigned long long)(se - sb));
                work += double(se - sb);
                const unsigned* sbb = std::upper_bound(ubeg, ue, o);   // U blocks with column > o
                const unsigned* tbb = rows.columns.data() + rows.ptr[o];
                const unsigned* tee = rows.columns.data() + rows.ptr[o + 1];
                tbb = std::upper_bound(tbb, tee, o);
                long long pv = -2; const unsigned* th = tbb;
                for (const unsigned* p = sbb; p != ue; ++p) {
                    th = std::lower_bound(th, tee, *p);
                    if (th == tee || *th != *p) ++res.unmapped;
                    const long long pos = th - tbb;
                    if (pos != pv + 1) ++cb;
                    pv = pos;
                }
                work += double(ue - sbb);
            }
            ++applies;
            if (first_update[o] == ~0u) first_update[o] = s;
            res.compressed.row_total += rc; res.compressed.col_total += cc;
            res.block.row_total += rb; res.block.col_total += cb;
            ++hist_c[rc + cc]; ++hist_b[rb + cb];
            if (work > meta.max_work) { aborted = true; break; }
        }
    }
    res.work = work;
    res.applies = applies;
    res.segments_done = !aborted;
    if (res.segments_done) {
        for (auto* pr : {&res.compressed, &res.block}) {
            pr->total = pr->row_total + pr->col_total;
            const auto& h = pr == &res.compressed ? hist_c : hist_b;
            pr->mean = applies ? double(pr->total) / applies : 0.0;
            pr->p50 = percentile(h, applies, 0.50); pr->p99 = percentile(h, applies, 0.99);
            pr->max = h.empty() ? 0 : h.rbegin()->first;
        }
        // ---- Task 00c: descriptor encodings and table sizes ----
        res.encA = res.compressed.total * 8;
        res.encB_small = b_small; res.encB_large = b_large; res.encB = 4 * b_small + 8 * b_large;
        res.encE = encE; res.arms = arms; res.arms_B = arms_B; res.arms_C = arms_C;
        res.encC_entries = entC; res.encC_entries32 = entC32; res.encC = 2 * (entC - entC32) + 4 * entC32;
        unsigned long long table_entries = 0;
        for (unsigned s = 0; s < count; ++s) table_entries += L.size(s) + U.size(s);
        res.encD_tables = 4 * table_entries; res.encD = 16 * applies + res.encD_tables;
        std::vector<long long> de(count + 1, 0), dt(count + 1, 0);
        for (unsigned o = 0; o < count; ++o) {
            if (first_update[o] == ~0u) continue;
            const long long w = plan.width[o], tab = (long long)L.size(o) + (long long)U.size(o);
            de[first_update[o]] += (w + tab) * w; de[o + 1] -= (w + tab) * w;
            dt[first_update[o]] += tab; dt[o + 1] -= tab;
        }
        long long ce = 0, ct = 0, pe = 0, tp = 0, tm = 0; unsigned ps = 0;
        for (unsigned t = 0; t < count; ++t) {
            ce += de[t]; ct += dt[t];
            if (ce > pe) { pe = ce; ps = t; tp = ct; }
            tm = std::max(tm, ct);
        }
        res.peak_row_elems = pe; res.peak_row_step = ps; res.tables_at_peak = 4 * tp; res.tables_max = 4 * tm;
    } else { res.compressed = SegStats(); res.block = SegStats(); }
    // ---- output ----
    if (out_dir) {
        const std::string dir(out_dir);
        const double nz = meta.nnz_LU, V = res.V, Vr = res.V_row;
        FILE* f = std::fopen((dir + "/row_compressed.txt").c_str(), "w");
        if (f) {
            std::fprintf(f, "matrix=%s ordering=%s W=%d\n", meta.matrix.c_str(), meta.ordering.c_str(), meta.width);
            std::fprintf(f, "V=%lld V_row=%lld nnz_LU=%lld V_row/V=%.6f V_row/nnz_LU=%s\n", res.V, res.V_row, meta.nnz_LU, V ? Vr / V : 0.0,
                         meta.nnz_LU > 0 ? std::to_string(Vr / nz).c_str() : "n/a");
            std::fprintf(f, "applies=%llu segment_pass=%s work=%.4g unmapped=%llu\n", res.applies, res.segments_done ? "done" : "ABORTED(max_work)", res.work, res.unmapped);
            if (res.segments_done) {
                const char* names[2] = {"row_compressed", "block"};
                const SegStats* ss[2] = {&res.compressed, &res.block};
                for (int k = 0; k < 2; ++k)
                    std::fprintf(f, "%s: segments total=%llu (row arm %llu, col arm %llu) bytes(x8)=%llu mean=%.4f p50=%llu p99=%llu max=%llu\n", names[k],
                                 ss[k]->total, ss[k]->row_total, ss[k]->col_total, ss[k]->total * 8, ss[k]->mean, ss[k]->p50, ss[k]->p99, ss[k]->max);
                std::fprintf(f, "segments row_compressed/block=%.6f\n", res.block.total ? double(res.compressed.total) / res.block.total : 0.0);
            }
            std::fprintf(f, "E=%llu E_row=%llu E_row/E=%.6f update_MACs=%llu update_MACs_row=%llu update_MACs_row/update_MACs=%.6f\n", res.E, res.E_row,
                         res.E ? double(res.E_row) / res.E : 0.0, res.macs, res.macs_row, res.macs ? double(res.macs_row) / res.macs : 0.0);
            if (res.segments_done) {
                const double base = 4.0 * V_row_f(res);
                std::fprintf(f, "descriptor bytes (ratio to V_row*4 = %.0f): A=%llu (%.6f) B=%llu (%.6f; 4-byte %llu, 8-byte %llu) C=%llu (%.6f; entries %llu, 32-bit %llu = %.6f) D=%llu (%.6f; tables %llu)\n",
                             base, res.encA, res.encA / base, res.encB, res.encB / base, res.encB_small, res.encB_large, res.encC, res.encC / base, res.encC_entries,
                             res.encC_entries32, res.encC_entries ? double(res.encC_entries32) / res.encC_entries : 0.0, res.encD, res.encD / base, res.encD_tables);
                std::fprintf(f, "mixed encoding E (per arm min(B,C)+1 byte tag, tie -> B): E=%llu (%.6f of V_row*4) arms=%llu chose B %llu (%.6f) chose C %llu (%.6f)\n",
                             res.encE, res.encE / base, res.arms, res.arms_B, res.arms ? double(res.arms_B) / res.arms : 0.0, res.arms_C, res.arms ? double(res.arms_C) / res.arms : 0.0);
                std::fprintf(f, "row-compressed active-set peak: elements=%llu step=%u; target row/column number tables resident at the peak=%llu bytes (%.6f MiB), largest over all steps=%llu bytes\n",
                             res.peak_row_elems, res.peak_row_step, res.tables_at_peak, res.tables_at_peak / 1048576.0, res.tables_max);
            }
            std::fclose(f);
        }
        f = std::fopen((dir + "/row_compressed_row.csv").c_str(), "w");
        if (f) {
            std::fprintf(f, "matrix,ordering,W,V,V_row,nnz_LU,V_row_over_V,V_row_over_nnz,applies,segment_pass,"
                            "c_total,c_row,c_col,c_bytes,c_mean,c_p50,c_p99,c_max,b_total,b_row,b_col,b_bytes,b_mean,b_p50,b_p99,b_max,c_over_b,work,unmapped,"
                            "E,E_row,E_row_over_E,macs,macs_row,macs_row_over_macs,encA,encB,encB_small,encB_large,encC,encC_entries,encC_entries32,encC_frac32,encD,encD_tables,"
                            "encA_over_Vrow4,encB_over_Vrow4,encC_over_Vrow4,encD_over_Vrow4,peak_row_elems,peak_row_step,tables_at_peak_bytes,tables_at_peak_MiB,tables_max_bytes,"
                            "encE,arms,arms_B,arms_C,encE_over_Vrow4,arms_B_frac,arms_C_frac\n");
            std::fprintf(f, "%s,%s,%d,%lld,%lld,%lld,%.6f,%s,%llu,%s,", meta.matrix.c_str(), meta.ordering.c_str(), meta.width, res.V, res.V_row, meta.nnz_LU,
                         V ? Vr / V : 0.0, meta.nnz_LU > 0 ? std::to_string(Vr / nz).c_str() : "", res.applies, res.segments_done ? "done" : "aborted");
            if (res.segments_done) {
                for (const SegStats* p : {&res.compressed, &res.block})
                    std::fprintf(f, "%llu,%llu,%llu,%llu,%.6f,%llu,%llu,%llu,", p->total, p->row_total, p->col_total, p->total * 8, p->mean, p->p50, p->p99, p->max);
                std::fprintf(f, "%.6f,%.4g,%llu,", res.block.total ? double(res.compressed.total) / res.block.total : 0.0, res.work, res.unmapped);
                const double base = 4.0 * V_row_f(res);
                std::fprintf(f, "%llu,%llu,%.6f,%llu,%llu,%.6f,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.6f,%llu,%llu,%.6f,%.6f,%.6f,%.6f,%llu,%u,%llu,%.6f,%llu,%llu,%llu,%llu,%llu,%.6f,%.6f,%.6f\n",
                             res.E, res.E_row, res.E ? double(res.E_row) / res.E : 0.0, res.macs, res.macs_row, res.macs ? double(res.macs_row) / res.macs : 0.0,
                             res.encA, res.encB, res.encB_small, res.encB_large, res.encC, res.encC_entries, res.encC_entries32,
                             res.encC_entries ? double(res.encC_entries32) / res.encC_entries : 0.0, res.encD, res.encD_tables,
                             res.encA / base, res.encB / base, res.encC / base, res.encD / base, res.peak_row_elems, res.peak_row_step,
                             res.tables_at_peak, res.tables_at_peak / 1048576.0, res.tables_max,
                             res.encE, res.arms, res.arms_B, res.arms_C, res.encE / base, res.arms ? double(res.arms_B) / res.arms : 0.0, res.arms ? double(res.arms_C) / res.arms : 0.0);
            } else std::fprintf(f, ",,,,,,,,,,,,,,,,,%.4g,%llu,%llu,%llu,%.6f,%llu,%llu,%.6f,,,,,,,,,,,,,,,,,,,,,,,,,,\n", res.work, res.unmapped,
                               res.E, res.E_row, res.E ? double(res.E_row) / res.E : 0.0, res.macs, res.macs_row, res.macs ? double(res.macs_row) / res.macs : 0.0);
            std::fclose(f);
        }
    }
    return res;
}
