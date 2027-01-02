// The checker (see checker.h). Three passes over the file: collect every global name (so order doesn't matter),
// resolve types and signatures, then check globals' values and functions' bodies. Untyped literals keep their
// exact value (128 bits) until their use gives them a type, which they must fit.
#include "checker.h"
#include "parser.h"
#include "report.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum
{
    TEXT_SIZE = 160 // room for a type or a number in a message
};

// The range of an untyped integer constant
#define CONSTANT_MAXIMUM ((__int128)(((unsigned __int128)1 << 127) - 1))
#define CONSTANT_MINIMUM (-CONSTANT_MAXIMUM - 1)

struct Scope;
typedef struct Scope Scope;

struct Scope
{
    Symbol* symbols;
    Scope* parent;
};

struct Flow;
typedef struct Flow Flow;

// A lambda being checked: what's declared outside it (below boundary) and used in it is captured
struct Lambda;
typedef struct Lambda Lambda;

struct Lambda
{
    Lambda* outer;
    Scope const* boundary; // the scope the lambda is written in
    Node* node;
    size_t capture_capacity;
};

struct Loop;
typedef struct Loop Loop;

struct Loop
{
    Token const* label;
    Loop* outer;
    Scope* scope; // the scope around the loop: what's declared below it is the loop's own
    Flow* entry;  // the state at the start of every pass
    Flow* exit;   // the state after the loop: where it ends, joined with every break; null if it never ends
};

enum DeferMode
{
    DEFER_NONE,
    DEFER_ALWAYS,   // in a defer: what it uses up is used up when its block exits
    DEFER_ON_ERROR, // in an errdefer: on the error paths only
};
typedef enum DeferMode DeferMode;

struct Checker
{
    Arena* arena;
    char const* strings;
    Program* program;
    Module* module; // the module being checked: its globals are globals
    Scope* globals;
    Scope* scope;
    Type const* result; // the result of the function being checked
    Type const* fails;  // and what it fails with, or null
    Loop* loops;
    Flow* flow;         // what's known on the path being checked
    Node const* handled; // the call or new a try or a catch is around
    Node const* target;  // the place being assigned or having its address taken: not narrowed
    Node const* callee;  // the function being called: a failing function is a value only there
    DeferMode defer_mode;
    int unsafe_depth; // inside unsafe { } or an unsafe fn: the closed list is allowed
    Lambda* lambda;   // the innermost lambda being checked, or null
    size_t made; // owners made so far in this statement and not in a variable yet: a way out would lose them
    Nodes pending; // copies of generic functions whose bodies are still to check
};
typedef struct Checker Checker;

// Every place a node can be written to, read from, or only seen as a value
struct Place
{
    bool is_place;
    bool is_writable;
    Symbol* root; // the local variable whose memory it is, if it's one (null for globals and through pointers)
    char const* why_read_only;
};
typedef struct Place Place;

static Type const* check_expression(Checker* const checker, Node* const node, Type const* const expected);
static void check_statement(Checker* const checker, Node* const node);
static Type const* resolve_type(Checker* const checker, Node* const node);
static void require_value_type(Checker* const checker, Type const* const type, Position const position);
static Type const* check_block_value(Checker* const checker, Node* const block, Type const* const expected);
static void check_block_end(Checker* const checker, Node* const value);
static void complete_enum(Checker* const checker, Type const* const type);
static void forbid_closure(Type const* const type, Position const position);
static void fill_fields(Checker* const checker, Type* const writable, Nodes const* const fields);
static void check_fits(Node const* const node, __int128 const value, Type const* const type);
static Type const* default_type(Node const* const node, Type const* const type);

// Names and messages

static bool same_name(Token const* const first, Token const* const second)
{
    return first->length == second->length && memcmp(first->text, second->text, first->length) == 0;
}

static bool is_named(Token const* const token, char const* const text)
{
    return token->length == strlen(text) && memcmp(token->text, text, token->length) == 0;
}

static char const* describe(Type const* const type, char* const buffer)
{
    type_describe(type, buffer, TEXT_SIZE);
    return buffer;
}

static char const* format_integer(__int128 const value, char* const buffer)
{
    char digits[48] = {0};
    size_t count = 0;
    unsigned __int128 magnitude = value < 0 ? (unsigned __int128)0 - (unsigned __int128)value : (unsigned __int128)value;
    do
    {
        digits[count] = (char)('0' + (int)(magnitude % 10));
        count++;
        magnitude /= 10;
    } while (magnitude != 0);
    size_t used = 0;
    if (value < 0)
    {
        buffer[used] = '-';
        used++;
    }
    while (count > 0)
    {
        count--;
        buffer[used] = digits[count];
        used++;
    }
    buffer[used] = '\0';
    return buffer;
}

// Scopes

static void push_scope(Checker* const checker)
{
    Scope* const scope = arena_allocate(checker->arena, sizeof(Scope));
    scope->parent = checker->scope;
    checker->scope = scope;
}

static void pop_scope(Checker* const checker)
{
    checker->scope = checker->scope->parent;
}

static Symbol* lookup(Checker const* const checker, Token const* const name)
{
    for (Scope const* scope = checker->scope; scope != NULL; scope = scope->parent)
    {
        for (Symbol* symbol = scope->symbols; symbol != NULL; symbol = symbol->next)
        {
            if (same_name(symbol->name, name))
            {
                return symbol;
            }
        }
    }
    return NULL;
}

static bool is_builtin_function(Token const* const name)
{
    static char const* const names[] = {"free", "resize", "replace", "copy", "leak", "slice", "from_c_string", "unchecked", "adopt"};
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++)
    {
        if (is_named(name, names[index]))
        {
            return true;
        }
    }
    return false;
}

// A global, or a function, of the module: what a local may hide (as in C), where a local can't hide another local
static bool hideable(Symbol const* const symbol)
{
    return symbol->is_global && (symbol->kind == SYMBOL_FUNCTION || symbol->kind == SYMBOL_VARIABLE || symbol->kind == SYMBOL_CONSTANT);
}

// The module's global or function a local of the same name hides, if there's one
static Symbol const* hidden_by(Checker const* const checker, Symbol const* const local)
{
    for (Symbol const* symbol = checker->globals->symbols; symbol != NULL; symbol = symbol->next)
    {
        if (symbol != local && same_name(symbol->name, local->name) && hideable(symbol))
        {
            return symbol;
        }
    }
    return NULL;
}

// A new name in the current scope: no shadowing among locals (a local may hide a global or a function of the
// module, as in C), and none among globals
static Symbol* declare(Checker* const checker, SymbolKind const kind, Token const* const name, Node* const declaration)
{
    if (builtin_type(name->text, name->length) != NULL)
    {
        report_error(name->position, "%.*s is a built-in type's name", (int)name->length, name->text);
    }
    if (kind == SYMBOL_FUNCTION && is_builtin_function(name))
    {
        report_error(name->position, "%.*s is built in: a function can't take its name", (int)name->length, name->text);
    }
    Symbol const* const existing = lookup(checker, name);
    bool const local = checker->scope != checker->globals;
    if (existing != NULL && !(local && hideable(existing)))
    {
        report_error(name->position, "%.*s is already declared (line %zu): Cx has no shadowing", (int)name->length, name->text, existing->name->position.line);
    }
    Symbol* const symbol = arena_allocate(checker->arena, sizeof(Symbol));
    symbol->kind = kind;
    symbol->name = name;
    symbol->declaration = declaration;
    symbol->is_global = checker->scope == checker->globals;
    symbol->module = checker->module;
    symbol->next = checker->scope->symbols;
    checker->scope->symbols = symbol;
    if (declaration != NULL)
    {
        declaration->symbol = symbol;
    }
    return symbol;
}

// Modules

static char const* arena_format(Arena* const arena, char const* const pattern, ...);

// What a module's declaration is checked in: its own globals (it may be reached from another module)
struct Context
{
    Module* module;
    Scope* globals;
    Scope* scope;
    char const* report; // a copy's: the errors' context before it
    bool reporting;
};
typedef struct Context Context;

static Context enter_module(Checker* const checker, Module* const module)
{
    Context const saved = {.module = checker->module, .globals = checker->globals, .scope = checker->scope};
    checker->module = module;
    checker->globals = module->globals;
    checker->scope = module->globals;
    return saved;
}

static void leave_module(Checker* const checker, Context const saved)
{
    checker->module = saved.module;
    checker->globals = saved.globals;
    checker->scope = saved.scope;
}

// The module the current one uses by these names: its whole path, or its last name alone
static Module* used_module(Checker const* const checker, Token const* const* const names, size_t const count)
{
    Nodes const* const declarations = &checker->module->file->as.file.declarations;
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const use = declarations->items[index];
        if (use->kind != NODE_USE)
        {
            continue;
        }
        size_t const length = use->as.use.path_length;
        bool same = count == length || count == 1;
        for (size_t part = 0; part < count && same; part++)
        {
            same = same_name(&use->as.use.path[count == length ? part : length - 1], names[part]);
        }
        if (same)
        {
            return program_find(checker->program, use->as.use.path, length);
        }
    }
    return NULL;
}

static char const* module_text(Token const* const* const names, size_t const count, Arena* const arena)
{
    char const* text = "";
    for (size_t index = 0; index < count; index++)
    {
        text = arena_format(arena, "%s%s%.*s", text, index == 0 ? "" : ".", (int)names[index]->length, names[index]->text);
    }
    return text;
}

// A pub name of a module, reached from another one
static Symbol* module_member(Module const* const module, Token const* const name)
{
    for (Symbol* symbol = module->globals->symbols; symbol != NULL; symbol = symbol->next)
    {
        if (same_name(symbol->name, name) && symbol->kind != SYMBOL_MODULE)
        {
            Node const* const declaration = symbol->declaration;
            bool const is_public = declaration != NULL && ((declaration->kind == NODE_TYPE_DECLARATION && declaration->as.type_declaration.is_public) || (declaration->kind == NODE_FUNCTION && declaration->as.function.is_public) || (declaration->kind == NODE_VARIABLE && declaration->as.variable.is_public));
            if (!is_public)
            {
                report_error(name->position, "%.*s isn't pub in %s", (int)name->length, name->text, module->name);
            }
            return symbol;
        }
    }
    report_error(name->position, "%s has no name %.*s", module->name, (int)name->length, name->text);
}

// The names of a chain of field accesses from a name (a.b.c), up to count of them; how many there are
static size_t chain_names(Node const* const node, Token const** const names, size_t const count)
{
    size_t length = 0;
    for (Node const* at = node; at->kind == NODE_FIELD_ACCESS; at = at->as.field_access.value)
    {
        length++;
        if (at->as.field_access.value->kind == NODE_NAME)
        {
            length++;
        }
        else if (at->as.field_access.value->kind != NODE_FIELD_ACCESS)
        {
            return 0;
        }
    }
    if (length == 0 || length > count)
    {
        return 0;
    }
    size_t index = length;
    for (Node const* at = node; at->kind == NODE_FIELD_ACCESS; at = at->as.field_access.value)
    {
        index--;
        names[index] = at->as.field_access.name;
        if (at->as.field_access.value->kind == NODE_NAME)
        {
            names[0] = at->as.field_access.value->as.leaf.token;
        }
    }
    return length;
}

// lexer.next, numbers.checked.largest: the pub name a field access reaches through a module, or null. The node
// becomes that name, with its symbol (the emitter names it as its module does).
static Symbol* reach_member(Checker* const checker, Node* const node)
{
    Token const* names[16] = {0};
    size_t const length = chain_names(node, names, 16);
    if (length < 2)
    {
        return NULL;
    }
    Symbol const* const root = lookup(checker, names[0]);
    if (root == NULL || root->kind != SYMBOL_MODULE)
    {
        return NULL;
    }
    Module const* const module = used_module(checker, names, length - 1);
    if (module == NULL)
    {
        return NULL;
    }
    Symbol* const symbol = module_member(module, names[length - 1]);
    node->kind = NODE_NAME;
    node->as.leaf.token = names[length - 1];
    node->as.leaf.module = (Module*)module;
    node->symbol = symbol;
    return symbol;
}

// Generics: by copying. A generic declaration is never checked itself; each set of type arguments makes a copy
// (its declaration parsed again, its type parameters bound to the arguments), checked as any declaration.

static Type const* function_signature(Checker* const checker, Node const* const node);
static bool converts(Type const* const from, Type const* const to);
static Type const* check_operand(Checker* const checker, Node* const node, Type const* const expected);
static void check_value(Checker* const checker, Node* const node, Type const* const target);

static bool is_generic(Node const* const declaration)
{
    return (declaration->kind == NODE_TYPE_DECLARATION && declaration->as.type_declaration.generic_count > 0) || (declaration->kind == NODE_FUNCTION && declaration->as.function.generic_count > 0);
}

static Token const** generics_of(Node const* const declaration, size_t* const count)
{
    if (declaration->kind == NODE_TYPE_DECLARATION)
    {
        *count = declaration->as.type_declaration.generic_count;
        return declaration->as.type_declaration.generics;
    }
    *count = declaration->as.function.generic_count;
    return declaration->as.function.generics;
}

// What a module's declaration is checked in, and a copy's type parameters, bound; an error in a copy says
// which it is and where it's used
static Context enter_declaration(Checker* const checker, Symbol const* const symbol)
{
    Context saved = enter_module(checker, symbol->module);
    if (symbol->bindings != NULL)
    {
        checker->scope = symbol->bindings;
        saved.report = report_context(arena_format(checker->arena, "in %s, used at %s:%zu:%zu", symbol->shown, symbol->used_at.file, symbol->used_at.line, symbol->used_at.column));
        saved.reporting = true;
    }
    return saved;
}

static void leave_declaration(Checker* const checker, Context const saved)
{
    if (saved.reporting)
    {
        report_context(saved.report);
    }
    leave_module(checker, saved);
}

// A generic's name as types show it: List, lexer.List
static char const* generic_name(Checker* const checker, Symbol const* const generic, char const separator)
{
    char const* const name = arena_format(checker->arena, "%.*s", (int)generic->name->length, generic->name->text);
    if (generic->module->is_root)
    {
        return name;
    }
    char* const text = (char*)arena_format(checker->arena, "%s%c%s", generic->module->name, separator, name);
    for (char* at = text; separator == '_' && *at != '\0'; at++)
    {
        *at = *at == '.' ? '_' : *at;
    }
    return text;
}

// How deeply a type is nested (List<[*]i32> is 2): a copy that makes ever deeper copies passes any limit
static size_t type_nesting(Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_POINTER:
        case TYPE_NULLABLE:
        case TYPE_SLICE:
        case TYPE_ARRAY: return type_nesting(type->target) + 1;
        case TYPE_STRUCT:
        case TYPE_ENUM:
        {
            size_t deepest = 0;
            for (size_t index = 0; index < type->argument_count; index++)
            {
                size_t const nesting = type_nesting(type->arguments[index]);
                deepest = nesting > deepest ? nesting : deepest;
            }
            return type->origin == NULL ? 0 : deepest + 1;
        }
        case TYPE_FUNCTION:
        {
            size_t deepest = type_nesting(type->result);
            for (size_t index = 0; index < type->parameter_count; index++)
            {
                size_t const nesting = type_nesting(type->parameters[index]);
                deepest = nesting > deepest ? nesting : deepest;
            }
            return deepest;
        }
        default: return 0;
    }
}

static Symbol* find_instance(Symbol const* const generic, Type const* const* const arguments, size_t const count)
{
    for (Symbol* instance = generic->instances; instance != NULL; instance = instance->next_instance)
    {
        bool same = true;
        for (size_t index = 0; index < count && same; index++)
        {
            same = instance->arguments[index] == arguments[index];
        }
        if (same)
        {
            return instance;
        }
    }
    return NULL;
}

// A copy's symbol: its declaration parsed again, its type parameters bound to the arguments
static Symbol* new_instance(Checker* const checker, Symbol* const generic, Type const* const* const arguments, Position const used_at)
{
    size_t count = 0;
    Token const* const* const names = generics_of(generic->declaration, &count);
    Module* const module = generic->module;
    Node const* const declaration = generic->declaration;
    size_t const first = declaration->kind == NODE_FUNCTION ? declaration->as.function.first_token : declaration->as.type_declaration.first_token;
    Node* const copy = parse_again(&module->tokens, first, checker->arena);
    Symbol* const instance = arena_allocate(checker->arena, sizeof(Symbol));
    instance->kind = generic->kind;
    instance->name = generic->name;
    instance->declaration = copy;
    instance->is_global = true;
    instance->module = module;
    instance->origin = generic;
    instance->used_at = used_at;
    Type const** const bound = arena_allocate(checker->arena, count * sizeof(Type const*));
    Scope* const bindings = arena_allocate(checker->arena, sizeof(Scope));
    bindings->parent = module->globals;
    char const* shown = "";
    char text[TEXT_SIZE] = {0};
    for (size_t index = 0; index < count; index++)
    {
        bound[index] = arguments[index];
        Symbol* const parameter = arena_allocate(checker->arena, sizeof(Symbol));
        parameter->kind = SYMBOL_TYPE;
        parameter->name = names[index];
        parameter->type = arguments[index];
        parameter->resolution = RESOLUTION_DONE;
        parameter->module = module;
        parameter->next = bindings->symbols;
        bindings->symbols = parameter;
        shown = arena_format(checker->arena, "%s%s%s", shown, index == 0 ? "" : ", ", describe(arguments[index], text));
    }
    instance->arguments = bound;
    instance->argument_count = count;
    instance->bindings = bindings;
    instance->shown = arena_format(checker->arena, "%s<%s>", generic_name(checker, generic, '.'), shown);
    instance->next_instance = generic->instances;
    generic->instances = instance;
    copy->symbol = instance;
    nodes_push(checker->arena, &module->instances, copy);
    return instance;
}

// The right number of type arguments, none of them nested without end (a copy that makes deeper copies)
static void require_arguments(Symbol const* const generic, Type const* const* const arguments, size_t const given, Position const position)
{
    size_t count = 0;
    generics_of(generic->declaration, &count);
    if (given != count)
    {
        report_error(position, "%.*s takes %zu type argument%s, not %zu", (int)generic->name->length, generic->name->text, count, count == 1 ? "" : "s", given);
    }
    for (size_t index = 0; index < given; index++)
    {
        if (type_nesting(arguments[index]) > 32)
        {
            report_context(NULL); // the chain of copies, not the last of them
            report_error(generic->name->position, "%.*s's copies make deeper copies without end", (int)generic->name->length, generic->name->text);
        }
    }
}

// List<i32>: the copy of a generic type for these arguments, made the first time
static Type const* instantiate_type(Checker* const checker, Symbol* const generic, Type const* const* const arguments, size_t const count, Position const position)
{
    require_arguments(generic, arguments, count, position);
    Symbol* const found = find_instance(generic, arguments, count);
    if (found != NULL)
    {
        return found->type;
    }
    Symbol* const instance = new_instance(checker, generic, arguments, position);
    Node* const declaration = instance->declaration;
    Node const* const written = declaration->as.type_declaration.type;
    if (written->kind == NODE_STRUCT_TYPE || written->kind == NODE_ENUM_TYPE)
    {
        Type* const made = named_type(written->kind == NODE_STRUCT_TYPE ? TYPE_STRUCT : TYPE_ENUM, generic->name, declaration);
        made->name = instance->shown;
        char const* c_name = generic_name(checker, generic, '_');
        for (size_t index = 0; index < count; index++)
        {
            c_name = arena_format(checker->arena, "%s_%s", c_name, type_mangle(arguments[index]));
        }
        made->c_name = c_name;
        made->origin = generic;
        made->arguments = instance->arguments;
        made->argument_count = count;
        instance->type = made;
        return made;
    }
    // An alias (type Pairs<T> = [*]Pair<T>): what it names, for these arguments
    instance->resolution = RESOLUTION_UNDER_WAY;
    Context const saved = enter_declaration(checker, instance);
    instance->type = resolve_type(checker, declaration->as.type_declaration.type);
    leave_declaration(checker, saved);
    instance->resolution = RESOLUTION_DONE;
    return instance->type;
}

// push<f64>: the copy of a generic function for these arguments; its body is checked later, with the others
static Symbol* instantiate_function(Checker* const checker, Symbol* const generic, Type const* const* const arguments, size_t const count, Position const position)
{
    require_arguments(generic, arguments, count, position);
    Symbol* const found = find_instance(generic, arguments, count);
    if (found != NULL)
    {
        return found;
    }
    Symbol* const instance = new_instance(checker, generic, arguments, position);
    Context const saved = enter_declaration(checker, instance);
    instance->type = function_signature(checker, instance->declaration);
    leave_declaration(checker, saved);
    instance->resolution = RESOLUTION_DONE;
    nodes_push(checker->arena, &checker->pending, instance->declaration);
    return instance;
}

// Inference: what a call's arguments (and the type expected of it) tell of the type parameters
struct Inference
{
    Token const* const* names;
    size_t count;
    Type const** bound;
    Node** untyped; // a parameter only an untyped literal tells: its default, if nothing else does
};
typedef struct Inference Inference;

static int parameter_index(Inference const* const inference, Node const* const node)
{
    if (node->kind != NODE_TYPE_NAME || node->as.type_name.module_count > 0 || node->as.type_name.arguments.length > 0)
    {
        return -1;
    }
    for (size_t index = 0; index < inference->count; index++)
    {
        if (same_name(node->as.type_name.name, inference->names[index]))
        {
            return (int)index;
        }
    }
    return -1;
}

// Whether a written type uses a type parameter
static bool mentions(Inference const* const inference, Node const* const node)
{
    if (node == NULL)
    {
        return false;
    }
    switch (node->kind)
    {
        case NODE_TYPE_NAME:
            if (parameter_index(inference, node) >= 0)
            {
                return true;
            }
            for (size_t index = 0; index < node->as.type_name.arguments.length; index++)
            {
                if (mentions(inference, node->as.type_name.arguments.items[index]))
                {
                    return true;
                }
            }
            return false;
        case NODE_POINTER_TYPE: return mentions(inference, node->as.pointer_type.target);
        case NODE_NULLABLE_TYPE: return mentions(inference, node->as.nullable_type.target);
        case NODE_SLICE_TYPE: return mentions(inference, node->as.slice_type.item);
        case NODE_ARRAY_TYPE: return mentions(inference, node->as.array_type.item);
        case NODE_FUNCTION_TYPE:
            for (size_t index = 0; index < node->as.function_type.parameters.length; index++)
            {
                if (mentions(inference, node->as.function_type.parameters.items[index]->as.parameter.type))
                {
                    return true;
                }
            }
            return mentions(inference, node->as.function_type.result);
        default: return false;
    }
}

// Matches a written type against a value's type, binding the type parameters it uses; strict: a parameter bound
// to two types is an error (for arguments; the type expected only fills in what they leave)
static void unify(Inference* const inference, Node const* const written, Type const* const type, Node* const value, bool const strict)
{
    int const index = parameter_index(inference, written);
    if (index >= 0)
    {
        char first[TEXT_SIZE] = {0};
        char second[TEXT_SIZE] = {0};
        if (is_untyped(type))
        {
            inference->untyped[index] = inference->untyped[index] == NULL ? value : inference->untyped[index];
        }
        else if (inference->bound[index] == NULL)
        {
            inference->bound[index] = type;
        }
        else if (inference->bound[index] != type && converts(inference->bound[index], type))
        {
            inference->bound[index] = type; // the wider of the two: what the other converts to (?@Box, after @Box)
        }
        else if (inference->bound[index] != type && !converts(type, inference->bound[index]) && strict)
        {
            Token const* const name = inference->names[index];
            report_error(value->position, "%.*s is %s here, and %s before", (int)name->length, name->text, describe(type, first), describe(inference->bound[index], second));
        }
        return;
    }
    switch (written->kind)
    {
        case NODE_TYPE_NAME:
            if (type->origin != NULL && same_name(type->origin->name, written->as.type_name.name) && type->argument_count == written->as.type_name.arguments.length)
            {
                for (size_t item = 0; item < type->argument_count; item++)
                {
                    unify(inference, written->as.type_name.arguments.items[item], type->arguments[item], value, strict);
                }
            }
            return;
        case NODE_POINTER_TYPE:
            if (type->kind == TYPE_POINTER)
            {
                unify(inference, written->as.pointer_type.target, type->target, value, strict);
            }
            return;
        case NODE_NULLABLE_TYPE: unify(inference, written->as.nullable_type.target, type->kind == TYPE_NULLABLE ? type->target : type, value, strict); return;
        case NODE_SLICE_TYPE:
            if (type->kind == TYPE_SLICE)
            {
                unify(inference, written->as.slice_type.item, type->target, value, strict);
            }
            return;
        case NODE_ARRAY_TYPE:
            if (type->kind == TYPE_ARRAY)
            {
                unify(inference, written->as.array_type.item, type->target, value, strict);
            }
            return;
        case NODE_FUNCTION_TYPE:
            if (type->kind == TYPE_FUNCTION)
            {
                Nodes const* const parameters = &written->as.function_type.parameters;
                for (size_t item = 0; item < parameters->length && item < type->parameter_count; item++)
                {
                    unify(inference, parameters->items[item]->as.parameter.type, type->parameters[item], value, strict);
                }
                if (written->as.function_type.result != NULL)
                {
                    unify(inference, written->as.function_type.result, type->result, value, strict);
                }
            }
            return;
        default: return;
    }
}

// Every type parameter told, or an error that says how to tell it
static void require_bound(Inference* const inference, Symbol const* const generic, Position const position)
{
    for (size_t index = 0; index < inference->count; index++)
    {
        if (inference->bound[index] == NULL && inference->untyped[index] != NULL)
        {
            Node* const value = inference->untyped[index];
            inference->bound[index] = default_type(value, value->type);
        }
        if (inference->bound[index] == NULL)
        {
            Token const* const name = inference->names[index];
            report_error(position, "can't tell %.*s for %.*s: give a type (a let with its type, as on an argument)", (int)name->length, name->text, (int)generic->name->length, generic->name->text);
        }
    }
}

static Inference inference_for(Checker* const checker, Symbol const* const generic)
{
    Inference inference = {0};
    inference.names = generics_of(generic->declaration, &inference.count);
    inference.bound = arena_allocate(checker->arena, inference.count * sizeof(Type const*));
    inference.untyped = arena_allocate(checker->arena, inference.count * sizeof(Node*));
    return inference;
}

static void finish_value(Checker* const checker, Node* const node, Type const* const target);

// A call to a generic function: its arguments, and the type expected of it, tell the type arguments; the call is
// to that copy. A parameter whose type has no type parameter checks its argument as any call does.
static Type const* infer_call(Checker* const checker, Node* const node, Symbol* const generic, Type const* const expected)
{
    Node* const callee = node->as.call.callee;
    Node const* const declaration = generic->declaration;
    Nodes const* const parameters = &declaration->as.function.parameters;
    Nodes const* const arguments = &node->as.call.arguments;
    if (arguments->length != parameters->length)
    {
        report_error(node->position, "this takes %zu argument%s, not %zu", parameters->length, parameters->length == 1 ? "" : "s", arguments->length);
    }
    Inference inference = inference_for(checker, generic);
    bool* const finished = arena_allocate(checker->arena, (arguments->length == 0 ? 1 : arguments->length) * sizeof(bool));
    for (size_t index = 0; index < arguments->length; index++)
    {
        Node* const argument = arguments->items[index];
        Node const* const written = parameters->items[index]->as.parameter.type;
        if (!mentions(&inference, written))
        {
            Context const saved = enter_module(checker, generic->module);
            Type const* const type = resolve_type(checker, (Node*)written);
            leave_module(checker, saved);
            check_value(checker, argument, type);
            finished[index] = true;
            continue;
        }
        check_operand(checker, argument, NULL);
        unify(&inference, written, argument->type, argument, true);
    }
    if (expected != NULL && declaration->as.function.result != NULL)
    {
        unify(&inference, declaration->as.function.result, expected, node, false);
    }
    require_bound(&inference, generic, node->position);
    Symbol* const instance = instantiate_function(checker, generic, inference.bound, inference.count, node->position);
    callee->symbol = instance;
    callee->type = instance->type;
    for (size_t index = 0; index < arguments->length; index++)
    {
        if (!finished[index])
        {
            finish_value(checker, arguments->items[index], instance->type->parameters[index]);
        }
    }
    return instance->type;
}

