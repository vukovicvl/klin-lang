#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-defer.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
cat > "$work/library.kln" <<'EOF'
struct Pair { x: i32, y: i32 }
struct Large { values: [6]i32 }
union Failure { Missing: void }
extern "c" fn c_record(count: *i32, value: i32)
extern "c" fn c_pair(value: *Pair, count: *i32)
extern "c" fn c_large(value: *Large, count: *i32)
extern "c" fn c_reset()
extern "c" fn c_probe() -> i32
extern "c" fn pipe(descriptors: *i32) -> i32
extern "c" fn close(descriptor: i32) -> i32
extern "c" fn c_closed(descriptor: i32) -> bool
fn fail() -> i32!Failure { return i32!Failure(Failure.Missing{}) }
export fn klin_scalar(count: *i32) -> i32 { defer c_record(count, 1)
    return 7
}
export fn klin_pair(count: *i32) -> Pair { value := Pair{x: 7, y: 8}
    defer c_pair(&value, count)
    return value
}
export fn klin_large(count: *i32) -> Large { value := Large{values: [1, 2, 3, 4, 5, 6]}
    defer c_large(&value, count)
    return value
}
export fn klin_try(count: *i32) -> i32!Failure { defer c_record(count, 1)
    value := try fail()
    return ok(value)
}
export fn klin_continue(count: *i32) -> i32 {
    c_reset()
    for index in 0..32 {
        if c_probe() != 0 { return 1 }
        defer c_record(count, 1)
        value := fail() else continue
        return value
    }
    return c_probe()
}
export fn klin_break(count: *i32) -> i32 {
    c_reset()
    _ = c_probe()
    for index in 0..1 {
        defer c_record(count, 2)
        value := fail() else break
        return value
    }
    return c_probe()
}
fn close_pair(first: i32, second: i32) {
    defer close(first)
    defer close(second)
}
export fn klin_resources() -> i32 {
    descriptors: [2]i32
    if pipe(descriptors.ptr) < 0 { return 1 }
    close_pair(descriptors[0], descriptors[1])
    if not c_closed(descriptors[0]) or not c_closed(descriptors[1]) { return 2 }
    return 0
}
EOF
cat > "$work/caller.c" <<'EOF'
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
typedef struct { int32_t x,y; } Pair;
typedef struct { int32_t values[6]; } Large;
typedef struct { uint8_t tag; int32_t value; } Result;
static uintptr_t stack_base;
void c_record(int32_t *count,int32_t value) { *count+=value; }
void c_pair(Pair *value,int32_t *count) { value->x=99; value->y=100; ++*count; }
void c_large(Large *value,int32_t *count) {
    for(int i=0;i<6;i++) value->values[i]=99;
    ++*count;
}
void c_reset(void) { stack_base=0; }
int32_t c_probe(void) {
    uintptr_t current=(uintptr_t)&current;
    if(!stack_base) stack_base=current;
    return current==stack_base ? 0 : 1;
}
bool c_closed(int32_t descriptor) {
    errno=0;
    return fcntl(descriptor,F_GETFD)==-1 && errno==EBADF;
}
extern int32_t klin_scalar(int32_t *);
extern Pair klin_pair(int32_t *);
extern Large klin_large(int32_t *);
extern Result klin_try(int32_t *);
extern int32_t klin_continue(int32_t *);
extern int32_t klin_break(int32_t *);
extern int32_t klin_resources(void);
int main(void) {
    int32_t count=0;
    if(klin_scalar(&count)!=7 || count!=1) return 1;
    Pair pair=klin_pair(&count);
    if(pair.x!=7 || pair.y!=8 || count!=2) return 2;
    Large large=klin_large(&count);
    for(int i=0;i<6;i++) if(large.values[i]!=i+1) return 3;
    if(count!=3) return 4;
    Result result=klin_try(&count);
    if(result.tag!=1 || count!=4) return 5;
    count=0;
    if(klin_continue(&count)!=0 || count!=32) return 6;
    count=0;
    if(klin_break(&count)!=0 || count!=2) return 7;
    return klin_resources();
}
EOF
for mode in debug release; do
    flags=
    if [ "$mode" = release ]; then flags=-release; fi
    ./klinc $flags --lib "$work/library.kln" -o "$work/$mode.s"
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" "$work/$mode.s" -o "$work/$mode"
    tests/tmp/check_exit 0 "$work/$mode"
    ./klinc $flags examples/defer_cleanup.kln -o "$work/cleanup-$mode.s"
    ${CC:-cc} "$work/cleanup-$mode.s" -o "$work/cleanup-$mode"
    tests/tmp/check_exit 7 "$work/cleanup-$mode"
done
echo 'all defer checks passed (return snapshots, C ABI, loop stack depth, try cleanup, real descriptors)'
