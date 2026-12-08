#include "mm_reader.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
std::string lower(std::string s) { for (auto& c : s) c = std::tolower((unsigned char)c); return s; }
struct Entry { unsigned row, col; double value; };
}

MmStatus read_matrix_market(const char* path, SparseMatrix& out, MmInfo& info, bool drop_zeros) {
    info = MmInfo();
    FILE* f = std::fopen(path, "r");
    if (!f) { info.skip_reason = std::string("cannot open ") + path; return MM_ERROR; }
    char* line = nullptr; size_t cap = 0;
    struct Closer { FILE* f; char*& l; ~Closer() { std::free(l); std::fclose(f); } } closer{f, line};
    if (getline(&line, &cap, f) < 0) { info.skip_reason = "empty file"; return MM_ERROR; }
    char tag[64], object[64], format[64], field[64], symmetry[64];
    if (std::sscanf(line, "%63s %63s %63s %63s %63s", tag, object, format, field, symmetry) != 5 ||
        lower(tag) != "%%matrixmarket") { info.skip_reason = "bad banner"; return MM_ERROR; }
    info.field = lower(field); info.symmetry = lower(symmetry);
    if (lower(object) != "matrix") { info.skip_reason = "not a matrix"; return MM_SKIPPED; }
    if (lower(format) != "coordinate") { info.skip_reason = "array (dense) format"; return MM_SKIPPED; }
    if (info.field == "complex") { info.skip_reason = "complex values"; return MM_SKIPPED; }
    if (info.field != "real" && info.field != "integer" && info.field != "pattern") {
        info.skip_reason = "unknown field " + info.field; return MM_SKIPPED; }
    const bool sym = info.symmetry == "symmetric", skew = info.symmetry == "skew-symmetric";
    if (!sym && !skew && info.symmetry != "general") {
        info.skip_reason = "unsupported symmetry " + info.symmetry; return MM_SKIPPED; }
    info.pattern = info.field == "pattern";
    // Size line (skip comments).
    unsigned long long rows = 0, cols = 0, entries = 0;
    for (;;) {
        if (getline(&line, &cap, f) < 0) { info.skip_reason = "missing size line"; return MM_ERROR; }
        const char* p = line; while (std::isspace((unsigned char)*p)) ++p;
        if (*p == 0 || *p == '%') continue;
        if (std::sscanf(p, "%llu %llu %llu", &rows, &cols, &entries) != 3) { info.skip_reason = "bad size line"; return MM_ERROR; }
        break;
    }
    info.entries_in_file = entries;
    if (rows != cols) { info.skip_reason = "not square"; return MM_SKIPPED; }
    if (rows == 0 || rows >= (1ull << 31) || entries >= (1ull << 32)) { info.skip_reason = "size out of range"; return MM_ERROR; }
    std::vector<Entry> e;
    e.reserve(entries * (sym || skew ? 2 : 1));
    unsigned long long read = 0;
    while (read < entries) {
        if (getline(&line, &cap, f) < 0) { info.skip_reason = "fewer entries than declared"; return MM_ERROR; }
        char* p = line; while (std::isspace((unsigned char)*p)) ++p;
        if (*p == 0 || *p == '%') continue;
        char* end;
        unsigned long long r = std::strtoull(p, &end, 10); if (end == p) { info.skip_reason = "bad entry"; return MM_ERROR; } p = end;
        unsigned long long c = std::strtoull(p, &end, 10); if (end == p) { info.skip_reason = "bad entry"; return MM_ERROR; } p = end;
        double v = 1.0;
        if (!info.pattern) { v = std::strtod(p, &end); if (end == p) { info.skip_reason = "bad value"; return MM_ERROR; } }
        if (r < 1 || r > rows || c < 1 || c > cols) { info.skip_reason = "index out of range"; return MM_ERROR; }
        if (!std::isfinite(v)) { info.skip_reason = "non-finite value"; return MM_ERROR; }
        ++read;
        if (v == 0.0) { ++info.explicit_zeros; if (drop_zeros) { ++info.dropped_zeros; continue; } }
        e.push_back({unsigned(r - 1), unsigned(c - 1), v});
        if ((sym || skew) && r != c) e.push_back({unsigned(c - 1), unsigned(r - 1), skew ? -v : v});
    }
    // Sort by (row, col): stable counting sort by row, then sort each row by column; sum duplicates.
    const unsigned n = unsigned(rows);
    std::vector<size_t> start(size_t(n) + 1, 0);
    for (const auto& x : e) ++start[x.row + 1];
    for (unsigned i = 0; i < n; ++i) start[i + 1] += start[i];
    std::vector<Entry> sorted(e.size());
    { std::vector<size_t> cur(start.begin(), start.end() - 1); for (const auto& x : e) sorted[cur[x.row]++] = x; }
    std::vector<Entry>().swap(e);
    out.n = n; out.row_ptr.assign(size_t(n) + 1, 0); out.col_indices.clear(); out.values.clear();
    out.col_indices.reserve(sorted.size()); out.values.reserve(sorted.size());
    for (unsigned i = 0; i < n; ++i) {
        auto b = sorted.begin() + start[i], en = sorted.begin() + start[i + 1];
        std::stable_sort(b, en, [](const Entry& a, const Entry& c) { return a.col < c.col; });
        for (auto it = b; it != en; ++it) {
            if (it != b && it->col == out.col_indices.back() && out.col_indices.size() > out.row_ptr[i]) {
                out.values.back() += it->value; ++info.duplicates; continue;
            }
            out.col_indices.push_back(it->col); out.values.push_back(it->value);
        }
        out.row_ptr[i + 1] = unsigned(out.col_indices.size());
    }
    info.nnz_A = out.col_indices.size();
    return MM_OK;
}
