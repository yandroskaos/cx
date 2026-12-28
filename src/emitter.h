// The emitter: a checked tree into C. The C includes "cx.h" (the runtime, runtime_header below), the headers of the
// extern blocks, then the generated types, the prototypes, the globals and the functions.
#ifndef CX_EMITTER_H
#define CX_EMITTER_H

#include "arena.h"
#include "ast.h"
#include "program.h"

// The C for the file, allocated (free it); source_path names the Cx file in the checks' messages
char* emit(Node const* const file, Nodes const* const instances, char const* const source_path, char const* const strings, Arena* const arena);

// A file of a program's C: its path from the output's folder (lexer.c, numbers/checked.h, cx.h), and its text
struct Output
{
    char* path;
    char* text;
};
typedef struct Output Output;

struct Outputs
{
    Output* files;
    size_t count;
};
typedef struct Outputs Outputs;

// The C of a program of several modules: a .c for each, a .h for each but the root (its pub names), and cx.h
// with the runtime and every type of the program
Outputs emit_program(Program const* const program, Arena* const arena);
void outputs_free(Outputs* const outputs);

// cx --assign-frees: an owner written into a place not known empty frees what the place held, instead of checking
// that it's empty
void emitter_assign_frees(bool const frees);

// runtime/cx.h, built into cx (src/runtime.c is made from it by the Makefile)
extern char const runtime_header[];

#endif
