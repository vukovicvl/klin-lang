#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-declaration.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
repo=$(pwd)
cat > "$work/oracle.c" <<EOF
#define main original_compiler_main
#include "$repo/src/main.c"
#undef main
static void dump_name(Token *name) {
    if(name) printf("%.*s",name->span.len,name->text);
    putchar(',');
}
static void dump_types(void) {
    for(int i=0;i<ntypes;i++) {
        TypeInfo *info=&types[i];
        printf("T:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,",i,info->kind,
               info->size,info->alignment,info->zeroable,info->signed_integer,
               info->state,info->element,info->length,info->variant_count,
               info->payload_offset,info->tag_type,info->optional,info->error_type,
               info->public,info->body_start);
        dump_name(info->name); putchar('\n');
        for(Field *f=info->fields;f;f=f->next) {
            printf("F:"); dump_name(f->name); printf("%d,%d,\n",f->type,f->offset);
        }
        for(Variant *v=info->variants;v;v=v->next) {
            printf("V:"); dump_name(v->name); printf("%d,%d,\n",v->type,v->tag);
        }
    }
}
static void dump_functions(void) {
    for(Function *f=functions;f;f=f->next) {
        printf("FN:"); dump_name(f->name);
        printf("%d,%d,%d,%d,%d,%d,%d,%d,\n",f->result,f->parameter_count,f->body_start,
               f->identifier,f->external,f->exported,f->public,f->stack_bytes);
        for(Parameter *p=f->parameters;p;p=p->next) {
            dump_name(p->name);
            printf("%d,%d,%d,%d,%d,\n",p->type,p->register_index,p->registers[0],p->registers[1],p->stack_offset);
        }
    }
}
int main(int argc,char **argv) {
    if(argc!=2) return 2;
    ast_arena=arena_new(1<<20);
    src_file=argv[1];
    src=read_file(ast_arena,src_file);
    lex();
    collect_types();
    collect_functions();
    for(Function *f=functions;f;f=f->next) assign_parameter_locations(f);
    dump_types();
    dump_functions();
    arena_free(ast_arena);
    return 0;
}
EOF
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/oracle.c" src/arena.c -o "$work/oracle"
./klinc -I . selfhost/decl_probe.kln -o "$work/probe.s"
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
        echo "declaration status mismatch: $source ($expected_status / $actual_status)"
        cat "$work/actual.error"
        exit 1
    fi
    if [ "$expected_status" -eq 0 ]; then
        diff -u "$work/expected" "$work/actual" || { echo "declaration mismatch: $source"; exit 1; }
    else
        normalize "$work/expected.error" > "$work/expected.normal"
        normalize "$work/actual.error" > "$work/actual.normal"
        diff -u "$work/expected.normal" "$work/actual.normal" || { echo "declaration diagnostic mismatch: $source"; exit 1; }
    fi
}
find -H tests/cases examples std tools selfhost -type f -name '*.kln' -print | sort > "$work/sources"
count=0
while IFS= read -r source; do
    check "$source"
    count=$((count+1))
done < "$work/sources"
test "$count" -gt 0
for variants in 255 256 260; do
    awk -v count="$variants" 'BEGIN {
        print "union Many {"
        for(i=0;i<count;i++) printf("    V%d: void\n",i)
        print "}"
        print "fn result() -> void!Many { return ok() }"
    }' > "$work/tags.kln"
    check "$work/tags.kln"
done
echo "all self-host declaration checks passed ($count sources, forward types, signatures, tag widening)"
