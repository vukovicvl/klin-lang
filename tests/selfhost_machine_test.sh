#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-machine.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
repo=$(pwd)
cat > "$work/check.kln" <<'EOF'
import selfhost.model
import selfhost.types
import selfhost.kinds
import selfhost.machine
import selfhost.writer
import std.arena
import std.io
fn main() -> i32 {
    a := arena.Arena{}
    defer arena.release(&a)
    c := model.Context{}
    types.init(&c,&a)
    buffer := writer.Buffer{}
    span := model.Span{}
    array := types.array(&c,kinds.TY_I32(),2,span)
    _ = types.pointer(&c,kinds.TY_I32(),span)
    _ = types.slice(&c,kinds.TY_I32(),span)
    _ = types.optional_type(&c,kinds.TY_F64(),span)
    for mode in 0..2 {
        c.release_mode = mode != 0
        writer.integer(&c,&buffer,"# mode {}\n",mode)
        for type in 0..c.type_count {
            machine.normalize(&c,&buffer,type)
            machine.load(&c,&buffer,type)
            machine.store(&c,&buffer,type)
            if types.integer(&c,type) {
                machine.division(&c,&buffer,type,false)
                machine.division(&c,&buffer,type,true)
                for target in 12..14 { machine.integer_to_float(&c,&buffer,type,target) }
                for source in 12..14 { machine.float_to_integer(&c,&buffer,source,type) }
            }
        }
        machine.load(&c,&buffer,array)
        for index in 0..6 {
            machine.load_chunk(&c,&buffer,"rbp",-16,index+1,machine.wide_register(index))
            machine.store_chunk(&c,&buffer,"rbp",-16,index+1,machine.wide_register(index))
            writer.two_texts(&c,&buffer,"# {}/{}",machine.byte_register(index),machine.word_register(index))
            writer.text(&c,&buffer,"{}\n",machine.argument_register(index))
        }
        machine.guard(&c,&buffer,"b")
        machine.assert_condition(&c,&buffer,"np")
        machine.push(&c,&buffer)
        for type in 12..14 {
            machine.float_input(&c,&buffer,type)
            machine.float_output(&c,&buffer,type)
            machine.float_bound(&c,&buffer,type,63,true)
        }
    }
    writer.two_integers(&c,&buffer,"# labels {} depth {}\n",c.next_label,c.expression_depth)
    io.print(writer.result(&buffer)) else return 1
    return 0
}
EOF
cat > "$work/oracle.c" <<EOF
#define main original_compiler_main
#include "$repo/src/main.c"
#undef main
int main(void) {
    ast_arena=arena_new(1<<20);
    Span span={0};
    Type array=array_type(TY_I32,2,span);
    pointer_type(TY_I32,span); slice_type(TY_I32,span); optional_type(TY_F64,span);
    for(int mode=0;mode<2;mode++) {
        release_mode=mode!=0;
        printf("# mode %d\n",mode);
        for(Type type=0;type<ntypes;type++) {
            gen_normalize(stdout,type); gen_load(stdout,type); gen_store(stdout,type);
            if(integer_type(type)) {
                gen_division(stdout,type,0); gen_division(stdout,type,1);
                for(Type target=TY_F32;target<=TY_F64;target++) gen_integer_to_float(stdout,type,target);
                for(Type source=TY_F32;source<=TY_F64;source++) gen_float_to_integer(stdout,source,type);
            }
        }
        gen_load(stdout,array);
        static const char *bytes[]={"dil","sil","dl","cl","r8b","r9b"};
        static const char *words[]={"di","si","dx","cx","r8w","r9w"};
        for(int i=0;i<6;i++) {
            gen_load_chunk(stdout,"rbp",-16,i+1,wide_registers[i]);
            gen_store_chunk(stdout,"rbp",-16,i+1,wide_registers[i]);
            printf("# %s/%s%s\n",bytes[i],words[i],argument_registers[i]);
        }
        gen_guard(stdout,"b"); gen_assert(stdout,"np"); push_result(stdout);
        for(Type type=TY_F32;type<=TY_F64;type++) {
            gen_float_input(stdout,type); gen_float_output(stdout,type); gen_float_bound(stdout,type,63,1);
        }
    }
    printf("# labels %d depth %d\n",next_label,expression_depth);
    arena_free(ast_arena);
    return 0;
}
EOF
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/oracle.c" src/arena.c -o "$work/oracle"
"$work/oracle" > "$work/expected"
./klinc -I . "$work/check.kln" -o "$work/check.s"
"${CC:-cc}" "$work/check.s" -o "$work/check"
tests/tmp/check_exit 0 "$work/check" > "$work/output"
diff -u "$work/expected" "$work/output"
echo "all self-host machine checks passed (exact C assembly, widths, chunks, float casts, debug/release guards)"