// A generic function as a value: the fn type expected says which copy
static Symbol* infer_value(Checker* const checker, Node const* const node, Symbol* const generic, Type const* const expected)
{
    if (expected == NULL || expected->kind != TYPE_FUNCTION)
    {
        report_error(node->position, "%.*s is generic: call it, or say the fn type it's used as (let f: fn(i32) = ...)", (int)generic->name->length, generic->name->text);
    }
    Node const* const declaration = generic->declaration;
    Nodes const* const parameters = &declaration->as.function.parameters;
    Inference inference = inference_for(checker, generic);
    for (size_t index = 0; index < parameters->length && index < expected->parameter_count; index++)
    {
        unify(&inference, parameters->items[index]->as.parameter.type, expected->parameters[index], (Node*)node, false);
    }
    if (declaration->as.function.result != NULL)
    {
        unify(&inference, declaration->as.function.result, expected->result, (Node*)node, false);
    }
    require_bound(&inference, generic, node->position);
    return instantiate_function(checker, generic, inference.bound, inference.count, node->position);
}

// A written type's arguments, resolved, then the copy they make: List<i32>
static Type const* resolve_arguments(Checker* const checker, Symbol* const generic, Nodes const* const written, Position const position)
{
    Type const** const arguments = arena_allocate(checker->arena, (written->length == 0 ? 1 : written->length) * sizeof(Type const*));
    for (size_t index = 0; index < written->length; index++)
    {
        arguments[index] = resolve_type(checker, written->items[index]);
    }
    return instantiate_type(checker, generic, arguments, written->length, position);
}

// Paths: what's known on the path being checked. Facts say a place (a local, *p, a.b) isn't null, or is;
// owners say what each local owner holds. An if splits the state and joins it after; a loop compares its
// body's end with its start; an exit checks that every owner is used up.

enum OwnerState
{
    OWNER_LIVE,     // owns something: must be used up
    OWNER_EMPTY,    // known to be null, or holding nothing: nothing to free
    OWNER_GONE,     // moved or freed
    OWNER_DEFERRED, // a defer uses it up when its block exits: it can be viewed, not moved
    OWNER_SHELL,    // some owning fields were moved out: it can only be freed, or have them put back
};
typedef enum OwnerState OwnerState;

struct Owner
{
    Symbol* symbol;
    OwnerState state;
    uint64_t moved;   // OWNER_SHELL: the owning fields moved out, by index
    uint64_t emptied; // owning fields known to hold null (from its literal, take, or = null), by index
    bool covered;    // an errdefer uses it up on the error paths
    Position where;  // where it was last used up, for messages
    Scope const* scope;          // where it's declared
    Scope const* deferred_scope; // OWNER_DEFERRED: the block whose defer frees it
    Scope const* covered_scope;  // covered: the block whose errdefer frees it
    unsigned generation;         // counts its values: a view of an earlier one is dead
    bool resized;                // its last new value came from resize(&owner, n), for messages
};
typedef struct Owner Owner;

struct Fact
{
    char const* key; // the place: "s<symbol>", then ".*" for a dereference and ".name" for a field
    Symbol* root;
    bool deep;    // reached through a pointer or a field, or its root's address was taken: a call may change it
    bool is_null; // known null; otherwise known not to be
};
typedef struct Fact Fact;

struct Flow
{
    Owner* owners;
    size_t owner_count;
    size_t owner_capacity;
    Fact* facts;
    size_t fact_count;
    size_t fact_capacity;
    bool unreachable; // after a return, a break or a continue
};

static Flow* flow_new(Arena* const arena)
{
    return arena_allocate(arena, sizeof(Flow));
}

static Flow* flow_clone(Arena* const arena, Flow const* const flow)
{
    Flow* const copy = flow_new(arena);
    *copy = *flow;
    copy->owners = arena_allocate(arena, (flow->owner_capacity == 0 ? 1 : flow->owner_capacity) * sizeof(Owner));
    memcpy(copy->owners, flow->owners, flow->owner_count * sizeof(Owner));
    copy->facts = arena_allocate(arena, (flow->fact_capacity == 0 ? 1 : flow->fact_capacity) * sizeof(Fact));
    memcpy(copy->facts, flow->facts, flow->fact_count * sizeof(Fact));
    return copy;
}

static Owner* owner_of(Flow const* const flow, Symbol const* const symbol)
{
    for (size_t index = 0; index < flow->owner_count; index++)
    {
        if (flow->owners[index].symbol == symbol)
        {
            return &flow->owners[index];
        }
    }
    return NULL;
}

static void owner_add(Arena* const arena, Flow* const flow, Symbol* const symbol, OwnerState const state, Position const where, Scope const* const scope)
{
    if (flow->owner_count == flow->owner_capacity)
    {
        size_t const capacity = flow->owner_capacity == 0 ? 8 : flow->owner_capacity * 2;
        Owner* const owners = arena_allocate(arena, capacity * sizeof(Owner));
        memcpy(owners, flow->owners, flow->owner_count * sizeof(Owner));
        flow->owners = owners;
        flow->owner_capacity = capacity;
    }
    flow->owners[flow->owner_count] = (Owner){.symbol = symbol, .state = state, .moved = 0, .emptied = 0, .covered = false, .where = where, .scope = scope, .deferred_scope = NULL, .covered_scope = NULL, .generation = 0};
    flow->owner_count++;
}

static bool fact_known(Flow const* const flow, char const* const key, bool const is_null)
{
    for (size_t index = 0; key != NULL && index < flow->fact_count; index++)
    {
        if (flow->facts[index].is_null == is_null && strcmp(flow->facts[index].key, key) == 0)
        {
            return true;
        }
    }
    return false;
}

static bool key_within(char const* const key, char const* const prefix)
{
    size_t const length = strlen(prefix);
    return strncmp(key, prefix, length) == 0 && (key[length] == '\0' || key[length] == '.');
}

// Forgets what's known of a place and of everything reached through it
static void facts_forget(Flow* const flow, char const* const prefix)
{
    size_t kept = 0;
    for (size_t index = 0; index < flow->fact_count; index++)
    {
        if (!key_within(flow->facts[index].key, prefix))
        {
            flow->facts[kept] = flow->facts[index];
            kept++;
        }
    }
    flow->fact_count = kept;
}

// After a call, or a write through a pointer: what's reached through pointers or fields may have changed
static void facts_forget_deep(Flow* const flow)
{
    size_t kept = 0;
    for (size_t index = 0; index < flow->fact_count; index++)
    {
        Fact const* const fact = &flow->facts[index];
        if (!fact->deep && !fact->root->is_exposed)
        {
            flow->facts[kept] = *fact;
            kept++;
        }
    }
    flow->fact_count = kept;
}

static void fact_add(Arena* const arena, Flow* const flow, char const* const key, Symbol* const root, bool const deep, bool const is_null)
{
    facts_forget(flow, key);
    if (flow->fact_count == flow->fact_capacity)
    {
        size_t const capacity = flow->fact_capacity == 0 ? 8 : flow->fact_capacity * 2;
        Fact* const facts = arena_allocate(arena, capacity * sizeof(Fact));
        memcpy(facts, flow->facts, flow->fact_count * sizeof(Fact));
        flow->facts = facts;
        flow->fact_capacity = capacity;
    }
    flow->facts[flow->fact_count] = (Fact){.key = key, .root = root, .deep = deep, .is_null = is_null};
    flow->fact_count++;
}

static bool is_used_up(Owner const* const owner)
{
    if (owner->state != OWNER_LIVE)
    {
        return true;
    }
    // A struct value owns nothing once every owning field is known empty (moved out, or never filled); an @T
    // still has to be freed
    Type const* const type = owner->symbol->type;
    if (type->kind != TYPE_STRUCT)
    {
        return false;
    }
    for (size_t index = 0; index < type->field_count; index++)
    {
        if (owns(type->fields[index].type) && (index >= 64 || (owner->emptied & ((uint64_t)1 << index)) == 0))
        {
            return false;
        }
    }
    return true;
}

static char const* owner_name(Owner const* const owner, char* const buffer)
{
    snprintf(buffer, 64, "%.*s", (int)owner->symbol->name->length, owner->symbol->name->text);
    return buffer;
}

// Where two paths meet: what's known on both, and owners in the same state on both (or an error)
static Flow* flow_join(Arena* const arena, Flow const* const first, Flow const* const second, Position const position)
{
    if (first->unreachable)
    {
        return flow_clone(arena, second);
    }
    if (second->unreachable)
    {
        return flow_clone(arena, first);
    }
    Flow* const joined = flow_clone(arena, first);
    joined->fact_count = 0;
    for (size_t index = 0; index < first->fact_count; index++)
    {
        Fact const* const fact = &first->facts[index];
        if (fact_known(second, fact->key, fact->is_null))
        {
            joined->facts[joined->fact_count] = *fact;
            joined->fact_count++;
        }
    }
    for (size_t index = 0; index < joined->owner_count; index++)
    {
        Owner* const mine = &joined->owners[index];
        Owner const* const theirs = owner_of(second, mine->symbol);
        if (theirs == NULL)
        {
            continue;
        }
        OwnerState const a = mine->state;
        OwnerState const b = theirs->state;
        mine->covered = mine->covered && theirs->covered;
        mine->emptied &= theirs->emptied;
        mine->generation = mine->generation > theirs->generation ? mine->generation : theirs->generation;
        if (a == b && (a != OWNER_SHELL || mine->moved == theirs->moved))
        {
            continue;
        }
        // Null on one path: like what the other path has, as far as freeing goes
        if (a == OWNER_EMPTY && (b == OWNER_LIVE || b == OWNER_GONE))
        {
            *mine = *theirs;
            continue;
        }
        if (b == OWNER_EMPTY && (a == OWNER_LIVE || a == OWNER_GONE))
        {
            continue;
        }
        char name[64] = {0};
        Owner const* const used = is_used_up(mine) ? mine : theirs;
        report_error(position, "%s is used up on one path (line %zu) but not on another: both must free it, move it, or keep it", owner_name(mine, name), used->where.line);
    }
    return joined;
}

static int field_index(Type const* const type, Token const* const name)
{
    for (size_t index = 0; index < type->field_count; index++)
    {
        if (same_name(type->fields[index].name, name))
        {
            return (int)index;
        }
    }
    return -1;
}

static Owner* field_owner(Checker const* const checker, Node const* const node, int* const index)
{
    Node const* const base = node->as.field_access.value;
    if (base->kind != NODE_NAME || base->symbol == NULL)
    {
        return NULL;
    }
    Owner* const owner = owner_of(checker->flow, base->symbol);
    if (owner == NULL)
    {
        return NULL;
    }
    Type const* const type = base->type->kind == TYPE_POINTER ? base->type->target : base->type;
    *index = field_index(type, node->as.field_access.name);
    return *index < 0 ? NULL : owner;
}

// Places as keys

static char const* arena_format(Arena* const arena, char const* const pattern, ...)
{
    va_list arguments;
    va_start(arguments, pattern);
    va_list copy;
    va_copy(copy, arguments);
    int const length = vsnprintf(NULL, 0, pattern, copy);
    va_end(copy);
    char* const buffer = arena_allocate(arena, (size_t)length + 1);
    vsnprintf(buffer, (size_t)length + 1, pattern, arguments);
    va_end(arguments);
    return buffer;
}

static char const* symbol_key(Checker const* const checker, Symbol const* const symbol)
{
    return arena_format(checker->arena, "s%p", (void const*)symbol);
}

// A checked place's key (a variable, *p, a.b), its root variable, and whether it's deep; null for the rest
static char const* place_key(Checker const* const checker, Node const* const node, Symbol** const root, bool* const deep)
{
    switch (node->kind)
    {
        case NODE_NAME:
        {
            // Not checked yet when a loop's body is looked over first: no shadowing, so the name finds it
            Symbol* const symbol = node->symbol != NULL ? node->symbol : lookup(checker, node->as.leaf.token);
            if (symbol == NULL || symbol->kind != SYMBOL_VARIABLE)
            {
                return NULL;
            }
            *root = symbol;
            *deep = symbol->is_global;
            return symbol_key(checker, symbol);
        }
        case NODE_UNARY:
        {
            if (node->as.unary.operation != TOKEN_STAR)
            {
                return NULL;
            }
            char const* const inner = place_key(checker, node->as.unary.operand, root, deep);
            *deep = true;
            return inner == NULL ? NULL : arena_format(checker->arena, "%s.*", inner);
        }
        case NODE_FIELD_ACCESS:
        {
            char const* const inner = place_key(checker, node->as.field_access.value, root, deep);
            Token const* const name = node->as.field_access.name;
            *deep = true;
            return inner == NULL ? NULL : arena_format(checker->arena, "%s.%.*s", inner, (int)name->length, name->text);
        }
        default: return NULL;
    }
}

// A checked ? place known not to be null here has the type without the ?
// A place's key with its sign: what's known of it when it's known not negative
static char const* sign_key(Checker const* const checker, char const* const key)
{
    return key == NULL ? NULL : arena_format(checker->arena, "%s.+", key);
}

static void narrow(Checker const* const checker, Node* const node)
{
    if (node->type != NULL && node->type->kind == TYPE_INTEGER && node->type->is_signed && node != checker->target)
    {
        Symbol* root = NULL;
        bool deep = false;
        char const* const key = sign_key(checker, place_key(checker, node, &root, &deep));
        node->non_negative = key != NULL && fact_known(checker->flow, key, false);
        return;
    }
    if (node->type == NULL || node->type->kind != TYPE_NULLABLE || node == checker->target)
    {
        return;
    }
    Symbol* root = NULL;
    bool deep = false;
    char const* const key = place_key(checker, node, &root, &deep);
    if (key != NULL && fact_known(checker->flow, key, false))
    {
        node->type = node->type->target;
    }
}

// Types

static Symbol* type_symbol(Type const* const type)
{
    return type->declaration == NULL ? NULL : type->declaration->symbol;
}

// A struct's fields, resolved once; a struct can't hold itself (only through a pointer)
static void complete_struct(Checker* const checker, Type const* const type)
{
    Symbol* const symbol = type_symbol(type);
    if (symbol == NULL || symbol->resolution == RESOLUTION_DONE)
    {
        return;
    }
    if (symbol->resolution == RESOLUTION_UNDER_WAY)
    {
        report_error(symbol->name->position, "%s holds itself: a struct can only hold itself through a pointer", type->name);
    }
    symbol->resolution = RESOLUTION_UNDER_WAY;
    Context const saved = enter_declaration(checker, symbol);
    fill_fields(checker, (Type*)type, &symbol->declaration->as.type_declaration.type->as.struct_type.fields);
    leave_declaration(checker, saved);
    symbol->resolution = RESOLUTION_DONE;
}

// A struct's fields from their declarations
static void fill_fields(Checker* const checker, Type* const writable, Nodes const* const fields)
{
    Type const* const type = writable;
    writable->fields = arena_allocate(checker->arena, (fields->length == 0 ? 1 : fields->length) * sizeof(TypeField));
    writable->field_count = 0;
    for (size_t index = 0; index < fields->length; index++)
    {
        Node* const field = fields->items[index];
        for (size_t earlier = 0; earlier < index; earlier++)
        {
            if (same_name(fields->items[earlier]->as.field.name, field->as.field.name))
            {
                report_error(field->position, "%.*s is already a field of %s", (int)field->as.field.name->length, field->as.field.name->text, type->name);
            }
        }
        Type const* const field_type = resolve_type(checker, field->as.field.type);
        require_value_type(checker, field_type, field->as.field.type->position);
        if (type->declaration != NULL && !type->is_extern && field_type->kind == TYPE_POINTER && field_type->mark == TOKEN_AT)
        {
            report_error(field->as.field.type->position, "an owner kept in a field is ?@T (a field can be emptied): ?@%s", field_type->target->name);
        }
        forbid_closure(field_type, field->as.field.type->position);
        writable->fields[index] = (TypeField){.name = field->as.field.name, .type = field_type, .value = 0};
        writable->field_count = index + 1;
    }
}

// An enum's cases: their data, and a plain enum's numbers (from 0, or after the one given)
static void complete_enum(Checker* const checker, Type const* const type)
{
    Symbol* const symbol = type_symbol(type);
    if (symbol == NULL || symbol->resolution == RESOLUTION_DONE)
    {
        return;
    }
    if (symbol->resolution == RESOLUTION_UNDER_WAY)
    {
        report_error(symbol->name->position, "%s holds itself: an enum can only hold itself through a pointer", type->name);
    }
    symbol->resolution = RESOLUTION_UNDER_WAY;
    Nodes const* const cases = &symbol->declaration->as.type_declaration.type->as.enum_type.cases;
    if (cases->length == 0)
    {
        report_error(symbol->name->position, "an enum has at least one case");
    }
    Type* const writable = (Type*)type;
    writable->fields = arena_allocate(checker->arena, cases->length * sizeof(TypeField));
    writable->field_count = 0;
    Context const saved = enter_declaration(checker, symbol);
    __int128 next = 0;
    Node const* numbered = NULL;
    Node const* with_data = NULL;
    for (size_t index = 0; index < cases->length; index++)
    {
        Node* const item = cases->items[index];
        Token const* const name = item->as.enum_case.name;
        for (size_t earlier = 0; earlier < index; earlier++)
        {
            if (same_name(cases->items[earlier]->as.enum_case.name, name))
            {
                report_error(item->position, "%.*s is already a case of %s", (int)name->length, name->text, type->name);
            }
        }
        Type const* data = NULL;
        Node* const written = item->as.enum_case.type;
        if (written != NULL && written->kind == NODE_STRUCT_TYPE)
        {
            // Its data is a struct of its own: Expr.binary, Expr_binary_data in C (Expr_binary is the case)
            Type* const made = named_type(TYPE_STRUCT, name, NULL);
            made->name = arena_format(checker->arena, "%s.%.*s", type->name, (int)name->length, name->text);
            made->c_name = arena_format(checker->arena, "%s_%.*s_data", type->c_name, (int)name->length, name->text);
            fill_fields(checker, made, &written->as.struct_type.fields);
            data = made;
        }
        else if (written != NULL)
        {
            data = resolve_type(checker, written);
            require_value_type(checker, data, written->position);
            forbid_closure(data, written->position);
        }
        if (data != NULL)
        {
            with_data = item;
        }
        if (item->as.enum_case.value != NULL)
        {
            Node* const value = item->as.enum_case.value;
            Type const* const value_type = check_expression(checker, value, NULL);
            if (value_type->kind != TYPE_UNTYPED_INTEGER || !value->constant.is_known)
            {
                report_error(value->position, "a case's number is a constant integer");
            }
            check_fits(value, value->constant.integer, builtin_type("c_int", 5));
            next = value->constant.integer;
            numbered = item;
        }
        for (size_t earlier = 0; earlier < index; earlier++)
        {
            if (writable->fields[earlier].value == next)
            {
                report_error(item->position, "%.*s has the number of %.*s", (int)name->length, name->text, (int)writable->fields[earlier].name->length, writable->fields[earlier].name->text);
            }
        }
        writable->fields[index] = (TypeField){.name = name, .type = data, .value = next};
        writable->field_count = index + 1;
        next++;
    }
    leave_declaration(checker, saved);
    if (numbered != NULL && with_data != NULL)
    {
        report_error(numbered->position, "only an enum without data numbers its cases (they're for C)");
    }
    symbol->resolution = RESOLUTION_DONE;
}

// A type a value can have: not void, not opaque, and complete
static void require_value_type(Checker* const checker, Type const* const type, Position const position)
{
    if (type->kind == TYPE_VOID)
    {
        report_error(position, "void only goes behind a pointer (a function that returns nothing has no ->)");
    }
    if (type->kind == TYPE_OPAQUE)
    {
        report_error(position, "%s is opaque: it only goes behind a pointer", type->name);
    }
    if (type->kind == TYPE_ERROR)
    {
        report_error(position, "an error set goes after fails, not as a value's type (for now)");
    }
    if (type->kind == TYPE_NEVER)
    {
        report_error(position, "never is only a function's result (-> never): no value has it");
    }
    if (type->kind == TYPE_STRUCT)
    {
        complete_struct(checker, type);
    }
    if (type->kind == TYPE_ENUM)
    {
        complete_enum(checker, type);
    }
    if (type->kind == TYPE_ARRAY)
    {
        require_value_type(checker, type->target, position);
    }
}

// A closure lives only as a parameter: it can't outlive the call it's passed to
static void forbid_closure(Type const* const type, Position const position)
{
    if (type->kind == TYPE_FUNCTION && type->is_closure)
    {
        report_error(position, "a closure only goes in a parameter: it can't outlive the call it's passed to");
    }
}

// A function's result: a value's type, or nothing (void), or never
static Type const* resolve_result(Checker* const checker, Node* const node)
{
    if (node == NULL)
    {
        return builtin.void_type;
    }
    Type const* const result = resolve_type(checker, node);
    if (result->kind != TYPE_NEVER)
    {
        require_value_type(checker, result, node->position);
    }
    forbid_closure(result, node->position);
    return result;
}

static Type const* resolve_alias(Checker* const checker, Symbol* const symbol)
{
    if (symbol->resolution == RESOLUTION_DONE)
    {
        return symbol->type;
    }
    if (symbol->resolution == RESOLUTION_UNDER_WAY)
    {
        report_error(symbol->name->position, "%.*s is defined by itself", (int)symbol->name->length, symbol->name->text);
    }
    if (is_generic(symbol->declaration))
    {
        report_error(symbol->name->position, "%.*s is generic: give its type arguments (%.*s<...>)", (int)symbol->name->length, symbol->name->text, (int)symbol->name->length, symbol->name->text);
    }
    symbol->resolution = RESOLUTION_UNDER_WAY;
    Context const saved = enter_declaration(checker, symbol);
    symbol->type = resolve_type(checker, symbol->declaration->as.type_declaration.type);
    leave_declaration(checker, saved);
    symbol->resolution = RESOLUTION_DONE;
    return symbol->type;
}

// An error set's names: its own, then those of the sets it includes (each name once)
static void complete_error(Checker* const checker, Type* const type, Node const* const node)
{
    Symbol* const symbol = type_symbol(type);
    if (symbol != NULL && symbol->resolution == RESOLUTION_DONE)
    {
        return;
    }
    if (symbol != NULL && symbol->resolution == RESOLUTION_UNDER_WAY)
    {
        report_error(symbol->name->position, "%s includes itself", type->name);
    }
    if (symbol != NULL)
    {
        symbol->resolution = RESOLUTION_UNDER_WAY;
    }
    Context const saved = enter_module(checker, symbol != NULL ? symbol->module : checker->module);
    if (symbol == NULL)
    {
        checker->scope = saved.scope; // an error set written in place: where it's written
    }
    Nodes const* const names = &node->as.error_type.names;
    Nodes const* const includes = &node->as.error_type.includes;
    size_t capacity = names->length;
    Type const** const included = arena_allocate(checker->arena, (includes->length == 0 ? 1 : includes->length) * sizeof(Type const*));
    for (size_t index = 0; index < includes->length; index++)
    {
        Type const* const other = resolve_type(checker, includes->items[index]);
        if (other->kind != TYPE_ERROR)
        {
            report_error(includes->items[index]->position, "only an error set can be included with ..");
        }
        included[index] = other;
        capacity += other->error_count;
    }
    Token const** const all = arena_allocate(checker->arena, (capacity == 0 ? 1 : capacity) * sizeof(Token const*));
    type->error_names = all;
    type->error_count = 0;
    for (size_t index = 0; index < names->length; index++)
    {
        Token const* const name = names->items[index]->as.leaf.token;
        if (error_has(type, name))
        {
            report_error(name->position, "%.*s is in this set already", (int)name->length, name->text);
        }
        all[type->error_count] = name;
        type->error_count++;
    }
    for (size_t index = 0; index < includes->length; index++)
    {
        for (size_t member = 0; member < included[index]->error_count; member++)
        {
            Token const* const name = included[index]->error_names[member];
            if (!error_has(type, name))
            {
                all[type->error_count] = name;
                type->error_count++;
            }
        }
    }
    leave_module(checker, saved);
    if (symbol != NULL)
    {
        symbol->resolution = RESOLUTION_DONE;
    }
}

static uint64_t constant_length(Checker* const checker, Node* const node)
{
    Type const* const type = check_expression(checker, node, builtin.usize);
    if (!is_integer(type) || !node->constant.is_known)
    {
        report_error(node->position, "an array's length is a constant integer");
    }
    if (node->constant.integer <= 0 || node->constant.integer > (__int128)INT64_MAX)
    {
        report_error(node->position, "an array's length is at least 1");
    }
    node->type = builtin.usize;
    return (uint64_t)node->constant.integer;
}

// An item that owns has an empty value (null, []), so a slice's spare room and an item moved out are empty: ?@T
// or [@]T, never @T
// Whether everything a type owns can be emptied (null, []): ?@T, [@]T, and structs of those, all the way down
static bool empties(Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_NULLABLE: return true;
        case TYPE_SLICE: return true;
        case TYPE_POINTER: return type->mark != TOKEN_AT;
        case TYPE_STRUCT:
            for (size_t index = 0; index < type->field_count; index++)
            {
                if (owns(type->fields[index].type) && !empties(type->fields[index].type))
                {
                    return false;
                }
            }
            return true;
        default: return !owns(type);
    }
}

static void require_no_owner_items(Type const* const item, Position const position)
{
    if (item->kind == TYPE_POINTER && item->mark == TOKEN_AT)
    {
        report_error(position, "an owner kept as an item is ?@T (an item can be emptied): ?@%s", item->target->name != NULL ? item->target->name : "T");
    }
    if (owns(item) && !empties(item))
    {
        report_error(position, "an item that owns can be emptied: ?@T, [@]T, or a struct of those (not an enum that owns), for now");
    }
}

// What a function fails with: an error set, or null
static Type const* resolve_fails(Checker* const checker, Node* const node)
{
    if (node == NULL)
    {
        return NULL;
    }
    Type const* const fails = resolve_type(checker, node);
    if (fails->kind != TYPE_ERROR)
    {
        report_error(node->position, "fails takes an error set (error { ... }), not %s", fails->name);
    }
    return fails;
}

