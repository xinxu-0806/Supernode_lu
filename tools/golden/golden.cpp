#include "golden.h"
#include "fp_prims.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <immintrin.h>
#include <xmmintrin.h>

namespace golden {
using namespace isa;

void set_ftz_daz() { _mm_setcsr(_mm_getcsr() | 0x8040u); }

// ---------------- array engine ----------------
void array_scalar(const float m[16][16], int rows, int w_in, const float* in, float* out) {
    for (int x = 0; x < rows; ++x) out[x] = fp::dot16(m[x], in, w_in);
}
// SIMD lanes run over the output index x; p_k = Mt[k] * broadcast(in[k]); the same fixed tree as fp::tree16. MXCSR FTZ|DAZ must be set (set_ftz_daz).
static inline __m512 canon_ps(__m512 r) { return _mm512_mask_mov_ps(r, _mm512_cmp_ps_mask(r, r, _CMP_UNORD_Q), _mm512_castsi512_ps(_mm512_set1_epi32(0x7FC00000))); }
static inline __m512 tree_ps(const __m512 p[16]) {
    const __m512 a0 = _mm512_add_ps(p[0], p[1]), a1 = _mm512_add_ps(p[2], p[3]), a2 = _mm512_add_ps(p[4], p[5]), a3 = _mm512_add_ps(p[6], p[7]);
    const __m512 a4 = _mm512_add_ps(p[8], p[9]), a5 = _mm512_add_ps(p[10], p[11]), a6 = _mm512_add_ps(p[12], p[13]), a7 = _mm512_add_ps(p[14], p[15]);
    const __m512 b0 = _mm512_add_ps(a0, a1), b1 = _mm512_add_ps(a2, a3), b2 = _mm512_add_ps(a4, a5), b3 = _mm512_add_ps(a6, a7);
    return _mm512_add_ps(_mm512_add_ps(b0, b1), _mm512_add_ps(b2, b3));
}
struct Resident {          // transposed resident matrix: mt[k] holds M[.][k] over the output lanes
    __m512 mt[16]; int w_in;
    void load(const float m[16][16], int rows, int w_in_) {
        w_in = w_in_;
        for (int k = 0; k < 16; ++k) { alignas(64) float col[16]; for (int x = 0; x < 16; ++x) col[x] = x < rows ? m[x][k] : 0.0f; mt[k] = _mm512_load_ps(col); }
    }
    __m512 apply(const float* in) const {     // returns t[x] for all 16 lanes
        __m512 p[16]; const __m512 zero = _mm512_setzero_ps();
        for (int k = 0; k < 16; ++k) p[k] = k < w_in ? _mm512_mul_ps(mt[k], _mm512_set1_ps(in[k])) : zero;
        return canon_ps(tree_ps(p));
    }
};
void array_avx(const float m[16][16], int rows, int w_in, const float* in, float* out) {
    Resident r; r.load(m, rows, w_in); alignas(64) float t[16]; _mm512_store_ps(t, r.apply(in)); for (int x = 0; x < rows; ++x) out[x] = t[x];
}

// ---------------- diagonal unit (ARITH_ORDER.md section 3) ----------------
void diag_unit(Dense& d, int w, uint32_t col0, const Options& opt, Dense& linv, Dense& uinv, std::vector<ZeroPivot>& piv, uint64_t& nonfinite) {
    float r[16];
    for (int k = 0; k < w; ++k) {
        float p = fp::flush(d.a[k][k]);
        if (!fp::finite(p)) { piv.push_back({col0 + k, 2}); ++nonfinite; }
        else if ((fp::bits(p) & 0x7FFFFFFFu) == 0 || (opt.pivot_threshold && std::fabs(p) < opt.pivot_floor)) {
            p = fp::from_bits(fp::bits(opt.pivot_floor) | (fp::bits(p) & 0x80000000u)); piv.push_back({col0 + k, 1});
        }
        d.a[k][k] = p; r[k] = fp::div(1.0f, p);
        for (int i = k + 1; i < w; ++i) {
            const float l = fp::mul(d.a[i][k], r[k]); d.a[i][k] = l;
            for (int j = k + 1; j < w; ++j) d.a[i][j] = fp::sub(d.a[i][j], fp::mul(l, d.a[k][j]));
        }
    }
    std::memset(&linv, 0, sizeof linv); std::memset(&uinv, 0, sizeof uinv);
    for (int j = 0; j < w; ++j) {                // L^-1, column by column: x_j = 1, x_i = 0 - sum_{k=j}^{i-1} L[i][k] x_k (k ascending)
        linv.a[j][j] = 1.0f;
        for (int i = j + 1; i < w; ++i) { float acc = 0.0f; for (int k = j; k < i; ++k) acc = fp::sub(acc, fp::mul(d.a[i][k], linv.a[k][j])); linv.a[i][j] = acc; }
    }
    for (int j = 0; j < w; ++j) {                // U^-1, column by column: x_j = r_j, x_i = (0 - sum_{k=i+1}^{j} U[i][k] x_k) * r_i (k ascending, i descending)
        uinv.a[j][j] = r[j];
        for (int i = j - 1; i >= 0; --i) { float acc = 0.0f; for (int k = i + 1; k <= j; ++k) acc = fp::sub(acc, fp::mul(d.a[i][k], uinv.a[k][j])); uinv.a[i][j] = fp::mul(acc, r[i]); }
    }
    for (int i = 0; i < w; ++i) for (int j = 0; j < w; ++j) {
        if (!fp::finite(d.a[i][j])) ++nonfinite; if (!fp::finite(linv.a[i][j])) ++nonfinite; if (!fp::finite(uinv.a[i][j])) ++nonfinite;
    }
}

// ---------------- machine ----------------
namespace {
struct alignas(64) Vec { float v[16]; };

struct Machine {
    const uint32_t *mem, *comp, *diag; size_t mem_n, comp_n, diag_n; const Options& opt; Result& res;
    std::vector<uint8_t>& img; size_t fact_units;
    // pool: state per address 0 free, 1 loaded, 2 DIAG done, 3 TRSM done; tag = hbm_addr + 1 of the LOAD; len / wid at the first address of a shape
    Vec* pool[2]; uint8_t* state[2]; uint32_t* tag[2]; uint32_t* len[2]; uint8_t* wid[2];
    struct Slot { Dense linv, uinv; uint32_t pool = 0, w = 0; uint64_t k = 0; bool full = false; };   // inverse ring buffer (ISA_v0.1 2.3)
    std::vector<Slot> ring;
    Vec* srcbuf; std::vector<uint32_t> sb_pool, sb_vec;   // source buffer (ISA_v0.2: statically allocated by the planner); per slot: the shape (pool address) and vector it holds
    uint32_t cnt[NCOUNTERS] = {0, 0, 0, 0, 0}; size_t mi = 0, ci = 0, di = 0; bool mem_end = false, comp_end = false, diag_end = false, failed = false;
    uint64_t n_diag = 0, n_trsm = 0;
    Machine(const uint32_t* m, size_t mn, const uint32_t* c, size_t cn, const uint32_t* d, size_t dn, const Options& o, Result& r, std::vector<uint8_t>& image)
        : mem(m), comp(c), diag(d), mem_n(mn), comp_n(cn), diag_n(dn), opt(o), res(r), img(image), fact_units(image.size() / 64), ring(std::max<uint32_t>(o.ring_depth, 1)) {
        for (int g = 0; g < 2; ++g) {
            pool[g] = static_cast<Vec*>(std::aligned_alloc(64, sizeof(Vec) << 19)); std::memset(pool[g], 0, sizeof(Vec) << 19);
            state[g] = static_cast<uint8_t*>(std::calloc(1 << 19, 1)); tag[g] = static_cast<uint32_t*>(std::calloc(1 << 19, 4)); len[g] = static_cast<uint32_t*>(std::calloc(1 << 19, 4)); wid[g] = static_cast<uint8_t*>(std::calloc(1 << 19, 1));
        }
        srcbuf = static_cast<Vec*>(std::aligned_alloc(64, sizeof(Vec) * SRC_BUF_VECS)); std::memset(srcbuf, 0, sizeof(Vec) * SRC_BUF_VECS); sb_pool.assign(SRC_BUF_VECS, ~0u); sb_vec.assign(SRC_BUF_VECS, 0);
    }
    ~Machine() { for (int g = 0; g < 2; ++g) { std::free(pool[g]); std::free(state[g]); std::free(tag[g]); std::free(len[g]); std::free(wid[g]); } std::free(srcbuf); }

