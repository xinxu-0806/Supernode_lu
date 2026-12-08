#!/usr/bin/env bash
# sweep1.sh: first batch of operator bindings (4 parallel). Output: sweep1.txt
cd "$(dirname "$0")"
run() { ./run_one.sh "$1" "$2" >> sweep1.txt; }
: > sweep1.txt
for cfg in \
 "a_fd6 -DADD_IMPL=fulldsp -DADD_LAT=6" "a_fd5 -DADD_IMPL=fulldsp -DADD_LAT=5" "a_md6 -DADD_IMPL=meddsp -DADD_LAT=6" "a_md5 -DADD_IMPL=meddsp -DADD_LAT=5" \
 "a_fab5 -DADD_IMPL=fabric -DADD_LAT=5" "a_fab4 -DADD_IMPL=fabric -DADD_LAT=4" "a_fab3 -DADD_IMPL=fabric -DADD_LAT=3" "a_pd5 -DADD_IMPL=primitivedsp -DADD_LAT=5" \
 "m_md3 -DMUL_IMPL=meddsp -DMUL_LAT=3" "m_fab3 -DMUL_IMPL=fabric -DMUL_LAT=3" "m_fab2 -DMUL_IMPL=fabric -DMUL_LAT=2" "m_max3 -DMUL_IMPL=maxdsp -DMUL_LAT=3"; do
  n=${cfg%% *}; f=${cfg#* }
  while [ $(jobs -r | wc -l) -ge 4 ]; do sleep 5; done
  run $n "$f" &
done; wait
