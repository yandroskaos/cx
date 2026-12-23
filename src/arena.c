#include "arena.h"
#include "report.h"

#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

enum
{
    ARENA_BLOCK_SIZE = 64 * 1024
};

struct ArenaBlock
{
    ArenaBlock* next;
    size_t used;
    size_t capacity;
    alignas(max_align_t) unsigned char bytes[];
};

void* arena_allocate(Arena* const arena, size_t const size)
{
    size_t const aligned = (size + alignof(max_align_t) - 1) / alignof(max_align_t) * alignof(max_align_t);
    ArenaBlock* block = arena->blocks;
    if (block == NULL || block->capacity - block->used < aligned)
    {
        size_t const capacity = aligned > ARENA_BLOCK_SIZE ? aligned : ARENA_BLOCK_SIZE;
        block = allocate(sizeof(ArenaBlock) + capacity);
        block->next = arena->blocks;
        block->used = 0;
        block->capacity = capacity;
        arena->blocks = block;
    }
    void* const memory = block->bytes + block->used;
    block->used += aligned;
    memset(memory, 0, size);
    return memory;
}

void arena_free(Arena* const arena)
{
    ArenaBlock* block = arena->blocks;
    while (block != NULL)
    {
        ArenaBlock* const next = block->next;
        free(block);
        block = next;
    }
    arena->blocks = NULL;
}
