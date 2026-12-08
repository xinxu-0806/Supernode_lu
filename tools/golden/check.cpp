#include "check.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace check {
bool Structure::load(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
    std::fseek(f, 0, SEEK_END); long sz = std::ftell(f); std::fseek(f, 0, SEEK_SET);
    std::vector<uint32_t> w(sz / 4); if (std::fread(w.data(), 4, w.size(), f) != w.size()) { std::fclose(f); return false; } std::fclose(f);
    if (w.size() < 3 || w[0] != 0x54534E53u) return false;
    T = w[1]; n = w[2]; shapes.resize(T); size_t p = 3;
    for (uint32_t t = 0; t < T; ++t, p += 7) shapes[t] = {w[p], w[p + 1], w[p + 2], w[p + 3], w[p + 4], w[p + 5], w[p + 6]};
    rptr.assign(T + 1, 0); cptr.assign(T + 1, 0);
    for (uint32_t t = 0; t < T; ++t) {
        ridx.insert(ridx.end(), w.begin() + p, w.begin() + p + shapes[t].nR); p += shapes[t].nR; rptr[t + 1] = ridx.size();
        cidx.insert(cidx.end(), w.begin() + p, w.begin() + p + shapes[t].nC); p += shapes[t].nC; cptr[t + 1] = cidx.size();
    }
    units.clear();
    if (p + 2 <= w.size() && w[p] == 0x54494E55u) {   // 'UNIT' trailer (ISA_v0.1): PIVCHK unit segments
        const uint32_t U = w[p + 1]; p += 2; if (p + 3ull * U > w.size()) return false;
        for (uint32_t u = 0; u < U; ++u, p += 3) units.push_back({w[p], w[p + 1], w[p + 2]});
    }
    return p == w.size();
}
bool Precond::load(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
    uint32_t magic; if (std::fread(&magic, 4, 1, f) != 1 || magic != 0x44435053u) { std::fclose(f); return false; }
    bool ok = std::fread(&n, 4, 1, f) == 1 && std::fread(&nb, 4, 1, f) == 1;
    perm.resize(n); row_perm.resize(n); row_scale.resize(n); col_scale.resize(n); bounds.resize(nb + 1);
    ok = ok && std::fread(perm.data(), 4, n, f) == n && std::fread(row_perm.data(), 4, n, f) == n && std::fread(row_scale.data(), 8, n, f) == n && std::fread(col_scale.data(), 8, n, f) == n && std::fread(bounds.data(), 4, nb + 1, f) == nb + 1;
    std::fclose(f); inv.assign(n, 0); for (uint32_t k = 0; k < n; ++k) inv[perm[k]] = k; return ok;
}

namespace {
struct Trip { uint32_t row, col; double v; };
Csc to_csc(uint32_t n, std::vector<Trip>& t) {
    Csc c; c.ptr.assign(n + 1, 0);
    for (auto& e : t) ++c.ptr[e.col + 1];
    for (uint32_t j = 0; j < n; ++j) c.ptr[j + 1] += c.ptr[j];
    c.idx.resize(t.size()); c.val.resize(t.size()); std::vector<uint64_t> pos(c.ptr.begin(), c.ptr.end() - 1);
    for (auto& e : t) { uint64_t d = pos[e.col]++; c.idx[d] = e.row; c.val[d] = e.v; }
    // sort rows within columns (shapes are scanned in order, but keep it canonical)
    for (uint32_t j = 0; j < n; ++j) {
        const uint64_t b = c.ptr[j], e = c.ptr[j + 1]; bool sorted = true;
        for (uint64_t q = b + 1; q < e; ++q) if (c.idx[q] < c.idx[q - 1]) { sorted = false; break; }
        if (sorted) continue;
        std::vector<std::pair<uint32_t, double>> tmp; for (uint64_t q = b; q < e; ++q) tmp.push_back({c.idx[q], c.val[q]});
        std::sort(tmp.begin(), tmp.end()); for (uint64_t q = b; q < e; ++q) { c.idx[q] = tmp[q - b].first; c.val[q] = tmp[q - b].second; }
    }
    return c;
}
}

