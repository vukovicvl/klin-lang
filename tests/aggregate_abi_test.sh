#!/bin/sh
# Independent layout and ABI checks; aliases bridge private test symbols only.
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-aggregate-abi.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

# Empty subobjects consume no registers even when their array bounds are large.
cat > "$work/empty.kln" <<'EOF'
struct Empty {}
struct Wrapped { empty: [100000][100000]Empty, value: i32 }
fn take(x: Wrapped, y: i32) -> i32 { return x.value + y }
fn main() -> i32 {
    x: Wrapped
    x.value = 40
    return take(x,2)
}
EOF
for mode in '' -release; do
    for source in "$work/empty.kln" tests/cases/0656_overlapping_array_assignment.kln; do
        timeout 10 ./klinc $mode "$source" -o "$work/edge.s"
        as "$work/edge.s" -o "$work/edge.o"
        ld "$work/edge.o" -o "$work/edge"
        tests/tmp/check_exit 42 "$work/edge"
    done
done

cat > "$work/check.kln" <<'EOF'
struct Pair { x: i32, y: i32 }
struct Triple { x: i32, y: i32, z: i32 }
struct Flags { first: bool, second: bool, third: bool }
struct Large { values: [6]i32 }
struct Reference { ready: bool, pointer: *i32, tail: i32 }
struct Node { value: i32, next: *Node }
struct PointerPair { pointer: *i32, ready: bool }
fn sum_pair(value: Pair) -> i32 { return value.x + 2*value.y }
fn rotate(value: Triple) -> Triple { return Triple{x:value.z,y:value.x,z:value.y} }
fn make_six(a: i32,b: i32,c: i32,d: i32,e: i32,f: i32) -> Large { return Large{values:[a,b,c,d,e,f]} }
fn rollback(a: i32,b: i32,c: i32,d: i32,e: i32,t: Triple,z: i32) -> i32 {
    return a+2*b+3*c+4*d+5*e+t.x+2*t.y+3*t.z+10*z
}
fn inspect(value: *Reference) -> i32 { value.pointer.* += value.tail
    if value.ready { return value.pointer.* }
    return 0
}
fn flip(value: Flags) -> Flags { return Flags{first:not value.first,second:not value.second,third:not value.third} }
fn consume_large(value: Large, tail: i32) -> i32 {
    return value.values[0]+2*value.values[1]+3*value.values[2]+4*value.values[3]+5*value.values[4]+6*value.values[5]+tail
}
fn make_reference(pointer: *i32,tail: i32) -> Reference { return Reference{ready:true,pointer:pointer,tail:tail} }
fn truth() -> bool { return true }
fn sum_chain(node: *Node, count: i32) -> i32 {
    current := node
    sum := 0
    for index in 0..count { sum += current.value
        current = current.next }
    return sum
}
fn pointer_pair(value: PointerPair) -> PointerPair { return PointerPair{pointer:value.pointer,ready:not value.ready} }
fn main() -> i32 {
    if sum_pair(Pair{x:3,y:4}) != 11 { return 1 }
    rotated := rotate(Triple{x:1,y:2,z:3})
    if rotated.x != 3 or rotated.y != 1 or rotated.z != 2 { return 2 }
    large := make_six(1,2,3,4,5,6)
    for index in 0..6 { if large.values[index] != index+1 { return 3 } }
    if rollback(1,2,3,4,5,Triple{x:6,y:7,z:8},9) != 189 { return 4 }
    value := 6
    reference := Reference{ready:true,pointer:&value,tail:7}
    if inspect(&reference) != 13 or value != 13 { return 5 }
    flags := flip(Flags{first:true,second:false,third:true})
    if flags.first or not flags.second or flags.third { return 6 }
    if consume_large(large,9) != 100 { return 7 }
    made := make_reference(&value,8)
    if not made.ready or made.pointer != &value or made.tail != 8 { return 8 }
    if truth() != true { return 9 }
    pair := pointer_pair(PointerPair{pointer:&value,ready:true})
    if pair.pointer != &value or pair.ready { return 11 }
    return 0
}
EOF
./klinc "$work/check.kln" -o "$work/check.s"
sed 's/_start/klin_unused_start/g' "$work/check.s" > "$work/export.s"
index=0
for name in sum_pair rotate make_six rollback inspect flip consume_large make_reference truth sum_chain pointer_pair; do
    printf '\n.globl klin_%s\n.set klin_%s, .Lfunction%s\n' "$name" "$name" "$index" >> "$work/export.s"
    index=$((index + 1))
