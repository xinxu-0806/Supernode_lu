#!/usr/bin/env python3 -I
"""Ordering decision: for every matrix both ND and AMD (BTF on) have been analysed symbolically; choose the one with the
smaller nnz(L+U). Writes docs/ordering_choice.csv. nnz(L+U) does not depend on W, so any width row works (W=16 used)."""
import csv, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
rows = {(r['matrix'], r['variant']): r for r in csv.DictReader(open(f'{root}/docs/stats_all_rows.csv')) if r['W'] == '16'}
status = {}
for line in csv.DictReader(open(f'{root}/docs/stats_run_log.tsv'), delimiter='\t'):
    status[(line['matrix'], line['variant'])] = line['status']
tier, out = None, []
for line in open(f'{root}/matrices.txt'):
    s = line.strip()
    if s.startswith('# ['): tier = s[3:s.index(']')]
    elif s and not s.startswith('#'):
        n = s.split('/')[1]
        nd, amd = rows.get((n, 'nd')), rows.get((n, 'amd'))
        a = int(nd['nnz_LU']) if nd else None; b = int(amd['nnz_LU']) if amd else None
        if a is not None and b is not None:
            chosen = 'amd' if b < a else 'nd'; note = 'both analysed' + ('; tie -> nd' if a == b else '')
        elif a is not None: chosen = 'nd'; note = 'amd not available: ' + status.get((n, 'amd'), '?')
        elif b is not None: chosen = 'amd'; note = 'nd not available: ' + status.get((n, 'nd'), '?')
        else: chosen = ''; note = 'neither available: nd: ' + status.get((n, 'nd'), '?') + '; amd: ' + status.get((n, 'amd'), '?')
        out.append(dict(matrix=n, tier=tier, nd_nnz_LU=a if a is not None else '', amd_nnz_LU=b if b is not None else '', chosen=chosen,
                        amd_over_nd=f'{b / a:.4f}' if a and b else '', note=note))
with open(f'{root}/docs/ordering_choice.csv', 'w', newline='') as fh:
    w = csv.DictWriter(fh, fieldnames=list(out[0].keys())); w.writeheader(); w.writerows(out)
c = {k: sum(1 for r in out if r['chosen'] == k) for k in ('nd', 'amd', '')}
print(f"nd chosen: {c['nd']}, amd chosen: {c['amd']}, none: {c['']}")
