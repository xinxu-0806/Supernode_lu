// snlu_check — runs the planner's static check (ISA_v0.2: field checks, canonical waits, three-queue abstract execution, read coverage, FACT write-then-read)
// on the binary streams of a plan directory (memq.bin compq.bin diagq.bin isa_regs.txt, fact.bin for its size). For hand-built streams of the M0 tests.
// Usage: snlu_check DIR [--level 1]     exit 0: ok, 1: violations, 2: cannot read.   --level 1: MEMQ only streams (COMPQ and DIAGQ are END only)
#include "static_check.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
static std::vector<uint32_t> rd32(const std::string& p, bool& ok) { std::ifstream f(p, std::ios::binary); std::vector<char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); ok = !b.empty(); std::vector<uint32_t> v(b.size() / 4); std::memcpy(v.data(), b.data(), v.size() * 4); return v; }
int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: snlu_check DIR [--level 1]\n"); return 2; }
    const std::string d = argv[1]; bool l1 = false; for (int i = 2; i < argc; ++i) if (!std::strcmp(argv[i], "--level") && i + 1 < argc && std::atoi(argv[++i]) == 1) l1 = true;
    bool ok1, ok2, ok3, ok4; auto m = rd32(d + "/memq.bin", ok1), c = rd32(d + "/compq.bin", ok2), q = rd32(d + "/diagq.bin", ok3); auto f = rd32(d + "/fact.bin", ok4);
    isa::Regs regs; if (!(ok1 && ok2 && ok3 && ok4) || !regs.load(d + "/isa_regs.txt")) { std::fprintf(stderr, "cannot read the plan in %s\n", d.c_str()); return 2; }
    StaticCheckOptions so; so.group_addrs = regs.pool_group_addrs; so.ring_depth = regs.inv_ring_depth; so.fact_units = f.size() * 4 / 64; so.mem_only = l1;
    StaticCheckResult r = static_check(m.data(), m.size(), c.data(), c.size(), q.data(), q.size(), so);
    std::printf("%s: %s (loads %llu stores %llu pivchks %llu trsms %llu diags %llu groups %llu; violations %llu, uncovered reads %llu, FACT reads after write %llu)\n", d.c_str(), r.ok ? "static check ok" : "STATIC CHECK FAILED",
                (unsigned long long)r.loads, (unsigned long long)r.stores, (unsigned long long)r.pivchks, (unsigned long long)r.trsms, (unsigned long long)r.diags, (unsigned long long)r.groups,
                (unsigned long long)r.violations, (unsigned long long)r.uncovered_reads, (unsigned long long)r.fact_reads_after_write);
    for (auto& s : r.messages) std::printf("  %s\n", s.c_str());
    return r.ok ? 0 : 1;
}
