#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-examples.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
root=$(pwd)
# Use a prefix with a space and run outside the source tree. An accidental
# fallback to the checkout's std/ would otherwise hide an incomplete install.
make -s -o klinc install DESTDIR="$work/stage" PREFIX="/Klin SDK"
prefix="$work/stage/Klin SDK"
cp examples/dot_product.kln "$work/"
sed -n '/^```klin$/,/^```$/ { /^```/d; p; }' docs/syntax.md > "$work/main.kln"
sed -n '/^```klin$/,/^```$/ { /^```/d; p; }' README.md > "$work/readme.kln"
cd "$work"
check_output() {
    "$prefix/bin/klinc" $flag -I "$prefix/share/klin" "$1" -o program.s
    "${CC:-cc}" program.s -o program
    "$root/tests/tmp/check_exit" 0 ./program > actual
    printf '%s\n' "$2" > expected
    cmp expected actual
}
for flag in '' -release; do
    check_output main.kln 'largest area: 12'
    check_output dot_product.kln '3.5'
    check_output readme.kln 'Klin'
done
echo 'all example checks passed (staged installation, README, syntax reference, dot product)'
