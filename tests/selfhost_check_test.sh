#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-selfhost-check.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
repo=$(pwd)
cat > "$work/oracle.c" <<EOF
#define main original_compiler_main
#include "$repo/src/main.c"
#undef main
static void cases(void) {
    NodeKind operations[]={ND_ADD,ND_SUB,ND_MUL,ND_DIV,ND_MOD,ND_SHL,ND_SHR,
        ND_AND,ND_OR,ND_XOR,ND_EQ,ND_NE,ND_LT,ND_GT,ND_LE,ND_GE,ND_LOGAND,ND_LOGOR};
    for(int type=0;type<19;type++)
        for(size_t i=0;i<sizeof(operations)/sizeof(operations[0]);i++)
            printf("%d %d %d 0\n",type,type,operations[i]);
    for(int left=0;left<14;left++) for(int right=0;right<14;right++) {
        if(left==right) continue;
        printf("%d %d %d 0\n",left,right,ND_ADD);
        printf("%d %d %d 0\n",left,right,ND_EQ);
    }
    for(int type=0;type<19;type++) printf("%d %d 254 0\n",type,type);
    printf("18 18 %d 1\n18 18 %d 2\n18 18 %d 3\n",ND_EQ,ND_NE,ND_EQ);
    printf("15 15 %d 1\n0 13 254 0\n0 0 254 4\n0 0 253 0\n",ND_EQ);
}
static void scopes(Span span) {
    Node first={.kind=ND_CALL,.val=1},second={.kind=ND_CALL,.val=2},third={.kind=ND_CALL,.val=3};
    Cleanup one={.call=&first},two={.call=&second,.next=&one},three={.call=&third};
    CleanupScope outer={.defers=&two},inner={.parent=&outer,.defers=&three};
    current_scope=&inner;
    for(Cleanup *copy=capture_cleanup(NULL);copy;copy=copy->next) printf("%ld,",copy->call->val);
    printf("0,");
    for(Cleanup *copy=capture_cleanup(&outer);copy;copy=copy->next) printf("%ld,",copy->call->val);
    Function function={.result=TY_I64};
    Node returned={.kind=ND_RETURN,.function=&function,.span=span};
    finish_return(&returned);
    printf("%d,%d,%d,\n",returned.slot,frame_used,peak_bytes);
    current_scope=NULL;
}
static void flow(void) {
    Node returned={.kind=ND_RETURN},broken={.kind=ND_BREAK};
    Node condition={.kind=ND_IF,.rhs=&returned,.alternative=&broken};
    printf("%d,%d,",always_transfers(&condition,0),always_transfers(&condition,1));
    condition.alternative=NULL;
    printf("%d,",always_transfers(&condition,1));
    Node block={.kind=ND_BLOCK,.lhs=&condition};
    condition.next=&returned;
    printf("%d,",always_transfers(&block,0));
    Node arm={.kind=ND_CASE,.lhs=&returned},last={.kind=ND_CASE,.lhs=&broken};
    arm.next=&last;
    Node switched={.kind=ND_SWITCH,.rhs=&arm};
    printf("%d,%d,\n",always_transfers(&switched,0),always_transfers(&switched,1));
}
int main(int argc,char **argv) {
    (void)argv;
    if(argc>1) { cases(); return 0; }
    unsigned char input[4];
    if(fread(input,1,4,stdin)!=4) return 2;
    ast_arena=arena_new(1<<20);
    Span span={.file="<check>",.source="x y",.line=1,.col=1,.len=1};
    Type pointer=pointer_type(TY_I32,span);
    optional_type(pointer,span); array_type(TY_I32,2,span);
    slice_type(TY_I32,span); optional_type(TY_I32,span);
    if(input[2]==253) { scopes(span); flow(); arena_free(ast_arena); return 0; }
    Node left={.kind=ND_VAR,.type=input[0],.slot=11,.span=span};
    span.col=3;
    Node right={.kind=ND_VAR,.type=input[1],.slot=22,.span=span};
    if(input[3]&1) left.kind=ND_NOTHING;
    if(input[3]&2) right.kind=ND_NOTHING;
    if(input[3]&4) left.kind=ND_NUM;
    Node *node=input[2]==254?store_node(&left,&right,left.span):binary_node(input[2],&left,&right);
    printf("%d,%d,%d,%ld,%d,%d,%d,%d,%d,%d,\n",node->kind,node->type,node->slot,node->val,
        node->span.col,node->span.len,node->lhs?(int)node->lhs->kind:-1,node->lhs?node->lhs->slot:-1,
        node->rhs?(int)node->rhs->kind:-1,node->rhs?node->rhs->slot:-1);
    arena_free(ast_arena);
    return 0;
}
EOF
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/oracle.c" src/arena.c -o "$work/oracle"
./klinc -I . selfhost/check_probe.kln -o "$work/probe.s"
"${CC:-cc}" "$work/probe.s" -o "$work/probe"
"$work/oracle" --cases > "$work/cases"
count=0
while read -r left right operation flags; do
    awk -v a="$left" -v b="$right" -v c="$operation" -v d="$flags" 'BEGIN { printf("%c%c%c%c",a,b,c,d) }' > "$work/input"
    if timeout 10 "$work/oracle" < "$work/input" > "$work/expected" 2> "$work/expected.error"; then expected_status=0
    else expected_status=$?; fi
    if timeout 10 "$work/probe" < "$work/input" > "$work/actual" 2> "$work/actual.error"; then actual_status=0
    else actual_status=$?; fi
    if [ "$expected_status" -gt 1 ] || [ "$expected_status" -ne "$actual_status" ]; then
        echo "checker status mismatch: $left $right $operation $flags ($expected_status / $actual_status)"
        cat "$work/actual.error"
        exit 1
    fi
    diff -u "$work/expected" "$work/actual"
    diff -u "$work/expected.error" "$work/actual.error"
    count=$((count+1))
done < "$work/cases"
echo "all self-host checker checks passed ($count typed operations, transfer analysis and deferred cleanup)"
