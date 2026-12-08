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
void array_top(const float M[16][16], const float in[16], const float cur[16], bool wmode, int wo, float out[16]) {
#pragma HLS array_partition variable = M complete dim = 0
#pragma HLS array_partition variable = in complete
#pragma HLS array_partition variable = cur complete
#pragma HLS array_partition variable = out complete
#pragma HLS interface ap_ctrl_none port = return
#pragma HLS pipeline II = 1
  for (int x = 0; x < 16; ++x) {
#pragma HLS unroll
    float p[16];
    for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
      p[k] = mulf(M[x][k], in[k]);
    }
    const float t = tree16(p);
    out[x] = x < wo ? (wmode ? t : subf(cur[x], t)) : cur[x];
  }
}
