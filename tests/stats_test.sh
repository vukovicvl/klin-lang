#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-stats.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

for mode in debug release; do
    if [ "$mode" = release ]; then flag=-release; else flag=; fi
    ./klinc $flag -I . tools/klin_stats.kln -o "$work/stats.s"
    "${CC:-cc}" "$work/stats.s" -o "$work/stats"
    printf 'Klin jezik\nradi lokalno\n' > "$work/input"
    printf 'bytes: 24\nlines: 2\nwords: 4\n' > "$work/expected"
    tests/tmp/check_exit 0 "$work/stats" < "$work/input" > "$work/output"
    cmp "$work/expected" "$work/output"
    printf 'bytes: 0\nlines: 0\nwords: 0\n' > "$work/expected"
    tests/tmp/check_exit 0 "$work/stats" < /dev/null > "$work/output"
    cmp "$work/expected" "$work/output"
    printf 'a\000b\n' > "$work/input"
    printf 'bytes: 4\nlines: 1\nwords: 1\n' > "$work/expected"
    tests/tmp/check_exit 0 "$work/stats" < "$work/input" > "$work/output"
    cmp "$work/expected" "$work/output"
    tests/tmp/check_exit 1 "$work/stats" <&- > "$work/output" 2> "$work/error"
    test ! -s "$work/output"
    printf 'klin-stats: input/output failed\n' > "$work/expected"
    cmp "$work/expected" "$work/error"
    tests/tmp/check_exit 1 "$work/stats" < /dev/null > /dev/full 2> "$work/error"
    cmp "$work/expected" "$work/error"
done
echo "all klin-stats checks passed (real stdlib CLI, empty/binary input, descriptor errors)"
