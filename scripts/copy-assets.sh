#!/bin/sh
# Copy the assets that OpenCraft reads at run time into an application bundle.
#
# Usage: scripts/copy-assets.sh <bundle>

set -eu

[ $# -eq 1 ] || { echo "usage: $0 <bundle>" >&2; exit 2; }
to="$1/Contents/Resources/assets"
cd "$(dirname "$0")/.."

mkdir -p "$to"
# -L: assets/skill.md is a link to the skill file of the repository.
cp -RL assets/lucide.tsv assets/lucide-LICENSE assets/opencraft-icons.tsv \
    assets/skill.md assets/starters assets/ready "$to/"
