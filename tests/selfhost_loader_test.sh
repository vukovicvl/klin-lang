#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-loader.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
unset KLIN_SELFHOST_PARSER_MODE
"${CC:-cc}" -DPROBE_LOADER -std=c11 -O2 -Wall -Wextra -Werror -pedantic \
    tests/selfhost_ast_oracle.c src/arena.c -o "$work/oracle"
./klinc --lib -I . selfhost/loader_probe.kln -o "$work/probe.s"
cat > "$work/main.c" <<'EOF'
extern int klin_probe(int argc,char **argv);
int main(int argc,char **argv) { return klin_probe(argc,argv); }
EOF
"${CC:-cc}" "$work/main.c" "$work/probe.s" -o "$work/probe"
count=0
check() {
    if timeout 30 "$work/oracle" "$@" > "$work/expected" 2> "$work/expected.error"; then expected_status=0
    else expected_status=$?; fi
    if timeout 30 "$work/probe" "$@" > "$work/actual" 2> "$work/actual.error"; then actual_status=0
    else actual_status=$?; fi
    if [ "$expected_status" -gt 1 ] || [ "$expected_status" -ne "$actual_status" ]; then
        echo "loader status mismatch: $* ($expected_status / $actual_status)"
        cat "$work/actual.error"
        exit 1
    fi
    if ! diff -u "$work/expected" "$work/actual" > "$work/difference"; then
        head -n 80 "$work/difference"
        echo "loader AST mismatch: $*"
        exit 1
    fi
    if ! diff -u "$work/expected.error" "$work/actual.error" > "$work/difference"; then
        head -n 80 "$work/difference"
        echo "loader diagnostic mismatch: $*"
        exit 1
    fi
    count=$((count+1))
}
for source in tests/cases/*.kln; do check "$source"; done
check -I . examples/modules/main.kln
check -I . tools/klin_stats.kln
check --lib -I . std/arena.kln
check --lib -I . selfhost/loader_probe.kln

mkdir -p "$work/geo" "$work/helper" "$work/common" "$work/data"
cat > "$work/geo/point.kln" <<'EOF'
module geo.point
pub struct Point { x: f32, y: f32 }
pub fn make() -> Point { return Point{x:1.25,y:2.5} }
EOF
cat > "$work/common/errors.kln" <<'EOF'
module common.errors
pub union Error { Bad: { code:i32 } }
EOF
cat > "$work/helper/use.kln" <<'EOF'
module helper.use
import geo.point
import common.errors
pub fn get() -> point.Point!errors.Error { return ok(point.make()) }
EOF
cat > "$work/main.kln" <<'EOF'
module app.main
import helper.use
import geo.point
import common.errors
fn main() -> i32 { p := use.get() else return 1
    return i32(p.x+p.y)
}
EOF
check "$work/main.kln"
check -release "$work/main.kln"
check --lib "$work/main.kln"
cat > "$work/data/hidden.kln" <<'EOF'
module data.hidden
fn secret() -> i32 { return 7 }
EOF
cat > "$work/private.kln" <<'EOF'
import data.hidden
fn main() -> i32 { return hidden.secret() }
EOF
check "$work/private.kln"
cat > "$work/data/plain.kln" <<'EOF'
pub fn value() -> i32 { return 7 }
EOF
cat > "$work/plain.kln" <<'EOF'
import data.plain
fn main() -> i32 { return plain.value() }
EOF
check "$work/plain.kln"
cat > "$work/data/wrong.kln" <<'EOF'
module data.other
pub fn value() -> i32 { return 7 }
EOF
cat > "$work/wrong.kln" <<'EOF'
import data.wrong
fn main() -> i32 { return wrong.value() }
EOF
check "$work/wrong.kln"
cat > "$work/data/a.kln" <<'EOF'
module data.a
import data.b
EOF
cat > "$work/data/b.kln" <<'EOF'
module data.b
import data.a
EOF
cat > "$work/cycle.kln" <<'EOF'
import data.a
fn main() -> i32 { return 0 }
EOF
check "$work/cycle.kln"
cat > "$work/data/good.kln" <<'EOF'
module data.good
pub fn value() -> i32 { return 7 }
EOF
cat > "$work/config.kln" <<'EOF'
if @debug { import data.good
} else { if @os != .linux { import missing.module
} }
if @debug { fn main() -> i32 { return good.value() }
} else { fn main() -> i32 { return 2 }
}
EOF
check "$work/config.kln"
check -release "$work/config.kln"
cat > "$work/data/unbalanced.kln" <<'EOF'
module data.unbalanced
pub fn value() -> i32 { return 7
EOF
cat > "$work/unbalanced.kln" <<'EOF'
import data.unbalanced
fn main() -> i32 { return 0 }
EOF
check "$work/unbalanced.kln"
awk 'BEGIN {
    print "module data.large"
    for(i=0;i<1200;i++) printf("fn generated_%d() -> i32 { return %d }\n",i,i)
    print "pub fn value() -> i32 { return 7 }"
}' > "$work/data/large.kln"
cat > "$work/large.kln" <<'EOF'
import data.large
fn main() -> i32 { return large.value() }
EOF
check "$work/large.kln"
check
check -o
check -I
check "$work/main.kln" "$work/other.kln"
check "$work/missing.kln"
printf '1\0002\n' > "$work/nul.kln"
check "$work/nul.kln"
# A sparse file exercises the one-based EOF coordinate without reading 2 GiB.
for size in 2147483647 2147483648; do
    truncate -s "$size" "$work/large-source.kln"
    (ulimit -v 131072 && check "$work/large-source.kln")
    grep -Fxq "klinc: source too large: $work/large-source.kln" "$work/actual.error"
    count=$((count+1))
done
echo "all self-host loader checks passed ($count projects/CLI cases, module graph, privacy, config, imported spans)"
