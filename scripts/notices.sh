#!/bin/sh
# Make THIRD-PARTY-NOTICES.txt: the licence notices of the works that the
# release executable of OpenCraft contains. The decision is
# docs/decisions/0044-blood-replaces-rust.md.
#
# Usage: scripts/notices.sh [--check]
#
#   (no option)  Write THIRD-PARTY-NOTICES.txt in the root of the repository.
#   --check      Make the notices again and compare them with the file. Stop
#                with exit status 1 if the file is missing or not the same.
#
# All packages of package.lock come from the Blood repository. The toolchain
# that workspace.blood pins has the notices for them and for the standard
# library. The Lucide icons are the only other work.

set -eu

NOTICES="THIRD-PARTY-NOTICES.txt"

cd "$(dirname "$0")/.."

fail() {
    echo "notices.sh: $*" >&2
    exit 1
}

version="$(sed -n 's/^ *toolchain: "\(.*\)"$/\1/p' workspace.blood)"
toolchain="$HOME/.blood/toolchains/v$version"
[ -f "$toolchain/THIRD-PARTY-NOTICES.md" ] || fail "the Blood toolchain $version is not installed."

foreign="$(sed -n 's/^ *url: "\(.*\)"$/\1/p' package.lock |
    grep -vx 'https://github.com/anomalyco/blood.git' || true)"
[ -z "$foreign" ] || fail "package.lock has a package with no notice here: $foreign"

line="================================================================================"
section() {
    printf '\n%s\n%s\n%s\n\n' "$line" "$1" "$line"
    cat "$2"
}

notices() {
    echo "OpenCraft contains the works below. scripts/notices.sh makes this file."
    section "Blood $version: standard library and packages (https://github.com/anomalyco/blood)" "$toolchain/LICENSE"
    section "Works in Blood $version" "$toolchain/THIRD-PARTY-NOTICES.md"
    section "Unicode data in Blood $version" "$toolchain/UNICODE-LICENSE.txt"
    section "Lucide icons (https://lucide.dev)" assets/lucide-LICENSE
}

case "${1:-}" in
    "") notices > "$NOTICES" ;;
    --check)
        notices | cmp -s - "$NOTICES" ||
            fail "$NOTICES is not correct. Run scripts/notices.sh and commit the file."
        echo "$NOTICES is correct." ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
