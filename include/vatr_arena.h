#ifndef VATR_ARENA_H
#define VATR_ARENA_H

#include <stddef.h>

/*
 * VatrArena -- region-based memory allocator for the compiler frontend.
 *
 * All allocations are bump-allocated from a chain of fixed-size blocks and are
 * freed together when the arena is destroyed. There is no individual free.
 *
 * Lifetime & ownership:
 *   - The caller creates an arena with vatr_arena_create() and owns it.
 *   - Pointers returned by vatr_arena_alloc()/vatr_arena_calloc()/
 *     vatr_arena_strndup() remain valid until vatr_arena_destroy().
 *   - vatr_arena_destroy() releases every block; call it exactly once per
 *     create. Passing the same arena twice is undefined behaviour.
 */

typedef struct VatrArenaBlock VatrArenaBlock;

typedef struct VatrArena {
    VatrArenaBlock *head;
    size_t block_size;
} VatrArena;

/* Default block size (bytes) used when 0 is passed to vatr_arena_create. */
#define VATR_ARENA_DEFAULT_BLOCK_SIZE (64u * 1024u)

/* Create an arena. block_size == 0 selects VATR_ARENA_DEFAULT_BLOCK_SIZE. */
VatrArena *vatr_arena_create(size_t block_size);

/* Destroy the arena and free all blocks. Does not free the arena struct itself. */
void vatr_arena_destroy(VatrArena *a);

/* Allocate size bytes aligned to the natural pointer alignment. */
void *vatr_arena_alloc(VatrArena *a, size_t size);

/* Allocate n*size bytes zero-initialised. */
void *vatr_arena_calloc(VatrArena *a, size_t n, size_t size);

/* Copy n bytes from s into the arena, NUL-terminated, and return the copy. */
char *vatr_arena_strndup(VatrArena *a, const char *s, size_t n);

/* Copy a NUL-terminated string into the arena and return the copy. */
char *vatr_arena_strdup(VatrArena *a, const char *s);

#endif /* VATR_ARENA_H */