    enum Q { QM, QC, QD };
    void fail(const std::string& msg, uint32_t bit, Q q) {
        if (failed) return; failed = true; static const char* qn[] = {"MEMQ word ", "COMPQ word ", "DIAGQ word "};
        const size_t pos = q == QM ? mi : q == QC ? ci : di;
        res.error = std::string(qn[q]) + std::to_string(pos) + ": " + msg; res.status |= bit;
        (q == QM ? res.err_mem_pos : q == QC ? res.err_comp_pos : res.err_diag_pos) = pos;
    }
    Vec& P(uint32_t addr) { return pool[(addr >> 19) & 1][addr & 0x7FFFF]; }
    bool in_pool(uint32_t addr, uint64_t n) const { return (addr & 0x7FFFF) + n <= opt.pool_group_addrs; }
    bool waits_ok(const Wait* w, uint32_t n) const { for (uint32_t k = 0; k < n; ++k) if (cnt[w[k].counter] < w[k].value) return false; return true; }
    // END of a queue (all zero word with waits); returns true when the queue reached END now
    bool step_end(const uint32_t* s, size_t n, size_t pos, bool& ended, Q q) {
        uint32_t nw; Wait w[2]; if (int e = dec_end(s + pos, s + n, nw, w)) { fail(err_name(e), 4, q); return false; }
        if (!waits_ok(w, nw)) return false;
        ended = true; return true;
    }
    // zero-pivot rule (SPEC 4.3,口径 b; threshold mode as a run-time switch) on one pivot; the same code path as diag_unit
    float pivot_rule(float p0, uint32_t column) {
        float p = fp::flush(p0);
        if (!fp::finite(p)) { res.pivots.push_back({column, 2}); ++res.nonfinite; }
        else if ((fp::bits(p) & 0x7FFFFFFFu) == 0 || (opt.pivot_threshold && std::fabs(p) < opt.pivot_floor)) {
            p = fp::from_bits(fp::bits(opt.pivot_floor) | (fp::bits(p) & 0x80000000u)); res.pivots.push_back({column, 1});
        }
        return p;
    }

