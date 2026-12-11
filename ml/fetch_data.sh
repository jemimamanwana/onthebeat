#!/usr/bin/env bash
# Download the MIT-BIH Arrhythmia Database v1.0.0 (PhysioNet, ODC-By 1.0) into ml/data/mitdb.
# The database is not committed to the repo. Usage: bash ml/fetch_data.sh
set -euo pipefail
cd "$(dirname "$0")"
OUT=data/mitdb
BASE=https://physionet.org/files/mitdb/1.0.0
mkdir -p "$OUT"
RECORDS="100 101 102 103 104 105 106 107 108 109 111 112 113 114 115 116 117 118 119 121
122 123 124 200 201 202 203 205 207 208 209 210 212 213 214 215 217 219 220 221 222 223
228 230 231 232 233 234"
for r in $RECORDS; do
  for ext in hea dat atr; do
    f="$OUT/$r.$ext"
    [ -s "$f" ] && continue
    curl -fsSL --retry 3 -o "$f" "$BASE/$r.$ext"
  done
done
echo "MIT-BIH: $(ls "$OUT"/*.atr | wc -l) records in ml/$OUT"
