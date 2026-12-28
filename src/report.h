// Errors in the Cx source: the first one is printed as "file:line:column: error: message" and stops the
// transpiler (exit code 1), for now.
#ifndef CX_REPORT_H
#define CX_REPORT_H

#include <stddef.h>

struct Position
{
    char const* file;
    size_t line;   // from 1
    size_t column; // from 1, in characters (UTF-8 code points), not bytes
};
typedef struct Position Position;

_Noreturn void report_error(Position const position, char const* const format, ...);

// What an error is in, put before its message ("in push<f64>, used at main.cx:3:5"), or null; gives the one before
char const* report_context(char const* const text);

// Out of memory, or another failure that isn't the source's fault
_Noreturn void report_fatal(char const* const format, ...);

// malloc and realloc that never return null (they stop with report_fatal)
void* allocate(size_t const size);
void* reallocate(void* const memory, size_t const size);

#endif