Split extract(const Structure& s, const uint8_t* image) {
    std::vector<Trip> lo, up;
    for (uint32_t t = 0; t < s.T; ++t) {
        const auto& sh = s.shapes[t]; const float* base = reinterpret_cast<const float*>(image + uint64_t(sh.fact_off) * 64);
        auto at = [&](uint64_t vec, uint32_t el) { return double(base[vec * sh.w + el]); };
        for (uint32_t i = 0; i < sh.w; ++i) for (uint32_t j = 0; j < sh.w; ++j) { const double v = at(i, j); if (v == 0.0) continue; (i > j ? lo : up).push_back({sh.first + i, sh.first + j, v}); }
        for (uint32_t k = 0; k < sh.nR; ++k) for (uint32_t j = 0; j < sh.w; ++j) { const double v = at(sh.w + k, j); if (v != 0.0) lo.push_back({s.ridx[s.rptr[t] + k], sh.first + j, v}); }
        for (uint32_t k = 0; k < sh.nC; ++k) for (uint32_t i = 0; i < sh.w; ++i) { const double v = at(sh.w + sh.nR + k, i); if (v != 0.0) up.push_back({sh.first + i, s.cidx[s.cptr[t] + k], v}); }
    }
    for (const auto& u : s.units) {   // unit segments: the pivots of 1x1 blocks
        const float* base = reinterpret_cast<const float*>(image + uint64_t(u.fact_off) * 64);
        for (uint32_t i = 0; i < u.n; ++i) { const double v = base[i]; if (v != 0.0) up.push_back({u.first + i, u.first + i, v}); }
    }
    Split sp; sp.n = s.n; sp.lower = to_csc(s.n, lo); sp.upper = to_csc(s.n, up); return sp;
}
std::vector<Entry32> entries32(const Structure& s, const uint8_t* image) {
    std::vector<Entry32> e;
    auto put = [&](uint32_t r, uint32_t c, const float* f) { uint32_t b; std::memcpy(&b, f, 4); if (b & 0x7FFFFFFFu) e.push_back({r, c, b}); };
    for (uint32_t t = 0; t < s.T; ++t) {
        const auto& sh = s.shapes[t]; const float* base = reinterpret_cast<const float*>(image + uint64_t(sh.fact_off) * 64);
        for (uint32_t i = 0; i < sh.w; ++i) for (uint32_t j = 0; j < sh.w; ++j) put(sh.first + i, sh.first + j, base + i * sh.w + j);
        for (uint32_t k = 0; k < sh.nR; ++k) for (uint32_t j = 0; j < sh.w; ++j) put(s.ridx[s.rptr[t] + k], sh.first + j, base + (sh.w + k) * sh.w + j);
        for (uint32_t k = 0; k < sh.nC; ++k) for (uint32_t i = 0; i < sh.w; ++i) put(sh.first + i, s.cidx[s.cptr[t] + k], base + (sh.w + sh.nR + k) * sh.w + i);
    }
    for (const auto& u : s.units) { const float* base = reinterpret_cast<const float*>(image + uint64_t(u.fact_off) * 64); for (uint32_t i = 0; i < u.n; ++i) put(u.first + i, u.first + i, base + i); }
    std::sort(e.begin(), e.end(), [](const Entry32& a, const Entry32& b) { return a.col != b.col ? a.col < b.col : a.row < b.row; });
    return e;
}

