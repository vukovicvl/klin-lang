#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-modules.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$work/geo" "$work/common" "$work/extra/shared" "$work/app" "$work/lib" "$work/std"
check_program() {
    source=$1
    expected=$2
    shift 2
    for mode in debug release; do
        flags=
        if [ "$mode" = release ]; then flags=-release; fi
        ./klinc $flags "$@" "$source" -o "$work/program.s"
        as "$work/program.s" -o "$work/program.o"
        ld "$work/program.o" -o "$work/program"
        tests/tmp/check_exit "$expected" "$work/program"
    done
}
check_error() {
    expected=$1
    source=$2
    shift 2
    if ./klinc "$@" "$source" -o "$work/error.s" 2> "$work/error"; then
        echo "FAIL modules: accepted $expected"
        exit 1
    fi
    if ! grep -qF "$expected" "$work/error"; then
        cat "$work/error"
        echo "FAIL modules: expected $expected"
        exit 1
    fi
}
check_program examples/modules/main.kln 7
cat > "$work/geo/point.kln" <<'EOF'
module geo.point
pub struct Point { x: i32 }
struct Hidden { x: i32 }
fn secret() -> i32 { return 7 }
pub fn value(point: Point) -> i32 { return point.x + 4 }
pub fn wrapper() -> i32 { return secret() }
fn main() -> i32 { return 200 }
EOF
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
fn value() -> i32 { return 99 }
fn main() -> i32 { return point.value(point.Point{x: 3}) }
EOF
check_program "$work/main.kln" 7
cat > "$work/main.kln" <<'EOF'
module main
fn main() -> i32 { return point.wrapper() }
import geo.point
EOF
check_program "$work/main.kln" 7
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
fn main() -> i32 { return point.secret() }
EOF
check_error "private function 'secret'" "$work/main.kln"
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
fn main() -> i32 { value := point.Hidden{x: 7}
    return value.x
}
EOF
check_error "private type 'Hidden'" "$work/main.kln"
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
fn main() -> i32 { return point.missing() }
EOF
check_error "unknown function 'missing'" "$work/main.kln"
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
fn main() -> i32 { point := 7
    return point
}
EOF
check_error 'reserved module alias' "$work/main.kln"
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
import another.point
fn main() -> i32 { return 0 }
EOF
check_error "duplicate import name 'point'" "$work/main.kln"
cat > "$work/main.kln" <<'EOF'
module main
import nonexistent.module_fixture
fn main() -> i32 { return 0 }
EOF
check_error "cannot find module 'nonexistent.module_fixture'" "$work/main.kln"
cat > "$work/main.kln" <<'EOF'
module main
import alpha
fn main() -> i32 { return 0 }
EOF
printf 'module alpha\nimport beta\npub fn value() -> i32 { return 1 }\n' > "$work/alpha.kln"
printf 'module beta\nimport alpha\npub fn value() -> i32 { return 2 }\n' > "$work/beta.kln"
check_error 'import cycle' "$work/main.kln"
printf 'module wrong\npub fn value() -> i32 { return 7 }\n' > "$work/alpha.kln"
check_error 'module declaration does not match import' "$work/main.kln"
printf 'pub fn value() -> i32 { return 7 }\n' > "$work/alpha.kln"
check_error 'imported file requires a module declaration' "$work/main.kln"

cat > "$work/common/data.kln" <<'EOF'
module common.data
pub struct Item { value: i32 }
EOF
cat > "$work/left.kln" <<'EOF'
module left
import common.data
pub fn make() -> data.Item { return data.Item{value: 7} }
EOF
cat > "$work/right.kln" <<'EOF'
module right
import common.data
pub fn take(value: data.Item) -> i32 { return value.value }
EOF
cat > "$work/main.kln" <<'EOF'
module main
import left
import right
fn main() -> i32 { return right.take(left.make()) }
EOF
check_program "$work/main.kln" 7
cat > "$work/right.kln" <<'EOF'
module right
pub struct Item { value: i32 }
pub fn take(value: Item) -> i32 { return value.value }
EOF
check_error 'argument type mismatch' "$work/main.kln"