    // ---- MEMQ ----
    bool step_mem() {
        if (mem_end || failed) return false;
        if (mi >= mem_n) { fail("stream ended without END", 4, QM); return false; }
        if ((mem[mi] >> 28) == OP_END) return step_end(mem, mem_n, mi, mem_end, QM);
        MemInstr m; int e = dec_mem(mem + mi, mem + mem_n, m);
        if (e) { fail(err_name(e), e == E_FIELD ? 8 : 4, QM); return false; }
        if (!waits_ok(m.waits, m.nwait)) return false;
        if (m.op == MEM_PIVCHK) {   // a unit segment: n FP32 pivots in place, never in the pool
            if (m.hbm_addr + unit_seg_units(m.n_vec) > fact_units) { fail("PIVCHK range beyond the FACT area", 8, QM); return false; }
            float* v = reinterpret_cast<float*>(img.data() + uint64_t(m.hbm_addr) * 64);
            if (!opt.factor_noop) for (uint32_t i = 0; i < m.n_vec; ++i) v[i] = pivot_rule(v[i], m.col0 + i);
            ++res.pivchks; mi += m.words(); return true;
        }
        const uint32_t g = (m.pool_addr >> 19) & 1, off = m.pool_addr & 0x7FFFF;
        if (!in_pool(m.pool_addr, m.n_vec)) { fail("pool range beyond the group", 8, QM); return false; }
        const uint64_t units = (uint64_t(m.n_vec) * m.w * 4 + 63) / 64;
        if (m.hbm_addr + units > fact_units) { fail("hbm range beyond the FACT area", 8, QM); return false; }
        uint8_t* base = img.data() + uint64_t(m.hbm_addr) * 64;
        if (m.op == MEM_LOAD) {
            for (uint32_t i = 0; i < m.n_vec; ++i) {
                if (opt.check_hazards && state[g][off + i]) { fail("hazard: LOAD overlaps a live pool address (missing wait on a STORE read-out)", 8, QM); return false; }
                Vec& v = pool[g][off + i]; std::memset(v.v, 0, sizeof v.v); std::memcpy(v.v, base + uint64_t(i) * m.w * 4, m.w * 4);
                state[g][off + i] = 1; tag[g][off + i] = m.hbm_addr + 1;
            }
            len[g][off] = m.n_vec; wid[g][off] = m.w; ++cnt[LD]; ++res.loads;
        } else {
            for (uint32_t i = 0; i < m.n_vec; ++i) {
                if (opt.check_hazards && (state[g][off + i] != 3 || tag[g][off + i] != m.hbm_addr + 1)) { fail("hazard: STORE of a range that is not live, not solved (TRSM) or loaded from elsewhere (missing wait on the COMPQ)", 8, QM); return false; }
                std::memcpy(base + uint64_t(i) * m.w * 4, pool[g][off + i].v, m.w * 4); state[g][off + i] = 0;
            }
            ++cnt[SR]; ++cnt[ST]; ++res.stores;   // read-out (SR) and write responses (ST): both complete in the golden's zero-latency model
        }
        mi += m.words(); return true;
    }

