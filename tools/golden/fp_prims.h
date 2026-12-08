// fp_prims.h — FP32 primitives of the golden (SPEC_v0 section 4.1): round-to-nearest-even, no FMA, sign-preserving DAZ/FTZ.
// Rule (same as Route 3 packing_numeric_reference.cpp:20-35): operands are flushed (exponent field 0 -> zero with the same sign), one host float
// operation is done, the result is flushed again. Non-finite values pass through (the caller sets the flag; nothing throws); NaN results are canonical.
// Compile everything that uses this file with -ffp-contract=off -mno-fma. The values were compared bit for bit against the official bit-accurate
// C model on the 28,672-vector corpus of Route 3 plus random vectors (tools/golden/test_fp_prims.cpp, result in docs/ARITH_ORDER.md).
#pragma once
#include <cstdint>
#include <cstring>

namespace fp {
inline uint32_t bits(float x) { uint32_t r; std::memcpy(&r, &x, 4); return r; }
inline float from_bits(uint32_t x) { float r; std::memcpy(&r, &x, 4); return r; }
inline float flush(float x) { const uint32_t b = bits(x); return (b & 0x7F800000u) == 0 ? from_bits(b & 0x80000000u) : x; }
inline bool finite(float x) { return (bits(x) & 0x7F800000u) != 0x7F800000u; }
// Every NaN result is the canonical quiet NaN 0x7FC00000, like the official C model (the host would give 0xFFC00000 for 0/0 and keep payloads of NaN operands).
inline float canon(float x) { const uint32_t b = bits(x); return (b & 0x7FFFFFFFu) > 0x7F800000u ? from_bits(0x7FC00000u) : flush(x); }
inline float add(float a, float b) { volatile float r = flush(a) + flush(b); return canon(r); }
inline float sub(float a, float b) { volatile float r = flush(a) - flush(b); return canon(r); }
inline float mul(float a, float b) { volatile float r = flush(a) * flush(b); return canon(r); }
inline float div(float a, float b) { volatile float r = flush(a) / flush(b); return canon(r); }

// The 16-lane balanced tree of SPEC 4.1 (p[16] already products; padded lanes are +0 supplied by the caller).
inline float tree16(const float p[16]) {
    const float a0 = add(p[0], p[1]), a1 = add(p[2], p[3]), a2 = add(p[4], p[5]), a3 = add(p[6], p[7]);
    const float a4 = add(p[8], p[9]), a5 = add(p[10], p[11]), a6 = add(p[12], p[13]), a7 = add(p[14], p[15]);
    const float b0 = add(a0, a1), b1 = add(a2, a3), b2 = add(a4, a5), b3 = add(a6, a7);
    return add(add(b0, b1), add(b2, b3));
}
// out = sum_k m[k] * in[k] for k < width, lanes >= width contribute +0 (not a product)
inline float dot16(const float* m, const float* in, int width) {
    float p[16];
    for (int k = 0; k < 16; ++k) p[k] = k < width ? mul(m[k], in[k]) : 0.0f;
    return tree16(p);
}
}  // namespace fp
