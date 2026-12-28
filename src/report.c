#include "report.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

static char const* context = NULL;

char const* report_context(char const* const text)
{
    char const* const previous = context;
    context = text;
    return previous;
}

_Noreturn void report_error(Position const position, char const* const format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "%s:%zu:%zu: error: ", position.file, position.line, position.column);
    if (context != NULL)
    {
        fprintf(stderr, "%s: ", context);
    }
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

_Noreturn void report_fatal(char const* const format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("cx: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

void* allocate(size_t const size)
{
    void* const memory = malloc(size == 0 ? 1 : size);
    if (memory == NULL)
    {
        report_fatal("out of memory");
    }
    return memory;
}

void* reallocate(void* const memory, size_t const size)
{
    void* const grown = realloc(memory, size == 0 ? 1 : size);
    if (grown == NULL)
    {
        report_fatal("out of memory");
    }
    return grown;
}
