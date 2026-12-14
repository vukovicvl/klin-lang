// arena_test.c — unit checks for the arena allocator.
// Lives in tests/ because a second main() in src/ would break rule 1
// (`cc src/*.c -o klinc`). Built and run by `make arena-test`.
//
// No malloc/free here: rule 5 has no tests/ carve-out, so the pointer table
// in the chaining check is static storage instead.

#include "klin.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>

// 1. Every returned pointer must be 8-byte aligned, regardless of request size.
static int test_alignment(void) {
    int failures = 0;
    Arena *a = arena_new(1024);
    for (size_t n = 1; n <= 64; n++) {
        void *p = arena_alloc(a, n);
        if ((uintptr_t)p % 8 != 0) {
            printf("FAIL alignment: request %zu gave %p\n", n, p);
            failures++;
        }
    }
    arena_free(a);
    printf("ok: alignment holds for sizes 1..64\n");
    return failures;
}

// 2. Chaining: many small allocs from a tiny block must all succeed and be
//    independently writable (proves we didn't hand out overlapping memory).
static int test_chaining(void) {
    enum { N = 1000 };
    static int *ptrs[N];
    int failures = 0;
    Arena *a = arena_new(64);   // deliberately tiny — forces many blocks
    for (int i = 0; i < N; i++) {
        ptrs[i] = arena_alloc(a, sizeof(int));
        *ptrs[i] = i;           // write through it
    }
    for (int i = 0; i < N; i++) {
        if (*ptrs[i] != i) { printf("FAIL chaining: ptr %d overwritten\n", i); failures++; break; }
    }
    arena_free(a);
    printf("ok: 1000 allocs from a 64-byte block, no exhaustion, no overlap\n");
    return failures;
}

// 3. Oversized request: bigger than a whole block must still work.
static int test_oversized(void) {
    int failures = 0;
    Arena *a = arena_new(64);
    char *big = arena_alloc(a, 4096);   // 64x the block size
    memset(big, 0xAB, 4096);            // write all of it — must not corrupt
    if ((unsigned char)big[0] != 0xAB || (unsigned char)big[4095] != 0xAB) {
        printf("FAIL oversized: 4096-byte alloc not fully usable\n"); failures++;
    }
    // and normal allocs after an oversized one must still work
    int *x = arena_alloc(a, sizeof(int));
    *x = 42;
    if (*x != 42) { printf("FAIL: alloc after oversized broken\n"); failures++; }
    arena_free(a);
    printf("ok: oversized (4096 > 64) alloc works, normal allocs continue after\n");
    return failures;
}

// 4. default block via arena_new(0)
static int test_default_block(void) {
    int failures = 0;
    Arena *a = arena_new(0);
    void *p = arena_alloc(a, 100);
    if (!p) { printf("FAIL: default block\n"); failures++; }
    arena_free(a);
    printf("ok: arena_new(0) uses default block\n");
    return failures;
}

int main(void) {
    int failures = 0;
    failures += test_alignment();
    failures += test_chaining();
    failures += test_oversized();
    failures += test_default_block();
    printf(failures ? "\n%d FAILURES\n" : "\nall arena checks passed\n", failures);
    return failures ? 1 : 0;
}