printf 'module shared.point\npub fn value() -> i32 { return 7 }\n' > "$work/extra/shared/point.kln"
printf 'module main\nimport shared.point\nfn main() -> i32 { return point.value() }\n' > "$work/main.kln"
check_program "$work/main.kln" 7 -I "$work/extra"
printf 'module lib.helper\npub fn value() -> i32 { return 7 }\n' > "$work/lib/helper.kln"
printf 'module app.main\nimport lib.helper\nfn main() -> i32 { return helper.value() }\n' > "$work/app/main.kln"
check_program "$work/app/main.kln" 7
cat > "$work/std/str.kln" <<'EOF'
module std.str
pub fn length(text: str) -> u64 { return text.len }
EOF
cat > "$work/main.kln" <<'EOF'
module main
import std.str
fn main() -> i32 { text: str = "Klin"
    return i32(str.length(text)) + 3
}
EOF
check_program "$work/main.kln" 7

cat > "$work/geo/point.kln" <<'EOF'
module geo.point
pub struct Point { x: i32 }
pub union Failure { Missing: void }
pub fn find() -> Point!Failure { return ok(Point{x: 7}) }
EOF
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
fn main() -> i32 {
    result: point.Point!point.Failure = point.find()
    switch result {
        ok value => return value.x
        Missing => return 1
    }
}
EOF
check_program "$work/main.kln" 7
cat > "$work/main.kln" <<'EOF'
module main
import geo.point
fn main() -> i32 {
    result := point.Point!point.Failure(point.Failure.Missing{})
    switch result {
        ok value => return value.x
        Missing => return 7
    }
}
EOF
check_program "$work/main.kln" 7
cat > "$work/geo/point.kln" <<'EOF'
module geo.point
pub fn value() -> i32 { return missing_in_import }
EOF
printf 'module main\nimport geo.point\nfn main() -> i32 { return point.value() }\n' > "$work/main.kln"
check_error "undeclared variable 'missing_in_import'" "$work/main.kln"
grep -qF "$work/geo/point.kln:2:" "$work/error"
grep -qF 'pub fn value() -> i32 { return missing_in_import }' "$work/error"

awk 'BEGIN {print "module geo.point";for(i=0;i<5000;i++) print "";print "pub fn value() -> i32 { return 7 }"}' > "$work/geo/point.kln"
awk 'BEGIN {print "module main\nimport geo.point";for(i=0;i<5000;i++) print "";print "fn main() -> i32 { return point.value() }"}' > "$work/main.kln"
check_program "$work/main.kln" 7
cat > "$work/api.kln" <<'EOF'
module api
import geo.point
export fn klin_module_value() -> i32 { return point.value() }
EOF
./klinc --lib "$work/api.kln" -o "$work/api.s"
printf 'extern int klin_module_value(void);\nint main(void) { return klin_module_value()==7 ? 0 : 1; }\n' > "$work/caller.c"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" "$work/api.s" -o "$work/caller"
tests/tmp/check_exit 0 "$work/caller"
cat > "$work/config.kln" <<'EOF'
module config
if @debug {
    fn main() -> i32 { return 7 }
} else {
    fn main() -> i32 { return 9 }
}
EOF
./klinc "$work/config.kln" -o "$work/debug.s"
as "$work/debug.s" -o "$work/debug.o"
ld "$work/debug.o" -o "$work/debug"
tests/tmp/check_exit 7 "$work/debug"
./klinc -release "$work/config.kln" -o "$work/release.s"
as "$work/release.s" -o "$work/release.o"
ld "$work/release.o" -o "$work/release"
tests/tmp/check_exit 9 "$work/release"
printf 'module geo.point\nfn main() -> i32 { return 7 }\n' > "$work/geo/point.kln"
printf 'module main\nimport geo.point\nfn helper() { }\n' > "$work/main.kln"
check_error 'missing main function' "$work/main.kln"
printf 'module alpha\nexport fn collision() -> i32 { return 1 }\n' > "$work/alpha.kln"
printf 'module beta\nexport fn collision() -> i32 { return 2 }\n' > "$work/beta.kln"
printf 'module main\nimport alpha\nimport beta\nfn main() -> i32 { return 0 }\n' > "$work/main.kln"
check_error 'duplicate exported symbol' "$work/main.kln"
printf 'module geo.point\n}\npub fn value() -> i32 { return 7 }\n' > "$work/geo/point.kln"
printf 'module main\nimport geo.point\nfn main() -> i32 { return point.value()\n' > "$work/main.kln"
check_error "expected '}'" "$work/main.kln"
echo 'all module checks passed (paths, privacy, shared imports, cycles, nominal types, diagnostics, C library)'
