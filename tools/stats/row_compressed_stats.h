// Row-compressed storage statistics (Task 00b), supernode_lu project. Adds statistics only.
//
// For every supernode s (columns ptr[s]..ptr[s+1]-1, width w_s):
//   Lrows_s = distinct rows >= ptr[s+1] that appear in struct(L(:,c)) for some column c of s  (below the diagonal block)
//   Ucols_s = distinct columns >= ptr[s+1] that appear in struct(U(r,:)) for some row r of s   (right of the diagonal block)
//   column panel stores (w_s + |Lrows_s|) rows, row panel stores |Ucols_s| columns, each w_s wide:
//   V_row = sum_s (w_s + |Lrows_s| + |Ucols_s|) * w_s.
//
// APPLY(s -> o) for every owner o of s. Vertical arm exists iff block U(s,o) exists: the stream is the rows of Lrows_s
// that are >= ptr[o] (they land in o's column panel: o's diagonal rows, then Lrows_o). Horizontal arm exists iff block
// L(o,s) exists and Ucols_s has columns >= ptr[o+1]: the stream is those columns (they land in o's row panel Ucols_o).
// A segment is a maximal run of consecutive source positions that map to consecutive target positions, i.e. one
// (source start, target start, length) entry of the row/column segment table of DESIGN_v0 section 5.
// The same rule applied to whole padded blocks gives the segment count of block storage (for comparison).
//
// Task 00c additions (statistics only; the rows above are unchanged):
//   E_row = sum_s |Lrows_s| * |Ucols_s| (sum of m*n over all block pairs after row compression), update_MACs_row = sum_s
//   |Lrows_s| * |Ucols_s| * w_s; E and update_MACs are the same sums over padded blocks.
//   Descriptor encodings (bytes over all APPLYs; every position is the index inside the panel, as in the 7x7 example):
//   A  segment table, 8 bytes per segment.
//   B  compact segment: 4 bytes when source start <= b_src_max (4095) and target start <= b_tgt_max (4095) and length <=
//      b_len_max (255), else 8 bytes. Source start of a vertical-arm segment = w_s + index in Lrows_s, of a horizontal-arm
//      segment = index in Ucols_s; target start = position in the target panel (vertical: diagonal rows of o first, then Lrows_o).
//   C  position table: one target position per streamed row/column, 2 bytes, or 4 bytes when the position > c_pos_max (65535).
//   E  mixed: for every arm (the vertical arm and the horizontal arm of an APPLY are counted separately; an arm with an empty
//      stream does not exist) take the smaller of its B bytes and its C bytes (a tie takes B) plus 1 byte of format tag.
//   D  on-chip merge: 16 bytes per APPLY plus a row-number table (|Lrows_s| entries) and a column-number table (|Ucols_s|
//      entries) per L-shape, 4 bytes per entry (diagonal rows/columns are implicit). Also reported: the size of the target
//      row/column number tables of the L-shapes resident at the row-compressed active-set peak (updated owners o resident on
//      [first update, o]; peak = largest sum of (w+|L|+|U|)*w, first such step), and the largest table size over all steps.
#pragma once
#include "analysis/supernode/plan.h"
#include "analysis/symbolic.h"
#include <string>

struct SegStats {
    unsigned long long total = 0, row_total = 0, col_total = 0;  // segments over all APPLY(s->o); vertical / horizontal arm
    double mean = 0;                                             // mean segments per APPLY (rows + cols)
    unsigned long long p50 = 0, p99 = 0, max = 0;                // nearest-rank percentiles of segments per APPLY
};
struct RowCompressedMeta {
    std::string matrix = "-", ordering = "-";
    int width = 0;
    long long nnz_LU = -1;          // unpadded nnz(L+U); -1 = unknown
    double max_work = 5e10;         // abort the segment pass (not V_row) when the element steps exceed this
    unsigned long long b_src_max = 4095, b_tgt_max = 4095, b_len_max = 255, c_pos_max = 65535;  // encoding limits (tests lower them)
};
struct RowCompressedResult {
    long long V = 0;                // padded block storage elements
    long long V_row = 0;            // row-compressed storage elements
    unsigned long long applies = 0; // number of APPLY(s -> o) pairs
    bool segments_done = false;     // false when max_work was exceeded
    double work = 0;                // element steps spent in the segment pass
    unsigned long long unmapped = 0; // source rows/columns not found in the target panel (expected 0 by fill-in closure)
    SegStats compressed, block;
    // ---- Task 00c ----
    unsigned long long E = 0, E_row = 0, macs = 0, macs_row = 0;   // padded blocks vs row-compressed
    // encodings (valid only when segments_done)
    unsigned long long encE = 0, arms = 0, arms_B = 0, arms_C = 0;   // mixed encoding E, arms (non-empty), arms that chose B / C
    unsigned long long encA = 0, encB = 0, encB_small = 0, encB_large = 0, encC = 0, encC_entries = 0, encC_entries32 = 0, encD = 0, encD_tables = 0;
    unsigned long long peak_row_elems = 0, tables_at_peak = 0, tables_max = 0;   // bytes for the tables
    unsigned peak_row_step = 0;
};
// Writes out_dir/row_compressed.txt and out_dir/row_compressed_row.csv; out_dir may be nullptr (compute only).
RowCompressedResult hislu_row_compressed_stats(const SupernodePlan&, const Symbolic_Matrix&, const char* out_dir,
                                               const RowCompressedMeta& meta);
