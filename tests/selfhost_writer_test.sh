#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-writer.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
unset KLIN_WRITER_CASE
cat > "$work/check.kln" <<'EOF'
import selfhost.model
import selfhost.types
import selfhost.writer
import std.arena
import std.io
extern "c" fn getenv(name: *u8) -> ?*u8
fn main() -> i32 {
    a := arena.Arena{}
    defer arena.release(&a)
    c := model.Context{}
    types.init(&c,&a)
    buffer := writer.Buffer{}
    if mode := getenv("KLIN_WRITER_CASE\0".ptr) {
        if mode.* == 109 { writer.emit(&c,&buffer,"{}",[writer.Arg.Text{value:"x"},writer.Arg.Text{value:"y"}][..]) }
        if mode.* == 102 { writer.emit(&c,&buffer,"{}{}",[writer.Arg.Text{value:"x"}][..]) }
    }
    writer.append(&c,&buffer,"")
    if writer.result(&buffer).len != 0 { return 2 }
    writer.append(&c,&buffer,"a\0b\n")
    writer.emit(&c,&buffer,"{} {} {}\n",[writer.Arg.Signed{value:-9223372036854775808i64},writer.Arg.Unsigned{value:18446744073709551615u64},writer.Arg.Text{value:"Klin"}][..])
    writer.unsigned(&c,&buffer,"    mov ${}, %rax\n",18446744073709551615u64)
    writer.text_integer_text(&c,&buffer,"    {} {}(%rbp), %{}\n","mov",-16,"rax")
    for index in 0..1025 { writer.integer(&c,&buffer,"row {} %rax {x}\n",index) }
    io.print(writer.result(&buffer)) else return 1
    return 0
}
EOF
cat > "$work/expected.c" <<'EOF'
#include <stdio.h>
int main(void) {
    fwrite("a\0b\n",1,4,stdout);
    puts("-9223372036854775808 18446744073709551615 Klin");
    puts("    mov $18446744073709551615, %rax");
    puts("    mov -16(%rbp), %rax");
    for(int i=0;i<1025;i++) printf("row %d %%rax {x}\n",i);
    return 0;
}
EOF
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic "$work/expected.c" -o "$work/expected"
"$work/expected" > "$work/expected.output"
for mode in debug release; do
    if [ "$mode" = release ]; then flag=-release; else flag=; fi
    ./klinc $flag -I . "$work/check.kln" -o "$work/check.s"
    "${CC:-cc}" "$work/check.s" -o "$work/check"
    tests/tmp/check_exit 0 "$work/check" > "$work/output"
    cmp "$work/expected.output" "$work/output"
    for invalid in many few; do
        KLIN_WRITER_CASE=$invalid tests/tmp/check_exit 1 "$work/check" > "$work/output" 2> "$work/error"
        printf 'klinc: internal output argument mismatch\n' > "$work/expected.error"
        cmp "$work/expected.error" "$work/error"
        test ! -s "$work/output"
    done
done
echo "all self-host writer checks passed (typed formatting, exact bytes, growth, argument mismatches)"
