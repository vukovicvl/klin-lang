#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-types.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
repo=$(pwd)
cat > "$work/oracle.c" <<EOF
#define main original_compiler_main
#include "$repo/src/main.c"
#undef main
static Token *probe_name(const char *text,Span span) {
    Token *token=arena_alloc(ast_arena,sizeof(Token));
    *token=(Token){.kind=TK_IDENT,.text=text,.span=span};
    token->span.len=(int)strlen(text);
    return token;
}
static Type probe_type(TypeKind kind) {
    Type type=ntypes++;
    types[type]=(TypeInfo){.kind=kind};
    return type;
}
static Field *probe_field(const char *name,Type type,Span span) {
    Field *field=arena_alloc(ast_arena,sizeof(Field));
    *field=(Field){.name=probe_name(name,span),.type=type};
    return field;
}
static Variant *probe_variant(const char *name,Type type,int tag,Span span) {
    Variant *variant=arena_alloc(ast_arena,sizeof(Variant));
    *variant=(Variant){.name=probe_name(name,span),.type=type,.tag=tag};
    return variant;
}
static Type probe_record(Span span) {
    Type type=probe_type(TYPE_STRUCT);
    Field *first=probe_field("first",TY_F32,span);
    first->next=probe_field("second",TY_I8,span);
    first->next->next=probe_field("third",TY_F64,span);
    types[type].fields=first;
    finish_type(type,span);
    return type;
}
static Type probe_choice(Type payload,Span span) {
    Type type=probe_type(TYPE_UNION);
    types[type].name=probe_name("Error",span);
    Variant *empty=probe_variant("Empty",TY_VOID,0,span);
    empty->next=probe_variant("Data",payload,1,span);
    types[type].variants=empty;
    types[type].variant_count=2;
    finish_type(type,span);
    return type;
}
static void invalid(int mode,Span span) {
    if(mode=='c') {
        Type type=probe_type(TYPE_STRUCT);
        types[type].fields=probe_field("cycle",type,span);
        finish_type(type,span);
    }
    if(mode=='v') array_type(TY_VOID,3,span);
    if(mode=='s') slice_type(TY_VOID,span);
    if(mode=='o') array_type(TY_I64,INT_MAX-32,span);
    if(mode=='e') result_type(TY_I32,TY_I32,span);
    if(mode=='u') finish_type(probe_type(TYPE_UNION),span);
    if(mode=='r') {
        Type type=probe_type(TYPE_UNION);
        types[type].name=probe_name("Error",span);
        types[type].variants=probe_variant("ok",TY_VOID,0,span);
        types[type].variant_count=1;
        finish_type(type,span);
        result_type(TY_I32,type,span);
    }
    if(mode=='m') for(int i=0;i<1020;i++) array_type(TY_I32,i,span);
}
static void build(Span span) {
    Type pointer=pointer_type(TY_I32,span);
    pointer_type(TY_I32,span);
    Type optional=optional_type(pointer,span);
    Type array=array_type(TY_I32,3,span);
    array_type(TY_I32,3,span);
    slice_type(TY_I32,span);
    optional_type(TY_I32,span);
    optional_type(optional,span);
    optional_type(TY_VOID,span);
    array_type(optional,2,span);
    Type payload=probe_record(span);
    Type error=probe_choice(payload,span);
    optional_type(payload,span);
    result_type(TY_I32,error,span);
    result_type(array,error,span);
    optional_type(TY_F64,span);
    optional_type(TY_F32,span);
    Type empty_error=probe_choice(TY_VOID,span);
    result_type(TY_F64,empty_error,span);
    Type recursive=probe_type(TYPE_STRUCT);
    Type recursive_pointer=pointer_type(recursive,span);
    Type next=optional_type(recursive_pointer,span);
    Field *first=probe_field("value",TY_I32,span);
    first->next=probe_field("next",next,span);
    types[recursive].fields=first;
    finish_type(recursive,span);
    array_type(pointer,0,span);
    optional_type(pointer,span);
    slice_type(TY_I32,span);
    result_type(array,error,span);
}
static void dump(void) {
    for(int i=0;i<ntypes;i++) {
        TypeInfo *info=&types[i];
        printf("T:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,\n",i,info->kind,
               info->size,info->alignment,info->zeroable,info->signed_integer,
               info->state,info->element,info->length,info->variant_count,
               info->payload_offset,info->tag_type,info->optional,info->error_type);
        for(Field *f=info->fields;f;f=f->next) printf("F:%d,%d,\n",f->type,f->offset);
        for(Variant *v=info->variants;v;v=v->next) printf("V:%d,%d,\n",v->type,v->tag);
    }
}
static void dump_abi(void) {
    for(int i=0;i<ntypes;i++) {
        AbiLayout layout=abi_layout(i);
        printf("A:%d,%d,%d,%d,\n",i,layout.chunks,layout.classes[0],layout.classes[1]);
    }
}
static void dump_parameters(Span span) {
    Type dd=array_type(TY_F64,2,span);
    Type mixed=probe_record(span);
    Type large=array_type(TY_I64,3,span);
    for(int scenario=0;scenario<3;scenario++) {
        Type first[]={TY_F64,TY_F64,TY_F64,TY_F64,TY_F64,TY_F64,TY_F64,dd,TY_F64,mixed,TY_I64,large,TY_I64};
        Type second[]={TY_I64,TY_I64,TY_I64,TY_I64,TY_I64,TY_I64,mixed,TY_F64,dd,TY_F32,large,TY_F64,TY_I64};
        Function function={.result=scenario==1?large:TY_I32};
        Parameter **tail=&function.parameters;
        for(int i=0;i<13;i++) {
            Parameter *parameter=arena_alloc(ast_arena,sizeof(Parameter));
            *parameter=(Parameter){.name=probe_name("p",span),.type=scenario==2?second[i]:first[i]};
            *tail=parameter;
            tail=&parameter->next;
        }
        assign_parameter_locations(&function);
        printf("P:%d,%d,\n",scenario,function.stack_bytes);
        for(Parameter *p=function.parameters;p;p=p->next)
            printf("%d,%d,%d,%d,%d,\n",p->type,p->register_index,p->registers[0],p->registers[1],p->stack_offset);
    }
}
int main(void) {
    ast_arena=arena_new(1<<20);
    Span span={.file="<types>",.source="",.line=1,.col=1,.len=1};
    invalid(getchar(),span);
    build(span);
    dump();
    dump_abi();
    dump_parameters(span);
    arena_free(ast_arena);
    return 0;
}
EOF
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/oracle.c" src/arena.c -o "$work/oracle"
for mode in debug release; do
    if [ "$mode" = release ]; then flag=-release; else flag=; fi
    ./klinc $flag -I . selfhost/types_probe.kln -o "$work/probe.s"
    "${CC:-cc}" "$work/probe.s" -o "$work/probe"
    for input in n c v s o e u r m; do
        if printf %s "$input" | timeout 10 "$work/oracle" > "$work/expected" 2> "$work/expected.error"; then expected_status=0
        else expected_status=$?; fi
        if printf %s "$input" | timeout 10 "$work/probe" > "$work/actual" 2> "$work/actual.error"; then actual_status=0
        else actual_status=$?; fi
        if [ "$expected_status" -gt 1 ] || [ "$expected_status" -ne "$actual_status" ]; then
            echo "self-host types status mismatch: $input ($expected_status / $actual_status)"
            cat "$work/actual.error"
            exit 1
        fi
        cmp "$work/expected" "$work/actual"
        diff -u "$work/expected.error" "$work/actual.error"
    done
done
echo "all self-host type checks passed (C layout parity, interning, recursion, optionals, errors, limits)"
