// Bit-for-bit comparison of fp_prims.h against the official bit-accurate C model (Xilinx Floating-Point v7.1, Vitis HLS 2022.2) on
// (a) the 28,672-vector corpus of X/tools/route3_fp_ip_cmodel_calibration_v1.py (17 edge values squared = 289 pairs, then xorshift32 pairs up to 4096 pairs, times 7 operations)
// (b) random vectors (random bit patterns, plus a bias towards subnormals and exponents near the limits).
// Build: g++ -O1 -ffp-contract=off -mno-fma -I$VITIS/include test_fp_prims.cpp -L$FPO -lIp_floating_point_v7_1_bitacc_cmodel -l:libmpfr.so.4 -l:libgmp.so.11 -Wl,-rpath,$FPO
#include "fp_prims.h"
#include "floating_point_v7_1_bitacc_cmodel.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

static uint32_t seed = 0x35a7b811;
static uint32_t next() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
struct Stat { unsigned long long n = 0, bad = 0, bad_nan = 0, bad_finite = 0; uint32_t ex_a = 0, ex_b = 0, ex_got = 0, ex_want = 0; };
static std::map<std::string, Stat> stats;
static void cmp(const char* op, uint32_t a, uint32_t b, float got, float want) {
    Stat& s = stats[op]; ++s.n;
    const uint32_t g = fp::bits(got), w = fp::bits(want);
    if (g != w) {
        ++s.bad; const bool nan = (g & 0x7FFFFFFF) > 0x7F800000 || (w & 0x7FFFFFFF) > 0x7F800000; (nan ? s.bad_nan : s.bad_finite)++;
        if (s.bad == 1 || (!nan && s.bad_finite == 1)) { s.ex_a = a; s.ex_b = b; s.ex_got = g; s.ex_want = w; }
    }
}
static void one(uint32_t a, uint32_t b) {
    float fa = fp::from_bits(a), fb = fp::from_bits(b), r;
    xip_fpo_add_flt(&r, fa, fb); cmp("add", a, b, fp::add(fa, fb), r);
    xip_fpo_sub_flt(&r, fa, fb); cmp("sub", a, b, fp::sub(fa, fb), r);
    xip_fpo_mul_flt(&r, fa, fb); cmp("mul", a, b, fp::mul(fa, fb), r);
    xip_fpo_div_flt(&r, fa, fb); cmp("div", a, b, fp::div(fa, fb), r);
}
int main(int argc, char** argv) {
    const uint32_t edges[] = {0, 0x80000000, 1, 0x007fffff, 0x00800000, 0x80800000, 0x3f800000, 0xbf800000, 0x3f000000, 0x7f7fffff, 0xff7fffff, 0x7f800000, 0xff800000, 0x7fc00000, 0x7f800001, 0xffc00000, 0x3f800001};
    for (unsigned i = 0; i < 4096; ++i) { uint32_t a = i < 289 ? edges[i / 17] : next(), c = i < 289 ? edges[i % 17] : next(); for (int rep = 0; rep < 7; ++rep) one(a, c); }
    std::printf("corpus: 28672 vectors (4096 distinct operand pairs x 7)\n");
    for (auto& kv : stats) std::printf("  %s: %llu compared, %llu differ (%llu NaN-only, %llu finite/inf)", kv.first.c_str(), kv.second.n, kv.second.bad, kv.second.bad_nan, kv.second.bad_finite);
    std::printf("\n");
    bool corpus_ok = true; for (auto& kv : stats) corpus_ok = corpus_ok && kv.second.bad == 0;
    for (auto& kv : stats) if (kv.second.bad) std::printf("  first mismatch %s: a=%08x b=%08x got=%08x want=%08x\n", kv.first.c_str(), kv.second.ex_a, kv.second.ex_b, kv.second.ex_got, kv.second.ex_want);
    stats.clear();
    const unsigned long long N = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 20000000ull;
    for (unsigned long long i = 0; i < N; ++i) {
        uint32_t a = next(), b = next();
        switch (i % 4) {   // bias: subnormal operands, values around the overflow/underflow limits
            case 1: a &= 0x807FFFFF; break;
            case 2: b &= 0x807FFFFF; a = (a & 0x80FFFFFF) | (((next() % 3) + 1) << 23); break;
            case 3: a = (a & 0x807FFFFF) | ((0x7E + next() % 3) << 23 ^ 0); b = (b & 0x807FFFFF) | ((0x7C + next() % 6) << 23); break;
        }
        one(a, b);
    }
    std::printf("random: %llu operand pairs\n", N);
    for (auto& kv : stats) std::printf("  %s: %llu compared, %llu differ (%llu NaN-only, %llu finite/inf)", kv.first.c_str(), kv.second.n, kv.second.bad, kv.second.bad_nan, kv.second.bad_finite);
    std::printf("\n");
    bool random_ok = true; for (auto& kv : stats) random_ok = random_ok && kv.second.bad == 0;
    for (auto& kv : stats) if (kv.second.bad) std::printf("  first mismatch %s: a=%08x b=%08x got=%08x want=%08x\n", kv.first.c_str(), kv.second.ex_a, kv.second.ex_b, kv.second.ex_got, kv.second.ex_want);
    std::printf(corpus_ok && random_ok ? "FP PRIMITIVES BIT-IDENTICAL TO THE OFFICIAL C MODEL\n" : "FP PRIMITIVES DIFFER FROM THE OFFICIAL C MODEL\n");
    return corpus_ok && random_ok ? 0 : 1;
}
