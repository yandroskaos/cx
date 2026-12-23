// An arena: memory handed out in pieces and freed all at once. The tree lives in one.
#ifndef CX_ARENA_H
#define CX_ARENA_H

#include <stddef.h>

struct ArenaBlock;
typedef struct ArenaBlock ArenaBlock;

struct Arena
{
    ArenaBlock* blocks; // the newest first
};
typedef struct Arena Arena;

// Zeroed memory, aligned for any type; it stays until arena_free
void* arena_allocate(Arena* const arena, size_t const size);
void arena_free(Arena* const arena);

#endif
