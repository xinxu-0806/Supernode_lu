// raw_bench — HBM write-to-read visibility microbenchmark (SPEC_M1 5.1 "写后可见性"). Vitis HLS, U280.
// Ports: res (results, 64-bit words) and p0..p7 (512-bit, hls::burst_maxi), all connected to HBM[0:31] (raw_bench.cfg).
// Argument order matters: v++ attaches the m_axi ports to hmss_0/S01.. in argument order, and on this platform
// S01 -> SAXI_08, S02..S09 -> SAXI_12..19 (hbm_bench link, 2026-11-30). With res first: p0 -> SAXI_12, p1..p3 -> SAXI_13..15
// (same mini-switch group 3 as p0), p4..p7 -> SAXI_16..19 (group 4). Check the link's bd after every link (README.md).
//
// Port p0 = A (writer). B (reader) = p[bsel], bsel in 1..7 chosen at run time. All ports are bound by the host to the same BO.
// Trial k = 0..n-1: off = (base + k*stride) mod span (beats, kept as a running sum); pattern v = pat(seed, k), unique per trial.
//   mode 0 (positive): A: write_request(off,1); write(v); write_response() [blocks until the B channel]; then `gap` loop iterations
//                      (pipelined II=1, ~1 cycle each, plus a fixed call overhead); then B: read_request(off,1); read(); compare with v.
//   mode 1 (negative control, race): A write and B read in one function without ordering: B's read request does not wait for
//                      A's write response (should sometimes return the old value).
//   mode 2 (detector check): B reads the beat completely, then A writes it: every trial must mismatch with the old value.
// The phases are chained non-inlined functions (see "Ordering" below; checked in the csynth schedule, README.md).
// zero: must be 0 (run-time constant used only to build data dependencies between the phases).
// Mismatch = any of the 512 bits differs. The first NREC mismatches are recorded; a mismatching beat is "consistent" when it
// equals pat(word1, word0) of some (seed', k') — i.e. an older complete pattern (stale), not a torn mix.
// res layout (64-bit words): [0] mismatches [1] torn (inconsistent) mismatches [2] trials done [3] magic 0x5241574245ULL ("RAWBE")
//   [4] mode [5] bsel [6] gap [7] stride; then for i < NREC at 8 + 4*i: trial k, offset (beats), (word1 << 32 | word0), (word15 << 32 | consistent)
#include <ap_int.h>
#include <ap_utils.h>
#include <hls_burst_maxi.h>

typedef ap_uint<512> beat_t;
typedef hls::burst_maxi<beat_t> port_t;
#define NREC 16
#define RES_WORDS (8 + 4 * NREC)

static beat_t pat(ap_uint<32> seed, ap_uint<32> k) {
#pragma HLS inline
    beat_t v;
    v(31, 0) = k;
    v(63, 32) = seed;
    for (int j = 2; j < 16; ++j) {
#pragma HLS unroll
        ap_uint<32> h = (k * ap_uint<32>(0x9E3779B1u)) ^ (seed * ap_uint<32>(0x85EBCA6Bu)) ^ ap_uint<32>(0x27D4EB2Fu * (unsigned)j);
        v(32 * j + 31, 32 * j) = h;
    }
    return v;
}

