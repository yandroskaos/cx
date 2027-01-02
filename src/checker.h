// The checker: names to symbols, a type for every expression, and the rules of DECISIONS.md that need types
// (mutability, untyped literals that must fit, conversions, views that can't escape). The first error stops it.
#ifndef CX_CHECKER_H
#define CX_CHECKER_H

#include "arena.h"
#include "ast.h"
#include "program.h"
#include "types.h"

enum SymbolKind
{
    SYMBOL_TYPE,
    SYMBOL_FUNCTION,
    SYMBOL_VARIABLE,
    SYMBOL_CONSTANT, // a let whose value is a constant expression: untyped until used
    SYMBOL_MODULE,   // a use's last name (module is the one it names), or a path's first name (module is null)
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
    Constant constant;    // SYMBOL_CONSTANT, and a typed let of a constant (a SYMBOL_VARIABLE with its value known)
    bool is_mutable;      // var
    bool is_global;
    bool is_extern;       // declared in an extern block: C has it, under this name
    bool is_parameter;
    bool is_exposed;   // its address was taken: a call or a write through a pointer may change it
    bool is_used;      // a name refers to it (the emitter leaves out a caught error no one reads)
    bool is_addressed; // a typed constant whose address is taken: it has storage in C
    Symbol* lent_from; // a local view of this owner's memory: unusable once that owner is used up
    unsigned lent_generation; // which of the owner's values it views
    Resolution resolution;
    Module* module; // the module it's declared in; for SYMBOL_MODULE, the one it names
    Symbol* next;   // the next symbol of its scope
    // Generics. A copy (List<i32>, push<f64>): its declaration is the generic's, parsed again; its type
    // parameters are bound in bindings; origin is the generic. A generic: its copies, each after the other.
    struct Scope* bindings;
    Symbol* origin;
    Type const** arguments;
    size_t argument_count;
    char const* shown;  // push<f64>
    Position used_at;   // where it was first needed
    Symbol* instances;
    Symbol* next_instance;
};

// Checks the whole program, every module; their nodes get their types and symbols
void check(Program* const program, Arena* const arena);

#endif
