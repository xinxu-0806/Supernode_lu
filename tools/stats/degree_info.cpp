// degree_info — row and column nonzero counts of A as read (after symmetric expansion), supernode_lu project.
// One TSV line per NAME FILE pair:
//   matrix n nnz threshold(=10*sqrt(n)) max_row max_col rows_over cols_over rows_or_cols_over top20_rows top20_cols over_c10 over_c20 over_c50
// over_cK = number of indices whose row count or column count exceeds K*sqrt(n) (original numbering, before matching).
// top lists are "index:degree" (0-based index, original numbering), largest first, ties by index.
#include "mm_reader.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
static std::string top(const std::vector<unsigned>& d, unsigned k) {
    std::vector<unsigned> idx(d.size());
    for (unsigned i = 0; i < d.size(); ++i) idx[i] = i;
    k = std::min<unsigned>(k, d.size());
    std::partial_sort(idx.begin(), idx.begin() + k, idx.end(), [&](unsigned a, unsigned b) { return d[a] != d[b] ? d[a] > d[b] : a < b; });
    std::string s;
    for (unsigned i = 0; i < k; ++i) s += (i ? "," : "") + std::to_string(idx[i]) + ":" + std::to_string(d[idx[i]]);
    return s;
}
int main(int argc, char** argv) {
    for (int a = 1; a + 1 < argc; a += 2) {
        SparseMatrix m; MmInfo info;
        if (read_matrix_market(argv[a + 1], m, info) != MM_OK) { std::printf("%s\tERROR\t%s\n", argv[a], info.skip_reason.c_str()); continue; }
        std::vector<unsigned> row(m.n), col(m.n, 0);
        for (unsigned i = 0; i < m.n; ++i) { row[i] = m.row_ptr[i + 1] - m.row_ptr[i]; for (unsigned q = m.row_ptr[i]; q < m.row_ptr[i + 1]; ++q) ++col[m.col_indices[q]]; }
        const double thr = 10.0 * std::sqrt(double(m.n));
        unsigned ro = 0, co = 0, uo = 0, mr = 0, mc = 0;
        for (unsigned i = 0; i < m.n; ++i) { mr = std::max(mr, row[i]); mc = std::max(mc, col[i]); ro += row[i] > thr; co += col[i] > thr; uo += (row[i] > thr || col[i] > thr); }
        unsigned over[3] = {0, 0, 0}; const double cs[3] = {10, 20, 50};
        for (int k = 0; k < 3; ++k) for (unsigned i = 0; i < m.n; ++i) over[k] += (row[i] > cs[k] * std::sqrt(double(m.n)) || col[i] > cs[k] * std::sqrt(double(m.n)));
        std::printf("%s\t%u\t%zu\t%.2f\t%u\t%u\t%u\t%u\t%u\t%s\t%s\t%u\t%u\t%u\n", argv[a], m.n, m.col_indices.size(), thr, mr, mc, ro, co, uo, top(row, 20).c_str(), top(col, 20).c_str(), over[0], over[1], over[2]);
        std::fflush(stdout);
    }
}
