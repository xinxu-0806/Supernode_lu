#!/usr/bin/env bash
# sweep2.sh: standalone array datapath (kernel-like variant) with separate bindings for mul / add / sub; 4 in parallel. Output: sweep2.txt
cd "$(dirname "$0")"; : > sweep2.txt
for cfg in \
 "k_m3a3s3 -DMUL_IMPL=maxdsp -DMUL_LAT=3 -DADD_IMPL=fabric -DADD_LAT=3 -DSUB_IMPL=fabric -DSUB_LAT=3" \
 "k_m2a3s3 -DMUL_IMPL=maxdsp -DMUL_LAT=2 -DADD_IMPL=fabric -DADD_LAT=3 -DSUB_IMPL=fabric -DSUB_LAT=3" \
 "k_m3a3s4 -DMUL_IMPL=maxdsp -DMUL_LAT=3 -DADD_IMPL=fabric -DADD_LAT=3 -DSUB_IMPL=fabric -DSUB_LAT=4" \
 "k_m3a4s4 -DMUL_IMPL=maxdsp -DMUL_LAT=3 -DADD_IMPL=fabric -DADD_LAT=4 -DSUB_IMPL=fabric -DSUB_LAT=4" \
 "k_m3a2s2 -DMUL_IMPL=maxdsp -DMUL_LAT=3 -DADD_IMPL=fabric -DADD_LAT=2 -DSUB_IMPL=fabric -DSUB_LAT=2" \
 "k_m2a2s3 -DMUL_IMPL=maxdsp -DMUL_LAT=2 -DADD_IMPL=fabric -DADD_LAT=2 -DSUB_IMPL=fabric -DSUB_LAT=3" \
 "k_m3a3s2 -DMUL_IMPL=maxdsp -DMUL_LAT=3 -DADD_IMPL=fabric -DADD_LAT=3 -DSUB_IMPL=fabric -DSUB_LAT=2" \
 "k_md3a3s3 -DMUL_IMPL=meddsp -DMUL_LAT=3 -DADD_IMPL=fabric -DADD_LAT=3 -DSUB_IMPL=fabric -DSUB_LAT=3"; do
  n=${cfg%% *}; f=${cfg#* }; while [ $(jobs -r | wc -l) -ge 4 ]; do sleep 5; done
  SRC=array_top_k.cpp ./run_one.sh $n "$f" >> sweep2.txt &
done; wait
