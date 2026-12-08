// Smoke test for the SuiteSparse AMD/BTF libraries that HiSLU's ordering code calls
// (third_party/hislu/src/ordering/nested_dissection.cpp:164 amd_order, :314 btf_strongcomp).
// Expected values are derived by hand / by structural properties, not from another library build.
// Prints a canonical result block so static and shared builds can be diffed.
#include <amd.h>
#include <btf.h>
#include <SuiteSparse_config.h>
#include <cstdio>
#include <vector>
#include <algorithm>
using std::vector;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static bool is_perm(const vector<int>& p) {
    vector<int> s(p); std::sort(s.begin(), s.end());
    for (size_t i = 0; i < s.size(); ++i) if (s[i] != int(i)) return false;
    return true;
}
struct Csc { int n; vector<int> p, i; };
static Csc from_dense(const vector<vector<int>>& a) {   // a[row][col] != 0 => entry
    Csc m; m.n = a.size(); m.p.push_back(0);
    for (int c = 0; c < m.n; ++c) { for (int r = 0; r < m.n; ++r) if (a[r][c]) m.i.push_back(r); m.p.push_back(m.i.size()); }
    return m;
}
int main() {
    int v[3]; SuiteSparse_version(v);
    std::printf("SuiteSparse %d.%d.%d  AMD %d.%d  BTF %d.%d\n", v[0], v[1], v[2],
                AMD_MAIN_VERSION, AMD_SUB_VERSION, BTF_MAIN_VERSION, BTF_SUB_VERSION);
    // ---- AMD on an arrow matrix: node 0 is adjacent to everyone. AMD must order it last.
    {
        const int n = 8; vector<vector<int>> a(n, vector<int>(n, 0));
        for (int k = 0; k < n; ++k) a[k][k] = a[0][k] = a[k][0] = 1;
        Csc m = from_dense(a); vector<int> perm(n);
        int st = amd_order(n, m.p.data(), m.i.data(), perm.data(), nullptr, nullptr);
        CHECK(st == AMD_OK || st == AMD_OK_BUT_JUMBLED); CHECK(is_perm(perm)); CHECK(perm[n - 1] == 0);
        std::printf("amd arrow status=%d perm:", st); for (int x : perm) std::printf(" %d", x); std::printf("\n");
    }
    // ---- AMD on a 4x4 grid Laplacian pattern: valid permutation, and symbolic fill not worse than natural.
    {
        const int g = 4, n = g * g; vector<vector<int>> a(n, vector<int>(n, 0));
        for (int x = 0; x < g; ++x) for (int y = 0; y < g; ++y) {
            int k = x * g + y; a[k][k] = 1;
            if (x + 1 < g) a[k][k + g] = a[k + g][k] = 1;
            if (y + 1 < g) a[k][k + 1] = a[k + 1][k] = 1;
        }
        Csc m = from_dense(a); vector<int> perm(n); double info[AMD_INFO];
        int st = amd_order(n, m.p.data(), m.i.data(), perm.data(), nullptr, info);
        CHECK(st == AMD_OK || st == AMD_OK_BUT_JUMBLED); CHECK(is_perm(perm));
        // amd reports nnz(L) of its ordering; the natural-order fill of a 4x4 grid with bandwidth 4 is 4*16-... computed below
        auto fill = [&](const vector<int>& pm) {   // dense symbolic Cholesky nnz(L) (strict lower)
            vector<int> inv(n); for (int k = 0; k < n; ++k) inv[pm[k]] = k;
            vector<vector<char>> b(n, vector<char>(n, 0));
            for (int r = 0; r < n; ++r) for (int c = 0; c < n; ++c) if (a[r][c]) b[inv[r]][inv[c]] = 1;
            long cnt = 0;
            for (int k = 0; k < n; ++k) {
                vector<int> nb; for (int r = k + 1; r < n; ++r) if (b[r][k]) nb.push_back(r);
                cnt += nb.size();
                for (int r : nb) for (int c : nb) if (r > c) b[r][c] = b[c][r] = 1;
            }
            return cnt;
        };
        vector<int> nat(n); for (int k = 0; k < n; ++k) nat[k] = k;
        long fa = fill(perm), fn = fill(nat);
        CHECK(fa <= fn); CHECK(long(info[AMD_LNZ]) == fa);   // amd's own nnz(L) (strict lower) equals our count
        std::printf("amd grid status=%d fill_amd=%ld fill_natural=%ld amd_lnz=%ld\n", st, fa, fn, long(info[AMD_LNZ]));
    }
    // ---- BTF: block upper triangular matrix with blocks of sizes 1,3,2 (hand-built), then scrambled.
    {
        const int n = 6; vector<vector<int>> t(n, vector<int>(n, 0));
        auto blk = [&](int b, int e) { for (int r = b; r < e; ++r) for (int c = b; c < e; ++c) t[r][c] = 1; };
        blk(0, 1); blk(1, 4); blk(4, 6);
        t[0][2] = t[0][5] = t[1][4] = t[2][5] = 1;                   // entries above the diagonal blocks
        vector<int> sc = {3, 0, 5, 1, 4, 2};                         // symmetric scramble of rows and cols
        vector<vector<int>> a(n, vector<int>(n, 0));
        for (int r = 0; r < n; ++r) for (int c = 0; c < n; ++c) a[sc[r]][sc[c]] = t[r][c];
        Csc m = from_dense(a);
        vector<int> q(n), p(n), r(n + 1), work(5 * n);
        int nb = btf_strongcomp(n, m.p.data(), m.i.data(), nullptr, p.data(), r.data(), work.data());
        CHECK(nb == 3); CHECK(is_perm(p));
        vector<int> sizes; for (int b = 0; b < nb; ++b) sizes.push_back(r[b + 1] - r[b]);
        vector<int> sorted = sizes; std::sort(sorted.begin(), sorted.end());
        CHECK(sorted == vector<int>({1, 2, 3}));
        // property: permuted matrix is block upper triangular (no entry below the diagonal blocks)
        vector<int> blk_of(n); for (int b = 0; b < nb; ++b) for (int k = r[b]; k < r[b + 1]; ++k) blk_of[k] = b;
        vector<int> inv(n); for (int k = 0; k < n; ++k) inv[p[k]] = k;
        bool upper = true;
        for (int c = 0; c < n; ++c) for (int e = m.p[c]; e < m.p[c + 1]; ++e) if (blk_of[inv[m.i[e]]] > blk_of[inv[c]]) upper = false;
        CHECK(upper);
        std::printf("btf_strongcomp nblocks=%d sizes:", nb); for (int s : sizes) std::printf(" %d", s); std::printf("\n");
        // btf_order (maxtrans + strongcomp) with a zero-free diagonal gives the same block structure
        double work_d = 0; int nmatch = 0;
        int nb2 = btf_order(n, m.p.data(), m.i.data(), 0.0, &work_d, p.data(), q.data(), r.data(), &nmatch, work.data());
        CHECK(nb2 == 3); CHECK(nmatch == n);
        std::printf("btf_order nblocks=%d nmatch=%d\n", nb2, nmatch);
    }
    std::printf(fails ? "SMOKE FAILED (%d)\n" : "SMOKE PASSED\n", fails);
    return fails != 0;
}
