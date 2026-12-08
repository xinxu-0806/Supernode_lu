// snlu_cmp — layout-independent bit comparison of two factorizations: every L\U entry (row, column, FP32 bits) that is not +-0, from two planner
// directories (structure.bin + result.bin each; ISA_v0 or ISA_v0.1 layout). Usage: snlu_cmp DIR_A DIR_B [RESULT_FILE_NAME (default result.bin)]
// Exit: 0 identical, 1 error, 2 different (the first differences are printed).
#include "check.h"
#include <cstdio>
#include <string>
#include <vector>

static bool read_file(const std::string& p, std::vector<uint8_t>& v) {
    FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return false;
    std::fseek(f, 0, SEEK_END); long long sz = std::ftell(f); std::fseek(f, 0, SEEK_SET); v.resize(sz);
    size_t got = std::fread(v.data(), 1, v.size(), f); std::fclose(f); return got == v.size();
}
int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: snlu_cmp DIR_A DIR_B [result file name]\n"); return 1; }
    const std::string rf = argc > 3 ? argv[3] : "result.bin";
    check::Structure sa, sb; std::vector<uint8_t> ia, ib;
    if (!sa.load(std::string(argv[1]) + "/structure.bin") || !sb.load(std::string(argv[2]) + "/structure.bin") || !read_file(std::string(argv[1]) + "/" + rf, ia) || !read_file(std::string(argv[2]) + "/" + rf, ib)) { std::fprintf(stderr, "cannot read structure.bin / %s\n", rf.c_str()); return 1; }
    if (ia.size() < sa.image_bytes() || ib.size() < sb.image_bytes()) { std::fprintf(stderr, "result image shorter than the structure\n"); return 1; }
    const auto ea = check::entries32(sa, ia.data()), eb = check::entries32(sb, ib.data());
    size_t i = 0, j = 0, diff = 0, only_a = 0, only_b = 0, same = 0;
    while (i < ea.size() || j < eb.size()) {
        const bool ta = i < ea.size(), tb = j < eb.size();
        if (ta && tb && ea[i].col == eb[j].col && ea[i].row == eb[j].row) {
            if (ea[i].bits == eb[j].bits) ++same; else { if (++diff <= 5) std::printf("differ (%u,%u): %08x vs %08x\n", ea[i].row, ea[i].col, ea[i].bits, eb[j].bits); }
            ++i; ++j;
        } else if (tb && (!ta || eb[j].col < ea[i].col || (eb[j].col == ea[i].col && eb[j].row < ea[i].row))) { if (++only_b <= 5) std::printf("only in B (%u,%u): %08x\n", eb[j].row, eb[j].col, eb[j].bits); ++j; }
        else { if (++only_a <= 5) std::printf("only in A (%u,%u): %08x\n", ea[i].row, ea[i].col, ea[i].bits); ++i; }
    }
    std::printf("entries A %zu, B %zu: identical %zu, different bits %zu, only in A %zu, only in B %zu -> %s\n", ea.size(), eb.size(), same, diff, only_a, only_b, (diff || only_a || only_b) ? "DIFFERENT" : "IDENTICAL");
    return (diff || only_a || only_b) ? 2 : 0;
}
