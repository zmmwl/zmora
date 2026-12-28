#!/usr/bin/env bash
# Reverts every change made since the last tools/baseline.sh:
# modified files are restored and newly created files are removed.
set -euo pipefail
cd "$(dirname "$0")/.."

removed=0
while IFS= read -r -d '' file; do
  rm -f -- "$file"
  removed=$((removed + 1))
done < <(git ls-files --others --exclude-standard -z)

git checkout -- .
echo "rolled back to baseline ($removed new files removed)"