    // ---- DIAGQ ----
    bool step_diag() {
        if (diag_end || failed) return false;
        if (di >= diag_n) { fail("stream ended without END", 4, QD); return false; }
        if ((diag[di] >> 28) == OP_END) return step_end(diag, diag_n, di, diag_end, QD);
        DiagInstr d; int e = dec_diag(diag + di, diag + diag_n, d); if (e) { fail(err_name(e), e == E_FIELD ? 8 : 4, QD); return false; }
        if (!waits_ok(d.waits, d.nwait)) return false;
        const uint32_t g = (d.pool_addr >> 19) & 1, off = d.pool_addr & 0x7FFFF; const int w = d.w;
        if (!in_pool(d.pool_addr, w)) { fail("pool range beyond the group", 8, QD); return false; }
        if (opt.check_hazards) {
            if (wid[g][off] != w) { fail("hazard: DIAG width differs from the loaded range", 8, QD); return false; }
            for (uint32_t i = 0; i < len[g][off]; ++i) if (state[g][off + i] != 1) { fail("hazard: DIAG of a range that is not loaded or already diagonalised", 8, QD); return false; }
        }
        const uint64_t k = ++n_diag; Slot& sl = ring[(k - 1) % ring.size()];
        if (sl.full) { fail("hazard: DIAG " + std::to_string(k) + " overwrites ring slot " + std::to_string((k - 1) % ring.size()) + " before TRSM " + std::to_string(sl.k) + " consumed it", 8, QD); return false; }
        if (!opt.factor_noop) {
            Dense a; std::memset(&a, 0, sizeof a);
            for (int i = 0; i < w; ++i) for (int j = 0; j < w; ++j) a.a[i][j] = pool[g][off + i].v[j];
            diag_unit(a, w, d.col0, opt, sl.linv, sl.uinv, res.pivots, res.nonfinite);
            for (int i = 0; i < w; ++i) for (int j = 0; j < w; ++j) pool[g][off + i].v[j] = a.a[i][j];
        } else { std::memset(&sl.linv, 0, sizeof sl.linv); std::memset(&sl.uinv, 0, sizeof sl.uinv); }
        sl.pool = d.pool_addr; sl.w = d.w; sl.k = k; sl.full = true;
        for (uint32_t i = 0; i < len[g][off]; ++i) state[g][off + i] = 2;
        ++cnt[DG]; ++res.diags; di += d.words(); return true;
    }

