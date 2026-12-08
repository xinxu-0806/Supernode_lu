// mm_info — print one TSV line per Matrix Market file with every nnz convention used to pick a matrix
// version against the baseline table: declared entries, nnz after symmetric expansion (+ duplicate sum),
// explicit zeros, and nnz with zero-valued entries removed.
// Columns: path, banner_name(% name:), field, symmetry, n, declared_entries, nnz_expanded, zeros_expanded,
//          nnz_expanded_nonzero, status
#include "mm_reader.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string name = "-";
        { std::ifstream f(argv[i]); std::string l; for (int k = 0; k < 40 && std::getline(f, l); ++k)
            if (l.rfind("% name:", 0) == 0) { name = l.substr(7); while (!name.empty() && name[0] == ' ') name.erase(0, 1); break; } }
        SparseMatrix a; MmInfo info;
        MmStatus st = read_matrix_market(argv[i], a, info);
        unsigned long long zeros = 0;
        if (st == MM_OK) for (double v : a.values) zeros += v == 0.0;
        std::printf("%s\t%s\t%s\t%s\t%u\t%llu\t%llu\t%llu\t%llu\t%s\n", argv[i], name.c_str(), info.field.c_str(), info.symmetry.c_str(),
                    st == MM_OK ? a.n : 0u, info.entries_in_file, info.nnz_A, zeros, info.nnz_A - zeros,
                    st == MM_OK ? "ok" : info.skip_reason.c_str());
        std::fflush(stdout);
    }
}