static Type const* resolve_type(Checker* const checker, Node* const node)
{
    switch (node->kind)
    {
        case NODE_TYPE_NAME:
        {
            Token const* const name = node->as.type_name.name;
            size_t const module_count = node->as.type_name.module_count;
            Type const* const builtin_found = module_count == 0 ? builtin_type(name->text, name->length) : NULL;
            if (builtin_found != NULL)
            {
                return builtin_found;
            }
            Symbol* symbol = NULL;
            if (module_count > 0)
            {
                // lexer.Token: a pub type of a module this one uses
                Module const* const module = used_module(checker, node->as.type_name.modules, module_count);
                if (module == NULL)
                {
                    report_error(node->position, "%s isn't used in %s (use %s;)", module_text(node->as.type_name.modules, module_count, checker->arena), checker->module->name, module_text(node->as.type_name.modules, module_count, checker->arena));
                }
                symbol = module_member(module, name);
            }
            else
            {
                symbol = lookup(checker, name);
            }
            if (symbol == NULL)
            {
                report_error(node->position, "unknown type %.*s", (int)name->length, name->text);
            }
            if (symbol->kind != SYMBOL_TYPE)
            {
                report_error(node->position, "%.*s isn't a type", (int)name->length, name->text);
            }
            bool const generic = symbol->declaration != NULL && is_generic(symbol->declaration);
            if (node->as.type_name.arguments.length > 0 && !generic)
            {
                report_error(node->position, "%.*s isn't generic: it takes no type arguments", (int)name->length, name->text);
            }
            if (generic)
            {
                if (node->as.type_name.arguments.length == 0)
                {
                    report_error(node->position, "%.*s is generic: give its type arguments (%.*s<...>)", (int)name->length, name->text, (int)name->length, name->text);
                }
                Type const* const made = resolve_arguments(checker, symbol, &node->as.type_name.arguments, node->position);
                node->symbol = made->declaration != NULL ? made->declaration->symbol : symbol;
                return made;
            }
            node->symbol = symbol;
            if (symbol->type == NULL)
            {
                return resolve_alias(checker, symbol);
            }
            if (symbol->type->kind == TYPE_ERROR)
            {
                complete_error(checker, (Type*)symbol->type, symbol->declaration->as.type_declaration.type);
            }
            return symbol->type;
        }
        case NODE_ERROR_TYPE:
        {
            static Token const anonymous = {.kind = TOKEN_IDENTIFIER, .text = "error { ... }", .length = 13};
            Type* const type = named_type(TYPE_ERROR, &anonymous, NULL);
            complete_error(checker, type, node);
            return type;
        }
        case NODE_POINTER_TYPE:
        {
            Type const* const target = resolve_type(checker, node->as.pointer_type.target);
            forbid_closure(target, node->position);
            return pointer_type(node->as.pointer_type.mark, target);
        }
        case NODE_NULLABLE_TYPE:
        {
            Type const* const target = resolve_type(checker, node->as.nullable_type.target);
            forbid_closure(target, node->position);
            if (target->kind != TYPE_POINTER && target->kind != TYPE_FUNCTION)
            {
                report_error(node->position, "? goes on a pointer or a function (a slice is never null: it's empty)");
            }
            return nullable_type(target);
        }
        case NODE_SLICE_TYPE:
        {
            Type const* const item = resolve_type(checker, node->as.slice_type.item);
            require_value_type(checker, item, node->as.slice_type.item->position);
            forbid_closure(item, node->position);
            require_no_owner_items(item, node->as.slice_type.item->position);
            return slice_type(node->as.slice_type.mark, item);
        }
        case NODE_ARRAY_TYPE:
        {
            uint64_t const length = constant_length(checker, node->as.array_type.length);
            Type const* const item = resolve_type(checker, node->as.array_type.item);
            require_value_type(checker, item, node->as.array_type.item->position);
            forbid_closure(item, node->position);
            require_no_owner_items(item, node->as.array_type.item->position);
            if (owns(item))
            {
                report_error(node->as.array_type.item->position, "an array's items don't own, for now: a [@]?@T does");
            }
            return array_type(length, item);
        }
        case NODE_STRUCT_TYPE:
            report_error(node->position, "a struct is declared on its own: type Name = struct { ... };");
        case NODE_ENUM_TYPE:
            report_error(node->position, "an enum is declared on its own: type Name = enum { ... };");
        case NODE_FUNCTION_TYPE:
        {
            Nodes const* const parameters = &node->as.function_type.parameters;
            Type const** const types = arena_allocate(checker->arena, (parameters->length == 0 ? 1 : parameters->length) * sizeof(Type const*));
            for (size_t index = 0; index < parameters->length; index++)
            {
                Node* const parameter = parameters->items[index];
                types[index] = resolve_type(checker, parameter->as.parameter.type);
                require_value_type(checker, types[index], parameter->position);
            }
            Type const* const result = resolve_result(checker, node->as.function_type.result);
            Type const* const fails = resolve_fails(checker, node->as.function_type.fails);
            if (node->as.function_type.is_closure)
            {
                return closure_type(types, parameters->length, result, fails);
            }
            return function_type(types, parameters->length, result, false, fails);
        }
        default:
            report_error(node->position, "expected a type");
    }
}

// Conversions

static bool is_slice_of(Type const* const type, TokenKind const mark, Type const* const item)
{
    return type->kind == TYPE_SLICE && type->mark == mark && type->target == item;
}

// ^ narrows to *; an owner is lent as either view
static bool mark_narrows(TokenKind const from, TokenKind const to)
{
    return from == to || (from == TOKEN_CARET && to == TOKEN_STAR) || (from == TOKEN_AT && to != TOKEN_AT);
}

// Inside a pointer or a slice: a mark may narrow only if every mark outside it is * after the conversion
static bool narrows_inside(Type const* const from, Type const* const to, bool const outside_read_only)
{
    if (from == to)
    {
        return true;
    }
    if (!outside_read_only)
    {
        return false;
    }
    if ((from->kind == TYPE_POINTER && to->kind == TYPE_POINTER) || (from->kind == TYPE_SLICE && to->kind == TYPE_SLICE))
    {
        return mark_narrows(from->mark, to->mark) && narrows_inside(from->target, to->target, to->mark == TOKEN_STAR);
    }
    if (from->kind == TYPE_NULLABLE && to->kind == TYPE_NULLABLE)
    {
        return narrows_inside(from->target, to->target, outside_read_only);
    }
    return false;
}

// A fn where a closure of the same parameters, result and fails is expected (not the other way: a closure may
// hold captures, which a function pointer can't carry)
static bool fn_as_closure(Type const* const from, Type const* const to)
{
    if (from->kind != TYPE_FUNCTION || to->kind != TYPE_FUNCTION || from->is_closure || !to->is_closure)
    {
        return false;
    }
    if (from->parameter_count != to->parameter_count || from->result != to->result || from->fails != to->fails)
    {
        return false;
    }
    for (size_t index = 0; index < from->parameter_count; index++)
    {
        if (from->parameters[index] != to->parameters[index])
        {
            return false;
        }
    }
    return true;
}

// A typed value used where to is expected, with no as: the same type, a narrower mark (^ to *), a pointer to
// void at the top, a pointer where a ? pointer is expected, or a fn where a closure is
static bool converts(Type const* const from, Type const* const to)
{
    if (from == to || fn_as_closure(from, to))
    {
        return true;
    }
    if (to->kind == TYPE_NULLABLE)
    {
        if (from->kind == TYPE_NULLABLE)
        {
            return converts(from->target, to->target);
        }
        return converts(from, to->target);
    }
    if (from->kind == TYPE_POINTER && to->kind == TYPE_POINTER)
    {
        if (!mark_narrows(from->mark, to->mark))
        {
            return false;
        }
        if (to->target->kind == TYPE_VOID)
        {
            return true;
        }
        return narrows_inside(from->target, to->target, to->mark == TOKEN_STAR);
    }
    if (from->kind == TYPE_SLICE && to->kind == TYPE_SLICE)
    {
        return mark_narrows(from->mark, to->mark) && narrows_inside(from->target, to->target, to->mark == TOKEN_STAR);
    }
    if (from->kind == TYPE_ERROR && to->kind == TYPE_ERROR)
    {
        return error_includes(to, from);
    }
    return false;
}

// The fewest and the most bits an integer type has where Cx runs (32- and 64-bit platforms, int of 32 bits):
// isize, usize and c_long change with the platform. c_char is none: its sign changes
static bool integer_bits(Type const* const type, unsigned* const least, unsigned* const most)
{
    char const* const name = type->name;
    bool const sized = strcmp(name, "isize") == 0 || strcmp(name, "usize") == 0 || strcmp(name, "c_long") == 0 || strcmp(name, "c_ulong") == 0;
    if (strcmp(name, "c_char") == 0)
    {
        return false;
    }
    *least = sized ? 32 : type->bits;
    *most = sized ? 64 : type->bits;
    return true;
}

// Whether every value of one number type is a value of another, everywhere: a bigger type of the same sign, or
// unsigned to a bigger signed one; f32 to f64. Signed to unsigned never is
static bool widens(Type const* const from, Type const* const to)
{
    if (from->kind == TYPE_FLOAT && to->kind == TYPE_FLOAT)
    {
        return from->bits <= to->bits;
    }
    unsigned from_least = 0;
    unsigned from_most = 0;
    unsigned to_least = 0;
    unsigned to_most = 0;
    if (from->kind != TYPE_INTEGER || to->kind != TYPE_INTEGER || !integer_bits(from, &from_least, &from_most) || !integer_bits(to, &to_least, &to_most))
    {
        return false;
    }
    if (from->is_signed == to->is_signed)
    {
        return from_most <= to_least;
    }
    return !from->is_signed && from_most < to_least;
}

// Whether a typed constant's value is one of another number type's: an integer that fits, or one a float holds exactly
static bool constant_fits(Node const* const node, Type const* const to)
{
    if (!node->constant.is_known || node->type->kind != TYPE_INTEGER)
    {
        return false;
    }
    __int128 const value = node->constant.integer;
    if (to->kind == TYPE_INTEGER)
    {
        return value >= integer_minimum(to) && value <= integer_maximum(to);
    }
    __int128 const exact = (__int128)1 << (to->bits == 32 ? 24 : 53);
    return to->kind == TYPE_FLOAT && value >= -exact && value <= exact;
}

// A signed integer known not negative (if x >= 0) as an unsigned type its positive values fit (isize to usize)
static bool sign_fits(Node const* const node, Type const* const to)
{
    Type const* const from = node->type;
    if (!node->non_negative || from->kind != TYPE_INTEGER || to->kind != TYPE_INTEGER || !from->is_signed || to->is_signed)
    {
        return false;
    }
    if (strcmp(from->name, "isize") == 0 && strcmp(to->name, "usize") == 0)
    {
        return true;
    }
    unsigned from_least = 0;
    unsigned from_most = 0;
    unsigned to_least = 0;
    unsigned to_most = 0;
    return integer_bits(from, &from_least, &from_most) && integer_bits(to, &to_least, &to_most) && from_most - 1 <= to_least;
}

// A number used as another number type, on its own: it widens, it's a constant that fits, or it's known not negative
static bool number_converts(Node const* const node, Type const* const to)
{
    return is_numeric(node->type) && is_numeric(to) && !is_untyped(node->type) && (widens(node->type, to) || constant_fits(node, to) || sign_fits(node, to));
}

static void check_fits(Node const* const node, __int128 const value, Type const* const type)
{
    if (value < integer_minimum(type) || value > integer_maximum(type))
    {
        char number[TEXT_SIZE] = {0};
        char minimum[TEXT_SIZE] = {0};
        char maximum[TEXT_SIZE] = {0};
        report_error(node->position, "%s doesn't fit in %s (%s to %s)", format_integer(value, number), type->name, format_integer(integer_minimum(type), minimum), format_integer(integer_maximum(type), maximum));
    }
}

static void require_value(Node const* const node)
{
    if (node->type->kind == TYPE_VOID)
    {
        report_error(node->position, "this returns nothing: it has no value");
    }
}

// The node's value used as a target: untyped constants take the type (and must fit), the rest must convert
static void convert_type(Node* const node, Type const* const target);

static void convert(Node* const node, Type const* const target)
{
    Type const* const from = node->type;
    convert_type(node, target);
    if (node->type != from)
    {
        node->converted_from = from;
    }
}

static void convert_type(Node* const node, Type const* const target)
{
    Type const* const from = node->type;
    char found[TEXT_SIZE] = {0};
    char wanted[TEXT_SIZE] = {0};
    require_value(node);
    if (from == target || from->kind == TYPE_NEVER)
    {
        return; // never: an arm that leaves fits any type
    }
    switch (from->kind)
    {
        case TYPE_UNTYPED_INTEGER:
            if (target->kind == TYPE_INTEGER)
            {
                check_fits(node, node->constant.integer, target);
                node->type = target;
                return;
            }
            if (target->kind == TYPE_FLOAT)
            {
                node->constant.number = (double)node->constant.integer;
                node->type = target;
                return;
            }
            break;
        case TYPE_UNTYPED_FLOAT:
            if (target->kind == TYPE_FLOAT)
            {
                node->type = target;
                return;
            }
            if (target->kind == TYPE_INTEGER)
            {
                report_error(node->position, "a number with a fraction never becomes an integer: write a whole number, or use as");
            }
            break;
        case TYPE_UNTYPED_STRING:
        {
            Type const* const c_string = pointer_type(TOKEN_STAR, builtin.c_char);
            if (is_slice_of(target, TOKEN_STAR, builtin.u8) || target == c_string || target == nullable_type(c_string))
            {
                node->type = target;
                return;
            }
            if (is_slice_of(target, TOKEN_CARET, builtin.u8))
            {
                report_error(node->position, "a string literal is read-only: copy it into an array to write it");
            }
            break;
        }
        case TYPE_NULL:
            if (target->kind == TYPE_NULLABLE)
            {
                node->type = target;
                return;
            }
            report_error(node->position, "null only goes where a ? type is expected, not %s", describe(target, wanted));
        default:
            if (converts(from, target))
            {
                node->type = target;
                return;
            }
            if (number_converts(node, target))
            {
                if (node->constant.is_known && from->kind == TYPE_INTEGER && target->kind == TYPE_FLOAT)
                {
                    node->constant.number = (double)node->constant.integer;
                }
                node->type = target;
                return;
            }
            break;
    }
    if (is_numeric(from) && is_numeric(target) && from->kind == TYPE_INTEGER && target->kind == TYPE_FLOAT)
    {
        report_error(node->position, "expected %s, found %s: an integer becomes a float with as", describe(target, wanted), describe(from, found));
    }
    if (is_numeric(from) && is_numeric(target) && !is_untyped(from))
    {
        char const* const test = from->kind == TYPE_INTEGER && target->kind == TYPE_INTEGER && from->is_signed && !target->is_signed ? ", or test it's >= 0 first" : "";
        report_error(node->position, "expected %s, found %s: not every %s fits in %s, so convert it with as (checked)%s", describe(target, wanted), describe(from, found), from->name, target->name, test);
    }
    report_error(node->position, "expected %s, found %s", describe(target, wanted), describe(from, found));
}

static Type const* check_operand(Checker* const checker, Node* const node, Type const* const expected)
{
    check_expression(checker, node, expected);
    require_value(node);
    return node->type;
}

static void use_up(Checker* const checker, Node const* const node, bool const is_free);
static void empty_place(Checker* const checker, Node const* const node);
static Type const* read_view(Type const* const type);
static bool zero_is_valid(Checker* const checker, Type const* const type);
static void lend(Checker* const checker, Node const* const node);

// An owner lent as a ^ may have its fields filled through it
static void lend_writable(Checker* const checker, Node const* const node, Type const* const view)
{
    Type const* const pointer = view->kind == TYPE_NULLABLE ? view->target : view;
    Owner* const owner = node->kind == NODE_NAME && node->symbol != NULL ? owner_of(checker->flow, node->symbol) : NULL;
    if (owner != NULL && (pointer->kind == TYPE_POINTER || pointer->kind == TYPE_SLICE) && pointer->mark == TOKEN_CARET)
    {
        owner->emptied = 0;
    }
}

// A value used where target is expected: converted, and if it owns, moved (to an owner) or lent (to a view)
static void check_value(Checker* const checker, Node* const node, Type const* const target)
{
    check_operand(checker, node, target);
    finish_value(checker, node, target);
}

// A checked value given where target is expected: converted, and an owner moved or lent
static void finish_value(Checker* const checker, Node* const node, Type const* const target)
{
    convert(node, target);
    Type const* const original = node->converted_from != NULL ? node->converted_from : node->type;
    if (owns(original))
    {
        if (owns(target))
        {
            use_up(checker, node, false);
        }
        else
        {
            lend(checker, node);
            lend_writable(checker, node, target);
        }
    }
}

// Places

// What a mark lets you do: ^ writes, and so does @ (you own it)
static bool writes(TokenKind const mark)
{
    return mark == TOKEN_CARET || mark == TOKEN_AT;
}

// The view a mark gives of what it points to: an owner lends a ^
static TokenKind view_mark(TokenKind const mark)
{
    return mark == TOKEN_AT ? TOKEN_CARET : mark;
}

static void capture(Checker* const checker, Node const* const node, Symbol* const symbol);

static Place place_of(Node const* const node)
{
    Place const none = {.is_place = false, .is_writable = false, .root = NULL, .why_read_only = "this isn't a variable, a field or an item"};
    switch (node->kind)
    {
        case NODE_NAME:
        {
            Symbol* const symbol = node->symbol;
            if (symbol == NULL || symbol->kind != SYMBOL_VARIABLE)
            {
                return none;
            }
            char const* const why = symbol->declaration == NULL ? "a loop's variable can't be changed" : "it's a let (declare it var to change it)";
            return (Place){.is_place = true, .is_writable = symbol->is_mutable, .root = symbol->is_global ? NULL : symbol, .why_read_only = why};
        }
        case NODE_UNARY:
            if (node->as.unary.operation != TOKEN_STAR)
            {
                return none;
            }
            return (Place){.is_place = true, .is_writable = writes(node->as.unary.operand->type->mark), .root = NULL, .why_read_only = "writing through a pointer needs a ^"};
        case NODE_FIELD_ACCESS:
        {
            Type const* const base = node->as.field_access.value->type;
            if (base->kind == TYPE_POINTER)
            {
                return (Place){.is_place = base->target->kind == TYPE_STRUCT || base->target->kind == TYPE_ENUM, .is_writable = writes(base->mark), .root = NULL, .why_read_only = "writing through a pointer needs a ^"};
            }
            if (base->kind == TYPE_STRUCT || base->kind == TYPE_ENUM)
            {
                return place_of(node->as.field_access.value);
            }
            return none;
        }
        case NODE_INDEX:
        {
            Type const* const base = node->as.index.value->type;
            if (base->kind == TYPE_SLICE)
            {
                return (Place){.is_place = true, .is_writable = writes(base->mark), .root = NULL, .why_read_only = "writing an item needs a [^] slice"};
            }
            if (base->kind == TYPE_POINTER)
            {
                return (Place){.is_place = true, .is_writable = writes(base->mark), .root = NULL, .why_read_only = "writing through a pointer needs a ^"};
            }
            return place_of(node->as.index.value);
        }
        default:
            return none;
    }
}

// The local whose memory a value shows (&local, local_array[..], or either inside a literal), or null
static Symbol* local_view(Node const* const node)
{
    switch (node->kind)
    {
        case NODE_UNARY:
            if (node->as.unary.operation == TOKEN_AMPERSAND)
            {
                return place_of(node->as.unary.operand).root;
            }
            return NULL;
        case NODE_SLICE:
            if (node->as.slice.value->type->kind == TYPE_ARRAY)
            {
                return place_of(node->as.slice.value).root;
            }
            return NULL;
        case NODE_STRUCT_LITERAL:
            for (size_t index = 0; index < node->as.struct_literal.fields.length; index++)
            {
                Symbol* const found = local_view(node->as.struct_literal.fields.items[index]->as.field_value.value);
                if (found != NULL)
                {
                    return found;
                }
            }
            return NULL;
        case NODE_ARRAY_LITERAL:
            for (size_t index = 0; index < node->as.array_literal.items.length; index++)
            {
                Symbol* const found = local_view(node->as.array_literal.items.items[index]);
                if (found != NULL)
                {
                    return found;
                }
            }
            return NULL;
        default:
            return NULL;
    }
}

// Constants

static void fold_overflow(Node const* const node)
{
    report_error(node->position, "this constant doesn't fit in 128 bits");
}

// Two untyped integer constants (or a comparison of them): the exact result
static __int128 fold_integer(Node const* const node, TokenKind const operation, __int128 const left, __int128 const right)
{
    __int128 result = 0;
    switch (operation)
    {
        case TOKEN_PLUS:
            if (__builtin_add_overflow(left, right, &result))
            {
                fold_overflow(node);
            }
            return result;
        case TOKEN_MINUS:
            if (__builtin_sub_overflow(left, right, &result))
            {
                fold_overflow(node);
            }
            return result;
        case TOKEN_STAR:
            if (__builtin_mul_overflow(left, right, &result))
            {
                fold_overflow(node);
            }
            return result;
        case TOKEN_SLASH:
        case TOKEN_PERCENT:
            if (right == 0)
            {
                report_error(node->position, "division by zero");
            }
            if (left == CONSTANT_MINIMUM && right == -1)
            {
                fold_overflow(node);
            }
            return operation == TOKEN_SLASH ? left / right : left % right;
        case TOKEN_AMPERSAND: return left & right;
        case TOKEN_BAR: return left | right;
        case TOKEN_CARET: return left ^ right;
        case TOKEN_SHIFT_LEFT:
        case TOKEN_SHIFT_RIGHT:
            if (right < 0 || right > 127)
            {
                report_error(node->position, "a shift takes 0 to 127 bits here");
            }
            if (operation == TOKEN_SHIFT_RIGHT)
            {
                return left >> right;
            }
            if (right == 127 && left != 0)
            {
                fold_overflow(node);
            }
            if (__builtin_mul_overflow(left, (__int128)1 << right, &result))
            {
                fold_overflow(node);
            }
            return result;
        case TOKEN_EQUAL: return left == right;
        case TOKEN_NOT_EQUAL: return left != right;
        case TOKEN_LESS: return left < right;
        case TOKEN_LESS_EQUAL: return left <= right;
        case TOKEN_GREATER: return left > right;
        case TOKEN_GREATER_EQUAL: return left >= right;
        default:
            report_error(node->position, "%s needs a typed operand: it works at the type's width", token_kind_name(operation));
    }
}

static double fold_float(Node const* const node, TokenKind const operation, double const left, double const right)
{
    switch (operation)
    {
        case TOKEN_PLUS: return left + right;
        case TOKEN_MINUS: return left - right;
        case TOKEN_STAR: return left * right;
        case TOKEN_SLASH:
            if (right == 0)
            {
                report_error(node->position, "division by zero");
            }
            return left / right;
        case TOKEN_EQUAL: return left == right;
        case TOKEN_NOT_EQUAL: return left != right;
        case TOKEN_LESS: return left < right;
        case TOKEN_LESS_EQUAL: return left <= right;
        case TOKEN_GREATER: return left > right;
        case TOKEN_GREATER_EQUAL: return left >= right;
        default:
            report_error(node->position, "%s doesn't take numbers with a fraction", token_kind_name(operation));
    }
}

static bool is_comparison(TokenKind const operation)
{
    return operation == TOKEN_EQUAL || operation == TOKEN_NOT_EQUAL || operation == TOKEN_LESS || operation == TOKEN_LESS_EQUAL || operation == TOKEN_GREATER || operation == TOKEN_GREATER_EQUAL;
}

static bool is_integer_only(TokenKind const operation)
{
    switch (operation)
    {
        case TOKEN_PERCENT:
        case TOKEN_PLUS_WRAP:
        case TOKEN_MINUS_WRAP:
        case TOKEN_STAR_WRAP:
        case TOKEN_AMPERSAND:
        case TOKEN_BAR:
        case TOKEN_CARET:
        case TOKEN_SHIFT_LEFT:
        case TOKEN_SHIFT_RIGHT: return true;
        default: return false;
    }
}

// Expressions

static Type const* check_name(Checker* const checker, Node* const node, Type const* const expected);

static void check_branches(Checker* const checker, Node* const node, Flow** const when_true, Flow** const when_false);

// Whether == takes values of the type (why not, if it doesn't): numbers, bools, pointers and owners (their
// addresses), fns, errors, enums without data; arrays and slices by their items; structs by their fields
static bool comparable(Checker* const checker, Type const* const type, char* const why)
{
    switch (type->kind)
    {
        case TYPE_INTEGER:
        case TYPE_FLOAT:
        case TYPE_BOOL:
        case TYPE_POINTER:
        case TYPE_ERROR: return true;
        case TYPE_NULLABLE: return type->target->kind != TYPE_FUNCTION || !type->target->is_closure;
        case TYPE_FUNCTION:
            if (type->is_closure)
            {
                snprintf(why, TEXT_SIZE, "a closure isn't compared");
                return false;
            }
            return true;
        case TYPE_ENUM:
            if (has_data(type))
            {
                snprintf(why, TEXT_SIZE, "%s has data: compare its case with is, or match it", type->name);
                return false;
            }
            return true;
        case TYPE_ARRAY:
        case TYPE_SLICE: return comparable(checker, type->target, why);
        case TYPE_STRUCT:
            complete_struct(checker, type);
            for (size_t index = 0; index < type->field_count; index++)
            {
                char inner[TEXT_SIZE] = {0};
                if (!comparable(checker, type->fields[index].type, inner))
                {
                    snprintf(why, TEXT_SIZE, "its field %.*s can't be compared (%s)", (int)type->fields[index].name->length, type->fields[index].name->text, inner);
                    return false;
                }
            }
            return true;
        default: snprintf(why, TEXT_SIZE, "it can't be compared"); return false;
    }
}

