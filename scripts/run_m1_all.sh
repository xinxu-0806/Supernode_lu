#!/usr/bin/env bash
# run_m1_all.sh [jobs]: all 29 evaluation matrices (full) and the 4 analysable out-of-spec ones (planner statistics only). cage13 is skipped (HiSLU cannot analyse it).
ROOT=$(cd "$(dirname "$0")/.." && pwd); J=${1:-4}
FULL="add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi ecology1 crashbasis heart1 raefsky3 ex11 TSOPF_RS_b300_c3 rma10 psmigr_1 ASIC_320k rajat30 pre2 ASIC_680k Hamrle3 Freescale1 FullChip ML_Laplace"
STATS="ML_Geer"   # atmosmodd, atmosmodl, Transport: planner needs > 30 GB (bad_alloc under the guard, 2026-11-27 run, logs in m1_skipped/): skipped and recorded
( for m in $FULL; do echo "$m full"; done; for m in $STATS; do echo "$m stats-only"; done ) | xargs -P "$J" -L1 "$ROOT/scripts/run_m1_one.sh"
