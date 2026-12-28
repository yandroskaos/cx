// A program: the root module (the file given to cx) and every module it uses, directly or not. Modules are files:
// use numbers.checked; is numbers/checked.cx in the root's folder, whichever module says it.
#ifndef CX_PROGRAM_H
#define CX_PROGRAM_H

#include "arena.h"
#include "ast.h"
#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>

struct Scope;

struct Module
{
    char const* name;     // its path with dots, numbers.checked (the root: its file's name)
    char const* last;     // the path's last name, checked: what a use declares
    char const* relative; // its file from the root's folder, without .cx: numbers/checked
    char const* path;     // its file
    bool is_root;
    char* source;
    Tokens tokens;
    Node* file;
    struct Scope* globals; // its names, once the checker has collected them
    Nodes instances;       // the copies of its generic types and functions, as the checker makes them
};
typedef struct Module Module;

struct Program
{
    Module** modules; // the root first, then in the order they're first used
    size_t count;
    size_t capacity;
    char* strings; // the bytes of every string literal: tokens' offsets are into this
    size_t strings_length;
    char* directory; // the root's folder, with its separator ("" for the current one)
};
typedef struct Program Program;

// The whole file, in binary; *length gets its size
char* read_file(char const* const path, size_t* const length);

// Lexes and parses the root and, with follow, every module it uses (a missing one is an error at its use)
Program program_load(char const* const root_path, Arena* const arena, bool const follow);

// The module of a use's path, or null
Module* program_find(Program const* const program, Token const* const names, size_t const count);

void program_free(Program* const program);

#endif