    // ---- array: resident vectors -> M ----
    struct Arm { float m[16][16]; int rows, w_in; };
    void build_m(Arm& a, const Vec* const* resident, const uint32_t* xs, uint32_t count, int w_in) {   // resident[t] is the vector of mask bit xs[t]
        std::memset(a.m, 0, sizeof a.m); a.w_in = w_in;
        for (uint32_t t = 0; t < count; ++t) for (int k = 0; k < 16; ++k) a.m[xs[t]][k] = resident[t]->v[k];
        for (int x = 0; x < 16; ++x) for (int k = w_in; k < 16; ++k) a.m[x][k] = 0.0f;     // lanes beyond the resident width are never used (the tree pads with +0)
    }
    // TRSM panels: n vectors at consecutive pool addresses replaced in place (write mode) by out[x] = tree(M[x][k] * in[k])
    void panel_inplace(const Arm& a, int rows, uint32_t first_addr, uint32_t n) {
        Resident r; if (!opt.scalar) r.load(a.m, 16, a.w_in);
        const __m512i exp_mask = _mm512_set1_epi32(0x7F800000);
        const __mmask16 lanes = rows >= 16 ? 0xFFFF : __mmask16((1u << rows) - 1);
        for (uint32_t t = 0; t < n; ++t) {
            Vec& v = P(first_addr + t);
            if (!opt.scalar) {
                __m512 nv = _mm512_mask_mov_ps(_mm512_load_ps(v.v), lanes, r.apply(v.v));
                res.nonfinite += __builtin_popcount(_mm512_mask_cmpeq_epi32_mask(lanes, _mm512_and_si512(_mm512_castps_si512(nv), exp_mask), exp_mask));
                _mm512_store_ps(v.v, nv);
            } else {
                float o[16]; array_scalar(a.m, rows, a.w_in, v.v, o);
                for (int x = 0; x < rows; ++x) { if (!fp::finite(o[x])) ++res.nonfinite; v.v[x] = o[x]; }
            }
            ++res.array_beats;
        }
    }

