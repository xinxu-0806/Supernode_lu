// hbm_bench — HBM microbenchmark kernel (TASK_M-1 step 6). Vitis HLS, 8 AXI master ports p0..p7 (512-bit), each an independent process in a dataflow region.
// Every port runs the same traffic program, chosen at run time:
//   write_mask: bit i = 1 -> port i writes, 0 -> port i reads (so one run can mix reading and writing ports); burst = beats per AXI request (1..64, 64 B each -> 64 B .. 4 KB; longer transfers are several back-to-back requests);
//   outstanding = requests in flight (1..64, the synthesized maximum is 64); nreq = number of requests; span = region size in beats (addresses wrap inside it);
//   ports = mask of active ports. Each port starts at its own buffer base (the host places the buffers in the pseudo-channels under test).
// Outstanding requests are controlled exactly with hls::burst_maxi (explicit read_request / read, write_request / write / write_response).
// depth = 1024 / 8 only sizes the C/RTL co-simulation buffers (the test bench span); it does not limit the hardware.
// The result word per port: XOR of all data read (reads) or the number of write responses (writes), so nothing is optimized away.
#include <ap_int.h>
#include <hls_burst_maxi.h>
#include <hls_stream.h>

typedef ap_uint<512> beat_t;
typedef hls::burst_maxi<beat_t> port_t;

static void traffic(port_t p, ap_uint<64>& result, int mode, int burst, int outstanding, int nreq, int span, bool active) {
    ap_uint<64> acc = 0;
    if (active) {
        int next = 0;   // offset (beats) of the next request
        if (mode == 0) {
            int issued = 0, done = 0;
        RD: while (done < nreq) {
#pragma HLS loop_tripcount min = 1 max = 1000000
                if (issued < nreq && issued - done < outstanding) {
                    p.read_request(next, burst); ++issued; next += burst; if (next + burst > span) next = 0;
                } else {
                RB: for (int b = 0; b < burst; ++b) {
#pragma HLS pipeline II = 1
#pragma HLS loop_tripcount min = 1 max = 64
                        beat_t v = p.read(); acc ^= v(63, 0) ^ v(511, 448);
                    }
                    ++done;
                }
            }
        } else {
            int issued = 0, done = 0;
        WR: while (done < nreq) {
#pragma HLS loop_tripcount min = 1 max = 1000000
                if (issued < nreq && issued - done < outstanding) {
                    p.write_request(next, burst);
                WB: for (int b = 0; b < burst; ++b) {
#pragma HLS pipeline II = 1
#pragma HLS loop_tripcount min = 1 max = 64
                        beat_t v = 0; v(31, 0) = issued; v(63, 32) = b; p.write(v);
                    }
                    ++issued; next += burst; if (next + burst > span) next = 0;
                } else { p.write_response(); ++done; ++acc; }
            }
        }
    }
    result = acc;
}

extern "C" void hbm_bench(port_t p0, port_t p1, port_t p2, port_t p3, port_t p4, port_t p5, port_t p6, port_t p7, ap_uint<64>* result,
                          int write_mask, int burst, int outstanding, int nreq, int span, int ports) {
#pragma HLS interface m_axi port = p0 bundle = gmem0 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = p1 bundle = gmem1 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = p2 bundle = gmem2 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = p3 bundle = gmem3 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = p4 bundle = gmem4 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = p5 bundle = gmem5 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = p6 bundle = gmem6 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = p7 bundle = gmem7 offset = slave depth = 1024 max_read_burst_length = 64 max_write_burst_length = 64 num_read_outstanding = 64 num_write_outstanding = 64 latency = 1
#pragma HLS interface m_axi port = result bundle = gmemr offset = slave depth = 8
#pragma HLS interface s_axilite port = return
    ap_uint<64> r[8];
#pragma HLS array_partition variable = r complete
    {
#pragma HLS dataflow
        traffic(p0, r[0], (write_mask >> 0) & 1, burst, outstanding, nreq, span, ports & 1);
        traffic(p1, r[1], (write_mask >> 1) & 1, burst, outstanding, nreq, span, (ports >> 1) & 1);
        traffic(p2, r[2], (write_mask >> 2) & 1, burst, outstanding, nreq, span, (ports >> 2) & 1);
        traffic(p3, r[3], (write_mask >> 3) & 1, burst, outstanding, nreq, span, (ports >> 3) & 1);
        traffic(p4, r[4], (write_mask >> 4) & 1, burst, outstanding, nreq, span, (ports >> 4) & 1);
        traffic(p5, r[5], (write_mask >> 5) & 1, burst, outstanding, nreq, span, (ports >> 5) & 1);
        traffic(p6, r[6], (write_mask >> 6) & 1, burst, outstanding, nreq, span, (ports >> 6) & 1);
        traffic(p7, r[7], (write_mask >> 7) & 1, burst, outstanding, nreq, span, (ports >> 7) & 1);
    }
    for (int i = 0; i < 8; ++i) result[i] = r[i];
}
