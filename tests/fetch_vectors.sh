#!/bin/sh
# Downloads the start of every SingleStepTests file for the 65816 and SPC700
# (a few hundred tests per opcode is plenty) into tests/vectors/.
#
#   sh tests/fetch_vectors.sh
#   build/cpu_vectors tests/vectors/65816
#   build/spc_vectors tests/vectors/spc700

set -e
cd "$(dirname "$0")"
mkdir -p vectors/65816 vectors/spc700
i=0
while [ $i -lt 256 ]; do
  op=$(printf "%02x" $i)
  for mode in n e; do
    curl -sSf --retry 3 -r 0-260000 -o vectors/65816/$op.$mode.json \
      https://raw.githubusercontent.com/SingleStepTests/65816/main/v1/$op.$mode.json &
  done
  curl -sSf --retry 3 -r 0-120000 -o vectors/spc700/$op.json \
    https://raw.githubusercontent.com/SingleStepTests/spc700/main/v1/$op.json &
  wait
  i=$((i + 1))
done
echo "vectors saved in tests/vectors"
