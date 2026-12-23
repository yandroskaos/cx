// The checker: names to symbols, a type for every expression, and the rules of DECISIONS.md that need types
// (mutability, untyped literals that must fit, conversions, views that can't escape). The first error stops it.
#ifndef CX_CHECKER_H
#define CX_CHECKER_H

#include "arena.h"
#include "ast.h"
#include "types.h"

enum SymbolKind
{
    SYMBOL_TYPE,
    SYMBOL_FUNCTION,
    SYMBOL_VARIABLE,
    SYMBOL_CONSTANT, // a let whose value is a constant expression: untyped until used
};
typedef enum SymbolKind SymbolKind;

// For a global's value and a type's definition, which are worked out when first needed
enum Resolution
{
    RESOLUTION_NOT_YET,
    RESOLUTION_UNDER_WAY,
    RESOLUTION_DONE,
};
typedef enum Resolution Resolution;

struct Symbol;
typedef struct Symbol Symbol;

struct Symbol
{
    SymbolKind kind;
    Token const* name;
    Node* declaration;
    Type const* type;
    Constant constant;    // SYMBOL_CONSTANT
    bool is_mutable;      // var
    bool is_global;
    bool is_extern;       // declared in an extern block: C has it, under this name
    bool is_parameter;
    bool is_exposed;   // its address was taken: a call or a write through a pointer may change it
    bool is_used;      // a name refers to it (the emitter leaves out a caught error no one reads)
    Symbol* lent_from; // a local view of this owner's memory: unusable once that owner is used up
    unsigned lent_generation; // which of the owner's values it views
    Resolution resolution;
    Symbol* next; // the next symbol of its scope
};

// Checks the whole file; its nodes get their types and symbols
void check(Node* const file, Arena* const arena, char const* const strings);

#endif
