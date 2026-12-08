// Test bench for raw_bench. C simulation (tb_raw_bench.cpp): positive mode with ONE buffer bound to all ports (must give 0 mismatches,
// final memory = last pattern per address) for several B ports / gaps / strides / bases, plus every mode with a separate buffer for B
// (B can never see A's data: every trial mismatches; checks the mismatch records, the stale/torn classification and A's final memory).
// RAW_TB_FORCE_SMALL (tb_cosim.cpp): only the separate-buffer cases with small n, because the C/RTL co-simulation wrapper keeps one
// memory copy per port (the same array on two ports would not alias in RTL simulation).
#include <ap_int.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
typedef ap_uint<512> beat_t;
extern "C" void raw_bench(ap_uint<64>* res, beat_t* p0, beat_t* p1, beat_t* p2, beat_t* p3, beat_t* p4, beat_t* p5, beat_t* p6, beat_t* p7,
                          int n, int base, int stride, int span, int gap, int bsel, int mode, int seed, int zero);
static const int SPAN_BUF = 1024;   // beats per buffer (= m_axi depth)

static beat_t pat_ref(unsigned seed, unsigned k) {
    beat_t v; v(31, 0) = k; v(63, 32) = seed;
    for (unsigned j = 2; j < 16; ++j) v(32 * j + 31, 32 * j) = (k * 0x9E3779B1u) ^ (seed * 0x85EBCA6Bu) ^ (0x27D4EB2Fu * j);
    return v;
}
static int bad = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); ++bad; } } while (0)

static void call(std::vector<beat_t>& a, std::vector<beat_t>& b, ap_uint<64>* res, int n, int base, int stride, int span, int gap, int bsel, int mode, int seed) {
    beat_t* q[8]; q[0] = a.data(); for (int i = 1; i < 8; ++i) q[i] = (i == bsel) ? b.data() : a.data();
    for (int i = 0; i < 72; ++i) res[i] = 0xDEAD;
    raw_bench(res, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7], n, base, stride, span, gap, bsel, mode, seed, 0);
}
// expected final contents of A's buffer after n trials
static void check_final(const std::vector<beat_t>& a, const std::vector<beat_t>& before, int n, int base, int stride, int span, int seed, const char* tag) {
    std::vector<beat_t> want = before; int off = base;
    for (int k = 0; k < n; ++k) { want[off] = pat_ref(seed, k); off += stride; if (off >= base + span) off -= span; }
    int wrong = 0; for (int i = 0; i < SPAN_BUF; ++i) wrong += a[i] != want[i];
    CHECK(wrong == 0, "%s: %d wrong beats in A's final memory", tag, wrong);
}

