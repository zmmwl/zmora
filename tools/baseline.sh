#!/usr/bin/env bash
# Records the current tree as the last verified state (staged, never committed).
# tools/rollback.sh brings the tree back to exactly this point.
set -euo pipefail
cd "$(dirname "$0")/.."
git add -A
echo "baseline recorded: $(git ls-files | wc -l) files"