done
as "$work/export.s" -o "$work/export.o"
cat > "$work/types.h" <<'EOF'
#include <stdbool.h>
#include <stddef.h>
typedef struct { int x, y; } Pair;
typedef struct { int x, y, z; } Triple;
typedef struct { bool first, second, third; } Flags;
typedef struct { int values[6]; } Large;
typedef struct { bool ready; int *pointer; int tail; } Reference;
typedef struct Node { int value; struct Node *next; } Node;
typedef struct { int *pointer; bool ready; } PointerPair;
_Static_assert(sizeof(Pair) == 8 && sizeof(Triple) == 12, "integer aggregate layout");
_Static_assert(sizeof(Flags) == 3 && sizeof(Large) == 24, "array and boolean layout");
_Static_assert(offsetof(Reference, pointer) == 8 && offsetof(Reference, tail) == 16, "pointer padding");
_Static_assert(sizeof(Reference) == 24, "tail padding");
_Static_assert(sizeof(Node) == 16 && offsetof(Node, next) == 8, "recursive pointer layout");
_Static_assert(sizeof(PointerPair) == 16 && offsetof(PointerPair, ready) == 8, "pointer register pair");
EOF
cat > "$work/caller.c" <<'EOF'
#include "types.h"
extern int klin_sum_pair(Pair);
extern Triple klin_rotate(Triple);
extern Large klin_make_six(int,int,int,int,int,int);
extern int klin_rollback(int,int,int,int,int,Triple,int);
extern int klin_inspect(Reference *);
extern Flags klin_flip(Flags);
extern int klin_consume_large(Large,int);
extern Reference klin_make_reference(int *,int);
extern bool klin_truth(void);
extern int klin_sum_chain(Node *,int);
extern PointerPair klin_pointer_pair(PointerPair);
int main(void) {
    if (klin_sum_pair((Pair){3,4}) != 11) return 1;
    Triple rotated = klin_rotate((Triple){1,2,3});
    if (rotated.x != 3 || rotated.y != 1 || rotated.z != 2) return 2;
    Large large = klin_make_six(1,2,3,4,5,6);
    for (int i = 0; i < 6; i++) if (large.values[i] != i+1) return 3;
    if (klin_rollback(1,2,3,4,5,(Triple){6,7,8},9) != 189) return 4;
    int value = 6;
    Reference reference = {true,&value,7};
    if (klin_inspect(&reference) != 13 || value != 13) return 5;
    Flags flags = klin_flip((Flags){true,false,true});
    if (flags.first || !flags.second || flags.third) return 6;
    if (klin_consume_large(large,9) != 100) return 7;
    Reference made = klin_make_reference(&value,8);
    if (!made.ready || made.pointer != &value || made.tail != 8) return 8;
    if (!klin_truth()) return 9;
    Node tail = {3,&tail};
    Node middle = {2,&tail};
    Node head = {1,&middle};
    if (klin_sum_chain(&head,3) != 6) return 10;
    PointerPair pair = klin_pointer_pair((PointerPair){&value,true});
    if (pair.pointer != &value || pair.ready) return 11;
    return 0;
}
EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" "$work/export.o" -o "$work/caller"
tests/tmp/check_exit 0 "$work/caller"

cat > "$work/callee.c" <<'EOF'
#include "types.h"
int c_sum_pair(Pair value) { return value.x + 2*value.y; }
Triple c_rotate(Triple value) { return (Triple){value.z,value.x,value.y}; }
Large c_make_six(int a,int b,int c,int d,int e,int f) { return (Large){{a,b,c,d,e,f}}; }
int c_rollback(int a,int b,int c,int d,int e,Triple value,int z) {
    return a+2*b+3*c+4*d+5*e+value.x+2*value.y+3*value.z+10*z;
}
int c_inspect(Reference *value) { *value->pointer += value->tail; return value->ready ? *value->pointer : 0; }
Flags c_flip(Flags value) { return (Flags){!value.first,!value.second,!value.third}; }
int c_consume_large(Large value,int tail) {
    int result = tail;
    for (int i = 0; i < 6; i++) result += (i+1)*value.values[i];
    return result;
}
Reference c_make_reference(int *pointer,int tail) { return (Reference){true,pointer,tail}; }
int c_sum_chain(Node *node,int count) {
    int sum = 0;
    for (int i = 0; i < count; i++) { sum += node->value; node = node->next; }
    return sum;
}
PointerPair c_pointer_pair(PointerPair value) { return (PointerPair){value.pointer,!value.ready}; }
EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic -c "$work/callee.c" -o "$work/callee.o"
cp "$work/check.s" "$work/calls.s"
: > "$work/probe.s"
index=0
for name in sum_pair rotate make_six rollback inspect flip consume_large make_reference truth sum_chain pointer_pair; do
    sed "s/call \\.Lfunction${index}\$/call abi_${name}/" "$work/calls.s" > "$work/replaced.s"
    mv "$work/replaced.s" "$work/calls.s"
    printf '\n.globl abi_%s\nabi_%s:\n' "$name" "$name" >> "$work/probe.s"
    printf '    mov %%rsp, %%rax\n    and $15, %%eax\n    cmp $8, %%eax\n    jne .Lbad_alignment\n' >> "$work/probe.s"
    if [ "$name" = truth ]; then
        printf '    mov $305397761, %%eax\n    ret\n' >> "$work/probe.s"
    else
        printf '    jmp c_%s\n' "$name" >> "$work/probe.s"
    fi
    index=$((index + 1))
done
printf '\n.Lbad_alignment:\n    mov $250, %%edi\n    mov $60, %%eax\n    syscall\n.section .note.GNU-stack,"",@progbits\n' >> "$work/probe.s"
as "$work/calls.s" -o "$work/calls.o"
as "$work/probe.s" -o "$work/probe.o"
${CC:-cc} -nostartfiles "$work/calls.o" "$work/probe.o" "$work/callee.o" -o "$work/probed"
tests/tmp/check_exit 0 "$work/probed"
echo 'all aggregate ABI checks passed (layout, registers, memory returns, rollback, bool width)'
