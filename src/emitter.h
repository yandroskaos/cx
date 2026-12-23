// The emitter: a checked tree into C. The C includes "cx.h" (the runtime, runtime_header below), the headers of the
// extern blocks, then the generated types, the prototypes, the globals and the functions.
#ifndef CX_EMITTER_H
#define CX_EMITTER_H

#include "arena.h"
#include "ast.h"

// The C for the file, allocated (free it); source_path names the Cx file in the checks' messages
char* emit(Node const* const file, char const* const source_path, char const* const strings, Arena* const arena);

// runtime/cx.h, built into cx (src/runtime.c is made from it by the Makefile)
extern char const runtime_header[];

#endif
