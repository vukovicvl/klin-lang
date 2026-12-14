#!/bin/sh
# tests/run.sh — the Klin test harness.
#
# A test is a .kln file carrying its own expected result in a comment:
#   // expect: N     compiles, runs, and must exit with status N (0..255)
#   // error:  text  klinc exits 1 and its source diagnostic contains `text`
#   // signal: NAME  compiles, runs, and must terminate with that signal
#
# This harness is the contract that keeps the compiler (and any agent working on
# it) honest. Every path that could report a false PASS is closed deliberately;
# the comments say which, because each was a real bug once.
#
# klinc convention: exit 0 on success, nonzero on any error.
# Exit codes are 8 bits, so every `// expect:` value must be 0..255.

set -u

KLINC=./klinc
CASES=tests/cases
TMP=tests/tmp
CHECK_EXIT=$TMP/check_exit
mkdir -p "$TMP"

if [ ! -x "$CHECK_EXIT" ]; then
    echo "missing $CHECK_EXIT; run make test to build the test tools"
    exit 1
fi

pass=0
fail=0

for f in "$CASES"/*.kln; do
    [ -e "$f" ] || continue   # empty dir: no cases, not a crash

    # A second directive is invalid even when both are the same kind.
    if ! directive=$(awk '/^\/\/ (error|expect|signal): / {
        if (seen++) exit 1
        sub(/\r$/, "")
        print
    }' "$f"); then
        echo "FAIL $f: unreadable case or multiple expectation directives"
        fail=$((fail + 1))
        continue
    fi
    want_err= want_val= want_signal=
    case "$directive" in
        '// error: '*) want_err=${directive#'// error: '} ;;
        '// expect: '*) want_val=${directive#'// expect: '} ;;
        '// signal: '*) want_signal=${directive#'// signal: '} ;;
    esac

    if [ -n "$want_err" ]; then
        got=$(timeout 30 "$KLINC" "$f" -o "$TMP/t.s" 2>&1)
        rc=$?
        # Ignore the echoed source and reject crashes and timeouts.
        message=$(printf '%s\n' "$got" | sed -nE '1s/^klinc: .*:[0-9]+:[0-9]+: //p')
        if [ "$rc" -eq 1 ] && printf '%s\n' "$message" | grep -qF -- "$want_err"; then
            pass=$((pass + 1))
        else
            fail=$((fail + 1))
            echo "FAIL $f"
            echo "  expected compile error containing: $want_err"
            echo "  klinc exit: $rc"
            echo "  klinc said: $got"
        fi
        continue
    fi

    # --- value cases: compile, assemble, link, run, check exit code --------
    if [ -z "$want_val" ] && [ -z "$want_signal" ]; then
        fail=$((fail + 1))
        echo "FAIL $f: no expectation directive"
        continue
    fi

    # Validate the directive before running anything, so a bad expect value
    # blames the test file, not the compiler. Only 0..255 can ever match an
    # exit status, and a 20-digit value would overflow the shell's own
    # integer test. Leading zeros are stripped so '0042' compares equal to 42.
    if [ -z "$want_signal" ]; then
    case "$want_val" in
        *[!0-9]*)
            fail=$((fail + 1))
            echo "FAIL $f: // expect: '$want_val' is not a number"
            continue ;;
    esac
    want_val=$(printf '%s' "$want_val" | sed 's/^00*//')
    [ -n "$want_val" ] || want_val=0
    if [ "${#want_val}" -gt 3 ] || [ "$want_val" -gt 255 ]; then
        fail=$((fail + 1))
        echo "FAIL $f: // expect: value out of range — exit codes are 0-255"
        continue
    fi
    else
        want_val="signal:$want_signal"
    fi

    # Delete last case's binary FIRST. Without this, a codegen bug that fails to
    # produce a new binary would leave the previous test's binary in place and
    # silently run THAT — a false PASS. The whole suite once reported green on
    # broken output this way.
    rm -f "$TMP/t.s" "$TMP/t.o" "$TMP/t"

    if ! timeout 30 "$KLINC" "$f" -o "$TMP/t.s" 2>"$TMP/err"; then
        fail=$((fail + 1)); echo "FAIL $f (klinc)"; sed 's/^/  /' "$TMP/err"; continue
    fi
    if ! as "$TMP/t.s" -o "$TMP/t.o" 2>"$TMP/err"; then
        fail=$((fail + 1)); echo "FAIL $f (as)"; sed 's/^/  /' "$TMP/err"; continue
    fi
    if grep -q '^# link: libc$' "$TMP/t.s"; then
        linker=${CC:-cc}
    else
        linker=ld
    fi
    if ! $linker "$TMP/t.o" -o "$TMP/t" 2>"$TMP/err"; then
        fail=$((fail + 1)); echo "FAIL $f (ld)"; sed 's/^/  /' "$TMP/err"; continue
    fi

    # Preserve the distinction between exit 136 and SIGFPE (shell status 136).
    if "$CHECK_EXIT" "$want_val" "$TMP/t" 2>"$TMP/err"; then
        pass=$((pass + 1))
    else
        fail=$((fail + 1))
        echo "FAIL $f (execution)"
        sed 's/^/  /' "$TMP/err"
    fi
done

echo "$pass passed, $fail failed"

# A suite that ran nothing must not report success — green on an empty
# tests/cases/ would be the quietest false PASS of all.
if [ $((pass + fail)) -eq 0 ]; then
    echo "no test cases found in $CASES"
    exit 1
fi
[ "$fail" -eq 0 ]