static Type const* check_binary(Checker* const checker, Node* const node, Type const* const expected)
{
    TokenKind const operation = node->as.binary.operation;
    Node* const left = node->as.binary.left;
    Node* const right = node->as.binary.right;
    char first[TEXT_SIZE] = {0};
    char second[TEXT_SIZE] = {0};
    if (operation == TOKEN_AND || operation == TOKEN_OR)
    {
        // As a value: what each side knows holds only inside it, so the paths meet again after
        Flow* when_true = NULL;
        Flow* when_false = NULL;
        check_branches(checker, node, &when_true, &when_false);
        checker->flow = flow_join(checker->arena, when_true, when_false, node->position);
        return node->type;
    }
    Type const* const hint = expected != NULL && is_numeric(expected) && !is_comparison(operation) ? expected : NULL;
    Type const* left_type = check_operand(checker, left, hint);
    Type const* right_hint = operation == TOKEN_SHIFT_LEFT || operation == TOKEN_SHIFT_RIGHT ? NULL : hint;
    if (left_type->kind == TYPE_ERROR)
    {
        right_hint = left_type; // an error's name on the right is one of the left's set
    }
    Type const* right_type = check_operand(checker, right, right_hint);

    if (operation == TOKEN_SHIFT_LEFT || operation == TOKEN_SHIFT_RIGHT)
    {
        if (!is_integer(left_type) || !is_integer(right_type))
        {
            report_error(node->position, "%s takes integers", token_kind_name(operation));
        }
        if (is_untyped(left_type) && is_untyped(right_type))
        {
            node->type = builtin.untyped_integer;
            node->constant = (Constant){.is_known = true, .integer = fold_integer(node, operation, left->constant.integer, right->constant.integer)};
            return node->type;
        }
        if (is_untyped(left_type))
        {
            convert(left, hint != NULL && hint->kind == TYPE_INTEGER ? hint : builtin.isize);
            left_type = left->type;
        }
        if (right->constant.is_known && (right->constant.integer < 0 || right->constant.integer >= (__int128)left_type->bits))
        {
            report_error(right->position, "a shift of %s takes 0 to %u bits", left_type->name, left_type->bits - 1);
        }
        if (is_untyped(right_type))
        {
            convert(right, left_type);
        }
        node->type = left_type;
        return node->type;
    }

    // Both untyped: a constant, worked out exactly
    if (is_untyped(left_type) && is_untyped(right_type))
    {
        if (!is_numeric(left_type) || !is_numeric(right_type))
        {
            report_error(node->position, "%s doesn't take %s and %s", token_kind_name(operation), describe(left_type, first), describe(right_type, second));
        }
        bool const fraction = left_type->kind == TYPE_UNTYPED_FLOAT || right_type->kind == TYPE_UNTYPED_FLOAT;
        if (fraction)
        {
            double const left_value = left_type->kind == TYPE_UNTYPED_FLOAT ? left->constant.number : (double)left->constant.integer;
            double const right_value = right_type->kind == TYPE_UNTYPED_FLOAT ? right->constant.number : (double)right->constant.integer;
            double const value = fold_float(node, operation, left_value, right_value);
            if (is_comparison(operation))
            {
                node->type = builtin.bool_type;
                node->constant = (Constant){.is_known = true, .integer = value != 0};
            }
            else
            {
                node->type = builtin.untyped_float;
                node->constant = (Constant){.is_known = true, .number = value};
            }
            return node->type;
        }
        __int128 const value = fold_integer(node, operation, left->constant.integer, right->constant.integer);
        node->type = is_comparison(operation) ? builtin.bool_type : builtin.untyped_integer;
        node->constant = (Constant){.is_known = true, .integer = value};
        return node->type;
    }

    // A string literal beside a slice: a [*]u8 (a writable slice compares with a read-only one)
    bool const equality = operation == TOKEN_EQUAL || operation == TOKEN_NOT_EQUAL;
    if (equality && left_type->kind == TYPE_UNTYPED_STRING && right_type->kind == TYPE_SLICE)
    {
        convert(left, slice_type(TOKEN_STAR, builtin.u8));
        left_type = left->type;
    }
    if (equality && right_type->kind == TYPE_UNTYPED_STRING && left_type->kind == TYPE_SLICE)
    {
        convert(right, slice_type(TOKEN_STAR, builtin.u8));
        right_type = right->type;
    }
    // One untyped: it takes the other's type
    if (is_untyped(left_type))
    {
        convert(left, right_type);
        left_type = right_type;
    }
    else if (is_untyped(right_type))
    {
        convert(right, left_type);
        right_type = left_type;
    }
    // Two number types: the narrower widens to the wider (or a constant takes the other's type)
    if (left_type != right_type && number_converts(left, right_type))
    {
        convert(left, right_type);
        left_type = right_type;
    }
    else if (left_type != right_type && number_converts(right, left_type))
    {
        convert(right, left_type);
        right_type = left_type;
    }
    Type const* operand = left_type;
    if (left_type != right_type)
    {
        bool const pointers = (operation == TOKEN_EQUAL || operation == TOKEN_NOT_EQUAL) && (converts(left_type, right_type) || converts(right_type, left_type));
        if (!pointers)
        {
            report_error(node->position, "%s takes two values of one type, not %s and %s (convert one with as)", token_kind_name(operation), describe(left_type, first), describe(right_type, second));
        }
    }

    // What each operator takes
    bool fits = false;
    if (operation == TOKEN_EQUAL || operation == TOKEN_NOT_EQUAL)
    {
        char why[TEXT_SIZE] = {0};
        fits = comparable(checker, operand, why);
        if (!fits && operand->kind == TYPE_ENUM)
        {
            report_error(node->position, "%s", why); // Value has data: ...
        }
        if (!fits)
        {
            report_error(node->position, "%s has no ==: %s", describe(operand, first), why);
        }
    }
    else if (is_comparison(operation))
    {
        fits = is_numeric(operand);
    }
    else if (is_integer_only(operation))
    {
        fits = operand->kind == TYPE_INTEGER;
    }
    else
    {
        fits = is_numeric(operand);
    }
    if (!fits)
    {
        report_error(node->position, "%s doesn't take %s", token_kind_name(operation), describe(operand, first));
    }
    if ((operation == TOKEN_SLASH || operation == TOKEN_PERCENT) && operand->kind == TYPE_INTEGER && right->constant.is_known && right->constant.integer == 0)
    {
        report_error(right->position, "division by zero");
    }
    node->type = is_comparison(operation) ? builtin.bool_type : operand;
    return node->type;
}

// What's reached through a * is read only: an owner there is seen as a * view of what it owns
static Type const* read_view(Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_POINTER: return type->mark == TOKEN_AT ? pointer_type(TOKEN_STAR, type->target) : type;
        case TYPE_SLICE: return type->mark == TOKEN_AT ? slice_type(TOKEN_STAR, type->target) : type;
        case TYPE_NULLABLE: return nullable_type(read_view(type->target));
        default: return type;
    }
}

// Whether a checked place was reached through a * (p.field with p: *T, *p, or a field of one of those)
static bool reached_read_only(Node const* const node)
{
    switch (node->kind)
    {
        case NODE_FIELD_ACCESS:
        {
            Type const* const base = node->as.field_access.value->type;
            if (base->kind == TYPE_POINTER)
            {
                return base->mark == TOKEN_STAR;
            }
            return reached_read_only(node->as.field_access.value);
        }
        case NODE_UNARY:
        {
            Type const* const operand = node->as.unary.operand->type;
            return node->as.unary.operation == TOKEN_STAR && operand->kind == TYPE_POINTER && operand->mark == TOKEN_STAR;
        }
        case NODE_INDEX:
        {
            Type const* const base = node->as.index.value->type;
            if (base->kind == TYPE_SLICE || base->kind == TYPE_POINTER)
            {
                return base->mark == TOKEN_STAR;
            }
            return reached_read_only(node->as.index.value);
        }
        default: return false;
    }
}

_Noreturn static void may_be_null(Node const* const node)
{
    report_error(node->position, "this may be null: check it first (if ... != null)");
}

// After &place: what was known of it may change through the pointer; an owner lent to be written may now own
static void address_taken(Checker* const checker, Node const* const place, bool const writable)
{
    Symbol* root = NULL;
    bool deep = false;
    char const* const key = place_key(checker, place, &root, &deep);
    if (key == NULL)
    {
        return;
    }
    facts_forget(checker->flow, key);
    if (place->kind == NODE_NAME && root->is_mutable)
    {
        root->is_exposed = true;
    }
    Owner* const owner = owner_of(checker->flow, root);
    char name[64] = {0};
    if (owner != NULL && place->kind == NODE_NAME && owner->state == OWNER_GONE)
    {
        report_error(place->position, "%s was moved or freed (line %zu)", owner_name(owner, name), owner->where.line);
    }
    if (writable && owner != NULL && place->kind == NODE_NAME)
    {
        owner->emptied = 0;
        if (owner->state == OWNER_EMPTY)
        {
            owner->state = OWNER_LIVE;
        }
    }
    if (writable && owner != NULL && place->kind == NODE_FIELD_ACCESS && place->as.field_access.value->kind == NODE_NAME)
    {
        Type const* const base = place->as.field_access.value->type;
        int const index = field_index(base->kind == TYPE_POINTER ? base->target : base, place->as.field_access.name);
        if (index >= 0 && index < 64)
        {
            owner->emptied &= ~((uint64_t)1 << index);
        }
    }
}

static Type const* check_unary(Checker* const checker, Node* const node, Type const* const expected)
{
    Node* const operand = node->as.unary.operand;
    char text[TEXT_SIZE] = {0};
    switch (node->as.unary.operation)
    {
        case TOKEN_MINUS:
        {
            Type const* const type = check_operand(checker, operand, expected);
            if (!is_numeric(type))
            {
                report_error(node->position, "- takes a number, not %s", describe(type, text));
            }
            if (type->kind == TYPE_INTEGER && !type->is_signed)
            {
                report_error(node->position, "- can't take an unsigned integer (%s)", type->name);
            }
            node->type = type;
            if (type->kind == TYPE_UNTYPED_INTEGER)
            {
                if (operand->constant.integer == CONSTANT_MINIMUM)
                {
                    fold_overflow(node);
                }
                node->constant = (Constant){.is_known = true, .integer = -operand->constant.integer};
            }
            else if (type->kind == TYPE_UNTYPED_FLOAT)
            {
                node->constant = (Constant){.is_known = true, .number = -operand->constant.number};
            }
            return node->type;
        }
        case TOKEN_BANG:
            check_value(checker, operand, builtin.bool_type);
            node->type = builtin.bool_type;
            if (operand->constant.is_known)
            {
                node->constant = (Constant){.is_known = true, .integer = !operand->constant.integer};
            }
            return node->type;
        case TOKEN_TILDE:
        {
            Type const* const type = check_operand(checker, operand, expected);
            if (!is_integer(type))
            {
                report_error(node->position, "~ takes an integer, not %s", describe(type, text));
            }
            node->type = type;
            if (type->kind == TYPE_UNTYPED_INTEGER)
            {
                node->constant = (Constant){.is_known = true, .integer = ~operand->constant.integer};
            }
            return node->type;
        }
        case TOKEN_STAR:
        {
            Type const* const type = check_operand(checker, operand, NULL);
            if (type->kind == TYPE_NULLABLE)
            {
                may_be_null(operand);
            }
            if (type->kind != TYPE_POINTER)
            {
                report_error(node->position, "* takes a pointer, not %s", describe(type, text));
            }
            if (type->target->kind == TYPE_VOID || type->target->kind == TYPE_OPAQUE)
            {
                report_error(node->position, "a pointer to %s can't be read through", type->target->name);
            }
            node->type = type->target;
            if (reached_read_only(node))
            {
                node->type = read_view(node->type);
            }
            narrow(checker, node);
            return node->type;
        }
        case TOKEN_AMPERSAND:
        {
            // The place as declared, not narrowed: what's written through the pointer has that type
            Node const* const saved = checker->target;
            checker->target = operand;
            Type const* const type = check_operand(checker, operand, NULL);
            checker->target = saved;
            if (operand->kind == NODE_NAME && operand->symbol->kind == SYMBOL_CONSTANT)
            {
                report_error(node->position, "a constant has no address: give it a type (let x: T = ...)");
            }
            Place const place = place_of(operand);
            if (!place.is_place)
            {
                report_error(node->position, "& takes a variable, a field or an item: this has no address");
            }
            node->type = pointer_type(place.is_writable ? TOKEN_CARET : TOKEN_STAR, type);
            if (operand->kind == NODE_NAME && operand->symbol->constant.is_known)
            {
                operand->symbol->is_addressed = true; // its address is its storage's
                capture(checker, operand, operand->symbol);
            }
            address_taken(checker, operand, place.is_writable);
            return node->type;
        }
        default:
            report_error(node->position, "unknown operator");
    }
}

static Type const* check_builtin(Checker* const checker, Node* const node, bool const handled);

static void made_owner(Checker* const checker, Type const* const type)
{
    if (owns(type))
    {
        checker->made++;
    }
}

// A try or a catch's block leaves: an owner made before it in the statement, not yet in a variable, would be lost
static void require_none_made(size_t const made_before, Position const position, char const* const what)
{
    if (made_before > 0)
    {
        report_error(position, "an owner made earlier in this statement would be lost if this %s leaves: put it in a variable first", what);
    }
}

// Enum.case(data)
static Type const* check_construction(Checker* const checker, Node* const node, Type const* const type)
{
    Node const* const callee = node->as.call.callee;
    Token const* const name = callee->as.field_access.name;
    bool const is_case = callee->kind == NODE_FIELD_ACCESS && callee->as.field_access.value->symbol != NULL && callee->as.field_access.value->symbol->kind == SYMBOL_TYPE;
    if (!is_case)
    {
        report_error(node->position, "%s isn't a function: it can't be called", type->name);
    }
    Type const* const data = type->fields[field_index(type, name)].type;
    if (data == NULL)
    {
        report_error(node->position, "%s.%.*s holds no data: write it without ( )", type->name, (int)name->length, name->text);
    }
    if (data->kind == TYPE_STRUCT && data->declaration == NULL)
    {
        report_error(node->position, "give %s.%.*s's fields: %s.%.*s { ... }", type->name, (int)name->length, name->text, type->name, (int)name->length, name->text);
    }
    if (node->as.call.arguments.length != 1)
    {
        report_error(node->position, "%s.%.*s takes its data: one value", type->name, (int)name->length, name->text);
    }
    check_value(checker, node->as.call.arguments.items[0], data);
    node->type = type;
    made_owner(checker, type);
    return type;
}

static Type const* check_call(Checker* const checker, Node* const node, Type const* const expected)
{
    Node* const callee = node->as.call.callee;
    bool const handled = checker->handled == node;
    checker->handled = NULL;
    if (callee->kind == NODE_NAME && is_builtin_function(callee->as.leaf.token) && lookup(checker, callee->as.leaf.token) == NULL)
    {
        return check_builtin(checker, node, handled);
    }
    checker->callee = callee;
    Type const* type = check_operand(checker, callee, NULL);
    checker->callee = NULL;
    char text[TEXT_SIZE] = {0};
    bool const generic = type->kind == TYPE_GENERIC;
    if (generic)
    {
        type = infer_call(checker, node, callee->symbol, expected); // its arguments are checked
    }
    if (type->kind == TYPE_ENUM)
    {
        return check_construction(checker, node, type);
    }
    if (type->kind == TYPE_NULLABLE)
    {
        may_be_null(callee);
    }
    if (type->kind != TYPE_FUNCTION)
    {
        Symbol const* const hidden = callee->kind == NODE_NAME && callee->symbol != NULL && !callee->symbol->is_global ? hidden_by(checker, callee->symbol) : NULL;
        if (hidden != NULL && hidden->kind == SYMBOL_FUNCTION)
        {
            report_error(node->position, "%.*s is a local here (line %zu), hiding the module's fn %.*s: rename one", (int)callee->as.leaf.token->length, callee->as.leaf.token->text, callee->symbol->name->position.line, (int)hidden->name->length, hidden->name->text);
        }
        report_error(node->position, "%s isn't a function: it can't be called", describe(type, text));
    }
    Nodes const* const arguments = &node->as.call.arguments;
    if (arguments->length < type->parameter_count || (arguments->length > type->parameter_count && !type->is_variadic))
    {
        report_error(node->position, "this takes %s%zu argument%s, not %zu", type->is_variadic ? "at least " : "", type->parameter_count, type->parameter_count == 1 ? "" : "s", arguments->length);
    }
    for (size_t index = 0; index < arguments->length && !generic; index++)
    {
        Node* const argument = arguments->items[index];
        if (index < type->parameter_count)
        {
            check_value(checker, argument, type->parameters[index]);
            continue;
        }
        // Through C's ...: numbers and pointers, each with its own type
        Type const* const passed = check_operand(checker, argument, NULL);
        switch (passed->kind)
        {
            case TYPE_UNTYPED_INTEGER:
                report_error(argument->position, "a number passed to ... needs its type (5 as c_int): C can't tell which it is");
            case TYPE_UNTYPED_FLOAT:
                convert(argument, builtin.f64);
                break;
            case TYPE_UNTYPED_STRING:
                convert(argument, pointer_type(TOKEN_STAR, builtin.c_char));
                break;
            case TYPE_INTEGER:
            case TYPE_FLOAT:
            case TYPE_BOOL:
            case TYPE_POINTER:
            case TYPE_NULLABLE:
                if (owns(passed))
                {
                    lend(checker, argument);
                }
                break;
            default:
                report_error(argument->position, "only numbers and pointers go through ..., not %s", describe(passed, text));
        }
    }
    if (type->fails != NULL)
    {
        if (!handled)
        {
            report_error(node->position, "this can fail (%s): try it, or catch it", describe(type->fails, text));
        }
        node->failure = type->fails;
    }
    facts_forget_deep(checker->flow);
    node->type = type->result;
    made_owner(checker, node->type);
    if (node->type->kind == TYPE_NEVER)
    {
        checker->flow->unreachable = true; // it doesn't come back
    }
    return node->type;
}

// x.f known to hold null, or not any more
static void set_emptied(Checker* const checker, Node const* const place, bool const empty)
{
    int index = -1;
    Owner* const owner = field_owner(checker, place, &index);
    if (owner == NULL || index >= 64)
    {
        return;
    }
    uint64_t const bit = (uint64_t)1 << index;
    owner->emptied = empty ? owner->emptied | bit : owner->emptied & ~bit;
}

// What a try or a catch is around (or the value itself)
static Node const* handled_value(Node const* const value)
{
    if (value->kind == NODE_TRY)
    {
        return value->as.try_value.value;
    }
    if (value->kind == NODE_CATCH)
    {
        return value->as.catch_value.value;
    }
    return value;
}

// The owning fields a new value starts with null in: new T { f = null }, or left out after ..
static uint64_t literal_emptied(Node const* value)
{
    value = handled_value(value);
    if (value->kind == NODE_NEW)
    {
        value = value->as.new_value.value;
    }
    if (value == NULL)
    {
        return 0;
    }
    if (value->kind != NODE_STRUCT_LITERAL || value->type == NULL || value->type->kind != TYPE_STRUCT)
    {
        return 0;
    }
    Type const* const type = value->type;
    uint64_t emptied = 0;
    for (size_t index = 0; index < type->field_count && index < 64; index++)
    {
        Node const* given = NULL;
        for (size_t field = 0; field < value->as.struct_literal.fields.length; field++)
        {
            Node const* const field_value = value->as.struct_literal.fields.items[field];
            if (same_name(field_value->as.field_value.name, type->fields[index].name))
            {
                given = field_value->as.field_value.value;
            }
        }
        if (owns(type->fields[index].type) && (given == NULL ? value->as.struct_literal.zero_rest : given->kind == NODE_NULL))
        {
            emptied |= (uint64_t)1 << index;
        }
    }
    return emptied;
}

// free, resize, take, replace and copy
// leak (safe), and the unsafe ones: slice, from_c_string, unchecked, adopt
static Type const* check_unsafe_builtin(Checker* const checker, Node* const node, Token const* const name)
{
    Nodes const* const arguments = &node->as.call.arguments;
    char text[TEXT_SIZE] = {0};
    size_t const count = is_named(name, "slice") ? 2 : 1;
    if (arguments->length != count)
    {
        report_error(node->position, "%.*s takes %zu argument%s", (int)name->length, name->text, count, count == 1 ? "" : "s");
    }
    if (!is_named(name, "leak") && checker->unsafe_depth == 0)
    {
        report_error(node->position, "%.*s is unsafe: call it inside unsafe { }", (int)name->length, name->text);
    }
    Node* const first = arguments->items[0];
    node->as.call.callee->type = builtin.void_type;
    if (is_named(name, "leak"))
    {
        // The owner gives its memory up for good: what's left is a view that never dies
        Type const* const type = check_operand(checker, first, NULL);
        Type const* const pointer = type->kind == TYPE_NULLABLE ? type->target : type;
        if ((pointer->kind != TYPE_POINTER && pointer->kind != TYPE_SLICE) || pointer->mark != TOKEN_AT)
        {
            report_error(first->position, "leak takes an owner (@T, [@]T or ?@T), not %s", describe(type, text));
        }
        use_up(checker, first, false);
        Type const* const view = pointer->kind == TYPE_POINTER ? pointer_type(TOKEN_CARET, pointer->target) : slice_type(TOKEN_CARET, pointer->target);
        node->type = type->kind == TYPE_NULLABLE ? nullable_type(view) : view;
        return node->type;
    }
    if (is_named(name, "unchecked"))
    {
        if (first->kind != NODE_INDEX)
        {
            report_error(first->position, "unchecked takes an index: unchecked(s[i])");
        }
        node->type = check_operand(checker, first, NULL);
        return node->type;
    }
    Type const* const type = check_operand(checker, first, NULL);
    bool const view = (type->kind == TYPE_POINTER || type->kind == TYPE_SLICE) && type->mark != TOKEN_AT;
    if (is_named(name, "adopt"))
    {
        // C's memory, from malloc: now an owner, freed with free
        if (!view)
        {
            report_error(first->position, "adopt takes a view (*T, ^T or a slice) of memory from malloc, not %s", describe(type, text));
        }
        node->type = type->kind == TYPE_POINTER ? pointer_type(TOKEN_AT, type->target) : slice_type(TOKEN_AT, type->target);
        made_owner(checker, node->type);
        return node->type;
    }
    if (!view || type->kind != TYPE_POINTER || type->target->kind == TYPE_VOID || type->target->kind == TYPE_OPAQUE)
    {
        report_error(first->position, "%.*s takes a pointer (*T or ^T) to items, not %s", (int)name->length, name->text, describe(type, text));
    }
    if (is_named(name, "from_c_string"))
    {
        // A C string's bytes, up to its 0
        if (type->target != builtin.c_char && type->target != builtin.u8)
        {
            report_error(first->position, "from_c_string takes a *c_char or a *u8, not %s", describe(type, text));
        }
        node->type = slice_type(TOKEN_STAR, builtin.u8);
        return node->type;
    }
    check_value(checker, arguments->items[1], builtin.usize);
    node->type = slice_type(type->mark, type->target); // slice(pointer, length)
    return node->type;
}

static Type const* check_builtin(Checker* const checker, Node* const node, bool const handled)
{
    Token const* const name = node->as.call.callee->as.leaf.token;
    bool const unsafe_list = is_named(name, "leak") || is_named(name, "slice") || is_named(name, "from_c_string") || is_named(name, "unchecked") || is_named(name, "adopt");
    if (unsafe_list && handled)
    {
        report_error(node->position, "%.*s can't fail: no try or catch", (int)name->length, name->text);
    }
    if (unsafe_list)
    {
        return check_unsafe_builtin(checker, node, name);
    }
    Nodes const* const arguments = &node->as.call.arguments;
    char text[TEXT_SIZE] = {0};
    size_t const count = is_named(name, "resize") || is_named(name, "replace") ? 2 : 1;
    if (arguments->length != count)
    {
        report_error(node->position, "%.*s takes %zu argument%s", (int)name->length, name->text, count, count == 1 ? "" : "s");
    }
    Node* const first = arguments->items[0];
    node->as.call.callee->type = builtin.void_type;
    bool const allocates = is_named(name, "resize") || is_named(name, "copy");
    if (allocates && handled)
    {
        node->failure = builtin.out_of_memory;
    }
    if (!allocates && handled)
    {
        report_error(node->position, "%.*s can't fail: no try or catch", (int)name->length, name->text);
    }
    if (is_named(name, "free"))
    {
        Type const* const type = check_operand(checker, first, NULL);
        Type const* const pointer = type->kind == TYPE_NULLABLE ? type->target : type;
        bool const value = (type->kind == TYPE_STRUCT || type->kind == TYPE_ENUM) && owns(type); // what a value owns
        if (!value && ((pointer->kind != TYPE_POINTER && pointer->kind != TYPE_SLICE) || pointer->mark != TOKEN_AT))
        {
            report_error(first->position, "free takes an owner (@T, [@]T, ?@T, or a value that owns), not %s", describe(type, text));
        }
        use_up(checker, first, true); // deep: what it owns is freed with it
        node->type = builtin.void_type;
        return node->type;
    }
    if (is_named(name, "resize"))
    {
        // resize(&place, n): the owner's buffer grows or shrinks where it is (the place is never left empty, so
        // through a view too); new items are zeros; under try, a failure leaves the old buffer
        Type const* const type = check_operand(checker, first, NULL);
        if (type->kind != TYPE_POINTER || type->mark != TOKEN_CARET || type->target->kind != TYPE_SLICE || type->target->mark != TOKEN_AT)
        {
            report_error(first->position, "resize takes where a [@]T is, to change it (resize(&items, n)), not %s", describe(type, text));
        }
        check_value(checker, arguments->items[1], builtin.usize);
        // Views of the old buffer are gone with it: a local owner's are known
        Node const* const place = first->kind == NODE_UNARY ? first->as.unary.operand : NULL;
        Owner* const owner = place != NULL && place->kind == NODE_NAME && place->symbol != NULL ? owner_of(checker->flow, place->symbol) : NULL;
        if (owner != NULL)
        {
            owner->generation++;
            owner->where = node->position;
            owner->resized = true;
        }
        node->type = builtin.void_type;
        return node->type;
    }
    if (is_named(name, "copy"))
    {
        Type const* const type = check_operand(checker, first, NULL);
        Type const* const value = type->kind == TYPE_NULLABLE ? NULL : type;
        if (value == NULL || (value->kind != TYPE_POINTER && value->kind != TYPE_SLICE) || value->target->kind == TYPE_VOID || value->target->kind == TYPE_OPAQUE)
        {
            report_error(first->position, "copy takes a pointer or a slice, not %s", describe(type, text));
        }
        if (owns(value->target))
        {
            report_error(first->position, "copy makes a shallow copy: what it copies can't own (that would free it twice)");
        }
        if (owns(type))
        {
            lend(checker, first);
        }
        node->type = value->kind == TYPE_POINTER ? pointer_type(TOKEN_AT, value->target) : slice_type(TOKEN_AT, value->target);
        made_owner(checker, node->type);
        return node->type;
    }
    // take(&place) and replace(&place, value): through a view, the place keeps a value
    Type const* const type = check_operand(checker, first, NULL);
    bool const view = type->kind == TYPE_POINTER && type->mark == TOKEN_CARET && owns(type->target);
    bool const nullable = view && type->target->kind == TYPE_NULLABLE;
    (void)nullable;
    if (!view)
    {
        report_error(first->position, "replace takes a ^ to an owner (replace(&node.next, other)), not %s", describe(type, text));
    }
    check_value(checker, arguments->items[1], type->target);
    facts_forget_deep(checker->flow);
    Node const* const place = first->kind == NODE_UNARY && first->as.unary.operation == TOKEN_AMPERSAND ? first->as.unary.operand : NULL;
    Owner* const owner = place != NULL && place->kind == NODE_NAME ? owner_of(checker->flow, place->symbol) : NULL;
    if (owner != NULL)
    {
        // What it held is out, another value in
        owner->state = OWNER_LIVE;
        owner->emptied = literal_emptied(arguments->items[1]);
        owner->generation++;
    }
    node->type = type->target;
    made_owner(checker, node->type);
    return node->type;
}

// The key of what an enum's place is known to hold: place, then .#case
static char const* case_key(Checker const* const checker, char const* const key, Token const* const name)
{
    return key == NULL ? NULL : arena_format(checker->arena, "%s.#%.*s", key, (int)name->length, name->text);
}

static Token const* case_name(Type const* const type, size_t const index)
{
    return type->kind == TYPE_ENUM ? type->fields[index].name : type->error_names[index];
}

static size_t case_count(Type const* const type)
{
    return type->kind == TYPE_ENUM ? type->field_count : type->error_count;
}

// Enum.case: a plain case, or one whose data follows (Enum.case(data), Enum.case { fields })
static Type const* check_case_value(Checker* const checker, Node* const node, Symbol* const symbol)
{
    Node* const value = node->as.field_access.value;
    Token const* const name = node->as.field_access.name;
    Type const* const type = symbol->type == NULL ? resolve_alias(checker, symbol) : symbol->type;
    if (type->kind != TYPE_ENUM)
    {
        report_error(node->position, "%s is a type: only an enum's cases are reached through it", type->name);
    }
    complete_enum(checker, type);
    value->symbol = symbol;
    value->type = type;
    int const index = field_index(type, name);
    if (index < 0)
    {
        report_error(name->position, "%s has no case %.*s", type->name, (int)name->length, name->text);
    }
    Type const* const data = type->fields[index].type;
    if (data != NULL && checker->callee != node)
    {
        if (data->kind == TYPE_STRUCT && data->declaration == NULL)
        {
            report_error(node->position, "%s.%.*s holds data: give its fields (%s.%.*s { ... })", type->name, (int)name->length, name->text, type->name, (int)name->length, name->text);
        }
        report_error(node->position, "%s.%.*s holds data: give it (%s.%.*s(...))", type->name, (int)name->length, name->text, type->name, (int)name->length, name->text);
    }
    node->type = type;
    return node->type;
}

