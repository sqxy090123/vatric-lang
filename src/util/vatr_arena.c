#include "vatr_arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define ALIGN_TO(n, a) (((n) + ((a)-1)) & ~((size_t)(a)-1))

struct VatrArenaBlock {
    VatrArenaBlock *next;
    size_t used;
    size_t capacity;
    /* data follows the header */
};

static size_t block_align(void) {
    return _Alignof(max_align_t);
}

static size_t block_header_size(void) {
    return ALIGN_TO(sizeof(VatrArenaBlock), block_align());
}

VatrArena *vatr_arena_create(size_t block_size) {
    if (block_size == 0) {
        block_size = VATR_ARENA_DEFAULT_BLOCK_SIZE;
    }
    VatrArena *a = (VatrArena *)malloc(sizeof(VatrArena));
    if (!a) {
        return NULL;
    }
    a->head = NULL;
    a->block_size = block_size;
    return a;
}

void vatr_arena_destroy(VatrArena *a) {
    if (!a) {
        return;
    }
    VatrArenaBlock *b = a->head;
    while (b) {
        VatrArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    a->head = NULL;
}

static VatrArenaBlock *new_block(VatrArena *a, size_t min_size) {
    size_t cap = a->block_size;
    if (cap < min_size) {
        cap = min_size;
    }
    VatrArenaBlock *b = (VatrArenaBlock *)malloc(block_header_size() + cap);
    if (!b) {
        return NULL;
    }
    b->next = a->head;
    b->used = 0;
    b->capacity = cap;
    a->head = b;
    return b;
}

void *vatr_arena_alloc(VatrArena *a, size_t size) {
    size = ALIGN_TO(size, block_align());
    if (size == 0) {
        size = block_align();
    }
    VatrArenaBlock *b = a->head;
    if (!b || b->used + size > b->capacity) {
        b = new_block(a, size);
        if (!b) {
            return NULL;
        }
    }
    char *base = (char *)b + block_header_size();
    void *p = base + b->used;
    b->used += size;
    return p;
}

void *vatr_arena_calloc(VatrArena *a, size_t n, size_t size) {
    if (n != 0 && size > (size_t)-1 / n) {
        return NULL; /* overflow */
    }
    size_t total = n * size;
    void *p = vatr_arena_alloc(a, total);
    if (p) {
        memset(p, 0, total);
    }
    return p;
}

char *vatr_arena_strndup(VatrArena *a, const char *s, size_t n) {
    char *p = (char *)vatr_arena_alloc(a, n + 1);
    if (!p) {
        return NULL;
    }
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

char *vatr_arena_strdup(VatrArena *a, const char *s) {
    return vatr_arena_strndup(a, s, strlen(s));
}
