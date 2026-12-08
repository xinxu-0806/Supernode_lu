#!/usr/bin/env python3
"""fifo_count.py TAPA_JSON [--expect N] [--classify]: FIFO instances of the top task M0 in the graph TAPA generated (tapa_work/tapa.json, from `tapa analyze`),
the M0 budget is that number (DECISIONS 2026-12-07: M0 has 111). Prints `fifo_count=N`; with --expect N exits 1 when the count differs (the fast regression
calls it so that a change of the FIFO count is seen at once). --classify: the FIFOs by endpoints for a K-cluster M1: inside a cluster (both ends are
per-cluster tasks, replicated K times), between a cluster and a shared task (one per cluster), between shared tasks (once). Shared tasks: Log and Timer
(one LOG and one clock for the whole kernel); every other task belongs to a cluster."""
import json, sys
p = sys.argv[1]; args = sys.argv[2:]
t = json.load(open(p))['graph']['tasks']['M0']; f = t['fifos']
print(f'fifo_count={len(f)}')
if '--classify' in args:
    SHARED = {'Log', 'Timer'}
    cls = {'cluster': [], 'cluster_shared': [], 'shared': []}
    for name, v in sorted(f.items()):
        ends = {v['produced_by'][0], v['consumed_by'][0]}; s = len(ends & SHARED)
        cls['shared' if s == len(ends) else 'cluster_shared' if s else 'cluster'].append(name)
    for k, v in cls.items(): print(f'{k}={len(v)}: {" ".join(v)}')
if '--expect' in args:
    n = int(args[args.index('--expect') + 1])
    if len(f) != n: print(f'FIFO count {len(f)} differs from the expected {n} (update M0_FIFO_EXPECT and docs/TASK_M0.md when intended)'); sys.exit(1)