    // ---- COMPQ ----
    bool step_comp() {
        if (comp_end || failed) return false;
        if (ci >= comp_n) { fail("stream ended without END", 4, QC); return false; }
        const uint32_t op = comp[ci] >> 28;
        if (op == OP_END) return step_end(comp, comp_n, ci, comp_end, QC);
        if (op == COMP_TRSM) return step_trsm();
        if (op == COMP_APPLY) return step_group();
        fail(op == COMP_RSVD_FACTOR ? "illegal opcode 0x1 (v0 FACTOR)" : "illegal opcode", 4, QC); return false;
    }
    bool step_trsm() {
        TrsmInstr f; int e = dec_trsm(comp + ci, comp + comp_n, f); if (e) { fail(err_name(e), e == E_FIELD ? 8 : 4, QC); return false; }
        if (!waits_ok(f.waits, f.nwait)) return false;
        const uint32_t nvec = f.w + f.R + f.C, g = (f.pool_addr >> 19) & 1, off = f.pool_addr & 0x7FFFF; const int w = f.w;
        if (!in_pool(f.pool_addr, nvec)) { fail("pool range beyond the group", 8, QC); return false; }
        if (opt.check_hazards) {
            if (len[g][off] != nvec || wid[g][off] != w) { fail("hazard: TRSM shape differs from the loaded range", 8, QC); return false; }
            for (uint32_t i = 0; i < nvec; ++i) if (state[g][off + i] != 2) { fail("hazard: TRSM of a range whose DIAG has not completed (or already solved)", 8, QC); return false; }
        }
        const uint64_t k = ++n_trsm; Slot& sl = ring[(k - 1) % ring.size()];
        if (!sl.full || sl.k != k) { fail("hazard: TRSM " + std::to_string(k) + " finds ring slot " + std::to_string((k - 1) % ring.size()) + " without the result of DIAG " + std::to_string(k), 8, QC); return false; }
        if (sl.pool != f.pool_addr || sl.w != f.w) { fail("TRSM " + std::to_string(k) + " and DIAG " + std::to_string(k) + " name different shapes", 8, QC); return false; }
        if (!opt.factor_noop) {
            // panels through the array (write mode). column panel: out[j] = sum_k Uinv[k][j] * a[k]; row panel: out[i] = sum_k Linv[i][k] * a[k]
            if (!opt.substitution) {
                Arm lu; std::memset(lu.m, 0, sizeof lu.m); lu.w_in = w; for (int j = 0; j < w; ++j) for (int k2 = 0; k2 < w; ++k2) lu.m[j][k2] = sl.uinv.a[k2][j];
                panel_inplace(lu, w, f.pool_addr + w, f.R);
                Arm ll; std::memset(ll.m, 0, sizeof ll.m); ll.w_in = w; for (int i = 0; i < w; ++i) for (int k2 = 0; k2 < w; ++k2) ll.m[i][k2] = sl.linv.a[i][k2];
                panel_inplace(ll, w, f.pool_addr + w + f.R, f.C);
            } else {
                Dense d; for (int i = 0; i < w; ++i) for (int j = 0; j < w; ++j) d.a[i][j] = pool[g][off + i].v[j];   // L\U of the diagonal block (written by DIAG)
                for (uint32_t t = 0; t < f.R; ++t) {          // L(r,j) = (A(r,j) - sum_{k<j} L(r,k) U(k,j)) * r_j, j ascending
                    Vec& v = pool[g][off + w + t];
                    for (int j = 0; j < w; ++j) { float acc = v.v[j]; for (int q = 0; q < j; ++q) acc = fp::sub(acc, fp::mul(v.v[q], d.a[q][j])); v.v[j] = fp::mul(acc, sl.uinv.a[j][j]); if (!fp::finite(v.v[j])) ++res.nonfinite; }
                    ++res.array_beats;
                }
                for (uint32_t t = 0; t < f.C; ++t) {          // U(i,c) = A(i,c) - sum_{k<i} L(i,k) U(k,c), i ascending
                    Vec& v = pool[g][off + w + f.R + t];
                    for (int i = 0; i < w; ++i) { float acc = v.v[i]; for (int q = 0; q < i; ++q) acc = fp::sub(acc, fp::mul(d.a[i][q], v.v[q])); v.v[i] = acc; if (!fp::finite(acc)) ++res.nonfinite; }
                    ++res.array_beats;
                }
            }
        }
        // with sb_en the panels are written to the source buffer as well (ISA_v0.2 1.2): vector i at slot (sb_off + i - w) mod 4096
        if (f.sb_en) for (uint32_t i = w; i < nvec; ++i) { const uint32_t sl = sb_slot(f.sb_off, i, w); srcbuf[sl] = pool[g][off + i]; sb_pool[sl] = f.pool_addr; sb_vec[sl] = i; }
        sl.full = false;
        for (uint32_t i = 0; i < nvec; ++i) state[g][off + i] = 3;
        ++cnt[CP]; ++res.trsms; ci += f.words(); return true;
    }
    bool step_group() {
        GroupHeader h; int e = dec_group_header(comp + ci, comp + comp_n, h); if (e) { fail(err_name(e), e == E_FIELD ? 8 : 4, QC); return false; }
        if (!waits_ok(h.waits, h.nwait)) return false;
        const uint32_t g = (h.pool_s >> 19) & 1, off = h.pool_s & 0x7FFFF, nvec = h.n_col_vec + h.n_row_vec;
        const int ws = h.w_s;
        if (!in_pool(h.pool_s, nvec)) { fail("source range beyond the group", 8, QC); return false; }
        if (opt.check_hazards) {
            if (len[g][off] != nvec || wid[g][off] != ws) { fail("hazard: APPLY_GROUP source differs from the loaded range", 8, QC); return false; }
            if (tag[g][off] != h.hbm_s + 1) { fail("hazard: APPLY_GROUP word4 hbm_addr_s differs from the source's LOAD", 8, QC); return false; }
            for (uint32_t i = 0; i < nvec; ++i) if (state[g][off + i] != 3) { fail("hazard: APPLY_GROUP source is not a solved (TRSM), live range", 8, QC); return false; }
        }
        // source vectors: from the source buffer when sb_en (the planner's static allocation, ISA_v0.2 1.2), else from the pool
        src_g = g; src_off = off; src_sb = h.sb_en; src_sb_off = h.sb_off; src_w = h.w_s;
        if (h.sb_en) {
            for (uint32_t i = h.w_s; i < nvec; ++i) { const uint32_t sl = sb_slot(h.sb_off, i, h.w_s); if (sb_pool[sl] != h.pool_s || sb_vec[sl] != i) { fail("hazard: source-buffer slot " + std::to_string(sl) + " does not hold vector " + std::to_string(i) + " of the source", 8, QC); return false; } }
            ++res.srcbuf_groups;
        }
        size_t j = ci + h.header_words();
        for (uint32_t t = 0; t < h.n_targets; ++t) {
            TargetRec tr; e = dec_target(comp + j, comp + comp_n, tr); if (e) { ci = j; fail(err_name(e), e == E_FIELD ? 8 : 4, QC); return false; }
            const uint32_t og = (tr.o_col >> 19) & 1, ooff = tr.o_col & 0x7FFFF; const int wo = tr.w_o;
            if (!in_pool(tr.o_col, 1) || tr.o_row < tr.o_col + tr.w_o) { ci = j; fail("target address out of range", 8, QC); return false; }
            const uint32_t o_nvec = opt.check_hazards ? len[og][ooff] : 0xFFFFF;
            if (opt.check_hazards) {
                if (wid[og][ooff] != wo || tr.o_row > tr.o_col + o_nvec || !in_pool(tr.o_col, o_nvec)) { ci = j; fail("hazard: target differs from its loaded range", 8, QC); return false; }
                for (uint32_t i = 0; i < o_nvec; ++i) if (state[og][ooff + i] != 1) { ci = j; fail("hazard: target is not a live range before its DIAG", 8, QC); return false; }
                if ((og == g) != (tr.same_group != 0)) { ci = j; fail("same_group flag differs from the pool addresses", 8, QC); return false; }
            }
            const uint32_t vpop = __builtin_popcount(tr.vmask), hpop = __builtin_popcount(tr.hmask);
            const uint32_t R_s = h.n_col_vec - h.w_s;
            const uint32_t v_len = tr.vstream <= R_s ? R_s - tr.vstream : 0, hstream = tr.vres0 + vpop, h_len = hstream <= h.n_row_vec ? h.n_row_vec - hstream : 0;
            if (tr.vstream > R_s || hstream > h.n_row_vec || hpop > v_len) { ci = j; fail("sub-head fields beyond the source panels", 8, QC); return false; }
            const bool varm = tr.vmask && v_len, harm = tr.hmask && h_len;
            if ((tr.v_nw != 0) != varm || (tr.h_nw != 0) != harm) { ci = j; fail("descriptor length does not match arm presence", 4, QC); return false; }
            // ---- vertical arm: resident = U column vectors of s (C_s from vres0), stream = L rows of s (R_s from vstream) ----
            if (varm && !arm(h, tr, true, v_len, vpop, ws, wo, o_nvec)) { ci = j; return false; }
            if (harm && !arm(h, tr, false, h_len, hpop, ws, wo, o_nvec)) { ci = j; return false; }
            ++res.targets; j += tr.words();
        }
        ++cnt[CP]; ++res.groups; ci = j; return true;
    }
    uint32_t src_g = 0, src_off = 0, src_sb = 0, src_sb_off = 0, src_w = 0;   // the current source: vector i from the source buffer (sb_en) or the pool
    const Vec& src(uint32_t i) const { return src_sb ? srcbuf[sb_slot(src_sb_off, i, src_w)] : pool[src_g][src_off + i]; }
    bool decode_desc(const uint32_t* d, uint32_t nw, uint32_t type, uint32_t len, std::vector<uint32_t>& pos) {
        pos.clear();
        if (type == 0) { for (uint32_t k = 0; k < nw; ++k) { uint32_t st = d[k] & 0xFFFFF, ln = d[k] >> 20; if (!ln) return false; for (uint32_t q = 0; q < ln; ++q) pos.push_back(st + q); } }
        else { for (uint32_t k = 0; k < len; ++k) { if (k / 2 >= nw) return false; pos.push_back((d[k / 2] >> (16 * (k % 2))) & 0xFFFF); } if (len % 2 && nw && (d[nw - 1] >> 16)) return false; }
        return pos.size() == len;
    }
    std::vector<uint32_t> pos_buf;
    bool arm(const GroupHeader& h, const TargetRec& tr, bool vertical, uint32_t n_stream, uint32_t n_res, int ws, int wo, uint32_t o_nvec) {
        const uint32_t mask = vertical ? tr.vmask : tr.hmask;
        // resident vectors, one per set mask bit in ascending order
        const Vec* rv[16]; uint32_t xs[16]; uint32_t cnt_r = 0;
        const uint32_t res_first = vertical ? h.n_col_vec + tr.vres0 : h.w_s + tr.vstream;
        for (uint32_t x = 0; x < 16; ++x) if (mask >> x & 1) { if (x >= (uint32_t)wo) { fail("mask bit beyond w_o", 4, QC); return false; } rv[cnt_r] = &src(res_first + cnt_r); xs[cnt_r] = x; ++cnt_r; }
        if (cnt_r != n_res) { fail("resident count differs from the mask", 4, QC); return false; }
        Arm a; build_m(a, rv, xs, cnt_r, ws);
        const uint32_t stream_first = vertical ? h.w_s + tr.vstream : h.n_col_vec + tr.vres0 + __builtin_popcount(tr.vmask);
        if (!decode_desc(vertical ? tr.vdesc : tr.hdesc, vertical ? tr.v_nw : tr.h_nw, vertical ? tr.vtype : tr.htype, n_stream, pos_buf)) { fail("malformed descriptor", 4, QC); return false; }
        const uint32_t limit = vertical ? (tr.o_row - tr.o_col) : (o_nvec == 0xFFFFF ? 0xFFFFF : o_nvec - (tr.o_row - tr.o_col));
        const uint32_t base = vertical ? tr.o_col : tr.o_row;
        for (uint32_t p : pos_buf) if (p >= limit) { fail("descriptor position beyond the target panel", 8, QC); return false; }
        // streaming
        Resident r; if (!opt.scalar) r.load(a.m, 16, ws);
        const __m512i exp_mask = _mm512_set1_epi32(0x7F800000);
        const __mmask16 lanes = wo >= 16 ? 0xFFFF : __mmask16((1u << wo) - 1);
        for (uint32_t t = 0; t < n_stream; ++t) {
            const Vec& in = src(stream_first + t); Vec& tg = P(base + pos_buf[t]);
            if (!opt.scalar) {
                __m512 tt = r.apply(in.v), cur = _mm512_load_ps(tg.v);
                __m512 nv = _mm512_mask_mov_ps(cur, lanes, canon_ps(_mm512_sub_ps(cur, tt)));
                res.nonfinite += __builtin_popcount(_mm512_mask_cmpeq_epi32_mask(lanes, _mm512_and_si512(_mm512_castps_si512(nv), exp_mask), exp_mask));
                _mm512_store_ps(tg.v, nv);
            } else {
                float o[16]; array_scalar(a.m, wo, ws, in.v, o);
                for (int x = 0; x < wo; ++x) { const float v = fp::sub(tg.v[x], o[x]); if (!fp::finite(v)) ++res.nonfinite; tg.v[x] = v; }
            }
            ++res.array_beats;
        }
        return true;
    }
};
}  // namespace

Result run(const uint32_t* mem, size_t mem_words, const uint32_t* comp, size_t comp_words, const uint32_t* diag, size_t diag_words, const uint8_t* fact, size_t fact_bytes, const Options& opt) {
    set_ftz_daz();
    Result res; res.image.assign(fact, fact + fact_bytes);
    Machine m(mem, mem_words, comp, comp_words, diag, diag_words, opt, res, res.image);
    auto all_end = [&]() { return m.mem_end && m.comp_end && m.diag_end; };
    while (!all_end() && !m.failed) {
        bool progressed = false;
        auto run_q = [&](int q) { if (q == 0) { while (m.step_mem()) progressed = true; } else if (q == 1) { while (m.step_comp()) progressed = true; } else { while (m.step_diag()) progressed = true; } };
        static const int order[3][3] = {{0, 2, 1}, {1, 2, 0}, {2, 1, 0}};   // schedule 0: MEMQ, DIAGQ, COMPQ; 1: COMPQ, DIAGQ, MEMQ; 2: DIAGQ, COMPQ, MEMQ
        const int s = opt.schedule >= 0 && opt.schedule <= 2 ? opt.schedule : 0;
        for (int q : order[s]) run_q(q);
        if (!progressed && !m.failed && !all_end()) {
            res.error = "deadlock: MEMQ word " + std::to_string(m.mi) + (m.mem_end ? " (END)" : "") + ", COMPQ word " + std::to_string(m.ci) + (m.comp_end ? " (END)" : "") + ", DIAGQ word " + std::to_string(m.di) + (m.diag_end ? " (END)" : "");
            res.status |= 4; m.failed = true;
        }
    }
    res.ld = m.cnt[LD]; res.st = m.cnt[ST]; res.cp = m.cnt[CP]; res.dg = m.cnt[DG]; res.sr = m.cnt[SR];
    if (m.failed) { res.ok = false; return res; }       // all three queues are considered ended (ISA_v0.1 8.1); the image is not meaningful
    res.status |= 1; if (res.nonfinite) res.status |= 2;
    res.ok = true; return res;
}
}  // namespace golden
