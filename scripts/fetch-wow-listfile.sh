#!/usr/bin/env bash
# Puts the community's newest World of Warcraft listfile into
# resources/listfiles/, which the build stages beside the viewer. Run before the
# build by every release workflow; the file is not committed, being 150 MB and
# new every week.
set -euo pipefail

url=https://github.com/wowdev/wow-listfile/releases/latest/download/community-listfile.csv
out="$(cd "$(dirname "$0")/.." && pwd)/resources/listfiles/community-listfile.csv"

curl -fL --silent --show-error --retry 5 --retry-delay 5 --retry-all-errors -o "$out.part" "$url"

# A page in its place, or a file cut short, would ship as a WoW explorer
# without names.
size=$(wc -c < "$out.part")
if ! head -n 1 "$out.part" | grep -Eq '^[0-9]+;.' || [ "$size" -lt 50000000 ]; then
  rm -f "$out.part"
  echo "::error::not a World of Warcraft listfile ($size bytes): $url"
  exit 1
fi
mv -f "$out.part" "$out"
echo "World of Warcraft listfile: $size bytes"
