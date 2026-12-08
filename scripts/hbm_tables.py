#!/usr/bin/env python3
"""Build markdown tables (outstanding x burst, per port, 1 port and 8 ports) from hbm_bench CSVs."""
import csv, sys
def load(paths):
    rows = []
    for p in paths:
        rows += [r for r in csv.DictReader(l for l in open(p) if not l.startswith('#'))]
    return rows
def table(rows, mode, ports, title):
    pts = {}
    for r in rows:
        if r['mode'] != mode or r['ports'] != str(ports) or r['kind'] not in ('bw', 'skip'): continue
        v = r['GBps_per_port'] if r['kind'] == 'bw' else ('skip' if r['kind'] == 'skip' else '')
        pts[(int(r['burst_bytes']), int(r['outstanding']))] = v if v else 'timeout'
    if not pts: return ''
    bs = sorted({b for b, _ in pts}); os_ = sorted({o for _, o in pts})
    name = lambda b: f'{b // 1024} KB' if b >= 1024 else f'{b} B'
    s = f'\n**{title}**（每端口 GB/s，{ports} 个端口同时运行）\n\n| 突发 \\ 在途 | ' + ' | '.join(map(str, os_)) + ' |\n|' + '---|' * (len(os_) + 1) + '\n'
    for b in bs:
        s += f'| {name(b)} | ' + ' | '.join(pts.get((b, o), '—') for o in os_) + ' |\n'
    return s
if __name__ == '__main__':
    label = sys.argv[1]; rows = load(sys.argv[2:])
    for mode in ('read', 'write'):
        for ports in (1, 8):
            print(table(rows, mode, ports, f'{label} {"读" if mode == "read" else "写"}'))
