#!/bin/sh
# Exercise the real runner in a disposable suite, preserving language cases.
set -eu

root=$(pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-harness.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$work/tests/cases" "$work/tests/tmp"
ln -s "$root/klinc" "$work/klinc"
cp tests/run.sh "$work/tests/run.sh"
cp tests/tmp/check_exit "$work/tests/tmp/check_exit"

check_suite() {
    expected_status=$1
    expected_summary=$2
    expected_diagnostic=$3
    status=0
    output=$(cd "$work" && sh tests/run.sh 2>&1) || status=$?
    if [ "$status" -ne "$expected_status" ] ||
       ! printf '%s\n' "$output" | grep -qF -- "$expected_summary" ||
       ! printf '%s\n' "$output" | grep -qF -- "$expected_diagnostic"; then
        printf 'FAIL harness regression: status %s\n%s\n' "$status" "$output"
        exit 1
    fi
}

for value in 0 127 136 255; do
    printf '// expect: %s\n%s\n' "$value" "$value" > "$work/tests/cases/exit_$value.kln"
done
check_suite 0 '4 passed, 0 failed' '4 passed'

printf '// expect: 136\n1 / 0\n' > "$work/tests/cases/trap.kln"
check_suite 1 '4 passed, 1 failed' 'got signal'
printf '// signal: SIGFPE\n1 / 0\n' > "$work/tests/cases/trap.kln"
check_suite 0 '5 passed, 0 failed' '5 passed'
printf '// signal: SIGFPE\n136\n' > "$work/tests/cases/trap.kln"
check_suite 1 '4 passed, 1 failed' 'got exit 136'
printf '// signal: SIGILL\n1 / 0\n' > "$work/tests/cases/trap.kln"
check_suite 1 '4 passed, 1 failed' 'got signal'
rm "$work/tests/cases/trap.kln"

printf '// expect: 5\n6\n' > "$work/tests/cases/mismatch.kln"
check_suite 1 '4 passed, 1 failed' 'expected exit 5, got exit 6'
printf '// expect: 5\n// expect: 6\n5\n' > "$work/tests/cases/mismatch.kln"
check_suite 1 '4 passed, 1 failed' 'multiple expectation directives'
printf '// error: only_in_source\nmissing  // only_in_source\n' > "$work/tests/cases/mismatch.kln"
check_suite 1 '4 passed, 1 failed' 'undeclared variable'

# A failed compiler must not pass just because it printed the right words.
rm "$work/klinc" "$work/tests/cases"/exit_*.kln
cat > "$work/klinc" <<'EOF'
#!/bin/sh
echo "klinc: $1:2:1: only_in_source" >&2
exit 2
EOF
chmod +x "$work/klinc"
check_suite 1 '0 passed, 1 failed' 'klinc exit: 2'

# A failed exec must never be confused with a program that really exits 127.
if tests/tmp/check_exit 127 "$work/missing" > "$work/output" 2>&1; then
    echo 'FAIL harness regression: missing executable passed as exit 127'
    exit 1
fi
grep -qF 'cannot execute' "$work/output"

printf '#!/bin/sh\nprintf "program output\\n"\nexit 136\n' > "$work/output_program"
chmod +x "$work/output_program"
tests/tmp/check_exit 136 "$work/output_program" > "$work/output"
grep -qxF 'program output' "$work/output"

printf '#!/bin/sh\nwhile :; do :; done\n' > "$work/infinite_program"
chmod +x "$work/infinite_program"
if tests/tmp/check_exit 0 "$work/infinite_program" > "$work/output" 2>&1; then
    echo 'FAIL harness regression: infinite program passed'
    exit 1
fi
grep -qF 'execution timed out' "$work/output"

echo 'all harness checks passed (exit codes, signals, exec errors, stdout, timeout)'
