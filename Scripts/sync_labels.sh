#!/usr/bin/env bash
# Create or update the repository's labels from .github/labels.yml. Maintainers only.
#   Scripts/sync_labels.sh [owner/repo]
# Needs the gh CLI, logged in with write access. Never deletes labels.
set -euo pipefail
repo="${1:-Underwater-Hockey/underwater-hockey}"
cd "$(git rev-parse --show-toplevel)"
python3 - .github/labels.yml <<'PY' | while IFS=$'\t' read -r name color desc; do
import re, sys
for line in open(sys.argv[1], encoding="utf-8"):
    m = re.match(r'\s*-\s*\{name:\s*(.+?),\s*color:\s*(\w+),\s*description:\s*"(.*)"\}', line)
    if m:
        print("\t".join(m.groups()))
PY
  gh label create "$name" --repo "$repo" --color "$color" --description "$desc" --force
done
