// arena.c — a chained bump allocator. See klin.h for the why.
//
// Design choice: CHAINED, not a single fixed block. A fixed block forces you to
// pick a capacity, and every capacity is wrong — too small dies on a big source
// file, too large wastes memory on "2+3". Chaining removes the number: when a
// block fills, we allocate another and link it. It never exhausts on real input.
//
// Oversized requests (larger than a whole block) get their own exact-sized
// block, so no single allocation can fail for being bigger than the block size.

#include "klin.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>   // SIZE_MAX

#define DEFAULT_BLOCK (1 << 20)   // 1 MiB, the size design.md uses
#define ALIGN 8

// One block of memory. Blocks form a singly linked list so arena_free can walk
// and release every one.
typedef struct Block {
    struct Block *next;
    size_t        cap;    // capacity available to hand out
    size_t        used;   // how far the cursor has advanced
    unsigned char data[]; // storage (flexible array member)
} Block;

struct Arena {
    Block *head;          // block currently being bumped
    size_t block;         // standard block size
};

static size_t align_up(size_t n) {
    return (n + (ALIGN - 1)) & ~(size_t)(ALIGN - 1);
}

// Allocate a Block whose data[] holds at least `cap` bytes. Fails loudly.
static Block *block_new(size_t cap, Block *next) {
    // Backstop: sizeof(Block) + cap must not wrap. Also guards arena_new(huge).
    // Checked before the addition, because after it wraps the size is a lie.
    if (cap > SIZE_MAX - sizeof(Block)) {
        fprintf(stderr, "klinc: allocation too large (%zu bytes)\n", cap);
        exit(1);
    }
    Block *b = malloc(sizeof(Block) + cap);
    if (!b) {
        fprintf(stderr, "klinc: out of memory (arena block of %zu bytes)\n", cap);
        exit(1);
    }
    b->next = next;
    b->cap  = cap;
    b->used = 0;
    return b;
}

Arena *arena_new(size_t block) {
    if (block == 0) block = DEFAULT_BLOCK;

    Arena *a = malloc(sizeof(Arena));
    if (!a) {
        fprintf(stderr, "klinc: out of memory (arena)\n");
        exit(1);
    }
    a->block = block;
    a->head  = block_new(block, NULL);
    return a;
}

void *arena_alloc(Arena *a, size_t n) {
    // Guard before align_up: (n + 7) wraps for n near SIZE_MAX, which would turn
    // a colossal request into a tiny one and hand out aliasing pointers. Reject
    // anything that can't survive alignment AND the sizeof(Block) headroom that
    // block_new will need. Same lesson as the lexer: check before the arithmetic.
    if (n > SIZE_MAX - sizeof(Block) - (ALIGN - 1)) {
        fprintf(stderr, "klinc: allocation too large (%zu bytes)\n", n);
        exit(1);
    }
    n = align_up(n);

    // A request larger than a standard block gets its own exact-sized block,
    // spliced in behind the current head so head stays the one we bump in.
    if (n > a->block) {
        Block *big = block_new(n, a->head->next);
        a->head->next = big;
        big->used = n;
        return big->data;
    }

    // Not enough room in the current block: start a fresh one at the head.
    if (a->head->used + n > a->head->cap) {
        a->head = block_new(a->block, a->head);
    }

    void *p = a->head->data + a->head->used;
    a->head->used += n;
    return p;
}

void arena_free(Arena *a) {
    Block *b = a->head;
    while (b) {
        Block *next = b->next;
        free(b);
        b = next;
    }
    free(a);
}