// value.case: the data of the case the value is known to be (after is, or in a match's arm)
static Type const* check_case_data(Checker* const checker, Node* const node, Type const* const base, Type const* const type)
{
    Node const* const value = node->as.field_access.value;
    Token const* const name = node->as.field_access.name;
    int const index = field_index(type, name);
    if (index < 0)
    {
        report_error(name->position, "%s has no case %.*s", type->name, (int)name->length, name->text);
    }
    if (type->fields[index].type == NULL)
    {
        report_error(name->position, "%s.%.*s holds no data", type->name, (int)name->length, name->text);
    }
    Symbol* root = NULL;
    bool deep = false;
    char const* key = place_key(checker, value, &root, &deep);
    if (key != NULL && base->kind == TYPE_POINTER)
    {
        key = arena_format(checker->arena, "%s.*", key);
    }
    if (!fact_known(checker->flow, case_key(checker, key, name), false))
    {
        report_error(node->position, "this needs the value known to be %.*s: match it, or check it with is", (int)name->length, name->text);
    }
    node->type = type->fields[index].type;
    if (reached_read_only(node))
    {
        node->type = read_view(node->type);
    }
    return node->type;
}

static Type const* check_field_access(Checker* const checker, Node* const node)
{
    if (reach_member(checker, node) != NULL)
    {
        return check_name(checker, node, NULL);
    }
    Node* const value = node->as.field_access.value;
    if (value->kind == NODE_TYPE_NAME)
    {
        // Option<i32>.some: a case of a generic enum's copy
        Type const* const type = resolve_type(checker, value);
        if (type->declaration == NULL || type->declaration->symbol == NULL)
        {
            report_error(value->position, "only an enum's cases are reached through a type");
        }
        return check_case_value(checker, node, type->declaration->symbol);
    }
    if (value->kind == NODE_FIELD_ACCESS)
    {
        reach_member(checker, value); // lexer.Token.end: the type, through its module
    }
    if (value->kind == NODE_NAME)
    {
        Symbol* const symbol = value->symbol != NULL ? value->symbol : lookup(checker, value->as.leaf.token);
        if (symbol != NULL && symbol->kind == SYMBOL_TYPE)
        {
            return check_case_value(checker, node, symbol);
        }
    }
    Type const* const base = check_operand(checker, value, NULL);
    Token const* const name = node->as.field_access.name;
    char text[TEXT_SIZE] = {0};
    if (base->kind == TYPE_NULLABLE)
    {
        may_be_null(value);
    }
    Type const* const type = base->kind == TYPE_POINTER ? base->target : base;
    if (type->kind == TYPE_ENUM)
    {
        return check_case_data(checker, node, base, type);
    }
    if (type->kind == TYPE_STRUCT)
    {
        complete_struct(checker, type);
        for (size_t index = 0; index < type->field_count; index++)
        {
            if (same_name(type->fields[index].name, name))
            {
                Owner const* const owner = value->kind == NODE_NAME ? owner_of(checker->flow, value->symbol) : NULL;
                bool const moved = owner != NULL && owner->state == OWNER_SHELL && (owner->moved & ((uint64_t)1 << index)) != 0;
                if (moved && node != checker->target)
                {
                    report_error(node->position, "%.*s.%.*s was moved out (line %zu)", (int)value->as.leaf.token->length, value->as.leaf.token->text, (int)name->length, name->text, owner->where.line);
                }
                node->type = type->fields[index].type;
                if (reached_read_only(node))
                {
                    node->type = read_view(node->type);
                }
                narrow(checker, node);
                return node->type;
            }
        }
        report_error(name->position, "%s has no field %.*s", type->name, (int)name->length, name->text);
    }
    if ((type->kind == TYPE_SLICE || type->kind == TYPE_ARRAY) && is_named(name, "length"))
    {
        node->type = builtin.usize;
        if (type->kind == TYPE_ARRAY)
        {
            node->constant = (Constant){.is_known = true, .integer = (__int128)type->length};
        }
        return node->type;
    }
    if (type->kind == TYPE_SLICE && is_named(name, "items"))
    {
        node->type = pointer_type(view_mark(type->mark), type->target);
        return node->type;
    }
    report_error(name->position, "%s has no field %.*s", describe(type, text), (int)name->length, name->text);
}

// The array or slice an index or a slice reaches (through one pointer to an array)
static Type const* indexed(Node const* const node, Type const* const base)
{
    char text[TEXT_SIZE] = {0};
    if (base->kind == TYPE_NULLABLE)
    {
        report_error(node->position, "this may be null: check it first (if ... != null)");
    }
    Type const* const type = base->kind == TYPE_POINTER ? base->target : base;
    if (type->kind != TYPE_ARRAY && type->kind != TYPE_SLICE)
    {
        report_error(node->position, "only arrays and slices have items, not %s", describe(base, text));
    }
    if (base->kind == TYPE_POINTER && type->kind != TYPE_ARRAY)
    {
        report_error(node->position, "indexing goes through a pointer to an array, not to %s", describe(type, text));
    }
    return type;
}

static void check_index_constant(Node const* const index, Type const* const type, bool const end_included)
{
    if (type->kind == TYPE_ARRAY && index->constant.is_known)
    {
        __int128 const limit = (__int128)type->length + (end_included ? 1 : 0);
        if (index->constant.integer >= limit)
        {
            char number[TEXT_SIZE] = {0};
            report_error(index->position, "%s is past the end of an array of %llu", format_integer(index->constant.integer, number), (unsigned long long)type->length);
        }
    }
}

static Type const* check_index(Checker* const checker, Node* const node)
{
    Type const* const base = check_operand(checker, node->as.index.value, NULL);
    Type const* const type = indexed(node, base);
    check_value(checker, node->as.index.index, builtin.usize);
    check_index_constant(node->as.index.index, type, false);
    node->type = type->target;
    if (node != checker->target && reached_read_only(node))
    {
        node->type = read_view(node->type); // an owner through a * is seen as a * view
    }
    return node->type;
}

static Type const* check_slice(Checker* const checker, Node* const node)
{
    Node* const value = node->as.slice.value;
    Type const* const base = check_operand(checker, value, NULL);
    Type const* const type = indexed(node, base);
    TokenKind mark = TOKEN_STAR;
    if (base->kind == TYPE_SLICE || base->kind == TYPE_POINTER)
    {
        mark = view_mark(base->mark);
        if (owns(base))
        {
            lend(checker, value);
        }
    }
    else
    {
        Place const place = place_of(value);
        if (!place.is_place)
        {
            report_error(node->position, "slicing an array needs it in a variable or a field");
        }
        mark = place.is_writable ? TOKEN_CARET : TOKEN_STAR;
    }
    Node* const start = node->as.slice.start;
    Node* const end = node->as.slice.end;
    if (start != NULL)
    {
        check_value(checker, start, builtin.usize);
        check_index_constant(start, type, true);
    }
    if (end != NULL)
    {
        check_value(checker, end, builtin.usize);
        check_index_constant(end, type, !node->as.slice.closed);
    }
    if (start != NULL && end != NULL && start->constant.is_known && end->constant.is_known && start->constant.integer > end->constant.integer + (node->as.slice.closed ? 1 : 0))
    {
        report_error(node->position, "a slice's start comes before its end");
    }
    node->type = slice_type(mark, type->target);
    return node->type;
}

// A value cut to a type's bits, two's complement: what as% gives
static __int128 wrap_integer(__int128 const value, Type const* const type)
{
    unsigned __int128 const mask = type->bits >= 128 ? ~(unsigned __int128)0 : (((unsigned __int128)1 << type->bits) - 1);
    unsigned __int128 const bits = (unsigned __int128)value & mask;
    if (type->is_signed && (bits >> (type->bits - 1)) != 0)
    {
        return (__int128)bits - ((__int128)1 << type->bits);
    }
    return (__int128)bits;
}

// value as% T: integers only, cut to T's bits, never checked
static Type const* check_wrapping_cast(Node* const node, Node* const value, Type const* const type, Type const* const target)
{
    if (!is_integer(type) || target->kind != TYPE_INTEGER)
    {
        report_error(node->position, "as%% takes integers: it cuts an integer's bits (x as%% u8)");
    }
    if (is_untyped(type))
    {
        value->type = builtin.isize; // never written in C: the cast of a constant is folded
        if (value->constant.integer > INT64_MAX)
        {
            value->type = builtin.u64;
        }
    }
    if (value->constant.is_known)
    {
        node->constant = (Constant){.is_known = true, .integer = wrap_integer(value->constant.integer, target)};
    }
    return target;
}

// A typed constant converted with as: checked when compiling, and a constant
static void fold_cast(Node* const node, Node const* const value, Type const* const type, Type const* const target)
{
    Constant const constant = value->constant;
    if (!constant.is_known)
    {
        return;
    }
    if (type->kind == TYPE_FLOAT && target->kind == TYPE_INTEGER)
    {
        __int128 const whole = (__int128)constant.number;
        check_fits(value, whole, target);
        node->constant = (Constant){.is_known = true, .integer = whole};
        return;
    }
    if (target->kind == TYPE_INTEGER)
    {
        check_fits(value, constant.integer, target); // an integer, a bool (0 or 1), an enum's case
        node->constant = constant;
        return;
    }
    if (target->kind == TYPE_FLOAT)
    {
        double const number = type->kind == TYPE_FLOAT ? constant.number : (double)constant.integer;
        node->constant = (Constant){.is_known = true, .number = number};
    }
}

static Type const* check_cast(Checker* const checker, Node* const node)
{
    Type const* const target = resolve_type(checker, node->as.cast.type);
    Node* const value = node->as.cast.value;
    Type const* const type = check_operand(checker, value, NULL);
    char from[TEXT_SIZE] = {0};
    char to[TEXT_SIZE] = {0};
    node->type = target;
    if (node->as.cast.wraps)
    {
        return check_wrapping_cast(node, value, type, target);
    }
    if (type->kind == TYPE_UNTYPED_INTEGER && (target->kind == TYPE_INTEGER || target->kind == TYPE_FLOAT))
    {
        convert(value, target);
        node->constant = value->constant;
        return target;
    }
    if (type->kind == TYPE_UNTYPED_FLOAT && target->kind == TYPE_FLOAT)
    {
        convert(value, target);
        node->constant = value->constant;
        return target;
    }
    if (type->kind == TYPE_UNTYPED_FLOAT && target->kind == TYPE_INTEGER)
    {
        __int128 const whole = (__int128)value->constant.number;
        check_fits(value, whole, target);
        value->type = builtin.f64;
        node->constant = (Constant){.is_known = true, .integer = whole};
        return target;
    }
    if (type == target)
    {
        node->constant = value->constant;
        return target;
    }
    bool const numbers = (type->kind == TYPE_INTEGER || type->kind == TYPE_FLOAT) && (target->kind == TYPE_INTEGER || target->kind == TYPE_FLOAT);
    bool const from_bool = type->kind == TYPE_BOOL && target->kind == TYPE_INTEGER;
    bool const from_enum = type->kind == TYPE_ENUM && !has_data(type) && target->kind == TYPE_INTEGER;
    if (numbers || from_bool || from_enum)
    {
        fold_cast(node, value, type, target);
        return target;
    }
    if (target->kind == TYPE_BOOL && is_numeric(type))
    {
        report_error(node->position, "a number doesn't become a bool: compare it (x != 0)");
    }
    bool const from_pointer = type->kind == TYPE_POINTER || type->kind == TYPE_NULLABLE;
    bool const to_pointer = target->kind == TYPE_POINTER || target->kind == TYPE_NULLABLE;
    if ((from_pointer && (to_pointer || target->kind == TYPE_INTEGER)) || (to_pointer && type->kind == TYPE_INTEGER))
    {
        if (checker->unsafe_depth == 0)
        {
            report_error(node->position, "a cast of a pointer is unsafe: put it inside unsafe { }");
        }
        if (owns(type) || owns(target))
        {
            report_error(node->position, "an owner isn't cast: leak it to a view first, or adopt the view after");
        }
        return target;
    }
    report_error(node->position, "%s doesn't convert to %s", describe(type, from), describe(target, to));
}

// Whether zero is a valid value of the type: what .. may fill a field or an item with
static bool zero_is_valid(Checker* const checker, Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_BOOL:
        case TYPE_INTEGER:
        case TYPE_FLOAT:
        case TYPE_NULLABLE:
        case TYPE_SLICE: return true;
        case TYPE_ARRAY: return zero_is_valid(checker, type->target);
        case TYPE_STRUCT:
            complete_struct(checker, type);
            for (size_t index = 0; index < type->field_count; index++)
            {
                if (!zero_is_valid(checker, type->fields[index].type))
                {
                    return false;
                }
            }
            return true;
        default: return false;
    }
}

static Type const* check_struct_literal(Checker* const checker, Node* const node)
{
    // Its path: the modules (the longest that's used here), the type, maybe a case
    Token const** const path = node->as.struct_literal.path;
    size_t const length = node->as.struct_literal.path_length;
    Symbol const* const root = lookup(checker, path[0]);
    Module const* module = NULL;
    size_t modules = 0;
    for (size_t count = length - 1; root != NULL && root->kind == SYMBOL_MODULE && count >= 1 && module == NULL; count--)
    {
        module = used_module(checker, path, count);
        modules = module != NULL ? count : 0;
    }
    if (root != NULL && root->kind == SYMBOL_MODULE && module == NULL)
    {
        report_error(node->position, "%.*s is a module: a literal names one of its types", (int)path[0]->length, path[0]->text);
    }
    if (length - modules > 2)
    {
        report_error(node->position, "a literal names a type, or an enum's case (Type.case { ... })");
    }
    node->as.struct_literal.type_name = path[modules];
    node->as.struct_literal.case_name = length - modules > 1 ? path[modules + 1] : NULL;
    Token const* const name = node->as.struct_literal.type_name;
    Symbol* const symbol = module != NULL ? module_member(module, name) : lookup(checker, name);
    if (symbol == NULL || symbol->kind != SYMBOL_TYPE)
    {
        report_error(node->position, "unknown type %.*s", (int)name->length, name->text);
    }
    Nodes const* const arguments = &node->as.struct_literal.arguments;
    bool const generic = symbol->declaration != NULL && is_generic(symbol->declaration);
    if (arguments->length > 0 && !generic)
    {
        report_error(node->position, "%.*s isn't generic: it takes no type arguments", (int)name->length, name->text);
    }
    if (generic && (arguments->length == 0 || node->as.struct_literal.generic_at != modules + 1))
    {
        report_error(node->position, "%.*s is generic: give its type arguments (%.*s<...> { ... })", (int)name->length, name->text, (int)name->length, name->text);
    }
    Type const* const named = generic ? resolve_arguments(checker, symbol, arguments, node->position) : symbol->type == NULL ? resolve_alias(checker, symbol)
                                                                                                                             : symbol->type;
    Type const* type = named;
    Token const* const case_token = node->as.struct_literal.case_name;
    if (case_token != NULL)
    {
        // Enum.case { fields }: the case's data is a struct
        if (named->kind != TYPE_ENUM)
        {
            report_error(node->position, "%.*s isn't an enum", (int)name->length, name->text);
        }
        complete_enum(checker, named);
        int const index = field_index(named, case_token);
        if (index < 0)
        {
            report_error(case_token->position, "%s has no case %.*s", named->name, (int)case_token->length, case_token->text);
        }
        type = named->fields[index].type;
        if (type == NULL || type->kind != TYPE_STRUCT)
        {
            report_error(node->position, "%s.%.*s's data has no fields", named->name, (int)case_token->length, case_token->text);
        }
    }
    if (type->kind != TYPE_STRUCT)
    {
        report_error(node->position, "%.*s isn't a struct", (int)name->length, name->text);
    }
    complete_struct(checker, type);
    Nodes const* const values = &node->as.struct_literal.fields;
    for (size_t index = 0; index < values->length; index++)
    {
        Node* const value = values->items[index];
        Token const* const field_name = value->as.field_value.name;
        for (size_t earlier = 0; earlier < index; earlier++)
        {
            if (same_name(values->items[earlier]->as.field_value.name, field_name))
            {
                report_error(value->position, "%.*s is given twice", (int)field_name->length, field_name->text);
            }
        }
        Type const* field_type = NULL;
        for (size_t field = 0; field < type->field_count; field++)
        {
            if (same_name(type->fields[field].name, field_name))
            {
                field_type = type->fields[field].type;
            }
        }
        if (field_type == NULL)
        {
            report_error(value->position, "%s has no field %.*s", type->name, (int)field_name->length, field_name->text);
        }
        check_value(checker, value->as.field_value.value, field_type);
    }
    for (size_t field = 0; field < type->field_count; field++)
    {
        bool given = false;
        for (size_t index = 0; index < values->length; index++)
        {
            given = given || same_name(values->items[index]->as.field_value.name, type->fields[field].name);
        }
        if (given)
        {
            continue;
        }
        Token const* const missing = type->fields[field].name;
        if (!node->as.struct_literal.zero_rest)
        {
            report_error(node->position, "%.*s isn't given: give every field, or end with .. for zeros", (int)missing->length, missing->text);
        }
        if (!zero_is_valid(checker, type->fields[field].type))
        {
            report_error(node->position, "%.*s can't be zero (a pointer that can't be null): give it", (int)missing->length, missing->text);
        }
    }
    node->type = named->kind == TYPE_ENUM ? named : type;
    if (named->kind == TYPE_ENUM)
    {
        made_owner(checker, named);
    }
    return node->type;
}

static Type const* check_array_literal(Checker* const checker, Node* const node, Type const* const expected)
{
    Nodes const* const items = &node->as.array_literal.items;
    if (expected != NULL && expected->kind == TYPE_SLICE && items->length == 0 && !node->as.array_literal.zero_rest)
    {
        node->type = expected;
        return expected;
    }
    if (expected == NULL || expected->kind != TYPE_ARRAY)
    {
        report_error(node->position, "an array literal needs a known array type: give the variable one ([3]i32)");
    }
    for (size_t index = 0; index < items->length; index++)
    {
        check_value(checker, items->items[index], expected->target);
    }
    if (items->length > expected->length)
    {
        report_error(node->position, "%zu items don't fit in an array of %llu", items->length, (unsigned long long)expected->length);
    }
    if (items->length < expected->length)
    {
        if (!node->as.array_literal.zero_rest)
        {
            report_error(node->position, "%zu items for an array of %llu: give them all, or end with .. for zeros", items->length, (unsigned long long)expected->length);
        }
        if (!zero_is_valid(checker, expected->target))
        {
            report_error(node->position, "the other items can't be zero: give them all");
        }
    }
    node->type = expected;
    return expected;
}

static void resolve_global(Checker* const checker, Symbol* const symbol);
static void check_block(Checker* const checker, Node* const block);

// Whether a symbol is declared in a scope between here and boundary (boundary excluded)
static bool declared_since(Checker const* const checker, Symbol const* const symbol, Scope const* const boundary)
{
    for (Scope const* scope = checker->scope; scope != NULL && scope != boundary; scope = scope->parent)
    {
        for (Symbol const* other = scope->symbols; other != NULL; other = other->next)
        {
            if (other == symbol)
            {
                return true;
            }
        }
    }
    return false;
}

static bool is_captured(Checker const* const checker, Symbol const* const symbol)
{
    return checker->lambda != NULL && !symbol->is_global && !declared_since(checker, symbol, checker->lambda->boundary);
}

// A local from outside the lambdas being checked: each of them captures it, by reference
static void capture(Checker* const checker, Node const* const node, Symbol* const symbol)
{
    if (!is_captured(checker, symbol))
    {
        return;
    }
    if (owns(symbol->type) && node == checker->target)
    {
        report_error(node->position, "a lambda can't give an owner it captures a new value: it's lent to the lambda");
    }
    symbol->is_exposed = true; // calls may change it, through the lambda
    for (Lambda* lambda = checker->lambda; lambda != NULL; lambda = lambda->outer)
    {
        if (declared_since(checker, symbol, lambda->boundary))
        {
            break;
        }
        Node* const owner = lambda->node;
        bool known = false;
        for (size_t index = 0; index < owner->as.function.capture_count; index++)
        {
            known = known || owner->as.function.captures[index] == symbol;
        }
        if (known)
        {
            continue;
        }
        if (owner->as.function.capture_count == lambda->capture_capacity)
        {
            size_t const capacity = lambda->capture_capacity == 0 ? 4 : lambda->capture_capacity * 2;
            Symbol** const grown = arena_allocate(checker->arena, capacity * sizeof(Symbol*));
            if (owner->as.function.capture_count > 0)
            {
                memcpy(grown, owner->as.function.captures, owner->as.function.capture_count * sizeof(Symbol*));
            }
            owner->as.function.captures = grown;
            lambda->capture_capacity = capacity;
        }
        owner->as.function.captures[owner->as.function.capture_count] = symbol;
        owner->as.function.capture_count++;
    }
}

static Type const* check_name(Checker* const checker, Node* const node, Type const* const expected)
{
    Token const* const name = node->as.leaf.token;
    Symbol* const symbol = node->symbol != NULL ? node->symbol : lookup(checker, name); // set: reached through its module
    if (symbol == NULL && expected != NULL && expected->kind == TYPE_ERROR && error_has(expected, name))
    {
        node->type = expected; // an error's name: a value of the set it's expected in
        return node->type;
    }
    if (symbol == NULL)
    {
        report_error(node->position, "unknown name %.*s", (int)name->length, name->text);
    }
    node->symbol = symbol;
    symbol->is_used = true;
    switch (symbol->kind)
    {
        case SYMBOL_TYPE:
            report_error(node->position, "%.*s is a type, not a value", (int)name->length, name->text);
        case SYMBOL_MODULE:
            report_error(node->position, "%.*s is a module: reach one of its pub names (%.*s.name)", (int)name->length, name->text, (int)name->length, name->text);
        case SYMBOL_FUNCTION:
            if (is_generic(symbol->declaration) && checker->callee == node)
            {
                static Type const generic_type = {.kind = TYPE_GENERIC, .name = "generic", .c_name = "generic"};
                node->type = &generic_type; // the call tells which copy
                return node->type;
            }
            if (is_generic(symbol->declaration))
            {
                Symbol* const instance = infer_value(checker, node, symbol, expected);
                node->symbol = instance;
                node->type = instance->type;
                return node->type;
            }
            if (symbol->declaration->as.function.is_unsafe && checker->callee != node)
            {
                report_error(node->position, "%.*s is an unsafe fn: it's called, not used as a value", (int)name->length, name->text);
            }
            if (symbol->declaration->as.function.is_unsafe && checker->unsafe_depth == 0)
            {
                report_error(node->position, "%.*s is an unsafe fn: call it inside unsafe { }", (int)name->length, name->text);
            }
            node->type = symbol->type;
            return node->type;
        case SYMBOL_VARIABLE:
        case SYMBOL_CONSTANT:
            if (symbol->is_global && !symbol->is_extern)
            {
                resolve_global(checker, symbol);
            }
            node->type = symbol->type;
            if (symbol->constant.is_known)
            {
                node->constant = symbol->constant; // a lambda needn't capture a constant: C has its value
            }
            else
            {
                capture(checker, node, symbol);
            }
            Owner const* const owner = owner_of(checker->flow, symbol);
            if (owner != NULL && owner->state == OWNER_GONE && node != checker->target)
            {
                report_error(node->position, "%.*s was moved or freed (line %zu)", (int)name->length, name->text, owner->where.line);
            }
            Owner const* const viewed = symbol->lent_from == NULL ? NULL : owner_of(checker->flow, symbol->lent_from);
            if (symbol->lent_from != NULL && viewed == NULL)
            {
                Token const* const other = symbol->lent_from->name;
                report_error(node->position, "%.*s views %.*s, which has gone out of scope", (int)name->length, name->text, (int)other->length, other->text);
            }
            if (viewed != NULL && (viewed->state == OWNER_GONE || viewed->generation != symbol->lent_generation))
            {
                Token const* const other = symbol->lent_from->name;
                report_error(node->position, "%.*s views %.*s, which was %s (line %zu)", (int)name->length, name->text, (int)other->length, other->text, viewed->state == OWNER_GONE || !viewed->resized ? "moved or freed" : "resized", viewed->where.line);
            }
            narrow(checker, node);
            return node->type;
    }
    return NULL;
}

// new T { ... }: an @T; new [n]T: a [@]T of zeros. Out of memory stops the program, unless under try or catch.
static Type const* check_new(Checker* const checker, Node* const node)
{
    bool const handled = checker->handled == node;
    checker->handled = NULL;
    if (node->as.new_value.value != NULL)
    {
        Type const* const type = check_expression(checker, node->as.new_value.value, NULL);
        node->type = pointer_type(TOKEN_AT, type);
    }
    else
    {
        check_value(checker, node->as.new_value.length, builtin.usize);
        Type const* const item = resolve_type(checker, node->as.new_value.item);
        require_value_type(checker, item, node->as.new_value.item->position);
        require_no_owner_items(item, node->as.new_value.item->position);
        node->type = slice_type(TOKEN_AT, item);
    }
    if (handled)
    {
        node->failure = builtin.out_of_memory;
    }
    made_owner(checker, node->type); // after its fields: if one of them fails, the emitted C frees the allocation
    return node->type;
}

static void check_exit(Checker* const checker, Scope const* const until, Position const position, bool const on_error, char const* const what);

// What try and catch go around: a call that can fail, or an allocation
static void check_failing(Checker* const checker, Node* const value, Type const* const expected, char const* const word)
{
    bool const fits = value->kind == NODE_CALL || value->kind == NODE_NEW;
    if (!fits)
    {
        report_error(value->position, "%s goes on a call that can fail, or on new", word);
    }
    checker->handled = value;
    check_expression(checker, value, expected);
    checker->handled = NULL;
    if (value->failure == NULL)
    {
        report_error(value->position, "this can't fail: no %s", word);
    }
}

// try value: on an error, the defers and errdefers run and the error goes up
static Type const* check_try(Checker* const checker, Node* const node, Type const* const expected)
{
    Node* const value = node->as.try_value.value;
    char text[TEXT_SIZE] = {0};
    char other[TEXT_SIZE] = {0};
    if (checker->defer_mode != DEFER_NONE)
    {
        report_error(node->position, "a defer can't leave its block: no try in it");
    }
    size_t const made_before = checker->made;
    check_failing(checker, value, expected, "try");
    require_none_made(made_before, node->position, "try");
    if (checker->fails == NULL)
    {
        report_error(node->position, "try passes %s up, but this function can't fail: say fails, or catch it", describe(value->failure, text));
    }
    if (!error_includes(checker->fails, value->failure))
    {
        report_error(node->position, "try passes %s up, but this function fails with %s", describe(value->failure, text), describe(checker->fails, other));
    }
    check_exit(checker, NULL, node->position, true, "try (on its error path)");
    node->type = value->type;
    return node->type;
}

// value catch fallback; value catch name { ... }, whose block leaves
static Type const* check_catch(Checker* const checker, Node* const node, Type const* const expected)
{
    Node* const value = node->as.catch_value.value;
    Node* const fallback = node->as.catch_value.fallback;
    check_failing(checker, value, expected, "catch");
    node->type = value->type;
    Flow* const success = checker->flow;
    checker->flow = flow_clone(checker->arena, success);
    if (node->as.catch_value.name != NULL)
    {
        size_t const made_before = checker->made - (owns(value->type) ? 1 : 0); // the value itself isn't made on failure
        require_none_made(made_before, node->position, "catch's block");
        checker->made = 0;
        push_scope(checker);
        Symbol* const error = declare(checker, SYMBOL_VARIABLE, node->as.catch_value.name, NULL);
        error->type = value->failure;
        error->resolution = RESOLUTION_DONE;
        node->symbol = error;
        if (value->type->kind == TYPE_VOID)
        {
            check_block(checker, fallback); // nothing to replace: it ends, or leaves
        }
        else
        {
            check_block_value(checker, fallback, value->type); // the value in place of the one that failed, or it leaves
        }
        pop_scope(checker);
        checker->flow = flow_join(checker->arena, success, checker->flow, node->position);
        checker->made = made_before + (owns(value->type) ? 1 : 0);
        return node->type;
    }
    if (value->type->kind == TYPE_VOID)
    {
        report_error(node->position, "this gives no value to replace: catch e { ... }");
    }
    check_value(checker, fallback, value->type);
    checker->flow = flow_join(checker->arena, success, checker->flow, node->position);
    return node->type;
}

