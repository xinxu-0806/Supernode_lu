// Shared helpers for the self-tests of planner / golden / cycle model: hand-built structures (scalar pattern -> Symbolic_Matrix + SupernodePlan).
#pragma once
#include "planner.h"
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

extern int g_checks;
#define EXPECT(cond, what) do { ++g_checks; if (!(cond)) { std::printf("CHECK FAILED: %s  (%s:%d)\n", what, __FILE__, __LINE__); std::exit(1); } } while (0)

struct Example {   // scalar structure (set of (row, col) entries of L+U, diagonal included) -> sym + plan, supernode boundaries ptr
    std::ostringstream out, err; Symbolic_Matrix sym; SupernodePlan plan;
    Example(std::vector<int> ptr, const std::set<std::pair<int, int>>& e) : sym(unsigned(ptr.back()), out, err) {
        const int n = ptr.back(), S = int(ptr.size()) - 1;
        sym.sym_c_ptr.assign(n + 1, 0); sym.l_col_ptr.assign(n, 0);
        for (int c = 0; c < n; ++c) { for (int r = 0; r < n; ++r) if (e.count({r, c})) { if (r == c) sym.l_col_ptr[c] = sym.sym_r_idx.size(); sym.sym_r_idx.push_back(r); } sym.sym_c_ptr[c + 1] = sym.sym_r_idx.size(); }
        sym.csr_r_ptr.assign(n + 1, 0);
        for (int r = 0; r < n; ++r) { for (int c = r + 1; c < n; ++c) if (e.count({r, c})) sym.csr_c_idx.push_back(c); sym.csr_r_ptr[r + 1] = sym.csr_c_idx.size(); }
        sym.nnz = sym.sym_r_idx.size();
        plan.ptr = ptr; for (int s = 0; s < S; ++s) plan.width.push_back(ptr[s + 1] - ptr[s]);
        plan.block_ptr.push_back(0); size_t off = 0;
        for (int s = 0; s < S; ++s) {
            for (int r = 0; r < S; ++r) { bool any = false;
                for (int c = ptr[s]; c < ptr[s + 1] && !any; ++c) for (int x = ptr[r]; x < ptr[r + 1]; ++x) if (e.count({x, c})) { any = true; break; }
                if (any) { plan.block_rows.push_back(r); plan.offsets.push_back(off); off += size_t(plan.width[r]) * plan.width[s]; } }
            plan.block_ptr.push_back(plan.block_rows.size());
        }
    }
};
// blocks = (row supernode, column supernode) pairs that are completely filled
inline std::set<std::pair<int, int>> dense_blocks(const std::vector<int>& ptr, const std::vector<std::pair<int, int>>& blocks) {
    std::set<std::pair<int, int>> e;
    for (auto b : blocks) for (int r = ptr[b.first]; r < ptr[b.first + 1]; ++r) for (int c = ptr[b.second]; c < ptr[b.second + 1]; ++c) e.insert({r, c});
    return e;
}
