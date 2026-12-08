// array_top — the datapath of ArrayExec (16 x 16 multiplies, 16 adder trees, subtract / write mode) as a standalone HLS top for the floating-point latency sweep
// (TASK_M0 1.4). One beat per cycle (II = 1); the reported iteration latency is the array pipeline (L_exec of the cycle model, without the stream ports).
// Macros set the operator bindings: MUL_IMPL / MUL_LAT, ADD_IMPL / ADD_LAT (fadd and fsub), e.g. -DMUL_IMPL=maxdsp -DMUL_LAT=4 -DADD_IMPL=fulldsp -DADD_LAT=7.
#include <ap_int.h>
#include <cstdint>
#ifndef MUL_IMPL
#define MUL_IMPL maxdsp
#endif
#ifndef MUL_LAT
#define MUL_LAT 4
#endif
#ifndef ADD_IMPL
#define ADD_IMPL fulldsp
#endif
#ifndef ADD_LAT
#define ADD_LAT 7
#endif
#ifndef SUB_IMPL
#define SUB_IMPL ADD_IMPL
#endif
#ifndef SUB_LAT
#define SUB_LAT ADD_LAT
#endif
#ifdef NO_BIND
#define BIND_MUL(r)
#define BIND_ADD(r)
#else
#define PRAGMA_(x) _Pragma(#x)
#define BIND_MUL(r) PRAGMA_(HLS bind_op variable = r op = fmul impl = MUL_IMPL latency = MUL_LAT)
#define BIND_ADD(r) PRAGMA_(HLS bind_op variable = r op = fadd impl = ADD_IMPL latency = ADD_LAT)
#define BIND_SUB(r) PRAGMA_(HLS bind_op variable = r op = fsub impl = SUB_IMPL latency = SUB_LAT)
#endif
static float mulf(float a, float b) { float r = a * b; BIND_MUL(r); return r; }
static float addf(float a, float b) { float r = a + b; BIND_ADD(r); return r; }
static float subf(float a, float b) { float r = a - b; BIND_SUB(r); return r; }
static float tree16(const float p[16]) {
  const float a0 = addf(p[0], p[1]), a1 = addf(p[2], p[3]), a2 = addf(p[4], p[5]), a3 = addf(p[6], p[7]), a4 = addf(p[8], p[9]), a5 = addf(p[10], p[11]), a6 = addf(p[12], p[13]), a7 = addf(p[14], p[15]);
  const float b0 = addf(a0, a1), b1 = addf(a2, a3), b2 = addf(a4, a5), b3 = addf(a6, a7);
  return addf(addf(b0, b1), addf(b2, b3));
}
typedef ap_uint<512> Word;
static float lane_f(const Word& v, int k) { union { uint32_t u; float f; } x; x.u = v.range(32 * k + 31, 32 * k).to_uint(); return x.f; }
static uint32_t fbits(float f) { union { uint32_t u; float f; } x; x.f = f; return x.u; }
static unsigned popc16(ap_uint<16> m) { unsigned c = 0; for (int i = 0; i < 16; ++i) c += m[i]; return c; }
void array_top(const float M[16][16], const Word& s0, const Word& s1, const Word& bufr, const Word& t0, const Word& t1, unsigned sel, bool tsel, bool wmode, unsigned wo, bool g1, ap_uint<20> ta,
               ap_uint<532>& wr0, ap_uint<532>& wr1, uint32_t& nf_total) {
#pragma HLS array_partition variable = M complete dim = 0
#pragma HLS interface ap_ctrl_none port = return
#pragma HLS pipeline II = 1
  static uint32_t nonfinite = 0;
  const Word in = sel == 2 ? bufr : sel == 1 ? s1 : s0;
  const Word cur = wmode ? in : (tsel ? t1 : t0);
  Word out = cur; ap_uint<16> nf_vec = 0;
  for (int x = 0; x < 16; ++x) {
#pragma HLS unroll
    float p[16];
    for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
      p[k] = mulf(M[x][k], lane_f(in, k));
    }
    const float t = tree16(p);
    const float r = wmode ? t : subf(lane_f(cur, x), t);
    const bool act = x < (int)wo; const uint32_t rb = fbits(r);
    out.range(32 * x + 31, 32 * x) = act ? ap_uint<32>(rb) : cur.range(32 * x + 31, 32 * x);
    nf_vec[x] = act && (rb & 0x7F800000u) == 0x7F800000u;
  }
  nonfinite += popc16(nf_vec); nf_total = nonfinite;
  const ap_uint<532> wv = (ap_uint<532>(out) << 20) | ap_uint<532>(ta.range(18, 0));
  wr0 = g1 ? ap_uint<532>(0) : wv; wr1 = g1 ? wv : ap_uint<532>(0);
}
