#!/usr/bin/env python3 -I
"""Replace every symlink in MATRIX_DIR by a real copy of its target (so nothing depends on other directories).
Per file: copy to a temporary name, verify SHA256 against matrices.manifest.tsv, then atomically replace the link.
Stops (exit 2) before copying if free space after the copy would be below MIN_FREE_GB (default 20). Updates the manifest:
source_kind = local-copy, resolved_source = where the copy came from."""
import csv, hashlib, os, shutil, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
M = os.environ.get('MATRIX_DIR', '/data/home/xuxin/supernode_lu/matrices'); MIN_FREE = float(os.environ.get('MIN_FREE_GB', 20)) * 2**30
man_path = f'{root}/matrices.manifest.tsv'
rows = list(csv.DictReader(open(man_path), delimiter='\t')); fields = list(rows[0].keys())
by_file = {os.path.basename(r['file']): r for r in rows}
links = sorted(f for f in os.listdir(M) if f.endswith('.mtx') and os.path.islink(f'{M}/{f}'))
need = sum(os.path.getsize(f'{M}/{f}') for f in links)
free = shutil.disk_usage(M).free
print(f'{len(links)} links, {need / 2**30:.2f} GiB to copy, {free / 2**30:.1f} GiB free, {(free - need) / 2**30:.1f} GiB after')
if free - need < MIN_FREE: print('STOP: not enough space'); sys.exit(2)
def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 22), b''): h.update(b)
    return h.hexdigest()
bad = []
for f in links:
    src = os.path.realpath(f'{M}/{f}'); tmp = f'{M}/.copy_{f}'
    shutil.copyfile(src, tmp)
    r = by_file[f]; h = sha(tmp)
    if h != r['sha256']: os.remove(tmp); bad.append((f, h[:12], r['sha256'][:12])); print(f'[MISMATCH] {f}'); continue
    os.replace(tmp, f'{M}/{f}')          # replaces the symlink itself, not its target
    r['source_kind'] = 'local-copy'; r['resolved_source'] = src
    print(f'[copied] {f} <- {src}')
with open(man_path, 'w', newline='') as fh:
    w = csv.DictWriter(fh, fieldnames=fields, delimiter='\t'); w.writeheader(); w.writerows(rows)
print('mismatches:', bad); sys.exit(1 if bad else 0)