namespace {
double nrm_inf(const std::vector<double>& v) { double m = 0; for (double x : v) m = std::max(m, std::fabs(x)); return m; }
// y = (Lower + Upper) x     (M x, lower without unit diagonal)
void mul_M(const Split& m, const std::vector<double>& x, std::vector<double>& y) {
    y.assign(m.n, 0.0);
    for (uint32_t c = 0; c < m.n; ++c) { for (uint64_t q = m.lower.ptr[c]; q < m.lower.ptr[c + 1]; ++q) y[m.lower.idx[q]] += m.lower.val[q] * x[c]; for (uint64_t q = m.upper.ptr[c]; q < m.upper.ptr[c + 1]; ++q) y[m.upper.idx[q]] += m.upper.val[q] * x[c]; }
}
// y = (I + Lower) (Upper x)
void mul_LU(const Split& f, const std::vector<double>& x, std::vector<double>& y) {
    std::vector<double> t(f.n, 0.0);
    for (uint32_t c = 0; c < f.n; ++c) for (uint64_t q = f.upper.ptr[c]; q < f.upper.ptr[c + 1]; ++q) t[f.upper.idx[q]] += f.upper.val[q] * x[c];
    y = t;
    for (uint32_t c = 0; c < f.n; ++c) for (uint64_t q = f.lower.ptr[c]; q < f.lower.ptr[c + 1]; ++q) y[f.lower.idx[q]] += f.lower.val[q] * t[c];
}
double norm_inf_rows(const Split& m) {      // max row sum of |M|
    std::vector<double> s(m.n, 0.0);
    for (uint32_t c = 0; c < m.n; ++c) { for (uint64_t q = m.lower.ptr[c]; q < m.lower.ptr[c + 1]; ++q) s[m.lower.idx[q]] += std::fabs(m.lower.val[q]); for (uint64_t q = m.upper.ptr[c]; q < m.upper.ptr[c + 1]; ++q) s[m.upper.idx[q]] += std::fabs(m.upper.val[q]); }
    return nrm_inf(s);
}
}