int main() {
#ifdef RAW_TB_FORCE_SMALL
    const bool small = true;
#else
    const bool small = false;
#endif
    ap_uint<64> res[72];
    // B buffer: even beats hold an older complete pattern (seed 77) -> "consistent" (stale); odd beats random-ish -> torn
    std::vector<beat_t> binit(SPAN_BUF);
    for (int i = 0; i < SPAN_BUF; ++i) { if (i % 2 == 0) binit[i] = pat_ref(77, i); else { beat_t v = 0; for (int j = 0; j < 16; ++j) v(32 * j + 31, 32 * j) = (i * 2654435761u) ^ (j * 40503u) ^ 0x5A5A0000u; binit[i] = v; } }
    std::vector<beat_t> ainit(SPAN_BUF); for (int i = 0; i < SPAN_BUF; ++i) ainit[i] = pat_ref(0, i);

    if (!small) {   // positive mode, one buffer bound to all ports
        const int bsels[] = {1, 3, 4, 7}, gaps[] = {0, 1, 16, 256}; const int cfg[][4] = {{0, 1, 1024, 300}, {5, 64, 1000, 200}, {17, 129, 999, 150}, {0, 0, 1024, 20}};
        for (int bs : bsels) for (int g : gaps) for (auto& c : cfg) {
            std::vector<beat_t> a = ainit; const int seed = 1000 + bs * 10 + g;
            beat_t* q = a.data(); for (int i = 0; i < 72; ++i) res[i] = 0xDEAD;
            raw_bench(res, q, q, q, q, q, q, q, q, c[3], c[0], c[1], c[2], g, bs, 0, seed, 0);
            CHECK(res[0] == 0 && res[1] == 0 && res[2] == (unsigned)c[3] && res[3] == 0x5241574245ULL, "positive bsel %d gap %d stride %d: mism %llu torn %llu done %llu",
                  bs, g, c[1], (unsigned long long)res[0], (unsigned long long)res[1], (unsigned long long)res[2]);
            check_final(a, ainit, c[3], c[0], c[1], c[2], seed, "positive");
        }
        {   // detector check (mode 2) on the shared buffer: B reads before A writes -> every trial sees the previous complete pattern
            std::vector<beat_t> a = ainit; beat_t* q = a.data(); const int nn2 = 100, span2 = 64, seed2 = 4242; for (int i = 0; i < 72; ++i) res[i] = 0xDEAD;
            raw_bench(res, q, q, q, q, q, q, q, q, nn2, 0, 1, span2, 0, 5, 2, seed2, 0);
            CHECK(res[0] == (unsigned)nn2 && res[1] == 0 && res[2] == (unsigned)nn2, "mode 2 shared: mism %llu torn %llu", (unsigned long long)res[0], (unsigned long long)res[1]);
            for (int i = 0; i < 16; ++i) CHECK(res[10 + 4 * i] == (unsigned long long)ainit[i](63, 0) && (res[11 + 4 * i] & 1) == 1, "mode 2 shared record %d", i);
            check_final(a, ainit, nn2, 0, 1, span2, seed2, "mode 2 shared");
        }
        std::printf("positive mode (shared buffer): done\n");
    }
    // separate buffer for B: every trial mismatches; B returns its own initial contents
    const int nn = small ? 12 : 100;
    const int cases[][5] = {   // mode, bsel, gap, stride, base
        {0, 1, 0, 1, 0}, {0, 4, 3, 1, 2}, {1, 2, 0, 1, 0}, {2, 7, 0, 3, 1}, {0, 7, 1, 2, 4}, {1, 5, 0, 1, 1}, {2, 3, 0, 1, 0}};
    const int ncases = small ? 4 : 7;
    for (int ci = 0; ci < ncases; ++ci) {
        const int mode = cases[ci][0], bs = cases[ci][1], g = cases[ci][2], stride = cases[ci][3], base = cases[ci][4], span = 64, seed = 500 + ci;
        std::vector<beat_t> a = ainit, b = binit;
        call(a, b, res, nn, base, stride, span, g, bs, mode, seed);
        // expected: all mismatch; torn = number of trials at odd offsets
        int torn = 0, off = base; std::vector<int> offs;
        for (int k = 0; k < nn; ++k) { offs.push_back(off); torn += off % 2; off += stride; if (off >= base + span) off -= span; }
        CHECK(res[0] == (unsigned)nn && res[1] == (unsigned)torn && res[2] == (unsigned)nn && res[3] == 0x5241574245ULL && res[4] == (unsigned)mode && res[5] == (unsigned)bs,
              "separate case %d: mism %llu torn %llu (want %d %d)", ci, (unsigned long long)res[0], (unsigned long long)res[1], nn, torn);
        for (int i = 0; i < 16 && i < nn; ++i) {
            const beat_t& o = binit[offs[i]];
            const unsigned long long w0 = (unsigned long long)o(63, 0), w15 = (unsigned long long)o(511, 480);
            CHECK(res[8 + 4 * i] == (unsigned)i && res[9 + 4 * i] == (unsigned)offs[i] && res[10 + 4 * i] == w0 && (res[11 + 4 * i] >> 32) == w15 && (res[11 + 4 * i] & 1) == (unsigned)(offs[i] % 2 == 0),
                  "separate case %d record %d", ci, i);
        }
        int wrongb = 0; for (int i = 0; i < SPAN_BUF; ++i) wrongb += b[i] != binit[i];
        CHECK(wrongb == 0, "separate case %d: B buffer modified", ci);
        check_final(a, ainit, nn, base, stride, span, seed, "separate");
    }
    std::printf(bad ? "TB FAILED (%d)\n" : "TB PASSED\n", bad);
    return bad ? 1 : 0;
}
