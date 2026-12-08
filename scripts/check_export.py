#!/usr/bin/env python3
"""Independent check of a snlu_plan --export directory (docs/EXPORT_FORMAT.md):
1. B == P_r D_r A D_c P_c entry by entry (reads the original .mtx with scipy, symmetric expansion, duplicates summed, explicit zeros kept);
2. B is block lower triangular for the BTF bounds and every diagonal entry of B is structurally present;
3. solving A x = b through B (scipy splu on B, natural order, b = A 1) and mapping back gives the FLUME residual of x.
Usage: check_export.py ORIGINAL.mtx EXPORT_DIR"""
import sys, numpy as np, scipy.io, scipy.sparse as sp, scipy.sparse.linalg as sla
def vec(path, t): return np.array([t(l) for l in open(path) if not l.startswith('%')])
A = scipy.io.mmread(sys.argv[1]).tocsr(); A.sum_duplicates(); A.sort_indices(); d = sys.argv[2]
B = scipy.io.mmread(d + '/B.mtx').tocsr(); B.sum_duplicates(); B.sort_indices()
pr, pc = vec(d + '/perm_row.txt', int), vec(d + '/perm_col.txt', int); rs, cs = vec(d + '/scale_row.txt', float), vec(d + '/scale_col.txt', float); bnd = vec(d + '/btf_bounds.txt', int)
n = A.shape[0]; ok = True
assert sorted(pr) == list(range(n)) and sorted(pc) == list(range(n)), 'not permutations'
Ac = A.tocoo(); ipr = np.empty(n, dtype=int); ipr[pr] = np.arange(n); ipc = np.empty(n, dtype=int); ipc[pc] = np.arange(n)
ref = sp.csr_matrix((Ac.data * (rs[Ac.row] * cs[Ac.col]), (ipr[Ac.row], ipc[Ac.col])), shape=(n, n)); ref.sum_duplicates(); ref.sort_indices()   # explicit zeros kept (no products)
same_pattern = ref.nnz == B.nnz and (ref.indptr == B.indptr).all() and (ref.indices == B.indices).all()
diff = np.abs(ref.data - B.data).max() if same_pattern else float('inf'); scale = np.abs(ref.data).max()
print('1. entries: nnz(B) = %d, nnz(ref) = %d, max |B - ref| = %.3g (relative %.3g)' % (B.nnz, ref.nnz, diff, diff / scale)); ok &= same_pattern and diff <= 1e-15 * scale
blk = np.zeros(n, dtype=int)
for j in range(len(bnd) - 1): blk[bnd[j]:bnd[j + 1]] = j
C = B.tocoo(); upper = int(np.sum(blk[C.row] < blk[C.col]))
diag_present = set(zip(C.row[C.row == C.col].tolist(), C.col[C.row == C.col].tolist())); missing = n - len(diag_present)
print('2. entries above the BTF block diagonal: %d (must be 0); missing diagonal entries: %d (MC64 matching puts a nonzero on every diagonal position)' % (upper, missing)); ok &= upper == 0 and missing == 0
b = np.asarray(A.sum(axis=1)).ravel()
try:
    lu = sla.splu(B.tocsc(), permc_spec='NATURAL', diag_pivot_thresh=0.0, options=dict(SymmetricMode=False))
    y = lu.solve(rs[pr] * b[pr]); x = np.empty(n); x[pc] = cs[pc] * y
    r = A @ x - b; an = abs(A).sum(axis=1).max(); den = an * abs(x).max() + abs(b).max(); res = abs(r).max() / den if den else abs(r).max()
    print('3. natural-order LU of B (no pivoting), mapped back: FLUME residual %.3e' % res)
except Exception as e:
    print('3. natural-order LU of B failed:', e)
print('EXPORT CHECK ' + ('PASSED' if ok else 'FAILED')); sys.exit(0 if ok else 1)