static void check_condition(Checker* const checker, Node* const condition, Flow** const when_true, Flow** const when_false);
static void end_scope(Checker* const checker);

// The type a value without one to go by takes: isize, f64, [*]u8
static Type const* default_type(Node const* const node, Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_UNTYPED_INTEGER: return builtin.isize;
        case TYPE_UNTYPED_FLOAT: return builtin.f64;
        case TYPE_UNTYPED_STRING: return slice_type(TOKEN_STAR, builtin.u8);
        case TYPE_NULL: report_error(node->position, "null needs a type to go by");
        default: return type;
    }
}

// The value an arm or a block gives: converted to what's wanted, or, with nothing to go by, with its own type
// (an untyped one takes the default); an owner moves into it
static Type const* give_value(Checker* const checker, Node* const node, Type const* const wanted)
{
    if (wanted != NULL)
    {
        check_value(checker, node, wanted);
        return node->type;
    }
    Type const* const type = check_operand(checker, node, NULL);
    if (is_untyped(type))
    {
        convert(node, default_type(node, type));
    }
    if (owns(node->type))
    {
        use_up(checker, node, false);
    }
    return node->type;
}

// One arm of an if or a match giving a value: the first that doesn't leave gives the type, if none was expected
static void give_arm(Checker* const checker, Node* const arm, Type const** const type, Type const* const expected)
{
    Type const* const wanted = *type != NULL ? *type : expected;
    Type const* const got = arm->kind == NODE_BLOCK ? check_block_value(checker, arm, wanted) : give_value(checker, arm, wanted);
    if (*type == NULL && got->kind != TYPE_NEVER)
    {
        *type = got;
    }
}

static void check_body(Checker* const checker, Node* const node, Type const* const type, Token const* const name);

// fn(parameters) -> T { ... } written in place: a plain fn if it captures nothing, else a closure, which only goes
// to a closure parameter
static Type const* check_lambda(Checker* const checker, Node* const node, Type const* const expected)
{
    Nodes const* const parameters = &node->as.function.parameters;
    Type const** const types = arena_allocate(checker->arena, (parameters->length == 0 ? 1 : parameters->length) * sizeof(Type const*));
    for (size_t index = 0; index < parameters->length; index++)
    {
        Node* const parameter = parameters->items[index];
        types[index] = resolve_type(checker, parameter->as.parameter.type);
        require_value_type(checker, types[index], parameter->as.parameter.type->position);
    }
    Type const* const result = resolve_result(checker, node->as.function.result);
    Type const* const fails = resolve_fails(checker, node->as.function.fails);
    Type const* const plain = function_type(types, parameters->length, result, false, fails);
    // Its own function: what's being checked outside it waits
    Checker const saved = *checker;
    Lambda lambda = {.outer = checker->lambda, .boundary = checker->scope, .node = node, .capture_capacity = 0};
    checker->lambda = &lambda;
    checker->loops = NULL;
    checker->defer_mode = DEFER_NONE;
    checker->handled = NULL;
    checker->target = NULL;
    checker->callee = NULL;
    checker->made = 0;
    check_body(checker, node, plain, NULL);
    Scope* const scope = checker->scope;
    *checker = saved;
    checker->scope = scope;
    bool const captures = node->as.function.capture_count > 0;
    bool const wants_closure = expected != NULL && expected->kind == TYPE_FUNCTION && expected->is_closure;
    Token const* const first = captures ? node->as.function.captures[0]->name : NULL;
    if (captures && expected != NULL && expected->kind == TYPE_FUNCTION && !expected->is_closure)
    {
        report_error(node->position, "this lambda captures %.*s, so it's a closure, not a fn: the parameter must be closure(...)", (int)first->length, first->text);
    }
    if (captures && !wants_closure)
    {
        report_error(node->position, "this lambda captures %.*s: it goes straight to a closure parameter", (int)first->length, first->text);
    }
    node->type = wants_closure ? closure_type(types, parameters->length, result, fails) : plain;
    return node->type;
}

// value is case
static Type const* check_is(Checker* const checker, Node* const node)
{
    Type const* const base = check_operand(checker, node->as.is_case.value, NULL);
    Type const* const type = base->kind == TYPE_POINTER ? base->target : base;
    Token const* const name = node->as.is_case.name;
    if (type->kind != TYPE_ENUM)
    {
        char text[TEXT_SIZE] = {0};
        report_error(node->position, "is asks an enum's case, and %s isn't an enum", describe(base, text));
    }
    if (field_index(type, name) < 0)
    {
        report_error(name->position, "%s has no case %.*s", type->name, (int)name->length, name->text);
    }
    node->type = builtin.bool_type;
    return node->type;
}

// if c { a } else { b } as a value: every arm gives one (or leaves)
static Type const* check_if_value(Checker* const checker, Node* const node, Type const* const expected)
{
    if (node->as.if_statement.otherwise == NULL)
    {
        report_error(node->position, "an if that gives a value needs an else");
    }
    Flow* when_true = NULL;
    Flow* when_false = NULL;
    check_condition(checker, node->as.if_statement.condition, &when_true, &when_false);
    Type const* type = NULL;
    // Only one arm runs: each counts the owners made in this statement from where it starts
    size_t const made_before = checker->made;
    checker->flow = when_true;
    give_arm(checker, node->as.if_statement.then, &type, expected);
    size_t const made_then = checker->made;
    Flow* const after_then = checker->flow;
    checker->flow = when_false;
    checker->made = made_before;
    give_arm(checker, node->as.if_statement.otherwise, &type, expected);
    checker->made = made_then > checker->made ? made_then : checker->made;
    checker->flow = flow_join(checker->arena, after_then, checker->flow, node->position);
    node->type = type != NULL ? type : builtin.never;
    return node->type;
}

// One integer pattern's range (a constant is one from itself to itself)
struct Span
{
    __int128 first;
    __int128 last;
    Position where;
};
typedef struct Span Span;

static __int128 pattern_constant(Checker* const checker, Node* const pattern, Type const* const type)
{
    check_value(checker, pattern, type);
    if (!pattern->constant.is_known)
    {
        report_error(pattern->position, "a pattern is a constant (or a range of them, a..b)");
    }
    return pattern->constant.integer;
}

// match value { pattern, pattern { ... } else { ... } }: on an enum's cases, an error set's names, or integers
// (constants and ranges, which include their end); every value is matched, by one arm
static Type const* check_match(Checker* const checker, Node* const node, Type const* const expected, bool const gives)
{
    push_scope(checker);
    Node* const value = node->as.match.value;
    Type const* subject = check_operand(checker, value, NULL);
    if (is_untyped(subject))
    {
        convert(value, default_type(value, subject));
        subject = value->type;
    }
    size_t const made_before = checker->made;
    size_t made_most = made_before;
    Symbol* root = NULL;
    bool deep = false;
    char const* key = NULL;
    if (node->as.match.name != NULL)
    {
        // match name := value: a let for the arms
        Symbol* const symbol = declare(checker, SYMBOL_VARIABLE, node->as.match.name, NULL);
        symbol->type = subject;
        symbol->resolution = RESOLUTION_DONE;
        node->symbol = symbol;
        if (owns(subject))
        {
            use_up(checker, value, false);
            owner_add(checker->arena, checker->flow, symbol, OWNER_LIVE, node->position, checker->scope);
        }
        root = symbol;
        key = symbol_key(checker, symbol);
    }
    else
    {
        key = place_key(checker, value, &root, &deep);
        if (owns(subject) && key == NULL)
        {
            report_error(value->position, "this owns, and would be lost: name it (match name := ...)");
        }
    }
    bool const by_case = subject->kind == TYPE_ENUM || subject->kind == TYPE_ERROR;
    bool const by_text = subject->kind == TYPE_SLICE && subject->target == builtin.u8; // match word { "if" { } ... }
    if (!by_case && !by_text && subject->kind != TYPE_INTEGER)
    {
        char text[TEXT_SIZE] = {0};
        report_error(value->position, "match takes an enum, an error, an integer or text ([*]u8), not %s", describe(subject, text));
    }
    if (subject->kind == TYPE_ENUM)
    {
        complete_enum(checker, subject);
    }
    Owner* const owner = root != NULL && value->kind != NODE_FIELD_ACCESS && value->kind != NODE_UNARY ? owner_of(checker->flow, root) : NULL;
    size_t const cases = by_case ? case_count(subject) : 0;
    bool* const seen = arena_allocate(checker->arena, (cases == 0 ? 1 : cases) * sizeof(bool));
    Nodes const* const arms = &node->as.match.arms;
    Span* const spans = arena_allocate(checker->arena, (arms->length == 0 ? 1 : arms->length) * 8 * sizeof(Span));
    size_t span_count = 0;
    size_t span_capacity = (arms->length == 0 ? 1 : arms->length) * 8;
    Span* span_items = spans;
    Flow* const start = checker->flow;
    Flow* joined = NULL;
    Type const* type = NULL;
    bool has_else = false;
    for (size_t index = 0; index < arms->length; index++)
    {
        Node* const arm = arms->items[index];
        if (has_else)
        {
            report_error(arm->position, "else is the last arm");
        }
        checker->flow = flow_clone(checker->arena, start);
        bool owning = false; // whether a case this arm takes owns: if none does, the value holds nothing to free
        Nodes const* const patterns = &arm->as.arm.patterns;
        if (arm->as.arm.is_else)
        {
            has_else = true;
            bool left = !by_case;
            for (size_t item = 0; item < cases; item++)
            {
                left = left || !seen[item];
                owning = owning || (!seen[item] && subject->kind == TYPE_ENUM && subject->fields[item].type != NULL && owns(subject->fields[item].type));
            }
            if (!left)
            {
                report_error(arm->position, "every case is matched already: this else is never reached");
            }
        }
        for (size_t item = 0; item < patterns->length; item++)
        {
            Node* const pattern = patterns->items[item];
            if (by_case)
            {
                Token const* const name = pattern->kind == NODE_NAME ? pattern->as.leaf.token : NULL;
                if (name == NULL)
                {
                    report_error(pattern->position, "a pattern here is a case's name");
                }
                size_t found = cases;
                for (size_t other = 0; other < cases; other++)
                {
                    if (same_name(case_name(subject, other), name))
                    {
                        found = other;
                    }
                }
                if (found == cases)
                {
                    report_error(pattern->position, "%s has no case %.*s", subject->name, (int)name->length, name->text);
                }
                if (seen[found])
                {
                    report_error(pattern->position, "%.*s is matched already", (int)name->length, name->text);
                }
                seen[found] = true;
                pattern->type = subject;
                owning = owning || (subject->kind == TYPE_ENUM && subject->fields[found].type != NULL && owns(subject->fields[found].type));
                if (patterns->length == 1 && subject->kind == TYPE_ENUM)
                {
                    fact_add(checker->arena, checker->flow, case_key(checker, key, name), root, deep, false);
                }
                continue;
            }
            if (by_text)
            {
                if (pattern->kind != NODE_STRING)
                {
                    report_error(pattern->position, "a pattern here is a string literal");
                }
                check_value(checker, pattern, slice_type(TOKEN_STAR, builtin.u8));
                StringBytes const bytes = pattern->as.leaf.token->string;
                for (size_t earlier = 0; earlier <= index; earlier++)
                {
                    Nodes const* const others = &arms->items[earlier]->as.arm.patterns;
                    for (size_t other = 0; other < others->length && !(earlier == index && other == item); other++)
                    {
                        StringBytes const seen_bytes = others->items[other]->as.leaf.token->string;
                        if (seen_bytes.length == bytes.length && memcmp(checker->strings + seen_bytes.offset, checker->strings + bytes.offset, bytes.length) == 0)
                        {
                            report_error(pattern->position, "this is matched already (line %zu)", others->items[other]->position.line);
                        }
                    }
                }
                continue;
            }
            Span span = {.where = pattern->position};
            if (pattern->kind == NODE_PATTERN_RANGE)
            {
                span.first = pattern_constant(checker, pattern->as.pattern_range.start, subject);
                span.last = pattern_constant(checker, pattern->as.pattern_range.end, subject) - (pattern->as.pattern_range.closed ? 0 : 1);
                pattern->type = subject;
                if (span.first > span.last)
                {
                    report_error(pattern->position, pattern->as.pattern_range.closed ? "a range's start comes before its end" : "this range is empty: a..<b leaves b out");
                }
            }
            else
            {
                span.first = pattern_constant(checker, pattern, subject);
                span.last = span.first;
            }
            for (size_t other = 0; other < span_count; other++)
            {
                if (span.first <= span_items[other].last && span_items[other].first <= span.last)
                {
                    report_error(pattern->position, "this is matched already (line %zu)", span_items[other].where.line);
                }
            }
            if (span_count == span_capacity)
            {
                Span* const grown = arena_allocate(checker->arena, span_capacity * 2 * sizeof(Span));
                memcpy(grown, span_items, span_count * sizeof(Span));
                span_items = grown;
                span_capacity *= 2;
            }
            span_items[span_count] = span;
            span_count++;
        }
        if (owner != NULL && owner->state == OWNER_LIVE && !owning)
        {
            Owner* const here = owner_of(checker->flow, root);
            here->state = OWNER_EMPTY;
        }
        if (gives)
        {
            // Only one arm runs: each counts the owners made in this statement from where the match starts
            checker->made = made_before;
            give_arm(checker, arm->as.arm.body, &type, expected);
            made_most = checker->made > made_most ? checker->made : made_most;
        }
        else
        {
            check_block(checker, arm->as.arm.body);
        }
        joined = joined == NULL ? checker->flow : flow_join(checker->arena, joined, checker->flow, arm->position);
    }
    if (gives)
    {
        checker->made = made_most;
    }
    if (!has_else && by_case)
    {
        for (size_t item = 0; item < cases; item++)
        {
            Token const* const name = case_name(subject, item);
            if (!seen[item])
            {
                report_error(node->position, "%.*s isn't matched: match every case, or end with else", (int)name->length, name->text);
            }
        }
    }
    if (!has_else && by_text)
    {
        report_error(node->position, "not all text is matched: end with else");
    }
    if (!has_else && !by_case && !by_text)
    {
        unsigned __int128 covered = 0;
        for (size_t item = 0; item < span_count; item++)
        {
            covered += (unsigned __int128)(span_items[item].last - span_items[item].first) + 1;
        }
        if (covered != (unsigned __int128)(integer_maximum(subject) - integer_minimum(subject)) + 1)
        {
            report_error(node->position, "not every %s is matched: end with else", subject->name);
        }
    }
    checker->flow = joined != NULL ? joined : start;
    end_scope(checker);
    if (gives)
    {
        node->type = type != NULL ? type : builtin.never;
    }
    return node->type;
}

static Type const* check_expression(Checker* const checker, Node* const node, Type const* const expected)
{
    switch (node->kind)
    {
        case NODE_NAME: return check_name(checker, node, expected);
        case NODE_INTEGER:
        {
            unsigned __int128 const value = node->as.leaf.token->integer;
            if (value > (unsigned __int128)CONSTANT_MAXIMUM)
            {
                report_error(node->position, "this number is too big for any type");
            }
            node->type = builtin.untyped_integer;
            node->constant = (Constant){.is_known = true, .integer = (__int128)value};
            return node->type;
        }
        case NODE_CHARACTER:
            node->type = builtin.untyped_integer;
            node->constant = (Constant){.is_known = true, .integer = (__int128)node->as.leaf.token->integer};
            return node->type;
        case NODE_FLOAT:
            node->type = builtin.untyped_float;
            node->constant = (Constant){.is_known = true, .number = node->as.leaf.token->number};
            return node->type;
        case NODE_STRING:
            node->type = builtin.untyped_string;
            return node->type;
        case NODE_BOOLEAN:
            node->type = builtin.bool_type;
            node->constant = (Constant){.is_known = true, .integer = node->as.leaf.token->kind == TOKEN_TRUE};
            return node->type;
        case NODE_NULL:
            node->type = builtin.null_type;
            return node->type;
        case NODE_UNARY: return check_unary(checker, node, expected);
        case NODE_BINARY: return check_binary(checker, node, expected);
        case NODE_CAST: return check_cast(checker, node);
        case NODE_CALL: return check_call(checker, node, expected);
        case NODE_INDEX: return check_index(checker, node);
        case NODE_SLICE: return check_slice(checker, node);
        case NODE_FIELD_ACCESS: return check_field_access(checker, node);
        case NODE_STRUCT_LITERAL: return check_struct_literal(checker, node);
        case NODE_ARRAY_LITERAL: return check_array_literal(checker, node, expected);
        case NODE_NEW: return check_new(checker, node);
        case NODE_TRY: return check_try(checker, node, expected);
        case NODE_CATCH: return check_catch(checker, node, expected);
        case NODE_IS: return check_is(checker, node);
        case NODE_IF: return check_if_value(checker, node, expected);
        case NODE_MATCH: return check_match(checker, node, expected, true);
        case NODE_UNSAFE:
        {
            checker->unsafe_depth++;
            node->type = check_block_value(checker, node->as.unsafe_block.body, expected);
            checker->unsafe_depth--;
            return node->type;
        }
        case NODE_LAMBDA: return check_lambda(checker, node, expected);
        default:
            report_error(node->position, "expected an expression");
    }
}

// Declarations

// A global's value is what C allows for a static: a constant, or a literal of constants
static bool is_constant_value(Node const* const node)
{
    if (node->constant.is_known || node->kind == NODE_STRING || node->kind == NODE_NULL)
    {
        return true;
    }
    if (node->kind == NODE_STRUCT_LITERAL)
    {
        for (size_t index = 0; index < node->as.struct_literal.fields.length; index++)
        {
            if (!is_constant_value(node->as.struct_literal.fields.items[index]->as.field_value.value))
            {
                return false;
            }
        }
        return true;
    }
    if (node->kind == NODE_ARRAY_LITERAL)
    {
        for (size_t index = 0; index < node->as.array_literal.items.length; index++)
        {
            if (!is_constant_value(node->as.array_literal.items.items[index]))
            {
                return false;
            }
        }
        return true;
    }
    return false;
}

// let and var: the symbol's kind and type (a let of a constant stays a constant)
static void check_variable(Checker* const checker, Node* const node, Symbol* const symbol)
{
    Node* const value = node->as.variable.value;
    bool const is_mutable = node->as.variable.is_mutable;
    if (node->as.variable.type != NULL)
    {
        Type const* const type = resolve_type(checker, node->as.variable.type);
        require_value_type(checker, type, node->as.variable.type->position);
        check_value(checker, value, type);
        symbol->type = type;
        // A typed let of a constant number or bool is a constant too (it sizes arrays, it's a case), and still a
        // variable: it has an address
        TypeKind const kind = type->kind;
        if (!is_mutable && !symbol->is_extern && value->constant.is_known && (kind == TYPE_INTEGER || kind == TYPE_FLOAT || kind == TYPE_BOOL))
        {
            symbol->constant = value->constant;
        }
    }
    else
    {
        Type const* const type = check_operand(checker, value, NULL);
        if (type->kind == TYPE_NULL)
        {
            report_error(node->position, "null needs a type to go by: write the variable's (x: ?*T = null)");
        }
        if (is_untyped(type) && is_mutable)
        {
            report_error(node->position, "a var with only a literal to go by must say its type (var x: usize = 0)");
        }
        if (is_untyped(type))
        {
            symbol->kind = SYMBOL_CONSTANT;
            symbol->constant = value->constant;
        }
        else if (!is_mutable && !symbol->is_extern && value->constant.is_known && (type->kind == TYPE_INTEGER || type->kind == TYPE_FLOAT || type->kind == TYPE_BOOL))
        {
            symbol->constant = value->constant; // a typed constant, as let x: T = v is (let cut = 300 as% u8)
        }
        symbol->type = type;
    }
    symbol->is_mutable = is_mutable;
    forbid_closure(symbol->type, node->position);
    // A global that owns is a place, as a field is: it starts empty (a constant can't allocate), moving out of it
    // empties it, and writing into it is checked
    if (symbol->is_global && owns(symbol->type) && symbol->type->kind == TYPE_POINTER && symbol->type->mark == TOKEN_AT)
    {
        report_error(node->position, "an owner kept in a global is ?@T (a global can be emptied): ?@%s", symbol->type->target->name);
    }
    if (symbol->is_global && !is_constant_value(value))
    {
        report_error(value->position, "a global starts with a constant value (what's computed goes at the start of main)");
    }
}

static void resolve_global(Checker* const checker, Symbol* const symbol)
{
    if (symbol->resolution == RESOLUTION_DONE)
    {
        return;
    }
    if (symbol->resolution == RESOLUTION_UNDER_WAY)
    {
        report_error(symbol->name->position, "%.*s's value depends on itself", (int)symbol->name->length, symbol->name->text);
    }
    symbol->resolution = RESOLUTION_UNDER_WAY;
    Type const* const saved_result = checker->result;
    Loop* const saved_loops = checker->loops;
    Context const saved = enter_module(checker, symbol->module);
    check_variable(checker, symbol->declaration, symbol);
    leave_module(checker, saved);
    checker->result = saved_result;
    checker->loops = saved_loops;
    symbol->resolution = RESOLUTION_DONE;
}

static Type const* function_signature(Checker* const checker, Node const* const node)
{
    Type const* const fails = resolve_fails(checker, node->as.function.fails);
    Nodes const* const parameters = &node->as.function.parameters;
    Type const** const types = arena_allocate(checker->arena, (parameters->length == 0 ? 1 : parameters->length) * sizeof(Type const*));
    for (size_t index = 0; index < parameters->length; index++)
    {
        Node* const parameter = parameters->items[index];
        types[index] = resolve_type(checker, parameter->as.parameter.type);
        require_value_type(checker, types[index], parameter->as.parameter.type->position);
        for (size_t earlier = 0; earlier < index; earlier++)
        {
            if (same_name(parameters->items[earlier]->as.parameter.name, parameter->as.parameter.name))
            {
                report_error(parameter->position, "%.*s is already a parameter", (int)parameter->as.parameter.name->length, parameter->as.parameter.name->text);
            }
        }
    }
    Type const* const result = resolve_result(checker, node->as.function.result);
    return function_type(types, parameters->length, result, node->as.function.is_variadic, fails);
}

// Owners on the path

// Whether a scope is the current one, or between it and until (until itself excluded; null: every scope)
static bool scope_inside(Checker const* const checker, Scope const* const scope, Scope const* const until)
{
    for (Scope const* walk = checker->scope; walk != NULL && walk != until; walk = walk->parent)
    {
        if (walk == scope)
        {
            return true;
        }
    }
    return false;
}

// An owner's value moved somewhere (or freed): the place it was in no longer has it
static void use_up(Checker* const checker, Node const* const node, bool const is_free)
{
    char name[64] = {0};
    switch (node->kind)
    {
        case NODE_NAME:
        {
            Symbol* const symbol = node->symbol;
            if (symbol != NULL && symbol->kind == SYMBOL_VARIABLE && is_captured(checker, symbol))
            {
                report_error(node->position, "%.*s is captured: a lambda can view it, not move or free it", (int)symbol->name->length, symbol->name->text);
            }
            if (symbol != NULL && symbol->is_global && symbol->kind == SYMBOL_VARIABLE)
            {
                // Out of a global: it's left empty, as a field is
                if (checker->defer_mode != DEFER_NONE)
                {
                    report_error(node->position, "a defer uses up locals, not globals");
                }
                if ((symbol->type->kind == TYPE_STRUCT || symbol->type->kind == TYPE_ENUM) && !zero_is_valid(checker, symbol->type))
                {
                    report_error(node->position, "%.*s is left as zeros when it's moved out, and zeros aren't a %s: move its fields out", (int)symbol->name->length, symbol->name->text, symbol->type->name);
                }
                empty_place(checker, node);
                return;
            }
            Owner* const owner = symbol == NULL ? NULL : owner_of(checker->flow, symbol);
            if (owner == NULL)
            {
                return;
            }
            if (owner->state == OWNER_DEFERRED)
            {
                report_error(node->position, "%s is freed by a defer (line %zu): it can be viewed, not moved or freed", owner_name(owner, name), owner->where.line);
            }
            if (owner->state == OWNER_SHELL && !is_free)
            {
                report_error(node->position, "%s has fields moved out (line %zu): put them back, or free it", owner_name(owner, name), owner->where.line);
            }
            switch (checker->defer_mode)
            {
                case DEFER_ALWAYS:
                    owner->state = OWNER_DEFERRED;
                    owner->deferred_scope = checker->scope;
                    break;
                case DEFER_ON_ERROR:
                    if (owner->covered)
                    {
                        report_error(node->position, "%s is freed by an errdefer already (line %zu)", owner_name(owner, name), owner->where.line);
                    }
                    owner->covered = true;
                    owner->covered_scope = checker->scope;
                    break;
                case DEFER_NONE:
                    owner->state = OWNER_GONE;
                    owner->generation++;
                    break;
            }
            owner->where = node->position;
            return;
        }
        case NODE_FIELD_ACCESS:
        {
            Node const* const base = node->as.field_access.value;
            if (base->type->kind == TYPE_ENUM)
            {
                // The data of the case it holds: once it's out, nothing is left to free
                Owner* const whole = base->kind == NODE_NAME && base->symbol != NULL ? owner_of(checker->flow, base->symbol) : NULL;
                if (whole == NULL)
                {
                    report_error(node->position, "a case's data is moved out of a variable (match name := ... names it)");
                }
                if (checker->defer_mode != DEFER_NONE || whole->state == OWNER_DEFERRED)
                {
                    report_error(node->position, "a defer uses up whole variables, not a case's data");
                }
                whole->state = OWNER_GONE;
                whole->generation++;
                whole->where = node->position;
                return;
            }
            // Out of a field, through an owner or a view: the field is left empty (null, [])
            if (checker->defer_mode != DEFER_NONE)
            {
                report_error(node->position, "a defer uses up whole variables, not fields");
            }
            empty_place(checker, node);
            return;
        }
        case NODE_INDEX:
            if (checker->defer_mode != DEFER_NONE)
            {
                report_error(node->position, "a defer uses up whole variables, not items");
            }
            empty_place(checker, node); // out of an item: it's left empty
            return;
        case NODE_UNARY:
            if (node->as.unary.operation == TOKEN_STAR)
            {
                if (node->type->kind != TYPE_NULLABLE && !(node->type->kind == TYPE_SLICE))
                {
                    report_error(node->position, "an @ behind a pointer has no empty value to leave: replace(p, other)");
                }
                empty_place(checker, node);
            }
            return;
        default:
            return; // a new value: a call, a new, a literal
    }
}

// An owner moved out of a place: the emitter leaves the place empty, and what's known says so (a new owner can be
// written into it)
static void empty_place(Checker* const checker, Node const* const node)
{
    ((Node*)node)->moves_out = true;
    if (node->kind == NODE_FIELD_ACCESS)
    {
        set_emptied(checker, node, true); // a field of a local owner: known empty
    }
    Symbol* root = NULL;
    bool deep = false;
    char const* const key = place_key(checker, node, &root, &deep);
    if (key != NULL)
    {
        fact_add(checker->arena, checker->flow, key, root, deep, true);
    }
}

