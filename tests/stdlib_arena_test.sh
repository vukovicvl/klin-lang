#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-stdlib-arena.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

cat > "$work/check.kln" <<'EOF'
import std.arena
extern "c" fn verify(pointer: *void, size: u64, alignment: u64) -> bool
extern "c" fn allocations() -> i32
extern "c" fn failures(enabled: bool)
export fn check() -> i32 {
    a := arena.Arena{block_size:64,head:nothing}
    defer arena.release(&a)
    if arena.alloc(&a,1,0) != nothing or arena.alloc(&a,1,3) != nothing { return 1 }
    if arena.alloc(&a,1,32) != nothing { return 2 }
    if arena.alloc(&a,18446744073709551615u64,1) != nothing { return 3 }
    if allocations() != 0 { return 4 }
    first_result := arena.bytes(&a,8)
    if first_result == nothing { return 5 }
    first := first_result.!
    first[0] = 17
    first[7] = 29
    for index in 0..100 {
        alignment := 1u64 << (index % 5)
        size := u64(index+1)
        result := arena.alloc(&a,size,alignment)
        if result == nothing { return 6 }
        memory := result.!
        if not verify(memory,size,alignment) { return 7 }
    }
    if first[0] != 17 or first[7] != 29 { return 8 }
    empty_result := arena.bytes(&a,0)
    if empty_result == nothing { return 9 }
    empty := empty_result.!
    if empty.len != 0 { return 10 }
    huge_result := arena.bytes(&a,10000)
    if huge_result == nothing { return 11 }
    huge := huge_result.!
    huge[9999] = 23
    if huge[9999] != 23 { return 12 }
    arena.release(&a)
    if allocations() != 0 { return 13 }
    arena.release(&a)
    failures(true)
    if arena.bytes(&a,8) != nothing { return 14 }
    failures(false)
    again_result := arena.bytes(&a,4)
    if again_result == nothing { return 15 }
    again := again_result.!
    again[0] = 7
    return 0
}
EOF

cat > "$work/check.c" <<'EOF'
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static bool failing;
static int active;
void *__real_malloc(size_t size);
void __real_free(void *pointer);
void *__wrap_malloc(size_t size) {
    if(failing) return NULL;
    void *pointer=__real_malloc(size);
    if(pointer) active++;
    return pointer;
}
void __wrap_free(void *pointer) {
    if(pointer) active--;
    __real_free(pointer);
}
bool verify(void *pointer,uint64_t size,uint64_t alignment) {
    if((uintptr_t)pointer%alignment) return false;
    memset(pointer,0xa5,(size_t)size);
    return true;
}
int allocations(void) { return active; }
void failures(bool enabled) { failing=enabled; }
extern int check(void);
int main(void) { int result=check(); return result?result:(active?16:0); }
EOF

for mode in debug release; do
    if [ "$mode" = release ]; then flag=-release; else flag=; fi
    ./klinc --lib $flag -I . "$work/check.kln" -o "$work/check.s"
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/check.c" "$work/check.s" \
        -Wl,--wrap=malloc -Wl,--wrap=free -o "$work/check"
    tests/tmp/check_exit 0 "$work/check"
done
echo "all Klin arena checks passed (alignment, stable storage, growth, overflow, OOM, release)"