// Ordering. Inside one function the HLS scheduler overlaps operations on different m_axi ports (a first version scheduled the
// gap loop in parallel with the write response wait). So every phase is a separate non-inlined function (own FSM; its return
// value is only valid at ap_done) and each phase takes the previous phase's return value as an input: the next phase can
// only start after the previous one has finished. `zero` is a run-time 0 from the host, so the offset arithmetic below
// cannot be folded away by the compiler.
static int phase_write(port_t& p0, int off, beat_t v, int zero) {   // A: write one beat and wait for the write response
#pragma HLS inline off
    p0.write_request(off, 1);
    p0.write(v);
    p0.write_response();
    return off ^ zero;
}
static int phase_gap(int gap, int tok) {   // `gap` iterations of a II = 1 pipelined loop (about one cycle each)
#pragma HLS inline off
    int t = tok;
GAP:
    for (int g = 0; g < gap; ++g) {
#pragma HLS pipeline II = 1
#pragma HLS loop_tripcount min = 0 max = 256
        ap_wait();
        t = t ^ (g & 0x40000000);   // g < 2^30: t unchanged, but the loop result is a real dependency
    }
    return t;
}
static beat_t phase_read(int bsel, port_t& p1, port_t& p2, port_t& p3, port_t& p4, port_t& p5, port_t& p6, port_t& p7, int off) {   // B: read one beat
#pragma HLS inline off
    beat_t r;
    switch (bsel) {
        case 1: p1.read_request(off, 1); r = p1.read(); break;
        case 2: p2.read_request(off, 1); r = p2.read(); break;
        case 3: p3.read_request(off, 1); r = p3.read(); break;
        case 4: p4.read_request(off, 1); r = p4.read(); break;
        case 5: p5.read_request(off, 1); r = p5.read(); break;
        case 6: p6.read_request(off, 1); r = p6.read(); break;
        default: p7.read_request(off, 1); r = p7.read(); break;
    }
    return r;
}
// mode 1: one function, no ordering constraint between A's write and B's read: B's read request goes out without waiting for
// A's write response (the scheduler may issue it in the same cycle as A's request/data, or right after).
static beat_t phase_race(port_t& p0, int bsel, port_t& p1, port_t& p2, port_t& p3, port_t& p4, port_t& p5, port_t& p6, port_t& p7, int off, beat_t v) {
#pragma HLS inline off
    beat_t r;
    p0.write_request(off, 1);
    p0.write(v);
    switch (bsel) {
        case 1: p1.read_request(off, 1); r = p1.read(); break;
        case 2: p2.read_request(off, 1); r = p2.read(); break;
        case 3: p3.read_request(off, 1); r = p3.read(); break;
        case 4: p4.read_request(off, 1); r = p4.read(); break;
        case 5: p5.read_request(off, 1); r = p5.read(); break;
        case 6: p6.read_request(off, 1); r = p6.read(); break;
        default: p7.read_request(off, 1); r = p7.read(); break;
    }
    p0.write_response();
    return r;
}

extern "C" void raw_bench(ap_uint<64>* res, port_t p0, port_t p1, port_t p2, port_t p3, port_t p4, port_t p5, port_t p6, port_t p7,
                          int n, int base, int stride, int span, int gap, int bsel, int mode, int seed, int zero) {
#pragma HLS interface m_axi port = res bundle = gmemr offset = slave depth = 72
#pragma HLS interface m_axi port = p0 bundle = gmem0 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface m_axi port = p1 bundle = gmem1 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface m_axi port = p2 bundle = gmem2 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface m_axi port = p3 bundle = gmem3 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface m_axi port = p4 bundle = gmem4 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface m_axi port = p5 bundle = gmem5 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface m_axi port = p6 bundle = gmem6 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface m_axi port = p7 bundle = gmem7 offset = slave depth = 1024 max_read_burst_length = 2 max_write_burst_length = 2 num_read_outstanding = 4 num_write_outstanding = 4 latency = 1
#pragma HLS interface s_axilite port = return
    ap_uint<64> mism = 0, torn = 0;
    ap_uint<64> rec[4 * NREC];
#pragma HLS array_partition variable = rec complete
    for (int i = 0; i < 4 * NREC; ++i) {
#pragma HLS unroll
        rec[i] = 0;
    }
    int off = base;
    int k = 0;
TRIAL:
    for (k = 0; k < n; ++k) {
#pragma HLS loop_tripcount min = 1 max = 1000000
        const beat_t v = pat(seed, k);
        beat_t r;
        if (mode == 0) {            // positive: write + response, then gap, then read
            const int t1 = phase_write(p0, off, v, zero);
            const int t2 = phase_gap(gap, t1);
            r = phase_read(bsel, p1, p2, p3, p4, p5, p6, p7, t2);
        } else if (mode == 1) {     // negative control: read without waiting for the write response
            r = phase_race(p0, bsel, p1, p2, p3, p4, p5, p6, p7, off, v);
        } else {                    // detector check: read completely BEFORE the write (must always see the old value)
            r = phase_read(bsel, p1, p2, p3, p4, p5, p6, p7, off);
            const int t1 = phase_write(p0, off ^ (int)(r(0, 0) & ap_uint<1>(zero)), v, zero);
            (void)t1;
        }
        if (r != v) {
            const bool consistent = r == pat(r(63, 32), r(31, 0));
            if (mism < NREC) {
                const int i = mism;
                rec[4 * i + 0] = k;
                rec[4 * i + 1] = off;
                rec[4 * i + 2] = r(63, 0);
                rec[4 * i + 3] = (ap_uint<64>(r(511, 480)) << 32) | ap_uint<64>(consistent ? 1 : 0);
            }
            ++mism;
            if (!consistent) ++torn;
        }
        off += stride;
        if (off >= base + span) off -= span;
    }
    res[0] = mism;
    res[1] = torn;
    res[2] = k;
    res[3] = 0x5241574245ULL;
    res[4] = mode;
    res[5] = bsel;
    res[6] = gap;
    res[7] = stride;
    for (int i = 0; i < 4 * NREC; ++i) {
#pragma HLS pipeline II = 1
        res[8 + i] = rec[i];
    }
}