// An owner used as a view: it keeps what it owns
static void lend(Checker* const checker, Node const* const node)
{
    char name[64] = {0};
    if (node->kind != NODE_NAME || node->symbol == NULL)
    {
        return;
    }
    Owner const* const owner = owner_of(checker->flow, node->symbol);
    if (owner != NULL && owner->state == OWNER_SHELL)
    {
        report_error(node->position, "%s has fields moved out (line %zu): it can't be viewed whole", owner_name(owner, name), owner->where.line);
    }
}

// The local owner whose memory a view points into, if the view's value says so
static Symbol* lent_root(Checker const* const checker, Node const* const node)
{
    switch (node->kind)
    {
        case NODE_NAME:
            if (node->symbol == NULL || node->symbol->kind != SYMBOL_VARIABLE)
            {
                return NULL;
            }
            if (owner_of(checker->flow, node->symbol) != NULL)
            {
                return node->symbol;
            }
            return node->symbol->lent_from;
        case NODE_UNARY:
            return node->as.unary.operation == TOKEN_AMPERSAND || node->as.unary.operation == TOKEN_STAR ? lent_root(checker, node->as.unary.operand) : NULL;
        case NODE_FIELD_ACCESS: return lent_root(checker, node->as.field_access.value);
        case NODE_SLICE: return lent_root(checker, node->as.slice.value);
        default: return NULL;
    }
}

static bool is_viewing(Type const* const type)
{
    return !owns(type) && (type->kind == TYPE_POINTER || type->kind == TYPE_SLICE || type->kind == TYPE_NULLABLE);
}

static void record_view(Checker const* const checker, Symbol* const symbol, Node const* const value)
{
    symbol->lent_from = NULL;
    if (!is_viewing(symbol->type))
    {
        return;
    }
    Symbol* const root = lent_root(checker, value);
    Owner const* const owner = root == NULL ? NULL : owner_of(checker->flow, root);
    if (owner != NULL)
    {
        symbol->lent_from = root;
        symbol->lent_generation = owner->generation;
    }
}

static bool known_null(Checker const* const checker, Symbol const* const symbol)
{
    return symbol->type->kind == TYPE_NULLABLE && fact_known(checker->flow, symbol_key(checker, symbol), true);
}

// Every owner declared between here and until must be used up, on the way out (an error exit: errdefers count)
static void check_exit(Checker* const checker, Scope const* const until, Position const position, bool const on_error, char const* const what)
{
    Flow const* const flow = checker->flow;
    char name[64] = {0};
    if (flow->unreachable)
    {
        return;
    }
    for (size_t index = 0; index < flow->owner_count; index++)
    {
        Owner const* const owner = &flow->owners[index];
        bool const inside = scope_inside(checker, owner->scope, until);
        if (inside && on_error && owner->covered && owner->state != OWNER_LIVE && owner->state != OWNER_EMPTY)
        {
            report_error(position, "%s is used up already (line %zu), and its errdefer would free it again at this %s", owner_name(owner, name), owner->where.line, what);
        }
        if (!inside || is_used_up(owner) || (on_error && owner->covered) || known_null(checker, owner->symbol))
        {
            continue;
        }
        if (what == NULL)
        {
            report_error(owner->symbol->name->position, "%s still owns memory when its block ends: free it, move it, or defer free(%s)", owner_name(owner, name), name);
        }
        if (owner->state == OWNER_SHELL)
        {
            report_error(position, "%s has fields moved out (line %zu) and still owns at this %s: free it, or put them back", owner_name(owner, name), owner->where.line, what);
        }
        report_error(position, "%s still owns memory at this %s: free it, move it, or %sdefer free(%s)", owner_name(owner, name), what, on_error ? "err" : "", name);
    }
}

// The path out of every scope between here and until: their owners leave, their defers run
static Flow* flow_leave(Checker const* const checker, Scope const* const until)
{
    Flow* const out = flow_clone(checker->arena, checker->flow);
    size_t kept = 0;
    for (size_t index = 0; index < out->owner_count; index++)
    {
        Owner owner = out->owners[index];
        if (scope_inside(checker, owner.scope, until))
        {
            continue;
        }
        if (owner.state == OWNER_DEFERRED && scope_inside(checker, owner.deferred_scope, until))
        {
            owner.state = OWNER_GONE;
            owner.generation++;
        }
        if (owner.covered && scope_inside(checker, owner.covered_scope, until))
        {
            owner.covered = false;
        }
        out->owners[kept] = owner;
        kept++;
    }
    out->owner_count = kept;
    return out;
}

static void end_scope(Checker* const checker)
{
    Scope const* const scope = checker->scope;
    check_exit(checker, scope->parent, (Position){0}, false, NULL);
    checker->flow = flow_leave(checker, scope->parent);
    pop_scope(checker);
}

// Owners from outside a loop are as they were when it started, on every way round
static bool same_owner_state(Owner const* const first, Owner const* const second)
{
    return is_used_up(first) == is_used_up(second) && (first->state == OWNER_SHELL) == (second->state == OWNER_SHELL) && first->moved == second->moved && (first->state == OWNER_DEFERRED) == (second->state == OWNER_DEFERRED);
}

static void check_round(Checker const* const checker, Loop const* const loop, Flow const* const flow, Position const position)
{
    char name[64] = {0};
    if (flow->unreachable)
    {
        return;
    }
    for (size_t index = 0; index < loop->entry->owner_count; index++)
    {
        Owner const* const before = &loop->entry->owners[index];
        Owner const* const after = owner_of(flow, before->symbol);
        if (after == NULL || same_owner_state(before, after) || (known_null(checker, before->symbol) && is_used_up(after)))
        {
            continue;
        }
        if (is_used_up(after))
        {
            report_error(position, "%s is used up in this loop (line %zu), and the loop can come round again: an owner from outside is used up only on a way out", owner_name(after, name), after->where.line);
        }
        report_error(position, "%s owns again when the loop comes round (line %zu): it was used up before the loop", owner_name(after, name), after->where.line);
    }
}

// What a loop's body may change: the facts about those places don't hold at its start
static void forget_changed(Checker* const checker, Node const* const node, bool* const calls)
{
    if (node == NULL)
    {
        return;
    }
    Symbol* root = NULL;
    bool deep = false;
    switch (node->kind)
    {
        case NODE_BLOCK:
            for (size_t index = 0; index < node->as.block.statements.length; index++)
            {
                forget_changed(checker, node->as.block.statements.items[index], calls);
            }
            forget_changed(checker, node->as.block.value, calls);
            return;
        case NODE_IF:
            forget_changed(checker, node->as.if_statement.condition, calls);
            forget_changed(checker, node->as.if_statement.then, calls);
            forget_changed(checker, node->as.if_statement.otherwise, calls);
            return;
        case NODE_WHILE:
            forget_changed(checker, node->as.while_statement.condition, calls);
            forget_changed(checker, node->as.while_statement.body, calls);
            return;
        case NODE_FOR:
            forget_changed(checker, node->as.for_statement.iterable, calls);
            forget_changed(checker, node->as.for_statement.end, calls);
            forget_changed(checker, node->as.for_statement.body, calls);
            return;
        case NODE_LOOP: forget_changed(checker, node->as.loop_statement.body, calls); return;
        case NODE_RETURN: forget_changed(checker, node->as.return_statement.value, calls); return;
        case NODE_DEFER: forget_changed(checker, node->as.defer_statement.body, calls); return;
        case NODE_VARIABLE: forget_changed(checker, node->as.variable.value, calls); return;
        case NODE_EXPRESSION_STATEMENT: forget_changed(checker, node->as.expression_statement.expression, calls); return;
        case NODE_ASSIGNMENT:
        {
            forget_changed(checker, node->as.assignment.target, calls);
            forget_changed(checker, node->as.assignment.value, calls);
            char const* const key = place_key(checker, node->as.assignment.target, &root, &deep);
            if (key == NULL || deep)
            {
                *calls = true; // a write through a pointer: like a call, it may change any place reached through one
            }
            if (key != NULL)
            {
                facts_forget(checker->flow, key);
            }
            Owner* const owner = node->as.assignment.target->kind == NODE_NAME && root != NULL ? owner_of(checker->flow, root) : NULL;
            if (owner != NULL && owner->state == OWNER_EMPTY)
            {
                owner->state = OWNER_LIVE; // the loop may fill it
            }
            return;
        }
        case NODE_UNARY:
            forget_changed(checker, node->as.unary.operand, calls);
            if (node->as.unary.operation == TOKEN_AMPERSAND)
            {
                char const* const key = place_key(checker, node->as.unary.operand, &root, &deep);
                if (key != NULL)
                {
                    facts_forget(checker->flow, key);
                    if (node->as.unary.operand->kind == NODE_NAME)
                    {
                        Owner* const owner = owner_of(checker->flow, root);
                        if (owner != NULL && owner->state == OWNER_EMPTY)
                        {
                            owner->state = OWNER_LIVE; // the loop may fill it through the pointer
                        }
                    }
                }
            }
            return;
        case NODE_BINARY:
            forget_changed(checker, node->as.binary.left, calls);
            forget_changed(checker, node->as.binary.right, calls);
            return;
        case NODE_CAST: forget_changed(checker, node->as.cast.value, calls); return;
        case NODE_CALL:
            *calls = true;
            forget_changed(checker, node->as.call.callee, calls);
            for (size_t index = 0; index < node->as.call.arguments.length; index++)
            {
                forget_changed(checker, node->as.call.arguments.items[index], calls);
            }
            return;
        case NODE_INDEX:
            forget_changed(checker, node->as.index.value, calls);
            forget_changed(checker, node->as.index.index, calls);
            return;
        case NODE_SLICE:
            forget_changed(checker, node->as.slice.value, calls);
            forget_changed(checker, node->as.slice.start, calls);
            forget_changed(checker, node->as.slice.end, calls);
            return;
        case NODE_FIELD_ACCESS: forget_changed(checker, node->as.field_access.value, calls); return;
        case NODE_STRUCT_LITERAL:
            for (size_t index = 0; index < node->as.struct_literal.fields.length; index++)
            {
                forget_changed(checker, node->as.struct_literal.fields.items[index]->as.field_value.value, calls);
            }
            return;
        case NODE_ARRAY_LITERAL:
            for (size_t index = 0; index < node->as.array_literal.items.length; index++)
            {
                forget_changed(checker, node->as.array_literal.items.items[index], calls);
            }
            return;
        case NODE_NEW:
            forget_changed(checker, node->as.new_value.value, calls);
            forget_changed(checker, node->as.new_value.length, calls);
            return;
        case NODE_TRY: forget_changed(checker, node->as.try_value.value, calls); return;
        case NODE_CATCH:
            forget_changed(checker, node->as.catch_value.value, calls);
            forget_changed(checker, node->as.catch_value.fallback, calls);
            return;
        case NODE_IS: forget_changed(checker, node->as.is_case.value, calls); return;
        case NODE_UNSAFE: forget_changed(checker, node->as.unsafe_block.body, calls); return;
        case NODE_MATCH:
            forget_changed(checker, node->as.match.value, calls);
            for (size_t index = 0; index < node->as.match.arms.length; index++)
            {
                forget_changed(checker, node->as.match.arms.items[index]->as.arm.body, calls);
            }
            return;
        case NODE_LAMBDA:
            *calls = true;
            forget_changed(checker, node->as.function.body, calls);
            return;
        default: return;
    }
}

// Statements

static void check_block(Checker* const checker, Node* const block)
{
    push_scope(checker);
    for (size_t index = 0; index < block->as.block.statements.length; index++)
    {
        check_statement(checker, block->as.block.statements.items[index]);
    }
    check_block_end(checker, block->as.block.value);
    end_scope(checker);
}

// A block's last expression where no value is wanted: only a call that gives nothing
static void check_block_end(Checker* const checker, Node* const value)
{
    if (value == NULL)
    {
        return;
    }
    checker->made = 0;
    if (handled_value(value)->kind != NODE_CALL)
    {
        report_error(value->position, "a block's last expression without ; is its value, and no value is wanted here: end it with ;");
    }
    check_expression(checker, value, NULL);
    if (value->type->kind != TYPE_VOID && value->type->kind != TYPE_NEVER)
    {
        report_error(value->position, "this gives a value that isn't wanted here: end it with ; to drop it");
    }
}

// An if with an else, a match or an unsafe block, last in a block that gives a value: that value
static bool gives_its_value(Node const* const node)
{
    return (node->kind == NODE_IF && node->as.if_statement.otherwise != NULL) || node->kind == NODE_MATCH || node->kind == NODE_UNSAFE;
}

// A block giving a value: its last expression's, or never if it leaves first
static Type const* check_block_value(Checker* const checker, Node* const block, Type const* const expected)
{
    Nodes* const statements = &block->as.block.statements;
    if (block->as.block.value == NULL && statements->length > 0 && gives_its_value(statements->items[statements->length - 1]))
    {
        block->as.block.value = statements->items[statements->length - 1];
        statements->length--;
    }
    size_t const made_before = checker->made;
    push_scope(checker);
    for (size_t index = 0; index < statements->length; index++)
    {
        check_statement(checker, statements->items[index]);
    }
    checker->made = made_before;
    Node* const value = block->as.block.value;
    Type const* type = builtin.never;
    if (value != NULL)
    {
        if (checker->flow->unreachable)
        {
            report_error(value->position, "this is never reached: the block leaves before it");
        }
        type = give_value(checker, value, expected);
        Symbol const* const view = local_view(value);
        for (Symbol const* symbol = checker->scope->symbols; view != NULL && symbol != NULL; symbol = symbol->next)
        {
            if (symbol == view)
            {
                report_error(value->position, "a pointer or a slice into the local %.*s can't leave its block", (int)view->name->length, view->name->text);
            }
        }
    }
    else if (!checker->flow->unreachable)
    {
        report_error(block->position, "this block gives no value: end it with one, written without ;");
    }
    end_scope(checker);
    block->type = type;
    return type;
}

static TokenKind assignment_operation(TokenKind const kind)
{
    switch (kind)
    {
        case TOKEN_PLUS_ASSIGN: return TOKEN_PLUS;
        case TOKEN_MINUS_ASSIGN: return TOKEN_MINUS;
        case TOKEN_STAR_ASSIGN: return TOKEN_STAR;
        case TOKEN_SLASH_ASSIGN: return TOKEN_SLASH;
        case TOKEN_PERCENT_ASSIGN: return TOKEN_PERCENT;
        case TOKEN_AMPERSAND_ASSIGN: return TOKEN_AMPERSAND;
        case TOKEN_BAR_ASSIGN: return TOKEN_BAR;
        case TOKEN_CARET_ASSIGN: return TOKEN_CARET;
        case TOKEN_SHIFT_LEFT_ASSIGN: return TOKEN_SHIFT_LEFT;
        case TOKEN_SHIFT_RIGHT_ASSIGN: return TOKEN_SHIFT_RIGHT;
        case TOKEN_PLUS_WRAP_ASSIGN: return TOKEN_PLUS_WRAP;
        case TOKEN_MINUS_WRAP_ASSIGN: return TOKEN_MINUS_WRAP;
        case TOKEN_STAR_WRAP_ASSIGN: return TOKEN_STAR_WRAP;
        default: return TOKEN_END;
    }
}

// What a ? place holds after it's given a value: null, not null, or unknown
static void learn_value(Checker* const checker, char const* const key, Symbol* const root, bool const deep, Type const* const declared, Node const* const value)
{
    if (key == NULL || declared->kind != TYPE_NULLABLE)
    {
        return;
    }
    if (value->kind == NODE_NULL)
    {
        fact_add(checker->arena, checker->flow, key, root, deep, true);
        return;
    }
    Type const* const before = value->converted_from != NULL ? value->converted_from : value->type;
    if (before->kind != TYPE_NULLABLE && before->kind != TYPE_NULL)
    {
        fact_add(checker->arena, checker->flow, key, root, deep, false);
    }
}

// An owning place given a new value: what it had must be gone
static void assign_owner(Checker* const checker, Node const* const target, Node const* const value)
{
    char name[64] = {0};
    Symbol* root = NULL;
    bool deep = false;
    char const* const key = place_key(checker, target, &root, &deep);
    bool const is_null = key != NULL && fact_known(checker->flow, key, true);
    if (target->kind == NODE_NAME)
    {
        Owner* const owner = owner_of(checker->flow, target->symbol);
        if (owner == NULL && target->symbol->is_global && !is_null)
        {
            ((Node*)target)->checks_empty = true; // a global: checked when the program runs, as any place
        }
        if (owner == NULL)
        {
            return;
        }
        if (owner->state == OWNER_DEFERRED || owner->state == OWNER_SHELL || (owner->state == OWNER_LIVE && !is_null))
        {
            report_error(target->position, "%s still owns memory: free it or move it before giving it a new value", owner_name(owner, name));
        }
        owner->state = value->kind == NODE_NULL ? OWNER_EMPTY : OWNER_LIVE;
        owner->emptied = literal_emptied(value);
        owner->generation++;
        owner->where = target->position;
        return;
    }
    if (target->kind == NODE_FIELD_ACCESS)
    {
        int index = -1;
        Owner* const owner = field_owner(checker, target, &index);
        uint64_t const bit = owner == NULL || index >= 64 ? 0 : (uint64_t)1 << index;
        bool const empty = owner != NULL && ((owner->state == OWNER_SHELL && (owner->moved & bit) != 0) || (owner->emptied & bit) != 0);
        if (empty || (owner != NULL && is_null))
        {
            owner->moved &= ~bit;
            if (owner->state == OWNER_SHELL && owner->moved == 0)
            {
                owner->state = OWNER_LIVE;
            }
            set_emptied(checker, target, value->kind == NODE_NULL);
            return;
        }
    }
    if (!is_null)
    {
        ((Node*)target)->checks_empty = true; // not known empty: checked when the program runs (or freed, with --assign-frees)
    }
}

static void check_assignment(Checker* const checker, Node* const node)
{
    Node* const target = node->as.assignment.target;
    Node* const value = node->as.assignment.value;
    // The place as declared, not narrowed: it takes any value of its type
    checker->target = target;
    Type const* const type = check_operand(checker, target, NULL);
    checker->target = NULL;
    char text[TEXT_SIZE] = {0};
    Place const place = place_of(target);
    if (!place.is_place)
    {
        report_error(target->position, "only a variable, a field or an item can be assigned");
    }
    if (!place.is_writable)
    {
        report_error(target->position, "this can't be written: %s", place.why_read_only);
    }
    TokenKind const operation = assignment_operation(node->as.assignment.operation);
    if (operation == TOKEN_END)
    {
        check_value(checker, value, type);
        Symbol const* const view = local_view(value);
        if (view != NULL && place.root == NULL)
        {
            report_error(value->position, "a view of the local %.*s can't be stored where it outlives it", (int)view->name->length, view->name->text);
        }
        Symbol* const lent = is_viewing(type) ? lent_root(checker, value) : NULL;
        if (lent != NULL && target->kind != NODE_NAME)
        {
            report_error(value->position, "a view of the owner %.*s is kept in a local, not stored", (int)lent->name->length, lent->name->text);
        }
        if (owns(type))
        {
            assign_owner(checker, target, value);
        }
        Symbol* root = NULL;
        bool deep = false;
        char const* const key = place_key(checker, target, &root, &deep);
        if (key == NULL || deep)
        {
            facts_forget_deep(checker->flow); // a write through a pointer may reach any place reached through one
        }
        if (key != NULL)
        {
            facts_forget(checker->flow, key);
            learn_value(checker, key, root, deep, type, value);
        }
        if (target->kind == NODE_NAME)
        {
            record_view(checker, target->symbol, value);
        }
        return;
    }
    // x += 1: what was known of x (that it isn't negative) is gone
    Symbol* changed_root = NULL;
    bool changed_deep = false;
    char const* const changed = place_key(checker, target, &changed_root, &changed_deep);
    if (changed != NULL)
    {
        facts_forget(checker->flow, changed);
    }
    if (operation == TOKEN_SHIFT_LEFT || operation == TOKEN_SHIFT_RIGHT)
    {
        Type const* const amount = check_operand(checker, value, NULL);
        if (type->kind != TYPE_INTEGER || !is_integer(amount))
        {
            report_error(node->position, "%s takes integers", token_kind_name(node->as.assignment.operation));
        }
        if (value->constant.is_known && (value->constant.integer < 0 || value->constant.integer >= (__int128)type->bits))
        {
            report_error(value->position, "a shift of %s takes 0 to %u bits", type->name, type->bits - 1);
        }
        if (is_untyped(amount))
        {
            convert(value, type);
        }
        return;
    }
    check_value(checker, value, type);
    bool const fits = is_integer_only(operation) ? type->kind == TYPE_INTEGER : type->kind == TYPE_INTEGER || type->kind == TYPE_FLOAT;
    if (!fits)
    {
        report_error(node->position, "%s doesn't take %s", token_kind_name(node->as.assignment.operation), describe(type, text));
    }
    if ((operation == TOKEN_SLASH || operation == TOKEN_PERCENT) && type->kind == TYPE_INTEGER && value->constant.is_known && value->constant.integer == 0)
    {
        report_error(value->position, "division by zero");
    }
}

static void require_bool(Node const* const node)
{
    if (node->type != builtin.bool_type)
    {
        char text[TEXT_SIZE] = {0};
        report_error(node->position, "a condition is a bool, not %s: compare it (x != 0)", describe(node->type, text));
    }
}

// A condition: the paths where it's true and where it's false, with what each knows
// a < b is b > a
static TokenKind mirrored(TokenKind const operation)
{
    switch (operation)
    {
        case TOKEN_LESS: return TOKEN_GREATER;
        case TOKEN_LESS_EQUAL: return TOKEN_GREATER_EQUAL;
        case TOKEN_GREATER: return TOKEN_LESS;
        case TOKEN_GREATER_EQUAL: return TOKEN_LESS_EQUAL;
        default: return operation;
    }
}

// x >= 0, x > 0, 0 <= x, and the other side of x < 0: a signed integer place known not negative on that path
static void note_sign(Checker* const checker, Node const* const node, Flow* const when_true, Flow* const when_false)
{
    TokenKind operation = node->as.binary.operation;
    Node const* place = node->as.binary.left;
    Node const* bound = node->as.binary.right;
    if (place->constant.is_known && !bound->constant.is_known)
    {
        // 0 <= x is x >= 0
        Node const* const swapped = place;
        place = bound;
        bound = swapped;
        operation = mirrored(operation);
    }
    if (!bound->constant.is_known || place->type->kind != TYPE_INTEGER || !place->type->is_signed)
    {
        return;
    }
    __int128 const value = bound->constant.integer;
    Flow* known = NULL;
    if ((operation == TOKEN_GREATER_EQUAL && value >= 0) || (operation == TOKEN_GREATER && value >= -1))
    {
        known = when_true;
    }
    else if ((operation == TOKEN_LESS && value <= 0) || (operation == TOKEN_LESS_EQUAL && value <= -1))
    {
        known = when_false;
    }
    Symbol* root = NULL;
    bool deep = false;
    char const* const key = sign_key(checker, place_key(checker, place, &root, &deep));
    if (known != NULL && key != NULL)
    {
        fact_add(checker->arena, known, key, root, deep, false);
    }
}

static void check_branches(Checker* const checker, Node* const node, Flow** const when_true, Flow** const when_false)
{
    if (node->kind == NODE_BINARY && (node->as.binary.operation == TOKEN_AND || node->as.binary.operation == TOKEN_OR))
    {
        bool const is_and = node->as.binary.operation == TOKEN_AND;
        Node* const left = node->as.binary.left;
        Node* const right = node->as.binary.right;
        Flow* left_true = NULL;
        Flow* left_false = NULL;
        check_branches(checker, left, &left_true, &left_false);
        require_bool(left);
        checker->flow = is_and ? left_true : left_false;
        Flow* right_true = NULL;
        Flow* right_false = NULL;
        check_branches(checker, right, &right_true, &right_false);
        require_bool(right);
        *when_true = is_and ? right_true : flow_join(checker->arena, left_true, right_true, node->position);
        *when_false = is_and ? flow_join(checker->arena, left_false, right_false, node->position) : right_false;
        node->type = builtin.bool_type;
        if (left->constant.is_known && right->constant.is_known)
        {
            bool const value = is_and ? left->constant.integer && right->constant.integer : left->constant.integer || right->constant.integer;
            node->constant = (Constant){.is_known = true, .integer = value};
        }
        return;
    }
    if (node->kind == NODE_UNARY && node->as.unary.operation == TOKEN_BANG)
    {
        Node* const operand = node->as.unary.operand;
        check_branches(checker, operand, when_false, when_true);
        require_bool(operand);
        node->type = builtin.bool_type;
        if (operand->constant.is_known)
        {
            node->constant = (Constant){.is_known = true, .integer = !operand->constant.integer};
        }
        return;
    }
    check_operand(checker, node, builtin.bool_type);
    *when_true = flow_clone(checker->arena, checker->flow);
    *when_false = flow_clone(checker->arena, checker->flow);
    if (node->kind == NODE_IS)
    {
        Node const* const value = node->as.is_case.value;
        Symbol* root = NULL;
        bool deep = false;
        char const* key = place_key(checker, value, &root, &deep);
        if (key != NULL && value->type->kind == TYPE_POINTER)
        {
            key = arena_format(checker->arena, "%s.*", key);
        }
        if (key != NULL)
        {
            fact_add(checker->arena, *when_true, case_key(checker, key, node->as.is_case.name), root, deep, false);
        }
        return;
    }
    if (node->kind == NODE_BINARY)
    {
        note_sign(checker, node, *when_true, *when_false);
    }
    bool const comparison = node->kind == NODE_BINARY && (node->as.binary.operation == TOKEN_EQUAL || node->as.binary.operation == TOKEN_NOT_EQUAL);
    if (!comparison)
    {
        return;
    }
    Node const* const left = node->as.binary.left;
    Node const* const right = node->as.binary.right;
    Node const* place = NULL;
    if (right->kind == NODE_NULL)
    {
        place = left;
    }
    else if (left->kind == NODE_NULL)
    {
        place = right;
    }
    if (place == NULL || place->type->kind != TYPE_NULLABLE)
    {
        return;
    }
    Symbol* root = NULL;
    bool deep = false;
    char const* const key = place_key(checker, place, &root, &deep);
    if (key == NULL)
    {
        return;
    }
    bool const equal = node->as.binary.operation == TOKEN_EQUAL;
    fact_add(checker->arena, *when_true, key, root, deep, equal);
    fact_add(checker->arena, *when_false, key, root, deep, !equal);
    // A ? owner known to be null holds nothing on that path
    Owner* const owner = place->kind == NODE_NAME ? owner_of(equal ? *when_true : *when_false, root) : NULL;
    if (owner != NULL && owner->state == OWNER_LIVE)
    {
        owner->state = OWNER_EMPTY;
    }
}

static void check_condition(Checker* const checker, Node* const condition, Flow** const when_true, Flow** const when_false)
{
    check_branches(checker, condition, when_true, when_false);
    require_bool(condition);
}

// A loop starts from what holds on every way round: what its body changes is forgotten
static void enter_loop(Checker* const checker, Loop* const loop, Token const* const label, Node const* const parts)
{
    for (Loop const* outer = checker->loops; outer != NULL && label != NULL; outer = outer->outer)
    {
        if (outer->label != NULL && same_name(outer->label, label))
        {
            report_error(label->position, "a loop around this one is already labelled %.*s", (int)label->length, label->text);
        }
    }
    bool calls = false;
    forget_changed(checker, parts, &calls);
    if (calls)
    {
        facts_forget_deep(checker->flow);
    }
    loop->label = label;
    loop->outer = checker->loops;
    loop->scope = checker->scope;
    loop->entry = flow_clone(checker->arena, checker->flow);
    loop->exit = NULL;
    checker->loops = loop;
}

