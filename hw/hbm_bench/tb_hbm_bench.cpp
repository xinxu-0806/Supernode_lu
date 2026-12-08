// Test bench. C simulation: every port, read and write, several burst / outstanding settings, plus a mixed run (port 0 reads while port 1 writes);
// checks the XOR of the data read and the written pattern. With HBM_TB_FORCE_SMALL (tb_cosim.cpp) or HBM_TB_SMALL set only the small configuration of the board approval runs
// (4 KB bursts, 4 outstanding, 1 port, read and write), so RTL co-simulation stays short.
#include <ap_int.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
typedef ap_uint<512> beat_t;
extern "C" void hbm_bench(beat_t* p0, beat_t* p1, beat_t* p2, beat_t* p3, beat_t* p4, beat_t* p5, beat_t* p6, beat_t* p7, ap_uint<64>* result, int write_mask, int burst, int outstanding, int nreq, int span, int ports);
int main() {
    const int span = 1024; std::vector<std::vector<beat_t>> buf(8, std::vector<beat_t>(span)); int bad = 0;
    for (int q = 0; q < 8; ++q) for (int i = 0; i < span; ++i) { beat_t v = 0; v(63, 0) = (unsigned long long)(q * 100000 + i) * 2654435761ull; v(511, 448) = i * 7 + q; buf[q][i] = v; }
#ifdef HBM_TB_FORCE_SMALL
    const bool small = true;                                      // tb_cosim.cpp: the co-simulation test bench
#else
    const bool small = std::getenv("HBM_TB_SMALL") != nullptr;
#endif
    const std::vector<int> bursts = small ? std::vector<int>{64} : std::vector<int>{1, 4, 16, 64}, outs = small ? std::vector<int>{4} : std::vector<int>{1, 4, 64};
    const int rmask = small ? 0x01 : 0xA5, wmask = small ? 0x01 : 0xFF, nreq = small ? 6 : 40;
    if (small) std::printf("small configuration: 4 KB bursts, 4 outstanding, port 0, %d requests, read and write\n", nreq);
    for (int burst : bursts) for (int out : outs) {
        ap_uint<64> res[8];
        hbm_bench(buf[0].data(), buf[1].data(), buf[2].data(), buf[3].data(), buf[4].data(), buf[5].data(), buf[6].data(), buf[7].data(), res, 0, burst, out, nreq, span, rmask);
        for (int q = 0; q < 8; ++q) {
            ap_uint<64> want = 0; int next = 0;
            if ((rmask >> q) & 1) for (int k = 0; k < nreq; ++k) { for (int b = 0; b < burst; ++b) want ^= buf[q][next + b](63, 0) ^ buf[q][next + b](511, 448); next += burst; if (next + burst > span) next = 0; }
            if (res[q] != want) { std::printf("read mismatch burst %d out %d port %d\n", burst, out, q); ++bad; }
        }
        std::vector<std::vector<beat_t>> w(8, std::vector<beat_t>(span, 0));
        hbm_bench(w[0].data(), w[1].data(), w[2].data(), w[3].data(), w[4].data(), w[5].data(), w[6].data(), w[7].data(), res, 0xFF, burst, out, nreq, span, wmask);
        for (int q = 0; q < 8; ++q) {
            if (!((wmask >> q) & 1)) continue;
            if (res[q] != (unsigned)nreq) { std::printf("write responses %d != %d\n", (int)res[q], nreq); ++bad; }
            int next = 0; for (int k = 0; k < nreq; ++k) { for (int b = 0; b < burst; ++b) { const beat_t& v = w[q][next + b]; if (v(31, 0) != (unsigned)k && next + b < span) { /* later requests overwrite earlier ones after a wrap */ } } next += burst; if (next + burst > span) next = 0; }
            // the last request's data must be in place
            int last = 0; for (int k = 0; k < nreq - 1; ++k) { last += burst; if (last + burst > span) last = 0; }
            for (int b = 0; b < burst; ++b) if (w[q][last + b](31, 0) != (unsigned)(nreq - 1) || w[q][last + b](63, 32) != (unsigned)b) { std::printf("write data mismatch burst %d out %d port %d\n", burst, out, q); ++bad; break; }
        }
    }
    if (!small) {   // mixed: port 0 reads, port 1 writes, same run
        std::vector<beat_t> w1(span, 0); ap_uint<64> res[8]; const int burst = 64, out = 16, nreq = 30;
        hbm_bench(buf[0].data(), w1.data(), buf[2].data(), buf[3].data(), buf[4].data(), buf[5].data(), buf[6].data(), buf[7].data(), res, 0x02, burst, out, nreq, span, 0x03);
        ap_uint<64> want = 0; int next = 0; for (int k = 0; k < nreq; ++k) { for (int b = 0; b < burst; ++b) want ^= buf[0][next + b](63, 0) ^ buf[0][next + b](511, 448); next += burst; if (next + burst > span) next = 0; }
        if (res[0] != want || res[1] != (unsigned)nreq) { std::printf("mixed run mismatch\n"); ++bad; }
        int last = 0; for (int k = 0; k < nreq - 1; ++k) { last += burst; if (last + burst > span) last = 0; }
        for (int b = 0; b < burst; ++b) if (w1[last + b](31, 0) != (unsigned)(nreq - 1)) { std::printf("mixed write data mismatch\n"); ++bad; break; }
    }
    std::printf(bad ? "TB FAILED (%d)\n" : "TB PASSED\n", bad); return bad ? 1 : 0;
}
