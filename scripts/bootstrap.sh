#!/bin/sh
set -eu
repo=$(pwd)
output="$repo/tests/tmp/bootstrap"
mkdir -p "$output"
for mode in debug release; do
    if [ "$mode" = release ]; then flag=-release; else flag=; fi
    ./klinc $flag --lib -I . selfhost/main.kln -o "$output/$mode-stage1.s"
    "${CC:-cc}" selfhost/entry.c "$output/$mode-stage1.s" -o "$output/$mode-stage1"
    "$output/$mode-stage1" $flag --lib -I . selfhost/main.kln -o "$output/$mode-stage2.s"
    cmp "$output/$mode-stage1.s" "$output/$mode-stage2.s"
    "${CC:-cc}" selfhost/entry.c "$output/$mode-stage2.s" -o "$output/$mode-stage2"
    "$output/$mode-stage2" $flag --lib -I . selfhost/main.kln -o "$output/$mode-stage3.s"
    cmp "$output/$mode-stage2.s" "$output/$mode-stage3.s"
    echo "$mode bootstrap passed (C -> stage1 -> stage2 -> stage3, identical assembly)"
done

suite=$(mktemp -d "${TMPDIR:-/tmp}/klin-bootstrap-suite.XXXXXX")
trap 'rm -rf "$suite"' EXIT
trap 'exit 1' HUP INT TERM
for directory in src std tools selfhost examples docs README.md; do ln -s "$repo/$directory" "$suite/$directory"; done
ln -s "$repo/Makefile" "$suite/Makefile"
ln -s "$output/debug-stage2" "$suite/klinc"
mkdir -p "$suite/tests/tmp"
ln -s "$repo/tests/cases" "$suite/tests/cases"
for file in "$repo"/tests/*.sh "$repo"/tests/*.c; do ln -s "$file" "$suite/tests/$(basename "$file")"; done
ln -s "$repo/tests/tmp/check_exit" "$suite/tests/tmp/check_exit"
(
    cd "$suite"
    "${MAKE:-make}" -o klinc test
) > "$output/stage2-tests.log" 2>&1 || {
    tail -n 80 "$output/stage2-tests.log"
    exit 1
}
tail -n 25 "$output/stage2-tests.log"
echo "self-host stage2 passed the complete isolated test suite"