Report evaluate(const SparseMatrix& A, const Structure& st, const Precond& pc, const uint8_t* image, const uint8_t* init_image, uint32_t dense_limit, int max_refine, bool gmres_always, bool rhs_alt) {
    Report rep; const uint32_t n = st.n;
    Split F = extract(st, image), M = extract(st, init_image);
    rep.norm_M = norm_inf_rows(M);
    {   // diagnostics
        double dmin = INFINITY, dmax = 0;
        for (uint32_t c = 0; c < n; ++c) {
            for (uint64_t q = F.upper.ptr[c]; q < F.upper.ptr[c + 1]; ++q) { const double v = std::fabs(F.upper.val[q]); rep.max_U = std::max(rep.max_U, v); if (F.upper.idx[q] == c) { dmin = std::min(dmin, v); dmax = std::max(dmax, v); } }
            for (uint64_t q = F.lower.ptr[c]; q < F.lower.ptr[c + 1]; ++q) rep.max_L = std::max(rep.max_L, std::fabs(F.lower.val[q]));
            for (uint64_t q = M.lower.ptr[c]; q < M.lower.ptr[c + 1]; ++q) rep.max_M = std::max(rep.max_M, std::fabs(M.lower.val[q]));
            for (uint64_t q = M.upper.ptr[c]; q < M.upper.ptr[c + 1]; ++q) rep.max_M = std::max(rep.max_M, std::fabs(M.upper.val[q]));
        }
        rep.u_diag_min = dmin == INFINITY ? 0 : dmin; rep.u_diag_max = dmax;
        std::vector<double> colsum(n, 0.0);
        for (uint32_t i = 0; i < n; ++i) { double rs = 0, ra = 0; for (uint32_t q = A.row_ptr[i]; q < A.row_ptr[i + 1]; ++q) { rs += A.values[q]; ra += std::fabs(A.values[q]); colsum[A.col_indices[q]] += A.values[q]; rep.max_A = std::max(rep.max_A, std::fabs(A.values[q])); }
            rep.norm_A1 = std::max(rep.norm_A1, std::fabs(rs)); rep.norm_A = std::max(rep.norm_A, ra); }
        rep.norm_1TA = nrm_inf(colsum);
    }
    for (uint32_t c = 0; c < n; ++c) { bool d = false; for (uint64_t q = F.upper.ptr[c]; q < F.upper.ptr[c + 1]; ++q) { if (F.upper.idx[q] == c) d = true; if (!std::isfinite(F.upper.val[q])) ++rep.nonfinite_values; } if (!d) ++rep.missing_diag; for (uint64_t q = F.lower.ptr[c]; q < F.lower.ptr[c + 1]; ++q) if (!std::isfinite(F.lower.val[q])) ++rep.nonfinite_values; }
    // ---- factor error by probes ----
    { uint64_t seed = 0x9E3779B97F4A7C15ull;
      for (int pr = 0; pr < 3; ++pr) {
          std::vector<double> x(n), y1, y2; for (uint32_t i = 0; i < n; ++i) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; x[i] = (seed & 1) ? 1.0 : -1.0; }
          mul_M(M, x, y1); mul_LU(F, x, y2); for (uint32_t i = 0; i < n; ++i) y1[i] -= y2[i];
          rep.factor_err_probe = std::max(rep.factor_err_probe, nrm_inf(y1) / (rep.norm_M * 1.0));
      } }
    // ---- dense FP64 reference for small n ----
    if (n <= dense_limit) {
        rep.dense_done = true; std::vector<double> D((size_t)n * n, 0.0);
        for (uint32_t c = 0; c < n; ++c) { for (uint64_t q = M.lower.ptr[c]; q < M.lower.ptr[c + 1]; ++q) D[(size_t)M.lower.idx[q] * n + c] = M.lower.val[q]; for (uint64_t q = M.upper.ptr[c]; q < M.upper.ptr[c + 1]; ++q) D[(size_t)M.upper.idx[q] * n + c] = M.upper.val[q]; }
        std::vector<double> Fd((size_t)n * n, 0.0);
        for (uint32_t c = 0; c < n; ++c) { for (uint64_t q = F.lower.ptr[c]; q < F.lower.ptr[c + 1]; ++q) Fd[(size_t)F.lower.idx[q] * n + c] = F.lower.val[q]; for (uint64_t q = F.upper.ptr[c]; q < F.upper.ptr[c + 1]; ++q) Fd[(size_t)F.upper.idx[q] * n + c] = F.upper.val[q]; }
        double maxM = 0; for (double v : D) maxM = std::max(maxM, std::fabs(v));
        // reconstruction error of the FP32 factors, accumulated in FP64
        double rec = 0;
        for (uint32_t i = 0; i < n; ++i) for (uint32_t j = 0; j < n; ++j) {
            double s = 0; const uint32_t kmax = std::min(i, j);
            for (uint32_t k = 0; k <= kmax; ++k) s += (k == i ? 1.0 : Fd[(size_t)i * n + k]) * (k <= j ? Fd[(size_t)k * n + j] : 0.0);
            rec = std::max(rec, std::fabs(D[(size_t)i * n + j] - s));
        }
        rep.dense_recon = rec / maxM;
        // FP64 dense LU of the same matrix, no pivoting, exact-zero pivots replaced by 1e-13 as in the golden
        for (uint32_t k = 0; k < n; ++k) {
            double p = D[(size_t)k * n + k]; if (p == 0.0) { p = 1e-13; D[(size_t)k * n + k] = p; }
            for (uint32_t i = k + 1; i < n; ++i) { double l = D[(size_t)i * n + k]; if (l == 0.0) continue; l /= p; D[(size_t)i * n + k] = l; for (uint32_t j = k + 1; j < n; ++j) D[(size_t)i * n + j] -= l * D[(size_t)k * n + j]; }
        }
        double mx = 0, df = 0; for (size_t q = 0; q < D.size(); ++q) { mx = std::max(mx, std::fabs(D[q])); df = std::max(df, std::fabs(D[q] - Fd[q])); }
        rep.dense_vs_ref = df / mx;
    }
    // ---- refinement ----
    std::vector<double> ones(n, 1.0), b(n, 0.0);
    auto make_b = [&]() { std::fill(b.begin(), b.end(), 0.0); for (uint32_t i = 0; i < n; ++i) for (uint32_t q = A.row_ptr[i]; q < A.row_ptr[i + 1]; ++q) b[i] += A.values[q] * (rhs_alt ? 1.0 + (A.col_indices[q] % 10) / 10.0 : 1.0); };
    make_b(); rep.rhs_used = rhs_alt ? "A*v" : "A*1";
    if (!rhs_alt && nrm_inf(b) == 0) { rhs_alt = true; make_b(); rep.rhs_used = "A*v (A*1 = 0)"; }   // right-hand side rule, DECISIONS 2026-11-29
    double normA = 0; for (uint32_t i = 0; i < n; ++i) { double s = 0; for (uint32_t q = A.row_ptr[i]; q < A.row_ptr[i + 1]; ++q) s += std::fabs(A.values[q]); normA = std::max(normA, s); }
    const double normb = nrm_inf(b);
    std::vector<uint32_t> block_of(n); for (uint32_t bl = 0; bl < pc.nb; ++bl) for (uint32_t k = pc.bounds[bl]; k < pc.bounds[bl + 1]; ++k) block_of[k] = bl;
    // solve A d = r through M^T u = rhs'
    std::vector<double> rhs(n), u(n), w(n); bool track = true;
    auto note_bad = [&](const char* pass, uint32_t k, double v) { if (track && !std::isfinite(v) && rep.first_overflow == "-") rep.first_overflow = std::string(pass) + " k=" + std::to_string(k) + " col=" + std::to_string(pc.perm[k]); };
    auto solve = [&](const std::vector<double>& r, std::vector<double>& x) {
        for (uint32_t k = 0; k < n; ++k) { const uint32_t old = pc.row_perm[pc.perm[k]]; rhs[k] = pc.row_scale[old] * r[old]; }
        for (uint32_t bl = 0; bl < pc.nb; ++bl) {
            const uint32_t lo = pc.bounds[bl], hi = pc.bounds[bl + 1];
            for (uint32_t k = lo; k < hi; ++k) {                      // off-diagonal-block coupling: rhs'[k] -= sum_i M[i][k] u[i], i in earlier blocks
                const uint32_t old = pc.row_perm[pc.perm[k]];
                for (uint32_t q = A.row_ptr[old]; q < A.row_ptr[old + 1]; ++q) { const uint32_t c = A.col_indices[q], i = pc.inv[c]; if (block_of[i] != bl) rhs[k] -= A.values[q] * (pc.row_scale[old] * pc.col_scale[c]) * u[i]; }
                note_bad("coupling", k, rhs[k]);
            }
            for (uint32_t k = lo; k < hi; ++k) {                      // U^T w = rhs : forward, column k of U holds U[i][k], i <= k
                double s = rhs[k], diag = 1.0;
                for (uint64_t q = F.upper.ptr[k]; q < F.upper.ptr[k + 1]; ++q) { if (F.upper.idx[q] == k) diag = F.upper.val[q]; else s -= F.upper.val[q] * w[F.upper.idx[q]]; }
                w[k] = s / diag; note_bad("U^T forward", k, w[k]);
            }
            for (uint32_t k = hi; k-- > lo;) {                        // L^T u = w : backward, column k of L holds L[i][k], i > k
                double s = w[k]; for (uint64_t q = F.lower.ptr[k]; q < F.lower.ptr[k + 1]; ++q) s -= F.lower.val[q] * u[F.lower.idx[q]];
                u[k] = s; note_bad("L^T backward", k, u[k]);
            }
        }
        x.assign(n, 0.0); for (uint32_t k = 0; k < n; ++k) { const uint32_t c = pc.perm[k]; x[c] = pc.col_scale[c] * u[k]; }
    };
    auto residual = [&](const std::vector<double>& x, std::vector<double>& r) {
        r.assign(n, 0.0); double nx = nrm_inf(x), mx = 0;
        for (uint32_t i = 0; i < n; ++i) { double s = 0; for (uint32_t q = A.row_ptr[i]; q < A.row_ptr[i + 1]; ++q) s += A.values[q] * x[A.col_indices[q]]; r[i] = b[i] - s; mx = std::max(mx, std::fabs(r[i])); }
        for (uint32_t i = 0; i < n; ++i) if (!std::isfinite(x[i])) return (double)INFINITY;      // FLUME backward(): non-finite x -> inf
        for (uint32_t i = 0; i < n; ++i) if (!std::isfinite(r[i])) return (double)INFINITY;
        const double den = normA * nx + normb; return den ? mx / den : mx;                    // FLUME backward(): den == 0 -> the plain residual
    };
    std::vector<double> x, r, d; solve(b, x); track = false; const std::vector<double> x0 = x;
    rep.res0 = residual(x, r); rep.res.push_back(rep.res0); rep.iterations = (std::isfinite(rep.res0) && rep.res0 <= 1e-8) ? 0 : -1;
    for (int it = 1; it <= max_refine && rep.iterations < 0; ++it) {
        solve(r, d); for (uint32_t i = 0; i < n; ++i) x[i] += d[i];
        if (!std::isfinite(rep.res.back())) break;
        const double rs = residual(x, r); rep.res.push_back(rs); if (!std::isfinite(rs)) break; if (rs <= 1e-8) rep.iterations = it;
    }
    rep.res_final = rep.res.back(); rep.pass = rep.iterations >= 0;
    for (uint32_t i = 0; i < n; ++i) rep.x_err_inf = std::max(rep.x_err_inf, std::fabs(x[i] - (rhs_alt ? 1.0 + (i % 10) / 10.0 : 1.0)));
    // ---- GMRES-IR: from the initial solve x0, outer step = r = b - A x; FGMRES(30) on A d = r with M^-1 = the FP32 LU solve; x += d ----
    if (!rep.pass || gmres_always) {
        rep.gm_ran = true; const int m = 30;
        auto matvec = [&](const std::vector<double>& v, std::vector<double>& y) { y.assign(n, 0.0); for (uint32_t i = 0; i < n; ++i) { double s2 = 0; for (uint32_t q = A.row_ptr[i]; q < A.row_ptr[i + 1]; ++q) s2 += A.values[q] * v[A.col_indices[q]]; y[i] = s2; } };
        auto dot = [&](const std::vector<double>& a2, const std::vector<double>& b2) { double s2 = 0; for (uint32_t i = 0; i < n; ++i) s2 += a2[i] * b2[i]; return s2; };
        std::vector<std::vector<double>> V(m + 1), Z(m); std::vector<double> wv, H((m + 1) * m), cs(m), sn(m), g(m + 1), y(m);
        x = x0; double rs = residual(x, r); rep.gm_res.push_back(rs); rep.gm_outer = (std::isfinite(rs) && rs <= 1e-8) ? 0 : -1;
        for (int outer = 1; outer <= 10 && rep.gm_outer < 0 && std::isfinite(rs); ++outer) {
            const double beta = std::sqrt(dot(r, r)); if (!(beta > 0) || !std::isfinite(beta)) break;
            V[0].assign(n, 0.0); for (uint32_t i = 0; i < n; ++i) V[0][i] = r[i] / beta;
            std::fill(g.begin(), g.end(), 0.0); g[0] = beta; int k = 0;
            for (; k < m; ++k) {
                solve(V[k], Z[k]); matvec(Z[k], wv); ++rep.gm_inner;
                for (int j = 0; j <= k; ++j) { const double h = dot(wv, V[j]); H[j * m + k] = h; for (uint32_t i = 0; i < n; ++i) wv[i] -= h * V[j][i]; }
                const double hn = std::sqrt(dot(wv, wv)); H[(k + 1) * m + k] = hn;
                for (int j = 0; j < k; ++j) { const double a1 = H[j * m + k], a2 = H[(j + 1) * m + k]; H[j * m + k] = cs[j] * a1 + sn[j] * a2; H[(j + 1) * m + k] = -sn[j] * a1 + cs[j] * a2; }
                const double a1 = H[k * m + k], a2 = H[(k + 1) * m + k], den = std::hypot(a1, a2);
                cs[k] = den ? a1 / den : 1.0; sn[k] = den ? a2 / den : 0.0; H[k * m + k] = den; H[(k + 1) * m + k] = 0;
                g[k + 1] = -sn[k] * g[k]; g[k] = cs[k] * g[k];
                if (!std::isfinite(hn)) { ++k; break; }
                if (std::fabs(g[k + 1]) <= 1e-10 * beta || hn == 0) { ++k; break; }
                V[k + 1].assign(n, 0.0); for (uint32_t i = 0; i < n; ++i) V[k + 1][i] = wv[i] / hn;
            }
            for (int j = k - 1; j >= 0; --j) { double s2 = g[j]; for (int q = j + 1; q < k; ++q) s2 -= H[j * m + q] * y[q]; y[j] = H[j * m + j] ? s2 / H[j * m + j] : 0.0; }
            for (int j = 0; j < k; ++j) for (uint32_t i = 0; i < n; ++i) x[i] += y[j] * Z[j][i];
            rs = residual(x, r); rep.gm_res.push_back(rs); if (std::isfinite(rs) && rs <= 1e-8) rep.gm_outer = outer;
        }
        rep.gm_res_final = rep.gm_res.back(); rep.gm_pass = rep.gm_outer >= 0;
    }
    return rep;
}
}  // namespace check
