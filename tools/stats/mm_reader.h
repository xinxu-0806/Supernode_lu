// Matrix Market reader for the statistics driver (supernode_lu project, not part of HiSLU).
// HiSLU's own reader (third_party/hislu/src/io) does not parse the header, does not expand
// symmetric storage and needs row-sorted triplets, so SuiteSparse files cannot be fed to it.
//
// Rules:
//   coordinate real/integer: values kept; pattern: every value 1.0 and info.pattern = true;
//   complex (and array format): skipped, info.skip_reason says why (status MM_SKIPPED);
//   symmetric / skew-symmetric: off-diagonal entries mirrored (skew: negated); hermitian only
//     occurs with complex, so it is skipped with it;
//   explicit zeros are kept as structural nonzeros; duplicate (i,j) entries are summed
//     (info.duplicates counts them); non-square or non-finite entries -> MM_ERROR.
// Output is the CSR layout HiSLU expects: rows ascending, columns strictly ascending within a row.
#pragma once
#include "matrix.h"
#include <string>

enum MmStatus { MM_OK = 0, MM_SKIPPED = 1, MM_ERROR = 2 };

struct MmInfo {
    std::string field, symmetry;      // as written in the banner
    bool pattern = false;             // values were filled with 1.0
    unsigned long long entries_in_file = 0;  // entries declared in the size line
    unsigned long long nnz_A = 0;     // after symmetric expansion and duplicate summation
    unsigned long long explicit_zeros = 0;   // stored entries whose value is exactly 0 (kept)
    unsigned long long duplicates = 0;       // entries merged into an earlier (i,j)
    unsigned long long dropped_zeros = 0;    // stored zeros removed because drop_zeros was requested
    std::string skip_reason;          // set when status != MM_OK
};

// drop_zeros: skip stored entries whose value is exactly 0 (baseline-table convention); counted in info.dropped_zeros.
MmStatus read_matrix_market(const char* path, SparseMatrix& out, MmInfo& info, bool drop_zeros = false);
