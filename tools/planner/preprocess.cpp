#include "preprocess.h"
#include "analysis/supernode/plan.h"
#include "analysis/symbolic.h"
#include "ordering/nested_dissection_ordering.h"
#include "preprocessing/matching.h"
#include "preprocessing/preprocessing.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

extern unsigned long long snlu_dense_moved;   // defined in the patched nested_dissection.cpp
namespace {
struct MatchingStorage {
    MatchingContext context{}; unsigned *indices = nullptr, *ptr = nullptr;
    ~MatchingStorage() { matching_destroy(&context); free(indices); free(ptr); }
};
double since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }
}

int preprocess_matrix(const std::string& mtx, const PreOptions& opt, Preprocessed& pre) {
    try {
        auto t0 = std::chrono::steady_clock::now();
        MmStatus st = read_matrix_market(mtx.c_str(), pre.A, pre.info, opt.drop_zeros);
        pre.t_read = since(t0);
        if (st != MM_OK) { pre.status_text = pre.info.skip_reason; return st == MM_SKIPPED ? 3 : 1; }
        if (pre.info.nnz_A >= (1ull << 31)) { pre.status_text = "nnz(A) >= 2^31"; return 4; }
        const unsigned n = pre.A.n;
        if (!opt.btf) setenv("SNLU_NO_BTF", "1", 1); else unsetenv("SNLU_NO_BTF");
        if (opt.dense_last) { setenv("SNLU_DENSE_LAST", "1", 1); char b[32]; std::snprintf(b, sizeof b, "%g", opt.dense_factor); setenv("SNLU_DENSE_FACTOR", b, 1); } else unsetenv("SNLU_DENSE_LAST");
        t0 = std::chrono::steady_clock::now();
        MatchingStorage m;
        int rc = match_pattern(pre.A.view(), &m.context, &m.indices, &m.ptr);
        if (rc) { pre.status_text = "match_pattern status " + std::to_string(rc); return 1; }
        pre.t_match = since(t0);
        pre.row_perm.assign(m.context.row_perm, m.context.row_perm + n);
        pre.row_scale.assign(m.context.row_scale, m.context.row_scale + n);
        pre.col_scale.assign(m.context.col_scale_perm, m.context.col_scale_perm + n);
        t0 = std::chrono::steady_clock::now();
        BtfOffDiagonal off;
        btf_nd(n, m.ptr, m.indices, pre.perm, pre.bounds);
        reorder_btf_pattern(n, m.indices, m.ptr, pre.perm, pre.bounds, off);
        pre.dense_moved = snlu_dense_moved; pre.t_order = since(t0);
        pre.inv.assign(n, 0); for (unsigned k = 0; k < n; ++k) pre.inv[pre.perm[k]] = k;
        t0 = std::chrono::steady_clock::now();
        pre.sym.reset(new Symbolic_Matrix(n, pre.out, pre.err));
        pre.sym->fill_in(m.indices, m.ptr);
        if (pre.sym->sym_r_idx.size() != pre.sym->nnz) { pre.status_text = "nnz(L+U) exceeds HiSLU's 32-bit offsets"; return 4; }
        pre.sym->csr(false);
        pre.t_fill = since(t0); t0 = std::chrono::steady_clock::now();
        pre.plan = make_supernode_plan(*pre.sym, opt.width);
        pre.t_plan = since(t0);
        // numeric entries of the diagonal BTF blocks, verified column by column against the pattern HiSLU factors (m.ptr / m.indices after reorder_btf_pattern)
        if (opt.want_entries) {
            std::vector<unsigned> block_of(n);
            for (size_t b = 0; b + 1 < pre.bounds.size(); ++b) for (unsigned k = pre.bounds[b]; k < pre.bounds[b + 1]; ++k) block_of[k] = b;
            pre.entries.reserve(m.ptr[n]);
            std::vector<unsigned> col_rows;
            for (unsigned k = 0; k < n; ++k) {
                const unsigned old = pre.row_perm[pre.perm[k]];
                const size_t first_entry = pre.entries.size();
                for (unsigned q = pre.A.row_ptr[old]; q < pre.A.row_ptr[old + 1]; ++q) {
                    const unsigned c = pre.A.col_indices[q], i = pre.inv[c];
                    if (block_of[i] != block_of[k]) { ++pre.off_block_entries; continue; }
                    const double scale = pre.row_scale[old] * pre.col_scale[c];
                    const float f = float(pre.A.values[q] * scale);
                    if (f != f || f - f != 0) ++pre.entries_nonfinite;
                    pre.entries.push_back({i, k, f});
                }
                col_rows.clear(); for (size_t e = first_entry; e < pre.entries.size(); ++e) col_rows.push_back(pre.entries[e].i);
                std::sort(col_rows.begin(), col_rows.end());
                if (col_rows.size() != m.ptr[k + 1] - m.ptr[k] || !std::equal(col_rows.begin(), col_rows.end(), m.indices + m.ptr[k])) ++pre.pattern_mismatch_columns;
            }
        }
        pre.status_text = "ok"; return 0;
    } catch (const std::exception& e) {
        pre.status_text = e.what();
        return std::string(e.what()).find("32-bit") != std::string::npos ? 4 : 1;
    }
}

bool write_precond(const std::string& path, const Preprocessed& pre) {
    FILE* f = std::fopen(path.c_str(), "wb"); if (!f) return false;
    const uint32_t n = pre.A.n, nb = pre.bounds.size() - 1, magic = 0x44435053u;   // "SPCD"
    std::fwrite(&magic, 4, 1, f); std::fwrite(&n, 4, 1, f); std::fwrite(&nb, 4, 1, f);
    std::fwrite(pre.perm.data(), 4, n, f); std::fwrite(pre.row_perm.data(), 4, n, f);
    std::fwrite(pre.row_scale.data(), 8, n, f); std::fwrite(pre.col_scale.data(), 8, n, f); std::fwrite(pre.bounds.data(), 4, nb + 1, f);
    std::fclose(f); return true;
}
