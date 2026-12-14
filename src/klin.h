// klin.h — shared declarations for klinc.
//
// Born in Phase 1 alongside the arena. As the compiler grows, the token, AST,
// and type declarations will join this file. For now it holds only what the
// arena needs to expose.

#ifndef KLIN_H
#define KLIN_H

#include <stddef.h>

// ---- arena allocator ------------------------------------------------------
// A bump allocator. Every token and AST node in a klinc run shares one
// lifetime ("until compilation ends"), so per-object free() buys nothing.
// We allocate blocks, hand out pieces by bumping a cursor, and free everything
// at once. Nothing is ever freed early, so use-after-free inside the arena is
// impossible by construction. This is the discipline AGENTS.md rule 5 enforces.

typedef struct Arena Arena;

// Create an arena. `block` is the size of each underlying block; passing 0
// selects a sensible default. Allocations larger than a block are handled by
// giving them their own exact-sized block, so no single request can exhaust it.
Arena *arena_new(size_t block);

// Return `n` bytes, 8-byte aligned, from the arena. Never returns NULL:
// on allocation failure it prints an error and exit(1)s. Returning NULL for
// callers to forget to check is the null-pointer disease Klin exists to cure.
void *arena_alloc(Arena *a, size_t n);

// Free the arena and every block in it. After this the arena pointer is dead.
void arena_free(Arena *a);

#endif // KLIN_H