static void add_exit(Checker const* const checker, Loop* const loop, Flow* const flow, Position const position)
{
    loop->exit = loop->exit == NULL ? flow : flow_join(checker->arena, loop->exit, flow, position);
}

// The end of a pass: owners as at the start; after the loop, its ways out meet
static void leave_loop(Checker* const checker, Loop* const loop, Flow* const ends, Position const position)
{
    check_round(checker, loop, checker->flow, position);
    checker->loops = loop->outer;
    if (ends != NULL)
    {
        add_exit(checker, loop, ends, position);
    }
    if (loop->exit == NULL)
    {
        checker->flow = flow_clone(checker->arena, loop->entry);
        checker->flow->unreachable = true;
        return;
    }
    checker->flow = loop->exit;
}

static void check_for(Checker* const checker, Node* const node)
{
    Node* const iterable = node->as.for_statement.iterable;
    Node* const end = node->as.for_statement.end;
    Token const* const index_name = node->as.for_statement.index;
    Token const* const item_name = node->as.for_statement.item;
    char text[TEXT_SIZE] = {0};
    Type const* item_type = NULL;
    if (end != NULL)
    {
        // A range: the index takes its type from the ends (untyped ends: usize, or isize from a negative start)
        if (index_name != NULL || node->as.for_statement.writes)
        {
            report_error(node->position, "a range gives one number: for i in a..b");
        }
        Type const* start_type = check_operand(checker, iterable, NULL);
        Type const* end_type = check_operand(checker, end, NULL);
        if (!is_integer(start_type) || !is_integer(end_type))
        {
            report_error(node->position, "a range's ends are integers");
        }
        if (is_untyped(start_type) && is_untyped(end_type))
        {
            Type const* const counter = iterable->constant.integer < 0 ? builtin.isize : builtin.usize;
            convert(iterable, counter);
            convert(end, counter);
        }
        else if (is_untyped(start_type))
        {
            convert(iterable, end_type);
        }
        else if (is_untyped(end_type))
        {
            convert(end, start_type);
        }
        else if (start_type != end_type && number_converts(iterable, end_type))
        {
            convert(iterable, end_type);
        }
        else if (start_type != end_type && number_converts(end, start_type))
        {
            convert(end, start_type);
        }
        else if (start_type != end_type)
        {
            char other[TEXT_SIZE] = {0};
            report_error(node->position, "a range's ends have one type, not %s and %s", describe(start_type, text), describe(end_type, other));
        }
        item_type = iterable->type;
    }
    else
    {
        Type const* const type = check_operand(checker, iterable, NULL);
        if (type->kind != TYPE_SLICE && type->kind != TYPE_ARRAY)
        {
            report_error(iterable->position, "for walks a range (a..b) or a slice, not %s", describe(type, text));
        }
        if (owns(type))
        {
            lend(checker, iterable);
        }
        item_type = type->target;
        if (owns(item_type) && !node->as.for_statement.writes)
        {
            item_type = read_view(item_type); // items that own are seen, not copied: a second owner would free twice
        }
        if (node->as.for_statement.writes)
        {
            bool const writable = type->kind == TYPE_SLICE ? writes(type->mark) : place_of(iterable).is_writable;
            if (!writable)
            {
                report_error(node->position, "for ^item writes the items: it needs a [^] slice, or a var array");
            }
            item_type = pointer_type(TOKEN_CARET, item_type);
        }
    }
    Loop loop = {0};
    enter_loop(checker, &loop, node->as.for_statement.label, node->as.for_statement.body);
    Flow* const ends = flow_clone(checker->arena, checker->flow); // walked to the end, or not at all
    push_scope(checker);
    if (index_name != NULL)
    {
        Symbol* const index = declare(checker, SYMBOL_VARIABLE, index_name, NULL);
        index->type = builtin.usize;
    }
    Symbol* const item = declare(checker, SYMBOL_VARIABLE, item_name, NULL);
    item->type = item_type;
    node->symbol = item;
    if (end != NULL && iterable->constant.is_known && iterable->constant.integer >= 0)
    {
        // for i in 0..<count: i is never negative, so it indexes with no as
        fact_add(checker->arena, checker->flow, sign_key(checker, symbol_key(checker, item)), item, false, false);
    }
    record_view(checker, item, iterable);
    check_block(checker, node->as.for_statement.body);
    end_scope(checker);
    leave_loop(checker, &loop, ends, node->position);
}

static Loop* check_jump(Checker const* const checker, Node const* const node)
{
    char const* const word = node->kind == NODE_BREAK ? "break" : "continue";
    if (checker->loops == NULL)
    {
        report_error(node->position, "%s is only inside a loop", word);
    }
    if (checker->defer_mode != DEFER_NONE)
    {
        report_error(node->position, "a defer can't leave its block: no %s in it", word);
    }
    Token const* const label = node->as.jump.label;
    if (label == NULL)
    {
        return checker->loops;
    }
    for (Loop* loop = checker->loops; loop != NULL; loop = loop->outer)
    {
        if (loop->label != NULL && same_name(loop->label, label))
        {
            return loop;
        }
    }
    report_error(label->position, "no loop around this %s is labelled %.*s", word, (int)label->length, label->text);
}

// return e in a function that fails: an error's name, or a caught error
static bool is_error_return(Checker const* const checker, Node const* const value)
{
    if (checker->fails == NULL || value == NULL || value->kind != NODE_NAME)
    {
        return false;
    }
    Symbol const* const symbol = lookup(checker, value->as.leaf.token);
    if (symbol == NULL)
    {
        return true; // an error's name, or an unknown one (which check_name reports)
    }
    return symbol->kind == SYMBOL_VARIABLE && symbol->type != NULL && symbol->type->kind == TYPE_ERROR;
}

static void check_return(Checker* const checker, Node* const node)
{
    Node* const value = node->as.return_statement.value;
    if (checker->defer_mode != DEFER_NONE)
    {
        report_error(node->position, "a defer can't leave its block: no return in it");
    }
    if (is_error_return(checker, value))
    {
        check_value(checker, value, checker->fails);
        check_exit(checker, NULL, node->position, true, "return of an error");
        checker->flow->unreachable = true;
        return;
    }
    if (checker->result->kind == TYPE_NEVER)
    {
        report_error(node->position, "this function never returns (-> never): it ends the program, or loops forever");
    }
    if (checker->result->kind == TYPE_VOID && value != NULL)
    {
        report_error(value->position, "this function returns nothing (it has no ->)");
    }
    if (checker->result->kind != TYPE_VOID && value == NULL)
    {
        char text[TEXT_SIZE] = {0};
        report_error(node->position, "this function returns %s: return a value", describe(checker->result, text));
    }
    if (value != NULL)
    {
        check_value(checker, value, checker->result);
        Symbol const* const view = local_view(value);
        if (view != NULL)
        {
            report_error(value->position, "a pointer or a slice into the local %.*s can't leave its function", (int)view->name->length, view->name->text);
        }
        Symbol const* const lent = is_viewing(checker->result) ? lent_root(checker, value) : NULL;
        if (lent != NULL)
        {
            report_error(value->position, "a view of the owner %.*s can't leave its function: %.*s is used up in it", (int)lent->name->length, lent->name->text, (int)lent->name->length, lent->name->text);
        }
    }
    check_exit(checker, NULL, node->position, false, "return");
    checker->flow->unreachable = true;
}

static void check_local(Checker* const checker, Node* const node)
{
    // The value first: the name isn't visible in its own value
    Symbol scratch = {.kind = SYMBOL_VARIABLE, .name = node->as.variable.name, .declaration = node};
    check_variable(checker, node, &scratch);
    Node* const value = node->as.variable.value;
    if (node->as.variable.type == NULL && owns(scratch.type))
    {
        use_up(checker, value, false); // inferred: check_variable only looked at it
    }
    Symbol* const symbol = declare(checker, scratch.kind, node->as.variable.name, node);
    symbol->type = scratch.type;
    symbol->constant = scratch.constant;
    symbol->is_mutable = scratch.is_mutable;
    symbol->resolution = RESOLUTION_DONE;
    if (symbol->kind != SYMBOL_VARIABLE)
    {
        return;
    }
    if (owns(symbol->type))
    {
        owner_add(checker->arena, checker->flow, symbol, value->kind == NODE_NULL ? OWNER_EMPTY : OWNER_LIVE, node->position, checker->scope);
        owner_of(checker->flow, symbol)->emptied = literal_emptied(value);
    }
    learn_value(checker, symbol_key(checker, symbol), symbol, false, symbol->type, value);
    record_view(checker, symbol, value);
}

static void check_defer(Checker* const checker, Node* const node)
{
    if (checker->defer_mode != DEFER_NONE)
    {
        report_error(node->position, "a defer goes in a block, not in another defer");
    }
    // It runs when the block exits: nothing known now about ? places holds then
    Flow* const saved = checker->flow;
    Flow* const inner = flow_clone(checker->arena, saved);
    inner->fact_count = 0;
    checker->flow = inner;
    checker->defer_mode = node->as.defer_statement.on_error ? DEFER_ON_ERROR : DEFER_ALWAYS;
    Node* const body = node->as.defer_statement.body;
    if (body->kind == NODE_BLOCK)
    {
        // Its own block: what it declares stays in it, but what it uses up is used up by the block it's in
        for (size_t index = 0; index < body->as.block.statements.length; index++)
        {
            check_statement(checker, body->as.block.statements.items[index]);
        }
        check_block_end(checker, body->as.block.value);
    }
    else
    {
        check_statement(checker, body);
    }
    checker->defer_mode = DEFER_NONE;
    saved->owners = inner->owners;
    saved->owner_count = inner->owner_count;
    saved->owner_capacity = inner->owner_capacity;
    checker->flow = saved;
}

static void check_statement(Checker* const checker, Node* const node)
{
    checker->made = 0;
    switch (node->kind)
    {
        case NODE_VARIABLE:
            check_local(checker, node);
            return;
        case NODE_ASSIGNMENT:
            check_assignment(checker, node);
            return;
        case NODE_EXPRESSION_STATEMENT:
        {
            Node* const expression = node->as.expression_statement.expression;
            if (handled_value(expression)->kind != NODE_CALL)
            {
                report_error(expression->position, "this does nothing: only a call stands as a statement");
            }
            check_expression(checker, expression, NULL);
            if (owns(expression->type))
            {
                report_error(expression->position, "this gives an owner, which would be lost: keep it, or free it");
            }
            return;
        }
        case NODE_BLOCK:
            check_block(checker, node);
            return;
        case NODE_IF:
        {
            Flow* when_true = NULL;
            Flow* when_false = NULL;
            check_condition(checker, node->as.if_statement.condition, &when_true, &when_false);
            checker->flow = when_true;
            check_block(checker, node->as.if_statement.then);
            Flow* const after_then = checker->flow;
            checker->flow = when_false;
            if (node->as.if_statement.otherwise != NULL)
            {
                check_statement(checker, node->as.if_statement.otherwise);
            }
            checker->flow = flow_join(checker->arena, after_then, checker->flow, node->position);
            return;
        }
        case NODE_WHILE:
        {
            Loop loop = {0};
            enter_loop(checker, &loop, node->as.while_statement.label, node);
            Flow* when_true = NULL;
            Flow* when_false = NULL;
            check_condition(checker, node->as.while_statement.condition, &when_true, &when_false);
            checker->flow = when_true;
            check_block(checker, node->as.while_statement.body);
            leave_loop(checker, &loop, when_false, node->position);
            return;
        }
        case NODE_FOR:
            check_for(checker, node);
            return;
        case NODE_LOOP:
        {
            Loop loop = {0};
            enter_loop(checker, &loop, node->as.loop_statement.label, node->as.loop_statement.body);
            check_block(checker, node->as.loop_statement.body);
            leave_loop(checker, &loop, NULL, node->position);
            return;
        }
        case NODE_BREAK:
        case NODE_CONTINUE:
        {
            Loop* const loop = check_jump(checker, node);
            char const* const word = node->kind == NODE_BREAK ? "break" : "continue";
            check_exit(checker, loop->scope, node->position, false, word);
            Flow* const out = flow_leave(checker, loop->scope);
            if (node->kind == NODE_BREAK)
            {
                add_exit(checker, loop, out, node->position);
            }
            else
            {
                check_round(checker, loop, out, node->position);
            }
            checker->flow->unreachable = true;
            return;
        }
        case NODE_RETURN:
            check_return(checker, node);
            return;
        case NODE_DEFER:
            check_defer(checker, node);
            return;
        case NODE_MATCH:
            check_match(checker, node, NULL, false);
            return;
        case NODE_UNSAFE:
            checker->unsafe_depth++;
            check_block(checker, node->as.unsafe_block.body);
            checker->unsafe_depth--;
            return;
        default:
            report_error(node->position, "expected a statement");
    }
}

// Whether a loop's body has a break that leaves it (a break in a loop inside leaves that one, unless labelled)
static bool breaks_out(Node const* const node, Token const* const label, bool const nested)
{
    switch (node->kind)
    {
        case NODE_BREAK:
            if (node->as.jump.label == NULL)
            {
                return !nested;
            }
            return label != NULL && same_name(node->as.jump.label, label);
        case NODE_BLOCK:
            for (size_t index = 0; index < node->as.block.statements.length; index++)
            {
                if (breaks_out(node->as.block.statements.items[index], label, nested))
                {
                    return true;
                }
            }
            return false;
        case NODE_IF:
            return breaks_out(node->as.if_statement.then, label, nested) || (node->as.if_statement.otherwise != NULL && breaks_out(node->as.if_statement.otherwise, label, nested));
        case NODE_WHILE: return breaks_out(node->as.while_statement.body, label, true);
        case NODE_FOR: return breaks_out(node->as.for_statement.body, label, true);
        case NODE_LOOP: return breaks_out(node->as.loop_statement.body, label, true);
        default: return false;
    }
}

// Whether control can't reach the end of the statement: it returns on every path, or loops forever
static bool always_returns(Node const* const node)
{
    switch (node->kind)
    {
        case NODE_RETURN: return true;
        case NODE_EXPRESSION_STATEMENT:
        {
            Type const* const type = node->as.expression_statement.expression->type;
            return type != NULL && type->kind == TYPE_NEVER;
        }
        case NODE_BLOCK:
            for (size_t index = 0; index < node->as.block.statements.length; index++)
            {
                if (always_returns(node->as.block.statements.items[index]))
                {
                    return true;
                }
            }
            return node->as.block.value != NULL && node->as.block.value->type != NULL && node->as.block.value->type->kind == TYPE_NEVER;
        case NODE_MATCH:
            for (size_t index = 0; index < node->as.match.arms.length; index++)
            {
                if (!always_returns(node->as.match.arms.items[index]->as.arm.body))
                {
                    return false;
                }
            }
            return true;
        case NODE_UNSAFE: return always_returns(node->as.unsafe_block.body);
        case NODE_IF:
            return node->as.if_statement.otherwise != NULL && always_returns(node->as.if_statement.then) && always_returns(node->as.if_statement.otherwise);
        case NODE_LOOP:
            return !breaks_out(node->as.loop_statement.body, node->as.loop_statement.label, false);
        default: return false;
    }
}

static void check_main(Node const* const node, Type const* const type)
{
    bool const no_arguments = type->parameter_count == 0;
    bool const arguments = type->parameter_count == 1 && type->parameters[0] == slice_type(TOKEN_STAR, slice_type(TOKEN_STAR, builtin.u8));
    bool const result = type->result == builtin.void_type || type->result == builtin.u8;
    if (!(no_arguments || arguments) || !result)
    {
        report_error(node->position, "main is fn main(), or fn main(arguments: [*][*]u8), with no result or -> u8, and maybe fails E");
    }
}

static void check_function(Checker* const checker, Node* const node)
{
    Symbol const* const symbol = node->symbol;
    Type const* const type = symbol->type;
    if (is_named(node->as.function.name, "main"))
    {
        check_main(node, type);
    }
    check_body(checker, node, type, node->as.function.name);
}

// A function's or a lambda's parameters and body (name: null for a lambda)
static void check_body(Checker* const checker, Node* const node, Type const* const type, Token const* const name)
{
    static Token const lambda_name = {.kind = TOKEN_IDENTIFIER, .text = "this lambda", .length = 11};
    Token const* const shown = name != NULL ? name : &lambda_name;
    Position const where = name != NULL ? name->position : node->position;
    checker->result = type->result;
    checker->fails = type->fails;
    checker->loops = NULL;
    checker->flow = flow_new(checker->arena);
    push_scope(checker);
    Nodes const* const parameters = &node->as.function.parameters;
    for (size_t index = 0; index < parameters->length; index++)
    {
        Node* const parameter = parameters->items[index];
        Symbol* const declared = declare(checker, SYMBOL_VARIABLE, parameter->as.parameter.name, parameter);
        declared->type = type->parameters[index];
        declared->is_mutable = parameter->as.parameter.is_mutable;
        declared->is_parameter = true;
        declared->resolution = RESOLUTION_DONE;
        if (owns(declared->type))
        {
            owner_add(checker->arena, checker->flow, declared, OWNER_LIVE, parameter->position, checker->scope);
        }
    }
    int const unsafe_depth = checker->unsafe_depth;
    checker->unsafe_depth = node->as.function.is_unsafe ? 1 : (name != NULL ? 0 : unsafe_depth);
    check_block(checker, node->as.function.body);
    end_scope(checker);
    checker->unsafe_depth = unsafe_depth;
    if (type->result->kind == TYPE_NEVER && !always_returns(node->as.function.body))
    {
        report_error(where, "%.*s is -> never, but can reach its end", (int)shown->length, shown->text);
    }
    if (type->result->kind != TYPE_VOID && type->result->kind != TYPE_NEVER && !always_returns(node->as.function.body))
    {
        report_error(where, "%.*s can reach its end without returning a value", (int)shown->length, shown->text);
    }
    checker->result = NULL;
    checker->fails = NULL;
    checker->flow = flow_new(checker->arena);
}

// The passes

// A type of a module other than the root: lexer.Token in messages, lexer_Token in C (types share one header)
static Type* qualified(Checker* const checker, Type* const type, bool const in_extern)
{
    if (!in_extern && !checker->module->is_root)
    {
        type->name = arena_format(checker->arena, "%s.%s", checker->module->name, type->name);
        char* const c_name = arena_allocate(checker->arena, strlen(type->name) + 1);
        strcpy(c_name, type->name);
        for (char* at = c_name; *at != '\0'; at++)
        {
            *at = *at == '.' ? '_' : *at;
        }
        type->c_name = c_name;
    }
    return type;
}

// An opaque type C declares (FILE), as another module's extern block has it already: the same type in every
// module, by its C name
static Type const* extern_opaque(Checker const* const checker, Token const* const name)
{
    for (size_t index = 0; index < checker->program->count; index++)
    {
        Module const* const module = checker->program->modules[index];
        for (Symbol const* symbol = module->globals->symbols; module != checker->module && symbol != NULL; symbol = symbol->next)
        {
            if (symbol->kind == SYMBOL_TYPE && symbol->is_extern && symbol->type != NULL && symbol->type->kind == TYPE_OPAQUE && same_name(symbol->name, name))
            {
                return symbol->type;
            }
        }
    }
    return NULL;
}

static void collect(Checker* const checker, Node* const declaration, bool const in_extern)
{
    switch (declaration->kind)
    {
        case NODE_TYPE_DECLARATION:
        {
            Symbol* const symbol = declare(checker, SYMBOL_TYPE, declaration->as.type_declaration.name, declaration);
            if (is_generic(declaration))
            {
                // Only its copies are types: List<i32>
                if (declaration->as.type_declaration.type->kind == NODE_ERROR_TYPE)
                {
                    report_error(declaration->position, "an error set has no type parameters");
                }
                symbol->resolution = RESOLUTION_DONE;
                return;
            }
            symbol->is_extern = in_extern;
            Node const* const type = declaration->as.type_declaration.type;
            if (type == NULL)
            {
                Type const* const known = in_extern ? extern_opaque(checker, declaration->as.type_declaration.name) : NULL;
                symbol->type = known != NULL ? known : qualified(checker, named_type(TYPE_OPAQUE, declaration->as.type_declaration.name, declaration), in_extern);
                symbol->resolution = RESOLUTION_DONE;
            }
            else if (type->kind == NODE_ERROR_TYPE)
            {
                symbol->type = qualified(checker, named_type(TYPE_ERROR, declaration->as.type_declaration.name, declaration), in_extern);
            }
            else if (type->kind == NODE_STRUCT_TYPE)
            {
                Type* const made = qualified(checker, named_type(TYPE_STRUCT, declaration->as.type_declaration.name, declaration), in_extern);
                made->is_extern = in_extern;
                symbol->type = made;
            }
            else if (type->kind == NODE_ENUM_TYPE)
            {
                Type* const made = qualified(checker, named_type(TYPE_ENUM, declaration->as.type_declaration.name, declaration), in_extern);
                made->is_extern = in_extern;
                symbol->type = made;
            }
            return;
        }
        case NODE_FUNCTION:
        {
            if (is_generic(declaration) && is_named(declaration->as.function.name, "main"))
            {
                report_error(declaration->position, "main isn't generic");
            }
            if (is_generic(declaration) && declaration->as.function.is_export)
            {
                report_error(declaration->position, "an export fn isn't generic: C calls one function");
            }
            Symbol* const symbol = declare(checker, SYMBOL_FUNCTION, declaration->as.function.name, declaration);
            symbol->is_extern = in_extern;
            if (!checker->module->is_root && !in_extern && is_named(declaration->as.function.name, "main"))
            {
                report_error(declaration->position, "main goes in the program's root (the file given to cx), not in %s", checker->module->name);
            }
            return;
        }
        case NODE_VARIABLE:
        {
            Symbol* const symbol = declare(checker, SYMBOL_VARIABLE, declaration->as.variable.name, declaration);
            symbol->is_extern = in_extern;
            symbol->is_mutable = declaration->as.variable.is_mutable;
            return;
        }
        case NODE_EXTERN:
            if (declaration->as.extern_block.header->string.length == 0)
            {
                report_error(declaration->position, "an extern block names its header: extern \"stdio.h\"");
            }
            for (size_t index = 0; index < declaration->as.extern_block.declarations.length; index++)
            {
                collect(checker, declaration->as.extern_block.declarations.items[index], true);
            }
            return;
        case NODE_USE:
        {
            // Its last name, and its path's first: both reach it
            Token const* const path = declaration->as.use.path;
            size_t const length = declaration->as.use.path_length;
            Module* const module = program_find(checker->program, path, length);
            if (module == checker->module)
            {
                report_error(declaration->position, "a module doesn't use itself");
            }
            if (module->is_root)
            {
                report_error(declaration->position, "%s is the program's root: it isn't used", module->name);
            }
            Symbol const* const existing = lookup(checker, &path[length - 1]);
            if (existing != NULL && existing->kind == SYMBOL_MODULE && existing->module != NULL)
            {
                report_error(declaration->position, "%.*s is already a use's name (%s)", (int)path[length - 1].length, path[length - 1].text, existing->module->name);
            }
            if (existing == NULL || existing->kind != SYMBOL_MODULE)
            {
                Symbol* const symbol = declare(checker, SYMBOL_MODULE, &path[length - 1], NULL);
                symbol->module = module;
                symbol->resolution = RESOLUTION_DONE;
            }
            else
            {
                ((Symbol*)existing)->module = module; // a path's first name before: now a module's too
            }
            if (length > 1 && lookup(checker, &path[0]) == NULL)
            {
                Symbol* const first = declare(checker, SYMBOL_MODULE, &path[0], NULL);
                first->module = NULL;
                first->resolution = RESOLUTION_DONE;
            }
            else if (length > 1 && lookup(checker, &path[0])->kind != SYMBOL_MODULE)
            {
                report_error(declaration->position, "%.*s is already declared: a use's path can't start with it", (int)path[0].length, path[0].text);
            }
            declaration->symbol = NULL;
            return;
        }
        default:
            report_error(declaration->position, "expected a declaration");
    }
}

static void resolve(Checker* const checker, Node* const declaration)
{
    switch (declaration->kind)
    {
        case NODE_TYPE_DECLARATION:
        {
            Symbol* const symbol = declaration->symbol;
            if (symbol->type == NULL)
            {
                resolve_alias(checker, symbol);
            }
            else if (symbol->type->kind == TYPE_STRUCT)
            {
                complete_struct(checker, symbol->type);
            }
            else if (symbol->type->kind == TYPE_ENUM)
            {
                complete_enum(checker, symbol->type);
            }
            else if (symbol->type->kind == TYPE_ERROR)
            {
                complete_error(checker, (Type*)symbol->type, declaration->as.type_declaration.type);
            }
            return;
        }
        case NODE_FUNCTION:
            declaration->symbol->type = function_signature(checker, declaration);
            return;
        case NODE_VARIABLE:
            if (declaration->symbol->is_extern)
            {
                Type const* const type = resolve_type(checker, declaration->as.variable.type);
                require_value_type(checker, type, declaration->as.variable.type->position);
                declaration->symbol->type = type;
                declaration->symbol->resolution = RESOLUTION_DONE;
            }
            return;
        case NODE_EXTERN:
            for (size_t index = 0; index < declaration->as.extern_block.declarations.length; index++)
            {
                resolve(checker, declaration->as.extern_block.declarations.items[index]);
            }
            return;
        default:
            return;
    }
}

// Each pass goes over every module before the next starts: names first (so modules can use each other in a
// cycle), then types and signatures, then globals' values, then functions
void check(Program* const program, Arena* const arena)
{
    Checker checker = {.arena = arena, .strings = program->strings, .program = program, .result = NULL, .loops = NULL, .flow = flow_new(arena)};
    for (size_t module = 0; module < program->count; module++)
    {
        program->modules[module]->globals = arena_allocate(arena, sizeof(Scope));
    }
    for (int pass = 0; pass < 4; pass++)
    {
        for (size_t module = 0; module < program->count; module++)
        {
            enter_module(&checker, program->modules[module]);
            Nodes const* const declarations = &program->modules[module]->file->as.file.declarations;
            for (size_t index = 0; index < declarations->length; index++)
            {
                Node* const declaration = declarations->items[index];
                if (pass == 0)
                {
                    collect(&checker, declaration, false);
                }
                else if (pass == 1 && !is_generic(declaration))
                {
                    resolve(&checker, declaration);
                }
                else if (pass == 2 && declaration->kind == NODE_VARIABLE)
                {
                    resolve_global(&checker, declaration->symbol);
                }
                else if (pass == 3 && declaration->kind == NODE_FUNCTION && !is_generic(declaration))
                {
                    check_function(&checker, declaration);
                }
            }
        }
    }
    // The copies: each function's body, and each type's fields, until checking them makes no more
    size_t checked = 0;
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (; checked < checker.pending.length; checked++)
        {
            Node* const declaration = checker.pending.items[checked];
            Context const saved = enter_declaration(&checker, declaration->symbol);
            check_function(&checker, declaration);
            leave_declaration(&checker, saved);
            changed = true;
        }
        for (size_t module = 0; module < program->count; module++)
        {
            Nodes const* const instances = &program->modules[module]->instances;
            for (size_t index = 0; index < instances->length; index++)
            {
                Symbol const* const symbol = instances->items[index]->symbol;
                bool const unfinished = symbol->kind == SYMBOL_TYPE && symbol->type != NULL && symbol->resolution != RESOLUTION_DONE;
                if (unfinished && (symbol->type->kind == TYPE_STRUCT || symbol->type->kind == TYPE_ENUM))
                {
                    require_value_type(&checker, symbol->type, symbol->used_at);
                    changed = true;
                }
            }
        }
    }
}
