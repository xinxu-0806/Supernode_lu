#!/usr/bin/env python3
"""cosim_probe.py WORKDIR PLANDIR TCL [LOGFILE] : re-run the xsim snapshot that frt left in WORKDIR (FRT_COSIM_WORK_DIR=WORKDIR ./build.sh cosim PLANDIR ...) with its own
buffers (rebuilt from the plan directory) and a probe script (tcl), for debugging a hanging or wrong RTL run in 10-30 s instead of a full cosim (docs/TOOLCHAIN_NOTES.md 12).
The buffers keep the sizes and base addresses of WORKDIR/dpi_config.json; the shared-memory files are /dev/shm/m0probe_<arg> (removed at the end)."""
import json, os, subprocess, sys
w, plan, tcl = sys.argv[1:4]; logf = sys.argv[4] if len(sys.argv) > 4 else os.path.join(w, 'probe.log')
base = {'fact_rd': 0x10000000, 'fact_wr': 0x20000000, 'memq': 0x30000000, 'compq': 0x40000000, 'diagq': 0x50000000, 'log': 0x60000000}   # tb_M0.sv writes these addresses
if os.path.exists(w + '/dpi_config.json'): cfg = json.load(open(w + '/dpi_config.json'))
else:   # frt removes the file after a normal run: rebuild it (sizes from the plan; the LOG buffer is generous)
    sz = lambda f: (os.path.getsize(os.path.join(plan, f)) + 63) // 64 * 64
    cfg = {'buffers': {k: {'path': '', 'size_bytes': {'fact_rd': sz('fact.bin'), 'fact_wr': sz('fact.bin'), 'memq': sz('memq.bin'), 'compq': sz('compq.bin'), 'diagq': sz('diagq.bin'), 'log': 64 * 200}[k], 'base_addr': b} for k, b in base.items()}, 'streams': {}}
src = {'fact_rd': 'fact.bin', 'fact_wr': 'fact.bin', 'memq': 'memq.bin', 'compq': 'compq.bin', 'diagq': 'diagq.bin'}
made = []
for k, v in cfg['buffers'].items():
    p = '/dev/shm/m0probe_' + k; data = open(os.path.join(plan, src[k]), 'rb').read() if k in src else bytes(v['size_bytes'])
    data = data[:v['size_bytes']].ljust(v['size_bytes'], b'\0'); open(p, 'wb').write(data); v['path'] = p; made.append(p)
env = dict(os.environ, TAPA_DPI_CONFIG=json.dumps(cfg), XILINX_VIVADO='/data/home/xuxin/Xilinx/Vivado/2022.2')
env['PATH'] = env['XILINX_VIVADO'] + '/bin:/usr/bin:/bin'
xs = os.path.join(w, 'run/cosim.sim/sim_1/behav/xsim')
r = subprocess.run(['xsim', 'tb_M0_behav', '-key', '{Behavioral:sim_1:Functional:tb_M0}', '-tclbatch', tcl, '-log', logf], cwd=xs, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=int(os.environ.get("PROBE_TIMEOUT", "3000")))
import struct
lg = open('/dev/shm/m0probe_log', 'rb').read()
print('LOG header words:', list(struct.unpack('<16I', lg[:64])))
for p in made: os.unlink(p)
print(open(logf, errors='replace').read())
