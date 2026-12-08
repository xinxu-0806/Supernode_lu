// btf_info — block triangular form structure of a matrix as HiSLU sees it (supernode_lu project).
// Same steps as the front of plan_stats: Matrix Market -> match_pattern (MC64-style) -> btf_strongcomp on the
// matched matrix, called exactly as third_party/hislu/src/ordering/nested_dissection.cpp:312-315 does.
// Env BTF_INFO_DROP_ZEROS=1 drops zero-valued entries first (baseline-table convention).
// One TSV line per file: name n nnz blocks max_block singleton_blocks rows_in_singletons rows_in_blocks_ge2
//                        nnz_in_diag_blocks nnz_off_diag_blocks off_diag_fraction
#include "mm_reader.h"
#include "preprocessing/matching.h"
#include <btf.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
int main(int argc, char** argv) {
    for (int a = 1; a + 1 < argc; a += 2) {   // pairs: NAME FILE
        const std::string name = argv[a];
        SparseMatrix m; MmInfo info;
        if (read_matrix_market(argv[a + 1], m, info, std::getenv("BTF_INFO_DROP_ZEROS") != nullptr) != MM_OK) { std::printf("%s\tERROR\t%s\n", name.c_str(), info.skip_reason.c_str()); continue; }
        MatchingContext ctx{}; unsigned *ind = nullptr, *ptr = nullptr;
        if (match_pattern(m.view(), &ctx, &ind, &ptr)) { std::printf("%s\tERROR\tmatching failed\n", name.c_str()); matching_destroy(&ctx); continue; }
        const unsigned n = m.n;
        std::vector<int> cp(ptr, ptr + n + 1), ri(ind, ind + ptr[n]);
        std::vector<int> perm(n), bptr(n + 1), work(4ull * n);
        int nb = btf_strongcomp(n, cp.data(), ri.data(), nullptr, perm.data(), bptr.data(), work.data());
        std::vector<int> owner(n);   // owner[old index] = block
        for (int b = 0; b < nb; ++b) for (int j = bptr[b]; j < bptr[b + 1]; ++j) owner[perm[j]] = b;
        unsigned long long diag = 0, off = 0; unsigned maxb = 0, single = 0, rows_single = 0;
        for (int b = 0; b < nb; ++b) { unsigned s = bptr[b + 1] - bptr[b]; maxb = s > maxb ? s : maxb; if (s == 1) { ++single; rows_single += 1; } }
        for (unsigned col = 0; col < n; ++col) for (unsigned q = ptr[col]; q < ptr[col + 1]; ++q) (owner[ind[q]] == owner[col] ? diag : off)++;
        std::printf("%s\t%u\t%u\t%d\t%u\t%u\t%u\t%u\t%llu\t%llu\t%.6f\n", name.c_str(), n, ptr[n], nb, maxb, single, rows_single, n - rows_single, diag, off,
                    double(off) / double(diag + off));
        std::fflush(stdout);
        matching_destroy(&ctx); free(ind); free(ptr);
    }
}
