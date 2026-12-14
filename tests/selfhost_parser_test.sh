#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-parser.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
unset KLIN_SELFHOST_PARSER_MODE
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic tests/selfhost_ast_oracle.c src/arena.c -o "$work/oracle"
./klinc -I . selfhost/parser_probe.kln -o "$work/probe.s"
"${CC:-cc}" "$work/probe.s" -o "$work/probe"
normalize() {
    sed -E '1s@^klinc: .*:([0-9]+):([0-9]+): @klinc: <source>:\1:\2: @' "$1"
}
check() {
    source=$1
    if timeout 10 "$work/oracle" "$source" > "$work/expected" 2> "$work/expected.error"; then expected_status=0
    else expected_status=$?; fi
    if timeout 10 "$work/probe" < "$source" > "$work/actual" 2> "$work/actual.error"; then actual_status=0
    else actual_status=$?; fi
    if [ "$expected_status" -gt 1 ] || [ "$expected_status" -ne "$actual_status" ]; then
        echo "parser status mismatch: $source ($expected_status / $actual_status)"
        cat "$work/actual.error"
        exit 1
    fi
    if [ "$expected_status" -eq 0 ]; then
        diff -u "$work/expected" "$work/actual" || { echo "AST mismatch: $source"; exit 1; }
    else
        normalize "$work/expected.error" > "$work/expected.normal"
        normalize "$work/actual.error" > "$work/actual.normal"
        diff -u "$work/expected.normal" "$work/actual.normal" || { echo "parser diagnostic mismatch: $source"; exit 1; }
    fi
}
find -H tests/cases examples std tools selfhost -type f -name '*.kln' -print | sort > "$work/sources"
count=0
for mode in debug release library; do
    KLIN_SELFHOST_PARSER_MODE=$mode
    export KLIN_SELFHOST_PARSER_MODE
    while IFS= read -r source; do
        check "$source"
        count=$((count+1))
    done < "$work/sources"
done
test "$count" -gt 0
echo "all self-host parser checks passed ($count AST/diagnostic comparisons in debug, release and library modes)"
