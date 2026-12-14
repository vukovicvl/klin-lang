#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-lexer.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
repo=$(pwd)

cat > "$work/oracle.c" <<EOF
#define main original_compiler_main
#include "$repo/src/main.c"
#undef main
int main(int argc, char **argv) {
    if(argc!=2) return 2;
    ast_arena=arena_new(1<<20);
    src_file=argv[1];
    src=read_file(ast_arena,src_file);
    lex();
    for(int i=0;i<ntokens;i++) {
        Token *token=&tokens[i];
        printf("%d,%" PRIu64 ",%d,%d,%ld,%d,%d,%d,",token->kind,token->number,
               token->literal_type,token->suffixed,token->val,
               token->span.line,token->span.col,token->span.len);
        if(token->text) {
            int length=token->kind==TK_STRING?(int)token->val:token->span.len;
            for(int j=0;j<length;j++) printf("%02x",(unsigned char)token->text[j]);
        }
        putchar('\n');
    }
    arena_free(ast_arena);
    return 0;
}
EOF
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/oracle.c" src/arena.c -o "$work/oracle"
./klinc -I . selfhost/lexer_probe.kln -o "$work/probe.s"
"${CC:-cc}" "$work/probe.s" -o "$work/probe"

normalize() {
    sed -E '1s@^klinc: .*:([0-9]+):([0-9]+): @klinc: <source>:\1:\2: @
        1s@^klinc: .* contains a NUL byte@klinc: <source> contains a NUL byte@' "$1"
}

check() {
    source=$1
    if timeout 10 "$work/oracle" "$source" > "$work/expected" 2> "$work/expected.error"; then expected_status=0
    else expected_status=$?; fi
    if timeout 10 "$work/probe" < "$source" > "$work/actual" 2> "$work/actual.error"; then actual_status=0
    else actual_status=$?; fi
    if [ "$expected_status" -gt 1 ] || [ "$expected_status" -ne "$actual_status" ]; then
        echo "self-host lexer status mismatch: $source ($expected_status / $actual_status)"
        cat "$work/actual.error"
        exit 1
    fi
    if [ "$expected_status" -eq 0 ]; then
        cmp "$work/expected" "$work/actual" || { echo "token mismatch: $source"; exit 1; }
    else
        normalize "$work/expected.error" > "$work/expected.normal"
        normalize "$work/actual.error" > "$work/actual.normal"
        diff -u "$work/expected.normal" "$work/actual.normal" || { echo "diagnostic mismatch: $source"; exit 1; }
    fi
}

find -H tests/cases examples std tools selfhost -type f -name '*.kln' -print | sort > "$work/sources"
count=0
while IFS= read -r source; do
    check "$source"
    count=$((count+1))
done < "$work/sources"
test "$count" -gt 0

awk 'BEGIN { for(i=0;i<1400;i++) printf("fn generated_%d() -> i32 { return %d }\n",i,i) }' > "$work/growth.kln"
check "$work/growth.kln"
for literal in 0x 0x_FF 0b102 0o8 1_ 1__2 1e 1e+ 1e_2 1.2_ 1.2e3_ 1.0u32 1f16 1e999 1e39f32; do
    printf '\t%s\n' "$literal" > "$work/number.kln"
    check "$work/number.kln"
done
printf '1\0002\n' > "$work/nul.kln"
check "$work/nul.kln"
echo "all self-host lexer checks passed ($count sources, growth and malformed input compared with C)"
