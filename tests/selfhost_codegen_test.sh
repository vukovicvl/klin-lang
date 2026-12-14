#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-codegen.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic src/*.c -o "$work/oracle"
./klinc --lib -I . selfhost/main.kln -o "$work/compiler.s"
"${CC:-cc}" selfhost/entry.c "$work/compiler.s" -o "$work/compiler"
count=0
check() {
    if timeout 30 "$work/oracle" "$@" > "$work/expected" 2> "$work/expected.error"; then expected_status=0
    else expected_status=$?; fi
    if timeout 30 "$work/compiler" "$@" > "$work/actual" 2> "$work/actual.error"; then actual_status=0
    else actual_status=$?; fi
    if [ "$expected_status" -gt 1 ] || [ "$expected_status" -ne "$actual_status" ]; then
        echo "self-host codegen status mismatch: $* ($expected_status / $actual_status)"
        cat "$work/actual.error"
        exit 1
    fi
    if ! diff -u "$work/expected" "$work/actual" > "$work/difference"; then
        head -n 80 "$work/difference"
        echo "assembly mismatch: $*"
        exit 1
    fi
    if ! diff -u "$work/expected.error" "$work/actual.error" > "$work/difference"; then
        head -n 80 "$work/difference"
        echo "compiler diagnostic mismatch: $*"
        exit 1
    fi
    count=$((count+1))
}
for source in tests/cases/*.kln; do
    check "$source"
    check -release "$source"
done
check -I . tools/klin_stats.kln
check -release -I . tools/klin_stats.kln
check -I . examples/modules/main.kln
check --lib -I . selfhost/main.kln
check -release --lib -I . selfhost/main.kln

# Exercise both recursive parsing and chains that become deep only in codegen.
for shape in group sum calls block type scan condition; do
    awk -v shape="$shape" 'BEGIN {
        print "fn id(x: i32) -> i32 { return x }"
        print "fn main() -> i32 {"
        if (shape == "type") printf "value: "
        else if (shape == "condition") printf "if @debug "
        else if (shape != "block") printf "return "
        if (shape == "scan") printf "[]"
        for (i = 0; i < 2048; ++i) {
            if (shape == "group") printf "("
            if (shape == "sum") printf "1+"
            if (shape == "calls") printf "id("
            if (shape == "block") print "if true {"
            if (shape == "type" || shape == "scan") printf "*"
            if (shape == "condition") printf " and true"
        }
        if (shape == "type" || shape == "scan") print "i32"
        else if (shape == "condition") print "{}"
        else if (shape != "block") printf "1"
        for (i = 0; i < 2048; ++i) {
            if (shape == "group" || shape == "calls") printf ")"
            if (shape == "block") print "}"
        }
        print "\nreturn 0\n}"
    }' > "$work/deep.kln"
    check "$work/deep.kln"
    test "$actual_status" -eq 1
    grep -qF 'compiler nesting limit exceeded' "$work/actual.error"
    test ! -s "$work/actual"
done
awk 'BEGIN {
    print "fn main() -> i32 {"
    for (i = 0; i < 2048; ++i) print "_ = 1"
    print "return 42\n}"
}' > "$work/wide.kln"
check "$work/wide.kln"
test "$actual_status" -eq 0

printf '// invalid\nunknown\n' > "$work/invalid.kln"
printf 'preserved output\n' > "$work/output.s"
if "$work/compiler" "$work/invalid.kln" -o "$work/output.s" > "$work/unused" 2> "$work/error"; then
    echo "self-host compiler accepted invalid source"
    exit 1
fi
printf 'preserved output\n' > "$work/preserved"
cmp "$work/preserved" "$work/output.s"
if "$work/compiler" examples/fib.kln -o /dev/full > "$work/unused" 2> "$work/error"; then
    echo "self-host compiler accepted an output write failure"
    exit 1
fi
grep -qF 'error writing output' "$work/error"
if "$work/compiler" examples/fib.kln > /dev/full 2> "$work/error"; then
    echo "self-host compiler accepted a stdout write failure"
    exit 1
fi
grep -qF 'error writing output' "$work/error"
cat > "$work/close.c" <<'EOF'
#include <stdio.h>

static FILE *output;
FILE *__real_fopen(const char *path, const char *mode);
int __real_fclose(FILE *file);

FILE *__wrap_fopen(const char *path, const char *mode) {
    FILE *file = __real_fopen(path, mode);
    if (mode[0] == 'w') output = file;
    return file;
}

int __wrap_fclose(FILE *file) {
    int fail = file == output;
    int status = __real_fclose(file);
    return fail ? EOF : status;
}
EOF
for engine in c native; do
    if [ "$engine" = c ]; then set -- src/*.c
    else set -- selfhost/entry.c "$work/compiler.s"; fi
    "${CC:-cc}" "$@" "$work/close.c" -Wl,--wrap=fopen,--wrap=fclose -o "$work/close"
    status=0
    "$work/close" examples/fib.kln -o "$work/output.s" 2> "$work/error" || status=$?
    test "$status" -eq 1
    grep -Fxq 'klinc: error writing output' "$work/error"
done
echo "all self-host codegen checks passed ($count exact C assembly/diagnostic comparisons, output preservation/errors)"
