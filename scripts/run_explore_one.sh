#!/usr/bin/env bash
# run_explore_one.sh NAME: F (alpha sweep, next-fit), policy comparison and deferred (H) for one matrix. Output: $EXP_OUT/NAME.{alpha,policy}.txt
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); N=$1; WHAT=${2:-both}; B=${BUILD:-$ROOT/build_b}; OUT=${EXP_OUT:-/data/home/xuxin/supernode_lu/exp}; mkdir -p "$OUT"
MTX=/data/home/xuxin/supernode_lu/matrices/$N.mtx; CFG=$ROOT/tools/cyclemodel/explore.cfg
ulimit -v 31457280
if [ $WHAT != policy ]; then rm -f "$OUT/$N.alpha.txt"; timeout 7200 $B/snlu_explore --mtx "$MTX" --name "$N" --out "$OUT/$N.alpha.txt" --alphas -1,0,0.25,0.5,1,2 --policies next --cfg $CFG --no-static > "$OUT/$N.alpha.log" 2>&1
echo "$N alpha rc=$?"; fi
if [ $WHAT != alpha ]; then rm -f "$OUT/$N.policy.txt"; timeout 7200 $B/snlu_explore --mtx "$MTX" --name "$N" --out "$OUT/$N.policy.txt" --alphas -1 --policies first,next,earliest --cfg $CFG --deferred > "$OUT/$N.policy.log" 2>&1
echo "$N policy rc=$?"; fi
