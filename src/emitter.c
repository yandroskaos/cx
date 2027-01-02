// The emitter (see emitter.h). Each expression becomes a C expression; what C would evaluate in another order
// (two operands with calls in them) or more than once goes first into temporaries, in a prelude written before
// the statement. Checks C can't skip call the runtime's helpers with the Cx position; checks the checker settled
// (a constant index into an array, a constant divisor) leave plain C.
#include "emitter.h"
#include "program.h"
#include "checker.h"
#include "report.h"
#include "types.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Growing text

struct Text
{
    char* data;
    size_t length;
    size_t capacity;
};
typedef struct Text Text;

static void text_append(Text* const text, char const* const data, size_t const length)
{
    if (text->length + length + 1 > text->capacity)
    {
        size_t capacity = text->capacity == 0 ? 256 : text->capacity;
        while (text->length + length + 1 > capacity)
        {
            capacity *= 2;
        }
        text->data = reallocate(text->data, capacity);
        text->capacity = capacity;
    }
    memcpy(text->data + text->length, data, length);
    text->length += length;
    text->data[text->length] = '\0';
}

static void text_put(Text* const text, char const* const data)
{
    text_append(text, data, strlen(data));
}

static void text_vprintf(Text* const text, char const* const format, va_list arguments)
{
    va_list copy;
    va_copy(copy, arguments);
    int const length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    char* const buffer = allocate((size_t)length + 1);
    vsnprintf(buffer, (size_t)length + 1, format, arguments);
    text_append(text, buffer, (size_t)length);
    free(buffer);
}

static void text_printf(Text* const text, char const* const format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    text_vprintf(text, format, arguments);
    va_end(arguments);
}

static void text_free(Text* const text)
{
    free(text->data);
    *text = (Text){0};
}

// The emitter's state

// C's precedence: what an emitted expression binds as, so its parent knows whether to put it in parentheses
enum Level
{
    LEVEL_CONDITIONAL = 3, // c ? a : b
    LEVEL_BINARY = 4,   // the lowest binary operator, ||; the others are between this and LEVEL_UNARY
    LEVEL_UNARY = 15,   // -a, !a, *p, &x, (T)x
    LEVEL_POSTFIX = 16, // names, literals, calls, a.b, a[i]
};
typedef enum Level Level;

struct Emitted
{
    char const* text;
    int level;
    TokenKind operation; // a binary operator's, for the parentheses gcc asks for; TOKEN_END for the rest
};
typedef struct Emitted Emitted;

// A generated type: a slice, an array or a function type, under its C name; or a struct of the program
struct TypeEntry
{
    Type const* type;
    char const* name;
    bool defined;
};
typedef struct TypeEntry TypeEntry;

// A slice conversion the program needs ([^]T to [*]T, or a narrower mark inside)
struct Conversion
{
    Type const* from;
    Type const* to;
    char const* name;
};
typedef struct Conversion Conversion;

// A defer, to be copied before every way out of its block: a statement, or a line of the emitter's own (new
// frees what it allocated when a field's try fails)
struct EmitDefer
{
    Node const* body;
    char const* text;
    bool on_error;
};
typedef struct EmitDefer EmitDefer;

struct EmitScope;
typedef struct EmitScope EmitScope;

struct EmitScope
{
    EmitDefer* defers;
    size_t count;
    size_t capacity;
    EmitScope* outer;
};

struct EmitLoop;
typedef struct EmitLoop EmitLoop;

struct EmitLoop
{
    Token const* label;
    EmitScope* scope; // the scopes around the loop: a break or a continue runs the defers inside it
    char const* break_label;    // C labels, for goto from an inner loop (or from a continue that must still run
    char const* continue_label; // the step): named when a jump first needs one
    bool continue_needs_goto;
    EmitLoop* outer;
};

// A fn used where a closure is expected runs through an adapter that takes the context: one for each named
// function (key: its symbol), one for each fn type of the values (key: the type)
struct Adapter
{
    void const* key;
    char const* name;
};
typedef struct Adapter Adapter;

struct Emitter
{
    Arena* arena;
    char const* strings;
    Text out;
    Text* prelude; // the current statement's temporaries
    size_t indent;
    TypeEntry* entries;
    size_t entry_count;
    size_t entry_capacity;
    Conversion* conversions;
    size_t conversion_count;
    size_t conversion_capacity;
    char const** taken; // names the program declares, and generated ones: no two the same
    size_t taken_count;
    size_t taken_capacity;
    char const** macros; // the global constants' #define names: a Cx name that is one gets a _ in C
    size_t macro_count;
    size_t macro_capacity;
    char const** labels; // the current function's C labels
    size_t label_count;
    size_t label_capacity;
    size_t temporaries;
    EmitLoop* loops;
    EmitScope* scopes;
    Type const* fails;    // what the current function fails with, or null
    Type const* result;   // and its result
    Token const** errors; // every error's name, in the order of C's enum (out_of_memory first)
    size_t error_count;
    size_t error_capacity;
    bool in_main;
    char const* function_name; // the current function's C name, for its lambdas'
    size_t lambda_count;
    Node const* lambda; // the lambda being emitted: its captures are reached through its context
    Text lifted;        // the lambdas, as functions of their own (and their contexts)
    char const** releases; // the deep free and leak functions made so far, by name
    size_t release_count;
    size_t release_capacity;
    Text release_prototypes;
    Text release_bodies;
    Adapter* adapters;  // the fns used as closures in this file, and their adapters
    size_t adapter_count;
    size_t adapter_capacity;
    bool in_static;     // a global's initializer: braces, no compound literals
    bool keep_name;     // under &: a typed constant is its variable, not its value
    size_t literal_depth; // inside a struct or array literal: zeros written in full, as gcc asks
};
typedef struct Emitter Emitter;

static Emitted emit_value(Emitter* const emitter, Node const* const node);
static void mark_unused(Emitter* const emitter, Nodes const* const parameters);
static bool owns_inside(Type const* const type); // a value that owns writes like a ^, let or var: not const in C
static void emit_statement(Emitter* const emitter, Node const* const node);
static char const* c_type(Emitter* const emitter, Type const* const type);

// Strings

static char const* format(Emitter* const emitter, char const* const pattern, ...)
{
    va_list arguments;
    va_start(arguments, pattern);
    va_list copy;
    va_copy(copy, arguments);
    int const length = vsnprintf(NULL, 0, pattern, copy);
    va_end(copy);
    char* const buffer = arena_allocate(emitter->arena, (size_t)length + 1);
    vsnprintf(buffer, (size_t)length + 1, pattern, arguments);
    va_end(arguments);
    return buffer;
}

static bool is_named(Token const* const token, char const* const text)
{
    return token->length == strlen(text) && memcmp(token->text, text, token->length) == 0;
}

// Whether C text is a name alone: a temporary, a variable
static bool is_identifier(char const* const text)
{
    for (char const* at = text; *at != '\0'; at++)
    {
        bool const letter = (*at >= 'a' && *at <= 'z') || (*at >= 'A' && *at <= 'Z') || *at == '_';
        if (!letter && !(at > text && *at >= '0' && *at <= '9'))
        {
            return false;
        }
    }
    return text[0] != '\0';
}

static void grow(void** const items, size_t* const capacity, size_t const count, size_t const size)
{
    if (count == *capacity)
    {
        *capacity = *capacity == 0 ? 16 : *capacity * 2;
        *items = reallocate(*items, *capacity * size);
    }
}

static bool is_taken(Emitter const* const emitter, char const* const name)
{
    for (size_t index = 0; index < emitter->taken_count; index++)
    {
        if (strcmp(emitter->taken[index], name) == 0)
        {
            return true;
        }
    }
    return false;
}

static void take(Emitter* const emitter, char const* const name)
{
    grow((void**)&emitter->taken, &emitter->taken_capacity, emitter->taken_count, sizeof(char const*));
    emitter->taken[emitter->taken_count] = name;
    emitter->taken_count++;
}

// A name for something generated: base, or base_2, base_3... if the program has it already
static char const* unique(Emitter* const emitter, char const* const base)
{
    char const* name = base;
    for (unsigned count = 2; is_taken(emitter, name); count++)
    {
        name = format(emitter, "%s_%u", base, count);
    }
    take(emitter, name);
    return name;
}

// A Cx name in C: as it is, unless C keeps it (a keyword, a macro from the headers cx.h includes) or it starts
// with cx_ (the generated names): then with a _ after it
static char const* c_name(Emitter* const emitter, Token const* const name)
{
    static char const* const reserved[] = {
        "auto",
        "break",
        "case",
        "char",
        "const",
        "continue",
        "default",
        "do",
        "double",
        "else",
        "enum",
        "extern",
        "float",
        "for",
        "goto",
        "if",
        "inline",
        "int",
        "long",
        "register",
        "restrict",
        "return",
        "short",
        "signed",
        "sizeof",
        "static",
        "struct",
        "switch",
        "typedef",
        "union",
        "unsigned",
        "void",
        "volatile",
        "while",
        "_Alignas",
        "_Alignof",
        "_Atomic",
        "_Bool",
        "_Complex",
        "_Generic",
        "_Imaginary",
        "_Noreturn",
        "_Static_assert",
        "_Thread_local",
        "bool",
        "true",
        "false",
        "NULL",
        "EOF",
        "errno",
        "assert",
        "offsetof",
        "main",
        "INFINITY",
        "NAN",
    };
    char const* const text = format(emitter, "%.*s", (int)name->length, name->text);
    bool keep = strncmp(text, "cx_", 3) != 0;
    for (size_t index = 0; keep && index < sizeof reserved / sizeof reserved[0]; index++)
    {
        keep = strcmp(text, reserved[index]) != 0;
    }
    for (size_t index = 0; keep && index < emitter->macro_count; index++)
    {
        keep = strcmp(text, emitter->macros[index]) != 0;
    }
    return keep ? text : format(emitter, "%s_", text);
}

// A module's path in C: numbers_checked
static char const* module_prefix(Emitter* const emitter, Module const* const module)
{
    char* const text = (char*)format(emitter, "%s", module->name);
    for (char* at = text; *at != '\0'; at++)
    {
        *at = *at == '.' ? '_' : *at;
    }
    return text;
}

// Whether a global is seen by other modules: pub, in a module other than the root (export fn keeps its own name)
static bool is_shared(Symbol const* const symbol)
{
    Node const* const declaration = symbol->declaration;
    if (declaration == NULL || symbol->is_extern || symbol->module == NULL || symbol->module->is_root)
    {
        return false;
    }
    bool const function = declaration->kind == NODE_FUNCTION && declaration->as.function.is_public && !declaration->as.function.is_export;
    return function || (declaration->kind == NODE_VARIABLE && declaration->as.variable.is_public);
}

// A global constant (a number, a bool or a string): a #define in C, its name in capitals
static bool is_macro_constant(Symbol const* const symbol)
{
    if (!symbol->is_global || symbol->is_extern || symbol->declaration == NULL || symbol->declaration->kind != NODE_VARIABLE)
    {
        return false;
    }
    TypeKind const kind = symbol->type->kind;
    return symbol->kind == SYMBOL_CONSTANT || (symbol->constant.is_known && (kind == TYPE_INTEGER || kind == TYPE_FLOAT || kind == TYPE_BOOL));
}

// Whether a name in capitals may be one of C's own macros (the headers cx.h includes) or the runtime's
static bool is_c_macro(char const* const name)
{
    static char const* const names[] = {"EOF", "NULL", "BUFSIZ", "FILENAME_MAX", "FOPEN_MAX", "L_tmpnam", "TMP_MAX", "RAND_MAX", "MB_CUR_MAX", "CHAR_BIT", "CHAR_MAX", "CHAR_MIN", "SCHAR_MAX", "SCHAR_MIN", "UCHAR_MAX", "SHRT_MAX", "SHRT_MIN", "USHRT_MAX", "INT_MAX", "INT_MIN", "UINT_MAX", "LONG_MAX", "LONG_MIN", "ULONG_MAX", "LLONG_MAX", "LLONG_MIN", "ULLONG_MAX", "MB_LEN_MAX", "SIZE_MAX", "PTRDIFF_MAX", "PTRDIFF_MIN", "INTPTR_MAX", "INTPTR_MIN", "UINTPTR_MAX", "INTMAX_MAX", "INTMAX_MIN", "UINTMAX_MAX", "SIG_ATOMIC_MAX", "SIG_ATOMIC_MIN", "WCHAR_MAX", "WCHAR_MIN", "WINT_MAX", "WINT_MIN", "INFINITY", "NAN", "HUGE_VAL", "HUGE_VALF", "HUGE_VALL", "M_PI", "M_E", "FP_NAN", "FP_INFINITE", "FP_ZERO", "FP_NORMAL", "FP_SUBNORMAL", "EDOM", "ERANGE", "EILSEQ", "_IOFBF", "_IOLBF", "_IONBF"};
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++)
    {
        if (strcmp(name, names[index]) == 0)
        {
            return true;
        }
    }
    static char const* const prefixes[] = {"CX_", "INT", "UINT", "SEEK_", "EXIT_", "PRI", "SCN", "FLT_", "DBL_", "LDBL_", "MATH_", "__"};
    for (size_t index = 0; index < sizeof prefixes / sizeof prefixes[0]; index++)
    {
        if (strncmp(name, prefixes[index], strlen(prefixes[index])) == 0)
        {
            return true;
        }
    }
    return false;
}

// A global constant's #define name: its name in capitals, after its module's path outside the root (LIMIT,
// LEXER_MAX_TOKENS), with a _ after it where C's headers may have it (INT64_MAX_)
static char const* macro_name(Emitter* const emitter, Symbol const* const symbol)
{
    bool const root = symbol->module == NULL || symbol->module->is_root;
    char* const text = (char*)(root ? format(emitter, "%.*s", (int)symbol->name->length, symbol->name->text) : format(emitter, "%s_%.*s", module_prefix(emitter, symbol->module), (int)symbol->name->length, symbol->name->text));
    for (char* at = text; *at != '\0'; at++)
    {
        *at = (*at >= 'a' && *at <= 'z') ? (char)(*at - 'a' + 'A') : *at;
    }
    return is_c_macro(text) ? format(emitter, "%s_", text) : text;
}

static char const* string_literal(Emitter* const emitter, char const* const bytes, size_t const length);
static char const* integer_literal(Emitter* const emitter, __int128 const value, Type const* const type);
static char const* float_literal(Emitter* const emitter, double const value, Type const* const type);

// A global constant's value in its #define: as its type writes it in C (((size_t)64), 0.5f, true, "hello"), or
// untyped as a literal
static char const* macro_value(Emitter* const emitter, Symbol const* const symbol)
{
    Type const* const type = symbol->type;
    Constant const constant = symbol->constant;
    switch (type->kind)
    {
        case TYPE_UNTYPED_STRING:
        {
            Token const* const token = symbol->declaration->as.variable.value->as.leaf.token;
            return string_literal(emitter, emitter->strings + token->string.offset, token->string.length);
        }
        case TYPE_UNTYPED_INTEGER: return integer_literal(emitter, constant.integer, builtin.isize);
        case TYPE_UNTYPED_FLOAT: return float_literal(emitter, constant.number, builtin.f64);
        case TYPE_FLOAT: return float_literal(emitter, constant.number, type);
        case TYPE_BOOL: return constant.integer != 0 ? "true" : "false";
        default: return format(emitter, "((%s)%s)", c_type(emitter, type), integer_literal(emitter, constant.integer, type));
    }
}

// A global's C name: a shared one has its module's path in front (lexer_next); the rest keep theirs
static char const* global_name(Emitter* const emitter, Symbol const* const symbol)
{
    if (symbol->origin != NULL)
    {
        // A copy of a generic function: its name, then its type arguments (make_i32, vector_push_lexer_Token)
        char const* name = global_name(emitter, symbol->origin);
        for (size_t index = 0; index < symbol->argument_count; index++)
        {
            name = format(emitter, "%s_%s", name, type_mangle(symbol->arguments[index]));
        }
        return name;
    }
    if (is_shared(symbol))
    {
        return format(emitter, "%s_%.*s", module_prefix(emitter, symbol->module), (int)symbol->name->length, symbol->name->text);
    }
    if (symbol->is_extern)
    {
        return format(emitter, "%.*s", (int)symbol->name->length, symbol->name->text); // C's own name (EOF, errno)
    }
    return c_name(emitter, symbol->name);
}

// A declared type's C name: a module's other than the root's has its path (lexer_Token)
static char const* declared_name(Emitter* const emitter, Type const* const type, Token const* const name)
{
    bool const qualified = type->c_name != NULL && type->name != NULL && strcmp(type->c_name, type->name) != 0;
    return qualified ? type->c_name : c_name(emitter, name); // an alias of an unnamed type (fn(...)) has no name of its own
}

static char const* where(Emitter* const emitter, Position const position)
{
    return format(emitter, "CX_FILE \":%zu:%zu\"", position.line, position.column);
}

static char const* temporary(Emitter* const emitter, char const* const purpose)
{
    emitter->temporaries++;
    return format(emitter, "cx_%s_%zu", purpose, emitter->temporaries);
}

static void indent(Text* const text, size_t const depth)
{
    for (size_t index = 0; index < depth; index++)
    {
        text_put(text, "    ");
    }
}

// A line of the current statement's prelude
static void prelude_line(Emitter* const emitter, char const* const line)
{
    indent(emitter->prelude, emitter->indent);
    text_put(emitter->prelude, line);
    text_put(emitter->prelude, "\n");
}

static void line(Emitter* const emitter, char const* const pattern, ...)
{
    indent(&emitter->out, emitter->indent);
    va_list arguments;
    va_start(arguments, pattern);
    text_vprintf(&emitter->out, pattern, arguments);
    va_end(arguments);
    text_put(&emitter->out, "\n");
}

// Types

static char const* mangle(Emitter* const emitter, Type const* const type)
{
    (void)emitter;
    return type_mangle(type);
}

static TypeEntry* find_entry(Emitter const* const emitter, Type const* const type)
{
    for (size_t index = 0; index < emitter->entry_count; index++)
    {
        if (emitter->entries[index].type == type)
        {
            return &emitter->entries[index];
        }
    }
    return NULL;
}

// An owner's slice is a [^]T's in C
static Type const* c_view(Type const* const type)
{
    return type->kind == TYPE_SLICE && type->mark == TOKEN_AT ? slice_type(TOKEN_CARET, type->target) : type;
}

static char const* entry_name(Emitter* const emitter, Type const* const given)
{
    Type const* const type = c_view(given);
    TypeEntry const* const found = find_entry(emitter, type);
    if (found != NULL)
    {
        return found->name;
    }
    char const* const name = unique(emitter, mangle(emitter, type));
    grow((void**)&emitter->entries, &emitter->entry_capacity, emitter->entry_count, sizeof(TypeEntry));
    emitter->entries[emitter->entry_count] = (TypeEntry){.type = type, .name = name, .defined = false};
    emitter->entry_count++;
    return name;
}

// The type as C writes it before a name: every type here reads left to right (arrays and functions have names)
static char const* c_type(Emitter* const emitter, Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_VOID: return "void";
        case TYPE_BOOL: return "bool";
        case TYPE_INTEGER:
        case TYPE_FLOAT: return type->c_name;
        case TYPE_NEVER: return "void";
        case TYPE_STRUCT:
        case TYPE_ENUM:
        case TYPE_OPAQUE:
        {
            TypeEntry const* const found = find_entry(emitter, type);
            if (found == NULL && type->kind == TYPE_STRUCT && type->declaration == NULL)
            {
                return entry_name(emitter, type); // a case's data with fields: a struct of its own
            }
            return found != NULL ? found->name : type->c_name;
        }
        case TYPE_POINTER: return format(emitter, "%s%s", c_type(emitter, type->target), type->mark == TOKEN_STAR ? " const*" : "*");
        case TYPE_ERROR:
            return type->declaration == NULL ? "cx_error" : declared_name(emitter, type, type->declaration->as.type_declaration.name);
        case TYPE_NULLABLE: return c_type(emitter, type->target);
        case TYPE_SLICE:
        case TYPE_ARRAY:
        case TYPE_FUNCTION: return entry_name(emitter, type);
        default: report_fatal("internal error: an untyped value reached the emitter");
    }
}

static char const* c_declaration(Emitter* const emitter, Type const* const type, bool const is_constant, char const* const name)
{
    return format(emitter, "%s%s %s", c_type(emitter, type), is_constant ? " const" : "", name);
}

// Literals

static char const* integer_literal(Emitter* const emitter, __int128 const value, Type const* const type)
{
    if (value >= INT32_MIN && value <= INT32_MAX)
    {
        if (value == INT32_MIN)
        {
            return "(-2147483647 - 1)";
        }
        return format(emitter, "%lld", (long long)value);
    }
    if (value == INT64_MIN)
    {
        return "INT64_MIN";
    }
    if (value < 0)
    {
        return format(emitter, "-INT64_C(%lld)", (long long)-value);
    }
    if (type->is_signed && value <= INT64_MAX)
    {
        return format(emitter, "INT64_C(%lld)", (long long)value);
    }
    return format(emitter, "UINT64_C(%llu)", (unsigned long long)value);
}

static char const* float_literal(Emitter* const emitter, double const value, Type const* const type)
{
    if (isnan(value))
    {
        return "NAN";
    }
    if (isinf(value))
    {
        return value < 0 ? "-INFINITY" : "INFINITY";
    }
    char buffer[64] = {0};
    for (int precision = 1; precision <= 17; precision++)
    {
        snprintf(buffer, sizeof buffer, "%.*g", precision, value);
        if (strtod(buffer, NULL) == value)
        {
            break;
        }
    }
    bool const has_point = strchr(buffer, '.') != NULL || strchr(buffer, 'e') != NULL;
    return format(emitter, "%s%s%s", buffer, has_point ? "" : ".0", type->bits == 32 ? "f" : "");
}

static char const* character_literal(Emitter* const emitter, unsigned const value)
{
    switch (value)
    {
        case '\n': return "'\\n'";
        case '\t': return "'\\t'";
        case '\r': return "'\\r'";
        case '\0': return "'\\0'";
        case '\\': return "'\\\\'";
        case '\'': return "'\\''";
        default:
            if (value >= 0x20 && value < 0x7F)
            {
                return format(emitter, "'%c'", (char)value);
            }
            return format(emitter, "'\\x%02X'", value);
    }
}

static char const* string_literal(Emitter* const emitter, char const* const bytes, size_t const length)
{
    Text text = {0};
    text_put(&text, "\"");
    bool after_hex = false;
    for (size_t index = 0; index < length; index++)
    {
        unsigned char const byte = (unsigned char)bytes[index];
        bool const hex_digit = (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f') || (byte >= 'A' && byte <= 'F');
        if (after_hex && hex_digit)
        {
            text_put(&text, "\" \""); // \x would take the digit too
        }
        after_hex = false;
        switch (byte)
        {
            case '\n': text_put(&text, "\\n"); break;
            case '\t': text_put(&text, "\\t"); break;
            case '\r': text_put(&text, "\\r"); break;
            case '\\': text_put(&text, "\\\\"); break;
            case '"': text_put(&text, "\\\""); break;
            case '?': text_put(&text, "\\?"); break; // no trigraphs
            default:
                if (byte >= 0x20 && byte < 0x7F)
                {
                    char const character = (char)byte;
                    text_append(&text, &character, 1);
                }
                else
                {
                    text_printf(&text, "\\x%02X", byte);
                    after_hex = true;
                }
                break;
        }
    }
    text_put(&text, "\"");
    char const* const result = format(emitter, "%s", text.data);
    text_free(&text);
    return result;
}

// Compound literals: (T){...} in code, {...} in a global's initializer
static char const* compound(Emitter const* const emitter, char const* const type, char const* const body)
{
    if (emitter->in_static)
    {
        return body;
    }
    size_t const length = strlen(type) + strlen(body) + 3;
    char* const result = arena_allocate(emitter->arena, length);
    snprintf(result, length, "(%s)%s", type, body);
    return result;
}

// Expressions

static Emitted emitted(char const* const text, int const level)
{
    return (Emitted){.text = text, .level = level, .operation = TOKEN_END};
}

static char const* wrap(Emitter* const emitter, Emitted const value, int const needed)
{
    return value.level >= needed ? value.text : format(emitter, "(%s)", value.text);
}

static int precedence(TokenKind const operation)
{
    switch (operation)
    {
        case TOKEN_STAR:
        case TOKEN_SLASH:
        case TOKEN_PERCENT: return 13;
        case TOKEN_PLUS:
        case TOKEN_MINUS: return 12;
        case TOKEN_SHIFT_LEFT:
        case TOKEN_SHIFT_RIGHT: return 11;
        case TOKEN_LESS:
        case TOKEN_LESS_EQUAL:
        case TOKEN_GREATER:
        case TOKEN_GREATER_EQUAL: return 10;
        case TOKEN_EQUAL:
        case TOKEN_NOT_EQUAL: return 9;
        case TOKEN_AMPERSAND: return 8;
        case TOKEN_CARET: return 7;
        case TOKEN_BAR: return 6;
        case TOKEN_AND: return 5;
        case TOKEN_OR: return 4;
        default: return LEVEL_POSTFIX;
    }
}

static char const* symbol_of(TokenKind const operation)
{
    switch (operation)
    {
        case TOKEN_STAR: return "*";
        case TOKEN_SLASH: return "/";
        case TOKEN_PERCENT: return "%";
        case TOKEN_PLUS: return "+";
        case TOKEN_MINUS: return "-";
        case TOKEN_SHIFT_LEFT: return "<<";
        case TOKEN_SHIFT_RIGHT: return ">>";
        case TOKEN_LESS: return "<";
        case TOKEN_LESS_EQUAL: return "<=";
        case TOKEN_GREATER: return ">";
        case TOKEN_GREATER_EQUAL: return ">=";
        case TOKEN_EQUAL: return "==";
        case TOKEN_NOT_EQUAL: return "!=";
        case TOKEN_AMPERSAND: return "&";
        case TOKEN_CARET: return "^";
        case TOKEN_BAR: return "|";
        case TOKEN_AND: return "&&";
        case TOKEN_OR: return "||";
        default: return NULL;
    }
}

// An operand of a C operator: in parentheses if C would bind it otherwise, or if gcc would ask (a shift or a
// bitwise operator next to another operator, && inside ||)
static char const* operand(Emitter* const emitter, TokenKind const parent, Emitted const child, bool const is_right)
{
    int const level = precedence(parent);
    bool parentheses = child.level < level || (is_right && child.level == level);
    if (child.operation != TOKEN_END && child.operation != parent)
    {
        bool const touchy = level == 11 || level == 8 || level == 7 || level == 6;
        bool const child_touchy = child.level == 11 || child.level == 8 || child.level == 7 || child.level == 6;
        parentheses = parentheses || touchy || child_touchy || (parent == TOKEN_OR && child.operation == TOKEN_AND);
    }
    return parentheses ? format(emitter, "(%s)", child.text) : child.text;
}

static Emitted infix(Emitter* const emitter, TokenKind const operation, Emitted const left, Emitted const right)
{
    char const* const text = format(emitter, "%s %s %s", operand(emitter, operation, left, false), symbol_of(operation), operand(emitter, operation, right, true));
    return (Emitted){.text = text, .level = precedence(operation), .operation = operation};
}

static bool has_effect(Node const* const node)
{
    if (node == NULL)
    {
        return false;
    }
    if (node->moves_out)
    {
        return true; // it empties its place
    }
    switch (node->kind)
    {
        case NODE_CALL:
        case NODE_NEW:
        case NODE_TRY:
        case NODE_CATCH:
        case NODE_IF:
        case NODE_MATCH:
        case NODE_UNSAFE: return true;
        case NODE_IS: return has_effect(node->as.is_case.value);
        case NODE_UNARY: return has_effect(node->as.unary.operand);
        case NODE_BINARY: return has_effect(node->as.binary.left) || has_effect(node->as.binary.right);
        case NODE_CAST: return has_effect(node->as.cast.value);
        case NODE_INDEX: return has_effect(node->as.index.value) || has_effect(node->as.index.index);
        case NODE_SLICE: return has_effect(node->as.slice.value) || has_effect(node->as.slice.start) || has_effect(node->as.slice.end);
        case NODE_FIELD_ACCESS: return has_effect(node->as.field_access.value);
        case NODE_FIELD_VALUE: return has_effect(node->as.field_value.value);
        case NODE_STRUCT_LITERAL:
            for (size_t index = 0; index < node->as.struct_literal.fields.length; index++)
            {
                if (has_effect(node->as.struct_literal.fields.items[index]))
                {
                    return true;
                }
            }
            return false;
        case NODE_ARRAY_LITERAL:
            for (size_t index = 0; index < node->as.array_literal.items.length; index++)
            {
                if (has_effect(node->as.array_literal.items.items[index]))
                {
                    return true;
                }
            }
            return false;
        default: return false;
    }
}

// A place C may evaluate twice: names, and fields and items of those, with no calls
static bool is_simple(Node const* const node)
{
    switch (node->kind)
    {
        case NODE_NAME: return true;
        case NODE_FIELD_ACCESS: return is_simple(node->as.field_access.value);
        case NODE_UNARY: return node->as.unary.operation == TOKEN_STAR && is_simple(node->as.unary.operand);
        case NODE_INDEX:
        {
            Node const* const index = node->as.index.index;
            return is_simple(node->as.index.value) && (index->constant.is_known || index->kind == NODE_NAME);
        }
        default: return false;
    }
}

// The value, in a temporary of the prelude
static Emitted hoist(Emitter* const emitter, Type const* const type, Emitted const value)
{
    char const* const name = temporary(emitter, "value");
    prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, type, true, name), value.text));
    return emitted(name, LEVEL_POSTFIX);
}

// Operands C would evaluate in any order: each with a call in it, before the last such, goes first into a
// temporary, so they run left to right
static void emit_operands(Emitter* const emitter, Node const* const* const nodes, size_t const count, Emitted* const results)
{
    size_t last = count;
    for (size_t index = 0; index < count; index++)
    {
        if (nodes[index] != NULL && has_effect(nodes[index]))
        {
            last = index;
        }
    }
    for (size_t index = 0; index < count; index++)
    {
        if (nodes[index] == NULL)
        {
            results[index] = emitted(NULL, LEVEL_POSTFIX);
            continue;
        }
        results[index] = emit_value(emitter, nodes[index]);
        if (last != count && index < last && has_effect(nodes[index]))
        {
            results[index] = hoist(emitter, nodes[index]->type, results[index]);
        }
    }
}

static char const* helper(Emitter* const emitter, char const* const operation, Type const* const type, Emitted const left, Emitted const right, Position const position)
{
    return format(emitter, "cx_%s_%s(%s, %s, %s)", operation, type->name, left.text, right.text, where(emitter, position));
}

// An integer or float operation on two emitted operands of the type (a binary or a compound assignment)
static Emitted arithmetic(Emitter* const emitter, TokenKind const operation, Type const* const type, Emitted const left, Node const* const right_node, Emitted const right, Position const position)
{
    bool const integer = type->kind == TYPE_INTEGER;
    bool const narrow = integer && type->bits < 32;
    bool const known = right_node != NULL && right_node->constant.is_known;
    __int128 const amount = known ? right_node->constant.integer : 0;
    switch (operation)
    {
        case TOKEN_PLUS:
        case TOKEN_MINUS:
        case TOKEN_STAR:
        {
            if (!integer)
            {
                return infix(emitter, operation, left, right);
            }
            char const* const name = operation == TOKEN_PLUS ? "add" : operation == TOKEN_MINUS ? "subtract"
                                                                                                : "multiply";
            return emitted(helper(emitter, name, type, left, right, position), LEVEL_POSTFIX);
        }
        case TOKEN_PLUS_WRAP:
        case TOKEN_MINUS_WRAP:
        case TOKEN_STAR_WRAP:
        {
            TokenKind const plain = operation == TOKEN_PLUS_WRAP ? TOKEN_PLUS : operation == TOKEN_MINUS_WRAP ? TOKEN_MINUS
                                                                                                              : TOKEN_STAR;
            if (!type->is_signed && !narrow)
            {
                return infix(emitter, plain, left, right);
            }
            char const* const name = operation == TOKEN_PLUS_WRAP ? "add" : operation == TOKEN_MINUS_WRAP ? "subtract"
                                                                                                          : "multiply";
            return emitted(format(emitter, "cx_%s_wrapping_%s(%s, %s)", name, type->name, left.text, right.text), LEVEL_POSTFIX);
        }
        case TOKEN_SLASH:
        case TOKEN_PERCENT:
        {
            bool const safe = known && amount != 0 && (!type->is_signed || amount != -1);
            if (!integer || safe)
            {
                return infix(emitter, operation, left, right);
            }
            return emitted(helper(emitter, operation == TOKEN_SLASH ? "divide" : "remainder", type, left, right, position), LEVEL_POSTFIX);
        }
        case TOKEN_SHIFT_LEFT:
            if (known && !type->is_signed)
            {
                Emitted const shifted = infix(emitter, operation, left, right);
                return narrow ? emitted(format(emitter, "(%s)(%s)", type->c_name, shifted.text), LEVEL_UNARY) : shifted;
            }
            return emitted(helper(emitter, "shift_left", type, left, right, position), LEVEL_POSTFIX);
        case TOKEN_SHIFT_RIGHT:
            if (known)
            {
                return infix(emitter, operation, left, right);
            }
            return emitted(helper(emitter, "shift_right", type, left, right, position), LEVEL_POSTFIX);
        case TOKEN_AMPERSAND:
        case TOKEN_BAR:
        case TOKEN_CARET: return infix(emitter, operation, left, right);
        default: report_fatal("internal error: unknown operation");
    }
}

// a && b, a || b: if b needs a prelude, it runs only when C would evaluate b
static Emitted emit_logical(Emitter* const emitter, Node const* const node)
{
    bool const is_and = node->as.binary.operation == TOKEN_AND;
    Emitted const left = emit_value(emitter, node->as.binary.left);
    Text* const outer = emitter->prelude;
    Text inner = {0};
    emitter->prelude = &inner;
    emitter->indent++;
    Emitted const right = emit_value(emitter, node->as.binary.right);
    emitter->indent--;
    emitter->prelude = outer;
    if (inner.length == 0)
    {
        text_free(&inner);
        return infix(emitter, node->as.binary.operation, left, right);
    }
    char const* const name = temporary(emitter, is_and ? "and" : "or");
    prelude_line(emitter, format(emitter, "bool %s = %s;", name, left.text));
    prelude_line(emitter, format(emitter, "if (%s%s)", is_and ? "" : "!", name));
    prelude_line(emitter, "{");
    text_put(emitter->prelude, inner.data);
    emitter->indent++;
    prelude_line(emitter, format(emitter, "%s = %s;", name, right.text));
    emitter->indent--;
    prelude_line(emitter, "}");
    text_free(&inner);
    return emitted(name, LEVEL_POSTFIX);
}

// Whether two values of the type are equal exactly when their bytes are: nothing to follow, no float (NaN isn't
// itself, -0 is 0), no padding
static bool plain_equality(Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_INTEGER:
        case TYPE_BOOL:
        case TYPE_POINTER:
        case TYPE_ERROR: return true;
        case TYPE_NULLABLE: return type->target->kind == TYPE_POINTER;
        case TYPE_ENUM: return !has_data(type);
        default: return false;
    }
}

static char const* equal_function(Emitter* const emitter, Type const* const type);

// The C that tells whether two values of the type are equal (==); a slice's are names (each is read twice)
static char const* equality(Emitter* const emitter, Type const* const type, char const* const left, char const* const right)
{
    switch (type->kind)
    {
        case TYPE_STRUCT:
        case TYPE_ARRAY: return format(emitter, "%s(%s, %s)", equal_function(emitter, type), left, right);
        case TYPE_SLICE:
            if (plain_equality(type->target))
            {
                return format(emitter, "cx_equal(%s.items, %s.length, %s.items, %s.length, sizeof *%s.items)", left, left, right, right, left);
            }
            return format(emitter, "%s(%s.items, %s.length, %s.items, %s.length)", equal_function(emitter, type), left, left, right, right);
        default: return format(emitter, "%s == %s", left, right);
    }
}

// cx_equal_Point, cx_equal_Array4_f64, cx_equal_items_f64: == on a struct (field by field), an array or a slice's
// items (item by item), made once
static char const* equal_function(Emitter* const emitter, Type const* const type)
{
    bool const slice = type->kind == TYPE_SLICE;
    char const* const name = slice ? format(emitter, "cx_equal_items_%s", type_mangle(type->target)) : format(emitter, "cx_equal_%s", type_mangle(type));
    for (size_t index = 0; index < emitter->release_count; index++)
    {
        if (strcmp(emitter->releases[index], name) == 0)
        {
            return name;
        }
    }
    grow((void**)&emitter->releases, &emitter->release_capacity, emitter->release_count, sizeof(char const*));
    emitter->releases[emitter->release_count] = name;
    emitter->release_count++;
    Text body = {0};
    char const* parameters = NULL;
    char const* what = NULL;
    if (type->kind == TYPE_STRUCT)
    {
        parameters = format(emitter, "%s const a, %s const b", c_type(emitter, type), c_type(emitter, type));
        what = format(emitter, "Whether two %s are equal, field by field", type->name);
        if (type->field_count == 0)
        {
            text_put(&body, "    (void)a;\n    (void)b;\n    return true;\n");
        }
        for (size_t index = 0; index < type->field_count; index++)
        {
            Token const* const field = type->fields[index].name;
            char const* const left = format(emitter, "a.%.*s", (int)field->length, field->text);
            char const* const right = format(emitter, "b.%.*s", (int)field->length, field->text);
            text_printf(&body, "%s%s", index == 0 ? "    return " : "\n        && ", equality(emitter, type->fields[index].type, left, right));
        }
        if (type->field_count > 0)
        {
            text_put(&body, ";\n");
        }
    }
    else if (type->kind == TYPE_ARRAY)
    {
        parameters = format(emitter, "%s const a, %s const b", c_type(emitter, type), c_type(emitter, type));
        what = format(emitter, "Whether two [%llu]%s are equal, item by item", (unsigned long long)type->length, type->target->name != NULL ? type->target->name : "T");
        if (plain_equality(type->target))
        {
            text_put(&body, "    return memcmp(a.items, b.items, sizeof a.items) == 0;\n");
        }
        else
        {
            text_printf(&body, "    for (size_t cx_index = 0; cx_index < %llu; cx_index++)\n    {\n        if (!(%s))\n        {\n            return false;\n        }\n    }\n    return true;\n", (unsigned long long)type->length, equality(emitter, type->target, "a.items[cx_index]", "b.items[cx_index]"));
        }
    }
    else
    {
        char const* const item = c_type(emitter, type->target);
        parameters = format(emitter, "%s const* const a, size_t const a_length, %s const* const b, size_t const b_length", item, item);
        what = format(emitter, "Whether two slices of %s are equal, item by item", type->target->name != NULL ? type->target->name : "T");
        text_printf(&body, "    if (a_length != b_length)\n    {\n        return false;\n    }\n    for (size_t cx_index = 0; cx_index < a_length; cx_index++)\n    {\n        if (!(%s))\n        {\n            return false;\n        }\n    }\n    return true;\n", equality(emitter, type->target, "a[cx_index]", "b[cx_index]"));
    }
    text_printf(&emitter->release_prototypes, "static inline bool %s(%s);\n", name, parameters);
    text_printf(&emitter->release_bodies, "// %s\nstatic inline bool %s(%s)\n{\n%s}\n\n", what, name, parameters, body.data);
    text_free(&body);
    return name;
}

static Emitted emit_binary(Emitter* const emitter, Node const* const node)
{
    TokenKind const operation = node->as.binary.operation;
    if (operation == TOKEN_AND || operation == TOKEN_OR)
    {
        return emit_logical(emitter, node);
    }
    Node const* const operands[2] = {node->as.binary.left, node->as.binary.right};
    Emitted results[2] = {0};
    emit_operands(emitter, operands, 2, results);
    TypeKind const compared = operands[0]->type->kind;
    if ((operation == TOKEN_EQUAL || operation == TOKEN_NOT_EQUAL) && (compared == TYPE_STRUCT || compared == TYPE_ARRAY || compared == TYPE_SLICE))
    {
        // A struct or an array by its fields or items; a slice by its items, each slice once, by name
        char const* left = results[0].text;
        char const* right = results[1].text;
        if (compared == TYPE_SLICE)
        {
            left = is_identifier(left) ? left : hoist(emitter, operands[0]->type, results[0]).text;
            right = is_identifier(right) ? right : hoist(emitter, operands[1]->type, results[1]).text;
        }
        char const* const test = equality(emitter, operands[0]->type, left, right);
        return operation == TOKEN_EQUAL ? emitted(test, LEVEL_POSTFIX) : emitted(format(emitter, "!%s", test), LEVEL_UNARY);
    }
    if (precedence(operation) == 10 || precedence(operation) == 9)
    {
        return infix(emitter, operation, results[0], results[1]);
    }
    return arithmetic(emitter, operation, node->type, results[0], operands[1], results[1], node->position);
}

static Emitted emit_unary(Emitter* const emitter, Node const* const node)
{
    Node const* const operand = node->as.unary.operand;
    bool const saved = emitter->keep_name;
    emitter->keep_name = node->as.unary.operation == TOKEN_AMPERSAND;
    Emitted const value = emit_value(emitter, operand);
    emitter->keep_name = saved;
    Type const* const type = node->type;
    switch (node->as.unary.operation)
    {
        case TOKEN_MINUS:
            if (type->kind == TYPE_INTEGER)
            {
                return emitted(format(emitter, "cx_negate_%s(%s, %s)", type->name, value.text, where(emitter, node->position)), LEVEL_POSTFIX);
            }
            return emitted(format(emitter, "-%s", wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
        case TOKEN_BANG: return emitted(format(emitter, "!%s", wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
        case TOKEN_TILDE:
            if (type->bits < 32)
            {
                return emitted(format(emitter, "(%s)~%s", type->c_name, wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
            }
            return emitted(format(emitter, "~%s", wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
        case TOKEN_STAR: return emitted(format(emitter, "*%s", wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
        case TOKEN_AMPERSAND: return emitted(format(emitter, "&%s", wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
        default: report_fatal("internal error: unknown unary operation");
    }
}

static Emitted emit_cast(Emitter* const emitter, Node const* const node)
{
    Node const* const value_node = node->as.cast.value;
    Emitted const value = emit_value(emitter, value_node);
    Type const* const from = value_node->type;
    Type const* const to = node->type;
    if (from == to)
    {
        return value;
    }
    if (node->as.cast.wraps)
    {
        return emitted(format(emitter, "(%s)%s", c_type(emitter, to), wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
    }
    if (from->kind == TYPE_INTEGER && to->kind == TYPE_INTEGER)
    {
        bool const fits = integer_minimum(from) >= integer_minimum(to) && integer_maximum(from) <= integer_maximum(to);
        if (!fits)
        {
            char const* const source = from->is_signed ? "signed" : "unsigned";
            return emitted(format(emitter, "cx_as_%s_from_%s(%s, %s)", to->name, source, value.text, where(emitter, node->position)), LEVEL_POSTFIX);
        }
    }
    if (from->kind == TYPE_FLOAT && to->kind == TYPE_INTEGER)
    {
        return emitted(format(emitter, "cx_as_%s_from_float(%s, %s)", to->name, value.text, where(emitter, node->position)), LEVEL_POSTFIX);
    }
    return emitted(format(emitter, "(%s)%s", c_type(emitter, to), wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
}

// A call; extra, if not null, is one more argument (where a failing function puts its result)
static Emitted emit_call_with(Emitter* const emitter, Node const* const node, char const* const extra)
{
    Nodes const* const arguments = &node->as.call.arguments;
    size_t const count = arguments->length + 1;
    Node const** const operands = arena_allocate(emitter->arena, count * sizeof(Node const*));
    Emitted* const results = arena_allocate(emitter->arena, count * sizeof(Emitted));
    operands[0] = node->as.call.callee;
    for (size_t index = 0; index < arguments->length; index++)
    {
        operands[index + 1] = arguments->items[index];
    }
    emit_operands(emitter, operands, count, results);
    Type const* const function = node->as.call.callee->type;
    Text text = {0};
    if (function->is_closure)
    {
        // closure.run(closure.context, ...)
        Emitted const closure = is_simple(node->as.call.callee) ? results[0] : hoist(emitter, function, results[0]);
        char const* const value = wrap(emitter, closure, LEVEL_POSTFIX);
        text_printf(&text, "%s.run(%s.context%s", value, value, arguments->length > 0 || extra != NULL ? ", " : "");
    }
    else
    {
        text_printf(&text, "%s(", wrap(emitter, results[0], LEVEL_POSTFIX));
    }
    for (size_t index = 0; index < arguments->length; index++)
    {
        Node const* const argument = arguments->items[index];
        char const* value = results[index + 1].text;
        // Through C's ...: a constant gets its type written, since C would pass it as an int or a double
        bool const variadic = index >= function->parameter_count;
        Type const* const type = argument->type;
        bool const plain = type->kind == TYPE_POINTER || type->kind == TYPE_NULLABLE || strcmp(c_type(emitter, type), "int") == 0 || strcmp(c_type(emitter, type), "double") == 0;
        if (variadic && argument->constant.is_known && !plain)
        {
            value = format(emitter, "(%s)%s", c_type(emitter, type), wrap(emitter, results[index + 1], LEVEL_UNARY));
        }
        text_printf(&text, "%s%s", index == 0 ? "" : ", ", value);
    }
    if (extra != NULL)
    {
        text_printf(&text, "%s%s", arguments->length == 0 ? "" : ", ", extra);
    }
    text_put(&text, ")");
    char const* const result = format(emitter, "%s", text.data);
    text_free(&text);
    return emitted(result, LEVEL_POSTFIX);
}

// The base of an index or a slice: an array (.items), a pointer to one (->items), or a slice
static char const* items_of(Emitter* const emitter, Node const* const base, Emitted const value)
{
    char const* const accessor = base->type->kind == TYPE_POINTER ? "->" : ".";
    return format(emitter, "%s%sitems", wrap(emitter, value, LEVEL_POSTFIX), accessor);
}

static Type const* sequence_of(Type const* const type)
{
    return type->kind == TYPE_POINTER ? type->target : type;
}

static Emitted emit_index(Emitter* const emitter, Node const* const node)
{
    Node const* const base = node->as.index.value;
    Node const* const index_node = node->as.index.index;
    Node const* const operands[2] = {base, index_node};
    Emitted results[2] = {0};
    emit_operands(emitter, operands, 2, results);
    Type const* const sequence = sequence_of(base->type);
    if (sequence->kind == TYPE_ARRAY)
    {
        char const* index = results[1].text;
        if (!index_node->constant.is_known)
        {
            index = format(emitter, "cx_check_index(%s, %llu, %s)", index, (unsigned long long)sequence->length, where(emitter, node->position));
        }
        return emitted(format(emitter, "%s[%s]", items_of(emitter, base, results[0]), index), LEVEL_POSTFIX);
    }
    if (is_simple(base))
    {
        char const* const slice = wrap(emitter, results[0], LEVEL_POSTFIX);
        return emitted(format(emitter, "%s.items[cx_check_index(%s, %s.length, %s)]", slice, results[1].text, slice, where(emitter, node->position)), LEVEL_POSTFIX);
    }
    char const* const name = entry_name(emitter, sequence);
    return emitted(format(emitter, "*%s_at(%s, %s, %s)", name, results[0].text, results[1].text, where(emitter, node->position)), LEVEL_UNARY);
}

static Emitted emit_slice(Emitter* const emitter, Node const* const node)
{
    Node const* const base = node->as.slice.value;
    Node const* const start = node->as.slice.start;
    Node const* const end = node->as.slice.end;
    Node const* const operands[3] = {base, start, end};
    Emitted results[3] = {0};
    emit_operands(emitter, operands, 3, results);
    Type const* const sequence = sequence_of(base->type);
    char const* const name = c_type(emitter, node->type);
    Emitted slice = results[0];
    char const* items = NULL;
    char const* length = NULL;
    if (sequence->kind == TYPE_ARRAY)
    {
        items = items_of(emitter, base, results[0]);
        length = format(emitter, "%llu", (unsigned long long)sequence->length);
        // Constant ends were checked against the array's length: no check left
        bool const known = (start == NULL || start->constant.is_known) && (end == NULL || end->constant.is_known);
        if (known)
        {
            __int128 const first = start == NULL ? 0 : start->constant.integer;
            __int128 const last = end == NULL ? (__int128)sequence->length : end->constant.integer + (node->as.slice.closed ? 1 : 0);
            char const* const pointer = first == 0 ? items : format(emitter, "%s + %lld", items, (long long)first);
            char const* const body = format(emitter, "{.items = %s, .length = %lld}", pointer, (long long)(last - first));
            return emitted(compound(emitter, name, body), LEVEL_POSTFIX);
        }
    }
    else
    {
        // A field read through a * view has the view's type, but its C is the field's ([@]u8 seen as [*]u8)
        Type const* held = base->type;
        if (base->kind == NODE_FIELD_ACCESS)
        {
            Type const* const outer = base->as.field_access.value->type;
            Type const* const record = outer->kind == TYPE_POINTER ? outer->target : outer;
            for (size_t index = 0; record->kind == TYPE_STRUCT && index < record->field_count; index++)
            {
                if (record->fields[index].name->length == base->as.field_access.name->length && memcmp(record->fields[index].name->text, base->as.field_access.name->text, base->as.field_access.name->length) == 0)
                {
                    held = c_view(record->fields[index].type);
                }
            }
        }
        if (start == NULL && end == NULL && base->type == node->type && strcmp(c_type(emitter, held), name) == 0)
        {
            return slice;
        }
        if (start == NULL && end == NULL)
        {
            // The same items, seen read-only: no check needed
            Emitted const whole = is_simple(base) ? slice : hoist(emitter, held, slice);
            char const* const text = wrap(emitter, whole, LEVEL_POSTFIX);
            return emitted(compound(emitter, name, format(emitter, "{.items = %s.items, .length = %s.length}", text, text)), LEVEL_POSTFIX);
        }
        if (!is_simple(base))
        {
            slice = hoist(emitter, base->type, slice);
        }
        items = format(emitter, "%s.items", wrap(emitter, slice, LEVEL_POSTFIX));
        length = format(emitter, "%s.length", wrap(emitter, slice, LEVEL_POSTFIX));
    }
    char const* const first = start == NULL ? "0" : results[1].text;
    char const* last = end == NULL ? length : results[2].text;
    if (end != NULL && node->as.slice.closed)
    {
        last = end->constant.is_known ? format(emitter, "%lld", (long long)(end->constant.integer + 1)) : format(emitter, "cx_add_usize(%s, 1, %s)", last, where(emitter, node->position));
    }
    return emitted(format(emitter, "%s_of(%s, %s, %s, %s, %s)", name, items, length, first, last, where(emitter, node->position)), LEVEL_POSTFIX);
}

static Emitted emit_field_access(Emitter* const emitter, Node const* const node)
{
    Node const* const base = node->as.field_access.value;
    Emitted const value = emit_value(emitter, base);
    char const* const accessor = base->type->kind == TYPE_POINTER ? "->" : ".";
    char const* const field = c_name(emitter, node->as.field_access.name);
    return emitted(format(emitter, "%s%s%s", wrap(emitter, value, LEVEL_POSTFIX), accessor, field), LEVEL_POSTFIX);
}

// An enum's case in C: Color_red (for an enum with data, the constant of its kind)
static char const* case_constant(Emitter* const emitter, Type const* const type, Token const* const name)
{
    return format(emitter, "%s_%.*s", c_type(emitter, type), (int)name->length, name->text);
}

// Zero as a C initializer: {0} alone at the top; inside a literal, down to a scalar, or gcc asks for braces
static char const* zero_of(Emitter* const emitter, Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_BOOL: return "false";
        case TYPE_INTEGER:
        case TYPE_FLOAT: return "0";
        case TYPE_POINTER:
        case TYPE_NULLABLE:
        case TYPE_FUNCTION: return "NULL";
        case TYPE_ARRAY: return format(emitter, "{.items = {%s}}", zero_of(emitter, type->target));
        case TYPE_STRUCT:
            return format(emitter, "{.%s = %s}", c_name(emitter, type->fields[0].name), zero_of(emitter, type->fields[0].type));
        case TYPE_ENUM:
            if (has_data(type))
            {
                return format(emitter, "{.kind = %s}", case_constant(emitter, type, type->fields[0].name));
            }
            return case_constant(emitter, type, type->fields[0].name);
        default: return "{0}";
    }
}

static char const* empty_literal(Emitter* const emitter, Type const* const type)
{
    return emitter->literal_depth > 0 ? zero_of(emitter, type) : "{0}";
}

static Emitted emit_struct_literal(Emitter* const emitter, Node const* const node)
{
    Nodes const* const fields = &node->as.struct_literal.fields;
    char const* const name = c_type(emitter, node->type);
    Token const* const case_token = node->as.struct_literal.case_name;
    if (fields->length == 0 && case_token == NULL)
    {
        return emitted(compound(emitter, name, empty_literal(emitter, node->type)), LEVEL_POSTFIX);
    }
    Node const** const operands = arena_allocate(emitter->arena, fields->length * sizeof(Node const*));
    Emitted* const results = arena_allocate(emitter->arena, fields->length * sizeof(Emitted));
    for (size_t index = 0; index < fields->length; index++)
    {
        operands[index] = fields->items[index]->as.field_value.value;
    }
    emitter->literal_depth++;
    emit_operands(emitter, operands, fields->length, results);
    emitter->literal_depth--;
    Text text = {0};
    text_put(&text, "{");
    for (size_t index = 0; index < fields->length; index++)
    {
        char const* const field = c_name(emitter, fields->items[index]->as.field_value.name);
        text_printf(&text, "%s.%s = %s", index == 0 ? "" : ", ", field, results[index].text);
    }
    text_put(&text, "}");
    char const* body = format(emitter, "%s", text.data);
    text_free(&text);
    if (case_token != NULL)
    {
        // Token.pair { ... }: the case's kind, and its data's fields
        if (fields->length == 0)
        {
            body = "{0}";
        }
        body = format(emitter, "{.kind = %s, .%s = %s}", case_constant(emitter, node->type, case_token), c_name(emitter, case_token), body);
    }
    return emitted(compound(emitter, name, body), LEVEL_POSTFIX);
}

static Emitted emit_array_literal(Emitter* const emitter, Node const* const node)
{
    Nodes const* const items = &node->as.array_literal.items;
    char const* const name = c_type(emitter, node->type);
    if (items->length == 0)
    {
        return emitted(compound(emitter, name, empty_literal(emitter, node->type)), LEVEL_POSTFIX);
    }
    Emitted* const results = arena_allocate(emitter->arena, items->length * sizeof(Emitted));
    emitter->literal_depth++;
    emit_operands(emitter, (Node const* const*)items->items, items->length, results);
    emitter->literal_depth--;
    Text text = {0};
    text_put(&text, "{.items = {");
    for (size_t index = 0; index < items->length; index++)
    {
        text_printf(&text, "%s%s", index == 0 ? "" : ", ", results[index].text);
    }
    text_put(&text, "}}");
    char const* const body = format(emitter, "%s", text.data);
    text_free(&text);
    return emitted(compound(emitter, name, body), LEVEL_POSTFIX);
}

static Emitted emit_constant(Emitter* const emitter, Node const* const node)
{
    Type const* const type = node->type;
    if (node->kind == NODE_CHARACTER && type->kind == TYPE_INTEGER)
    {
        return emitted(character_literal(emitter, (unsigned)node->constant.integer), LEVEL_POSTFIX);
    }
    if (type->kind == TYPE_BOOL)
    {
        return emitted(node->constant.integer != 0 ? "true" : "false", LEVEL_POSTFIX);
    }
    if (type->kind == TYPE_FLOAT)
    {
        char const* const text = float_literal(emitter, node->constant.number, type);
        return emitted(text, text[0] == '-' ? LEVEL_UNARY : LEVEL_POSTFIX);
    }
    char const* const text = integer_literal(emitter, node->constant.integer, type);
    return emitted(text, text[0] == '-' ? LEVEL_UNARY : LEVEL_POSTFIX);
}

// A string literal as the type its use gave it: a C string, or a [*]u8 of its bytes. A name of a string
// constant has the literal of its declaration.
static Emitted emit_string(Emitter* const emitter, Node const* const used, Type const* const type)
{
    char const* macro = NULL;
    Node const* node = used;
    if (used->kind == NODE_NAME)
    {
        if (!is_macro_constant(used->symbol))
        {
            return emit_string(emitter, used->symbol->declaration->as.variable.value, type);
        }
        macro = macro_name(emitter, used->symbol);
        node = used->symbol->declaration->as.variable.value;
    }
    Token const* const token = node->as.leaf.token;
    char const* const literal = macro != NULL ? macro : string_literal(emitter, emitter->strings + token->string.offset, token->string.length);
    if (type->kind != TYPE_SLICE)
    {
        return emitted(literal, LEVEL_POSTFIX);
    }
    char const* const body = format(emitter, "{.items = (uint8_t const*)%s, .length = %zu}", literal, token->string.length);
    return emitted(compound(emitter, c_type(emitter, type), body), LEVEL_POSTFIX);
}

static Emitted emit_try(Emitter* const emitter, Node const* const node);
static void emit_block_body(Emitter* const emitter, Node const* const block, char const* const target);
static Emitted emit_catch(Emitter* const emitter, Node const* const node);
static Emitted emit_new_value(Emitter* const emitter, Node const* const node);
static Emitted emit_builtin(Emitter* const emitter, Node const* const node);
static bool is_builtin(Node const* const call, char const* const name);
static char const* error_constant(Emitter* const emitter, Token const* const name);

static Emitted emit_is(Emitter* const emitter, Node const* const node);
static Emitted emit_if_value(Emitter* const emitter, Node const* const node);
static Emitted emit_match_value(Emitter* const emitter, Node const* const node);
static Emitted emit_unsafe_value(Emitter* const emitter, Node const* const node);
static Emitted emit_lambda(Emitter* const emitter, Node const* const node);

static bool is_capture(Node const* const lambda, Symbol const* const symbol)
{
    for (size_t index = 0; lambda != NULL && index < lambda->as.function.capture_count; index++)
    {
        if (lambda->as.function.captures[index] == symbol)
        {
            return true;
        }
    }
    return false;
}

// Enum.case, as a value (not data reached through a value)
static bool is_case(Node const* const node)
{
    if (node->kind != NODE_FIELD_ACCESS)
    {
        return false;
    }
    Node const* const value = node->as.field_access.value;
    if (value->kind == NODE_TYPE_NAME)
    {
        return true; // Option<i32>.some: a generic enum's copy, written with its arguments
    }
    Symbol const* const symbol = value->symbol;
    return value->kind == NODE_NAME && symbol != NULL && symbol->kind == SYMBOL_TYPE;
}

// Color.red, Token.end
static Emitted emit_case(Emitter* const emitter, Node const* const node)
{
    char const* const constant = case_constant(emitter, node->type, node->as.field_access.name);
    if (!has_data(node->type))
    {
        return emitted(constant, LEVEL_POSTFIX);
    }
    return emitted(compound(emitter, c_type(emitter, node->type), format(emitter, "{.kind = %s}", constant)), LEVEL_POSTFIX);
}

// Token.number(5)
static Emitted emit_construction(Emitter* const emitter, Node const* const node)
{
    Token const* const name = node->as.call.callee->as.field_access.name;
    emitter->literal_depth++;
    Emitted const data = emit_value(emitter, node->as.call.arguments.items[0]);
    emitter->literal_depth--;
    char const* const body = format(emitter, "{.kind = %s, .%s = %s}", case_constant(emitter, node->type, name), c_name(emitter, name), data.text);
    return emitted(compound(emitter, c_type(emitter, node->type), body), LEVEL_POSTFIX);
}

static Emitted emit_raw(Emitter* const emitter, Node const* const node)
{
    TypeKind const kind = node->type->kind;
    bool const named = node->kind == NODE_NAME && node->symbol != NULL;
    bool const kept = named && emitter->keep_name && node->symbol->kind == SYMBOL_VARIABLE;
    if (named && !kept && is_macro_constant(node->symbol) && (kind == TYPE_INTEGER || kind == TYPE_FLOAT || kind == TYPE_BOOL))
    {
        return emitted(macro_name(emitter, node->symbol), LEVEL_POSTFIX);
    }
    if (node->constant.is_known && !kept && (kind == TYPE_INTEGER || kind == TYPE_FLOAT || kind == TYPE_BOOL))
    {
        return emit_constant(emitter, node);
    }
    switch (node->kind)
    {
        case NODE_NAME:
            if (node->symbol == NULL)
            {
                return emitted(error_constant(emitter, node->as.leaf.token), LEVEL_POSTFIX); // an error's name
            }
            if (node->symbol->kind == SYMBOL_CONSTANT)
            {
                return emit_string(emitter, node, node->type); // numbers have their constant
            }
            if (is_capture(emitter->lambda, node->symbol))
            {
                return emitted(format(emitter, "*cx_captured->%s", c_name(emitter, node->as.leaf.token)), LEVEL_UNARY);
            }
            return emitted(node->symbol->is_global ? global_name(emitter, node->symbol) : c_name(emitter, node->as.leaf.token), LEVEL_POSTFIX);
        case NODE_STRING: return emit_string(emitter, node, node->type);
        case NODE_NULL: return emitted("NULL", LEVEL_POSTFIX);
        case NODE_UNARY: return emit_unary(emitter, node);
        case NODE_BINARY: return emit_binary(emitter, node);
        case NODE_CAST: return emit_cast(emitter, node);
        case NODE_CALL:
            if (node->as.call.callee->kind == NODE_NAME && node->as.call.callee->symbol == NULL)
            {
                return emit_builtin(emitter, node);
            }
            if (is_case(node->as.call.callee))
            {
                return emit_construction(emitter, node);
            }
            return emit_call_with(emitter, node, NULL);
        case NODE_IS: return emit_is(emitter, node);
        case NODE_IF: return emit_if_value(emitter, node);
        case NODE_MATCH: return emit_match_value(emitter, node);
        case NODE_UNSAFE: return emit_unsafe_value(emitter, node);
        case NODE_LAMBDA: return emit_lambda(emitter, node);
        case NODE_NEW: return emit_new_value(emitter, node);
        case NODE_TRY: return emit_try(emitter, node);
        case NODE_CATCH: return emit_catch(emitter, node);
        case NODE_INDEX: return emit_index(emitter, node);
        case NODE_SLICE: return emit_slice(emitter, node);
        case NODE_FIELD_ACCESS:
            if (is_case(node))
            {
                return emit_case(emitter, node);
            }
            return emit_field_access(emitter, node);
        case NODE_STRUCT_LITERAL: return emit_struct_literal(emitter, node);
        case NODE_ARRAY_LITERAL: return emit_array_literal(emitter, node);
        default: report_fatal("internal error: the emitter can't emit this expression");
    }
}

static Type const* unwrap_nullable(Type const* const type)
{
    return type->kind == TYPE_NULLABLE ? type->target : type;
}

static char const* conversion_name(Emitter* const emitter, Type const* const from, Type const* const to)
{
    for (size_t index = 0; index < emitter->conversion_count; index++)
    {
        if (emitter->conversions[index].from == from && emitter->conversions[index].to == to)
        {
            return emitter->conversions[index].name;
        }
    }
    char const* const name = unique(emitter, format(emitter, "%s_from_%s", c_type(emitter, to), c_type(emitter, from)));
    grow((void**)&emitter->conversions, &emitter->conversion_capacity, emitter->conversion_count, sizeof(Conversion));
    emitter->conversions[emitter->conversion_count] = (Conversion){.from = from, .to = to, .name = name};
    emitter->conversion_count++;
    return name;
}

// The value, converted to the type its use asked for (the checker allowed it)
// The adapter of a fn used as a closure, written into the lambdas' part once: it takes the context, and calls
// the function (callee: a named one), or the fn its context points to
static char const* adapter(Emitter* const emitter, void const* const key, Type const* const type, char const* const callee)
{
    for (size_t index = 0; index < emitter->adapter_count; index++)
    {
        if (emitter->adapters[index].key == key)
        {
            return emitter->adapters[index].name;
        }
    }
    char const* const name = unique(emitter, format(emitter, "%s_as_closure", callee != NULL ? callee : c_type(emitter, type)));
    grow((void**)&emitter->adapters, &emitter->adapter_capacity, emitter->adapter_count, sizeof(Adapter));
    emitter->adapters[emitter->adapter_count] = (Adapter){.key = key, .name = name};
    emitter->adapter_count++;
    Type const* const returned = type->fails != NULL ? type->fails : type->result;
    bool const out = type->fails != NULL && type->result->kind != TYPE_VOID;
    Text parameters = {0};
    Text arguments = {0};
    for (size_t index = 0; index < type->parameter_count; index++)
    {
        char const* const argument = format(emitter, "cx_argument_%zu", index + 1);
        text_printf(&parameters, ", %s", c_declaration(emitter, type->parameters[index], true, argument));
        text_printf(&arguments, "%s%s", index == 0 ? "" : ", ", argument);
    }
    if (out)
    {
        text_printf(&parameters, ", %s* const cx_result", c_type(emitter, type->result));
        text_printf(&arguments, "%scx_result", type->parameter_count == 0 ? "" : ", ");
    }
    char const* const function = callee != NULL ? callee : format(emitter, "(*(%s const*)cx_context)", c_type(emitter, type));
    char const* const call = format(emitter, "%s(%s)", function, arguments.data == NULL ? "" : arguments.data);
    bool const gives = returned->kind != TYPE_VOID && returned->kind != TYPE_NEVER;
    text_printf(&emitter->lifted, "// %s, run as a closure\n", callee != NULL ? callee : "a fn");
    text_printf(&emitter->lifted, "static %s %s(void const* const cx_context%s)\n{\n", c_type(emitter, returned), name, parameters.data == NULL ? "" : parameters.data);
    if (callee != NULL)
    {
        text_put(&emitter->lifted, "    (void)cx_context;\n");
    }
    text_printf(&emitter->lifted, "    %s%s;\n}\n\n", gives ? "return " : "", call);
    text_free(&parameters);
    text_free(&arguments);
    return name;
}

// A fn where a closure is expected: a named function needs no context; a fn value's context is where it's held
static Emitted fn_as_closure(Emitter* const emitter, Node const* const node, Emitted const value, Type const* const from, Type const* const to)
{
    char const* const closure = c_type(emitter, to);
    Symbol const* const symbol = node->kind == NODE_NAME ? node->symbol : NULL;
    if (symbol != NULL && symbol->kind == SYMBOL_FUNCTION)
    {
        char const* const name = adapter(emitter, symbol, from, value.text);
        return emitted(compound(emitter, closure, format(emitter, "{.run = %s, .context = NULL}", name)), LEVEL_POSTFIX);
    }
    // A variable has its place; any other value is held in a temporary, which lasts as long as the call
    Emitted const held = symbol != NULL && symbol->kind == SYMBOL_VARIABLE ? value : hoist(emitter, from, value);
    char const* const name = adapter(emitter, from, from, NULL);
    return emitted(compound(emitter, closure, format(emitter, "{.run = %s, .context = &%s}", name, wrap(emitter, held, LEVEL_UNARY))), LEVEL_POSTFIX);
}

// Deep free and leak: what a value owns is freed (or, for leak, given up) by generated functions, one for each type
// that owns: cx_free_Node for an owner of a Node, cx_drop_Node for a Node's own fields, cx_free_items_X for a
// slice's owning items. A field that owns its own type (a list's next) is a loop, not a call.

static char const* release(Emitter* const emitter, Type const* const type, char const* const place, bool const leak);

// What a value of the type owns: its owning fields, a case's owned data (an @T itself isn't the value's)
static bool owns_inside(Type const* const type)
{
    return (type->kind == TYPE_STRUCT || type->kind == TYPE_ENUM) && owns(type);
}

static char const* release_function(Emitter* const emitter, Type const* const type, char const* const kind, bool const leak)
{
    char const* const name = format(emitter, "cx_%s_%s%s", leak ? (strcmp(kind, "drop") == 0 ? "forget" : "leak") : kind, strcmp(kind, "free_items") == 0 ? "" : "", type_mangle(type));
    for (size_t index = 0; index < emitter->release_count; index++)
    {
        if (strcmp(emitter->releases[index], name) == 0)
        {
            return name;
        }
    }
    grow((void**)&emitter->releases, &emitter->release_capacity, emitter->release_count, sizeof(char const*));
    emitter->releases[emitter->release_count] = name;
    emitter->release_count++;
    char const* const free_call = leak ? "cx_leak" : "cx_free";
    Text body = {0};
    char const* parameter = NULL;
    if (strcmp(kind, "drop") == 0)
    {
        // A value's owning fields, or its case's owned data
        parameter = format(emitter, "%s const* const value", c_type(emitter, type)); // it only reads what to free
        for (size_t index = 0; index < type->field_count; index++)
        {
            TypeField const* const field = &type->fields[index];
            if (field->type == NULL || !owns(field->type))
            {
                continue;
            }
            char const* const member = format(emitter, "value->%.*s", (int)field->name->length, field->name->text);
            if (type->kind == TYPE_ENUM)
            {
                text_printf(&body, "    if (value->kind == %s)\n    {\n        %s;\n    }\n", case_constant(emitter, type, field->name), release(emitter, field->type, member, leak));
            }
            else
            {
                text_printf(&body, "    %s;\n", release(emitter, field->type, member, leak));
            }
        }
    }
    else if (strcmp(kind, "free_items") == 0)
    {
        // A slice's owning items, then its buffer
        parameter = format(emitter, "%s const items", c_type(emitter, slice_type(TOKEN_CARET, type)));
        text_printf(&body, "    for (size_t cx_index = 0; cx_index < items.length; cx_index++)\n    {\n        %s;\n    }\n", release(emitter, type, "items.items[cx_index]", leak));
        text_printf(&body, "    %s(items.items);\n", free_call);
    }
    else
    {
        // An owner of a value that owns: what it owns, then itself; a field of its own type is followed by a loop
        char const* const c_target = c_type(emitter, type);
        parameter = format(emitter, "%s* item", c_target);
        Token const* next = NULL;
        for (size_t index = 0; type->kind == TYPE_STRUCT && index < type->field_count; index++)
        {
            Type const* const field = type->fields[index].type;
            if (field->kind == TYPE_NULLABLE && field->target->kind == TYPE_POINTER && field->target->mark == TOKEN_AT && field->target->target == type)
            {
                next = type->fields[index].name;
            }
        }
        if (next != NULL)
        {
            // The other owning fields here, so the walk writes nothing (a leaked list is still read after)
            text_printf(&body, "    while (item != NULL)\n    {\n        %s* const next = item->%.*s;\n", c_target, (int)next->length, next->text);
            for (size_t index = 0; index < type->field_count; index++)
            {
                TypeField const* const field = &type->fields[index];
                if (owns(field->type) && field->name != next)
                {
                    text_printf(&body, "        %s;\n", release(emitter, field->type, format(emitter, "item->%.*s", (int)field->name->length, field->name->text), leak));
                }
            }
            text_printf(&body, "        %s(item);\n        item = next;\n    }\n", free_call);
        }
        else
        {
            text_printf(&body, "    if (item != NULL)\n    {\n        %s(item);\n        %s(item);\n    }\n", release_function(emitter, type, "drop", leak), free_call);
        }
    }
    text_printf(&emitter->release_prototypes, "static inline void %s(%s);\n", name, parameter);
    char const* const counted = leak ? "#ifdef CX_COUNT_ALLOCATIONS\n" : "";
    char const* const uncounted = leak ? format(emitter, "#else\n    (void)%s;\n#endif\n", strstr(parameter, "value") != NULL ? "value" : strstr(parameter, "items") != NULL ? "items"
                                                                                                                                                                             : "item")
                                       : "";
    char const* const comment = leak ? "given up for good (only the count of allocations sees it)" : "freed";
    char const* const what = strcmp(kind, "drop") == 0 ? format(emitter, "What a %s owns", type->name) : strcmp(kind, "free_items") == 0 ? format(emitter, "Items of %s and what they own", type->name)
                                                                                                                                         : format(emitter, "A %s and what it owns", type->name);
    text_printf(&emitter->release_bodies, "// %s, %s\nstatic inline void %s(%s)\n{\n%s%s%s}\n\n", what, comment, name, parameter, counted, body.data == NULL ? "" : body.data, uncounted);
    text_free(&body);
    return name;
}

// The C that frees (or leaks) what the value at place owns, and the value itself if it's an owner (no ;)
static char const* release(Emitter* const emitter, Type const* const type, char const* const place, bool const leak)
{
    char const* const free_call = leak ? "cx_leak" : "cx_free";
    Type const* const owner = type->kind == TYPE_NULLABLE ? type->target : type;
    if (owner->kind == TYPE_POINTER)
    {
        return owns_inside(owner->target) ? format(emitter, "%s(%s)", release_function(emitter, owner->target, "free", leak), place) : format(emitter, "%s(%s)", free_call, place);
    }
    if (owner->kind == TYPE_SLICE)
    {
        return owns(owner->target) ? format(emitter, "%s(%s)", release_function(emitter, owner->target, "free_items", leak), place) : format(emitter, "%s(%s.items)", free_call, place);
    }
    return format(emitter, "%s(&%s)", release_function(emitter, owner, "drop", leak), place);
}

// An owner moved out of a field or an item: read, then the place emptied (null, []), as C++'s move
static Emitted emit_moved(Emitter* const emitter, Node const* const node)
{
    Emitted const place = emit_raw(emitter, node);
    char const* const type = c_type(emitter, node->type);
    TypeKind const kind = node->type->kind;
    char const* const empty = kind == TYPE_SLICE ? format(emitter, "(%s){.items = NULL, .length = 0}", type) : kind == TYPE_STRUCT || kind == TYPE_ENUM ? format(emitter, "(%s){0}", type)
                                                                                                                                                        : "NULL";
    char const* const moved = temporary(emitter, "moved");
    if (strchr(place.text, '(') == NULL)
    {
        prelude_line(emitter, format(emitter, "%s const %s = %s;", type, moved, place.text));
        prelude_line(emitter, format(emitter, "%s = %s;", place.text, empty));
        return emitted(moved, LEVEL_POSTFIX);
    }
    // A place with calls in it (a checked index): its address once
    char const* const pointer = temporary(emitter, "place");
    prelude_line(emitter, format(emitter, "%s* const %s = &%s;", type, pointer, wrap(emitter, place, LEVEL_UNARY)));
    prelude_line(emitter, format(emitter, "%s const %s = *%s;", type, moved, pointer));
    prelude_line(emitter, format(emitter, "*%s = %s;", pointer, empty));
    return emitted(moved, LEVEL_POSTFIX);
}

static Emitted emit_value(Emitter* const emitter, Node const* const node)
{
    if (node->moves_out)
    {
        return emit_moved(emitter, node);
    }
    Emitted const value = emit_raw(emitter, node);
    Type const* const from = node->converted_from;
    Type const* const to = node->type;
    if (from == NULL || is_untyped(from) || from->kind == TYPE_NULL || from->kind == TYPE_ERROR || from == to)
    {
        return value;
    }
    if (is_numeric(from) && is_numeric(to))
    {
        if (from->kind == TYPE_INTEGER && to->kind == TYPE_INTEGER && from->is_signed && !to->is_signed)
        {
            return emitted(format(emitter, "(%s)%s", c_type(emitter, to), wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY); // known not negative
        }
        return value; // a number that widens: C converts it on its own
    }
    Type const* const wanted = to->kind == TYPE_NULLABLE ? to->target : to;
    if (from->kind == TYPE_FUNCTION && wanted->kind == TYPE_FUNCTION && wanted->is_closure && !from->is_closure)
    {
        return fn_as_closure(emitter, node, value, from, to);
    }
    if (from->kind == TYPE_FUNCTION)
    {
        return value; // a fn where a ?fn is expected: the same pointer
    }
    if (from->kind == TYPE_SLICE && node->kind == NODE_SLICE && from->target == to->target)
    {
        return value; // made as the narrower slice already
    }
    if (from->kind == TYPE_SLICE && strcmp(c_type(emitter, from), c_type(emitter, to)) == 0)
    {
        return value; // an owner lent as a [^]: the same in C
    }
    if (from->kind == TYPE_SLICE)
    {
        return emitted(format(emitter, "%s(%s)", conversion_name(emitter, c_view(from), to), value.text), LEVEL_POSTFIX);
    }
    Type const* const source = unwrap_nullable(from);
    Type const* const target = unwrap_nullable(to);
    // C adds the first const on its own, and goes to void* on its own; deeper marks need a cast
    bool const implicit = source == target || target->target->kind == TYPE_VOID || source->target == target->target || strcmp(c_type(emitter, source), c_type(emitter, target)) == 0;
    if (implicit)
    {
        return value;
    }
    return emitted(format(emitter, "(%s)%s", c_type(emitter, target), wrap(emitter, value, LEVEL_UNARY)), LEVEL_UNARY);
}

static char const* once(Emitter* const emitter, Node const* const node, Emitted const value, char const* const purpose);
static void flush_prelude(Emitter* const emitter, Text* const prelude);

// Defers and the ways out

static void push_scope(Emitter* const emitter, EmitScope* const scope)
{
    *scope = (EmitScope){.defers = NULL, .count = 0, .capacity = 0, .outer = emitter->scopes};
    emitter->scopes = scope;
}

static void pop_scope(Emitter* const emitter)
{
    EmitScope* const scope = emitter->scopes;
    emitter->scopes = scope->outer;
    free(scope->defers);
}

static void add_defer(Emitter* const emitter, EmitDefer const defer)
{
    EmitScope* const scope = emitter->scopes;
    grow((void**)&scope->defers, &scope->capacity, scope->count, sizeof(EmitDefer));
    scope->defers[scope->count] = defer;
    scope->count++;
}

static bool declares(Node const* const block)
{
    for (size_t index = 0; index < block->as.block.statements.length; index++)
    {
        if (block->as.block.statements.items[index]->kind == NODE_VARIABLE)
        {
            return true;
        }
    }
    return false;
}

static void emit_defer_body(Emitter* const emitter, EmitDefer const* const defer)
{
    if (defer->text != NULL)
    {
        line(emitter, "%s", defer->text);
        return;
    }
    Node const* const body = defer->body;
    if (body->kind != NODE_BLOCK)
    {
        emit_statement(emitter, body);
        return;
    }
    // Its names could meet another copy's in one C block: then it keeps its braces
    if (declares(body))
    {
        emit_statement(emitter, body);
        return;
    }
    for (size_t index = 0; index < body->as.block.statements.length; index++)
    {
        emit_statement(emitter, body->as.block.statements.items[index]);
    }
}

// The defers of the scopes from here out to until (null: all of them), innermost and latest first; the errdefers
// too on an error's way out
static void emit_defers(Emitter* const emitter, EmitScope const* const until, bool const on_error)
{
    Text* const prelude = emitter->prelude;
    for (EmitScope const* scope = emitter->scopes; scope != until; scope = scope->outer)
    {
        for (size_t index = scope->count; index > 0; index--)
        {
            EmitDefer const* const defer = &scope->defers[index - 1];
            if (!defer->on_error || on_error)
            {
                emit_defer_body(emitter, defer);
            }
        }
    }
    emitter->prelude = prelude;
}

static bool has_defers(Emitter const* const emitter, EmitScope const* const until, bool const on_error)
{
    for (EmitScope const* scope = emitter->scopes; scope != until; scope = scope->outer)
    {
        for (size_t index = 0; index < scope->count; index++)
        {
            if (!scope->defers[index].on_error || on_error)
            {
                return true;
            }
        }
    }
    return false;
}

// Statements written into the current statement's prelude instead of the output: a try's way out, a catch's block
static Text redirect(Emitter* const emitter)
{
    Text const saved = emitter->out;
    emitter->out = (Text){0};
    return saved;
}

static void restore(Emitter* const emitter, Text const saved, Text* const prelude)
{
    Text written = emitter->out;
    emitter->out = saved;
    emitter->prelude = prelude;
    if (written.length > 0)
    {
        text_put(prelude, written.data);
    }
    text_free(&written);
}

// return error: through main, the program's end, with its name
static void emit_error_exit(Emitter* const emitter, char const* const error)
{
    emit_defers(emitter, NULL, true);
    if (emitter->in_main)
    {
        line(emitter, "return cx_report(%s);", error);
        return;
    }
    line(emitter, "return %s;", error);
}

// Errors

static char const* error_constant(Emitter* const emitter, Token const* const name)
{
    return format(emitter, "cx_error_%.*s", (int)name->length, name->text);
}

static void note_errors(Emitter* const emitter, Type const* const type)
{
    for (size_t index = 0; type != NULL && index < type->error_count; index++)
    {
        Token const* const name = type->error_names[index];
        bool known = false;
        for (size_t other = 0; other < emitter->error_count; other++)
        {
            Token const* const existing = emitter->errors[other];
            known = known || (existing->length == name->length && memcmp(existing->text, name->text, name->length) == 0);
        }
        if (!known)
        {
            grow((void**)&emitter->errors, &emitter->error_capacity, emitter->error_count, sizeof(Token const*));
            emitter->errors[emitter->error_count] = name;
            emitter->error_count++;
        }
    }
}

// Calls that can fail, and allocations

// What a failing operation left behind: its value (a variable, or null), the condition it failed on and its error,
// and what still runs on success only
struct Failing
{
    char const* value;
    char const* failed;
    char const* error;
    Text success;
};
typedef struct Failing Failing;

static bool is_builtin(Node const* const call, char const* const name)
{
    Node const* const callee = call->as.call.callee;
    return callee->kind == NODE_NAME && callee->symbol == NULL && is_named(callee->as.leaf.token, name);
}

static Emitted emit_call_with(Emitter* const emitter, Node const* const node, char const* const extra);

// A new slice of the items: in a variable if a catch's fallback may replace it
static char const* slice_value(Emitter* const emitter, Type const* const type, char const* const items, char const* const length, bool const reassigned)
{
    char const* const body = format(emitter, "{.items = %s, .length = %s}", items, length);
    if (!reassigned)
    {
        return compound(emitter, c_type(emitter, type), body);
    }
    char const* const name = temporary(emitter, "slice");
    prelude_line(emitter, format(emitter, "%s %s = %s;", c_type(emitter, type), name, body));
    return name;
}

// What a new or a built-in made, before any conversion its use asked for
static Type const* made_type(Node const* const node)
{
    return node->converted_from != NULL ? node->converted_from : node->type;
}

// new T { ... }: the allocation first, then the value, so a field's try that fails has only it to free
static Failing emit_new(Emitter* const emitter, Node const* const node, bool const handled, bool const reassigned)
{
    Failing result = {.value = NULL, .failed = NULL, .error = "cx_error_out_of_memory", .success = {0}};
    Type const* const type = made_type(node);
    if (node->as.new_value.value == NULL)
    {
        // new [n]T: zeros
        Type const* const item = type->target;
        Emitted const length = emit_value(emitter, node->as.new_value.length);
        char const* const count = once(emitter, node->as.new_value.length, length, "length");
        char const* const items = temporary(emitter, "items");
        char const* const c_item = c_type(emitter, item);
        if (handled)
        {
            prelude_line(emitter, format(emitter, "%s* const %s = cx_try_allocate_items(%s, sizeof(%s));", c_item, items, count, c_item));
            result.failed = format(emitter, "%s == NULL", items);
        }
        else
        {
            prelude_line(emitter, format(emitter, "%s* const %s = cx_allocate_items(%s, sizeof(%s), %s);", c_item, items, count, c_item, where(emitter, node->position)));
        }
        result.value = slice_value(emitter, type, items, count, reassigned);
        return result;
    }
    Type const* const target = type->target;
    char const* const c_target = c_type(emitter, target);
    char const* const name = temporary(emitter, "new");
    char const* const constant = reassigned ? "" : " const";
    if (handled)
    {
        prelude_line(emitter, format(emitter, "%s*%s %s = cx_try_allocate(sizeof(%s));", c_target, constant, name, c_target));
        result.failed = format(emitter, "%s == NULL", name);
    }
    else
    {
        prelude_line(emitter, format(emitter, "%s*%s %s = cx_allocate(sizeof(%s), %s);", c_target, constant, name, c_target, where(emitter, node->position)));
    }
    // The value, on success: its own temporaries go there too
    Text* const prelude = emitter->prelude;
    emitter->prelude = &result.success;
    EmitScope scope = {0};
    push_scope(emitter, &scope);
    add_defer(emitter, (EmitDefer){.body = NULL, .text = format(emitter, "cx_free(%s);", name), .on_error = true});
    Emitted const value = emit_value(emitter, node->as.new_value.value);
    pop_scope(emitter);
    prelude_line(emitter, format(emitter, "*%s = %s;", name, value.text));
    emitter->prelude = prelude;
    result.value = name;
    return result;
}

static char const* item_size(Emitter* const emitter, Type const* const slice)
{
    return format(emitter, "sizeof(%s)", c_type(emitter, slice->target));
}

// resize(items, n) and copy(x); handled, they give NULL when out of memory
static Failing emit_allocating(Emitter* const emitter, Node const* const node, bool const handled, bool const reassigned)
{
    Failing result = {.value = NULL, .failed = NULL, .error = "cx_error_out_of_memory", .success = {0}};
    Nodes const* const arguments = &node->as.call.arguments;
    Node const* const first = arguments->items[0];
    char const* const at = where(emitter, node->position);
    char const* const prefix = handled ? "cx_try_" : "cx_";
    char const* const suffix = handled ? "" : format(emitter, ", %s", at);
    Type const* const type = made_type(node);
    if (is_builtin(node, "resize"))
    {
        // resize(&place, n): the place gets the new buffer only on success (a failed realloc keeps the old one)
        (void)reassigned;
        Type const* const slice = first->type->target;
        Node const* const operands[2] = {first, arguments->items[1]};
        Emitted results[2] = {0};
        emit_operands(emitter, operands, 2, results);
        char const* const place = temporary(emitter, "place");
        prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, first->type, true, place), results[0].text));
        char const* const count = once(emitter, arguments->items[1], results[1], "length");
        char const* const c_item = c_type(emitter, slice->target);
        char const* const items = temporary(emitter, "items");
        prelude_line(emitter, format(emitter, "%s* const %s = %sresize(%s->items, %s->length, %s, %s%s);", c_item, items, prefix, place, place, count, item_size(emitter, slice), suffix));
        result.failed = handled ? format(emitter, "%s == NULL", items) : NULL;
        Text* const prelude = emitter->prelude;
        emitter->prelude = &result.success;
        prelude_line(emitter, format(emitter, "*%s = (%s){.items = %s, .length = %s};", place, c_type(emitter, slice), items, count));
        emitter->prelude = prelude;
        result.value = NULL;
        return result;
    }
    // copy: of one item, or of a slice's items
    Emitted const value = emit_value(emitter, first);
    Type const* const source = first->converted_from != NULL ? first->converted_from : first->type;
    if (type->kind == TYPE_POINTER)
    {
        char const* const name = temporary(emitter, "copy");
        char const* const c_target = c_type(emitter, type->target);
        prelude_line(emitter, format(emitter, "%s*%s %s = %sduplicate(%s, sizeof(%s)%s);", c_target, handled ? "" : " const", name, prefix, value.text, c_target, suffix));
        result.failed = handled ? format(emitter, "%s == NULL", name) : NULL;
        result.value = name;
        return result;
    }
    char const* const slice = is_simple(first) ? wrap(emitter, value, LEVEL_POSTFIX) : hoist(emitter, source, value).text;
    char const* const c_item = c_type(emitter, type->target);
    char const* const items = temporary(emitter, "items");
    prelude_line(emitter, format(emitter, "%s* const %s = %sduplicate(%s.items, %s.length * %s%s);", c_item, items, prefix, slice, slice, item_size(emitter, type), suffix));
    result.failed = handled ? format(emitter, "%s == NULL", items) : NULL;
    result.value = slice_value(emitter, type, items, format(emitter, "%s.length", slice), reassigned);
    return result;
}

// A call to a function that fails: its result through a pointer, its error returned
static Failing emit_failing_call(Emitter* const emitter, Node const* const node)
{
    Failing result = {.value = NULL, .failed = NULL, .error = NULL, .success = {0}};
    Type const* const function = node->as.call.callee->type;
    char const* extra = NULL;
    if (function->result->kind != TYPE_VOID)
    {
        char const* const name = temporary(emitter, "value");
        prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, function->result, false, name), zero_of(emitter, function->result)));
        result.value = name;
        extra = format(emitter, "&%s", name);
    }
    Emitted const call = emit_call_with(emitter, node, extra);
    char const* const error = temporary(emitter, "error");
    prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, function->fails, true, error), call.text));
    result.failed = format(emitter, "%s != cx_success", error);
    result.error = error;
    return result;
}

static Failing emit_failing(Emitter* const emitter, Node const* const node, bool const reassigned)
{
    if (node->kind == NODE_NEW)
    {
        return emit_new(emitter, node, true, reassigned);
    }
    if (is_builtin(node, "resize") || is_builtin(node, "copy"))
    {
        return emit_allocating(emitter, node, true, reassigned);
    }
    return emit_failing_call(emitter, node);
}

static void finish_success(Emitter* const emitter, Failing* const failing)
{
    if (failing->success.length > 0)
    {
        text_put(emitter->prelude, failing->success.data);
    }
    text_free(&failing->success);
}

static Emitted failing_value(Failing const* const failing)
{
    return emitted(failing->value, LEVEL_POSTFIX);
}

// try value: on an error, the defers and the errdefers, and the error goes up
static Emitted emit_try(Emitter* const emitter, Node const* const node)
{
    Failing failing = emit_failing(emitter, node->as.try_value.value, false);
    Text* const prelude = emitter->prelude;
    prelude_line(emitter, format(emitter, "if (%s)", failing.failed));
    prelude_line(emitter, "{");
    Text const saved = redirect(emitter);
    emitter->indent++;
    emit_error_exit(emitter, failing.error);
    emitter->indent--;
    restore(emitter, saved, prelude);
    prelude_line(emitter, "}");
    finish_success(emitter, &failing);
    return failing_value(&failing);
}

// value catch fallback, value catch name { ... } (a block that leaves)
static Emitted emit_catch(Emitter* const emitter, Node const* const node)
{
    Token const* const name = node->as.catch_value.name;
    Node const* const fallback = node->as.catch_value.fallback;
    // A block that ends gives the value in place of the one that failed
    bool const replaces = name == NULL || (fallback->type != NULL && fallback->type->kind != TYPE_NEVER);
    Failing failing = emit_failing(emitter, node->as.catch_value.value, replaces);
    Text* const prelude = emitter->prelude;
    prelude_line(emitter, format(emitter, "if (%s)", failing.failed));
    prelude_line(emitter, "{");
    Text const saved = redirect(emitter);
    emitter->indent++;
    if (name != NULL)
    {
        Type const* const set = node->as.catch_value.value->failure;
        if (node->symbol->is_used)
        {
            line(emitter, "%s = %s;", c_declaration(emitter, set, true, c_name(emitter, name)), failing.error);
        }
        emit_block_body(emitter, fallback, replaces ? failing.value : NULL);
    }
    else
    {
        Text inner = {0};
        emitter->prelude = &inner;
        Emitted const value = emit_value(emitter, fallback);
        flush_prelude(emitter, &inner);
        line(emitter, "%s = %s;", failing.value, value.text);
    }
    emitter->indent--;
    restore(emitter, saved, prelude);
    prelude_line(emitter, "}");
    if (replaces && failing.success.length > 0)
    {
        // A fallback in place of the value: what builds the value runs only without one
        prelude_line(emitter, "else");
        prelude_line(emitter, "{");
        text_put(prelude, failing.success.data);
        prelude_line(emitter, "}");
        text_free(&failing.success);
        return failing_value(&failing);
    }
    finish_success(emitter, &failing);
    return failing_value(&failing);
}

static Emitted emit_new_value(Emitter* const emitter, Node const* const node)
{
    Failing failing = emit_new(emitter, node, false, false);
    finish_success(emitter, &failing);
    return failing_value(&failing);
}

// free, take, replace; resize and copy when nothing handles them (out of memory stops the program)
// A value read more than once: as it is if it's simple, else in a temporary
static Emitted reused(Emitter* const emitter, Node const* const node, Emitted const value)
{
    return is_simple(node) ? value : hoist(emitter, node->type, value);
}

// leak, and the unsafe ones: slice, from_c_string, unchecked, adopt
static Emitted emit_unsafe_builtin(Emitter* const emitter, Node const* const node)
{
    Nodes const* const arguments = &node->as.call.arguments;
    Node const* const first = arguments->items[0];
    char const* const type = c_type(emitter, node->type);
    if (is_builtin(node, "unchecked"))
    {
        Node const* const base = first->as.index.value;
        Node const* const operands[2] = {base, first->as.index.index};
        Emitted results[2] = {0};
        emit_operands(emitter, operands, 2, results);
        char const* const items = sequence_of(base->type)->kind == TYPE_ARRAY ? items_of(emitter, base, results[0]) : format(emitter, "%s.items", wrap(emitter, results[0], LEVEL_POSTFIX));
        return emitted(format(emitter, "%s[%s]", items, results[1].text), LEVEL_POSTFIX);
    }
    if (is_builtin(node, "slice"))
    {
        Node const* const operands[2] = {first, arguments->items[1]};
        Emitted results[2] = {0};
        emit_operands(emitter, operands, 2, results);
        return emitted(compound(emitter, type, format(emitter, "{.items = %s, .length = %s}", results[0].text, results[1].text)), LEVEL_POSTFIX);
    }
    Type const* const result = node->type->kind == TYPE_NULLABLE ? node->type->target : node->type;
    bool const twice = is_builtin(node, "from_c_string") || result->kind == TYPE_SLICE; // read for the items and the length
    Emitted const value = twice ? reused(emitter, first, emit_value(emitter, first)) : emit_value(emitter, first);
    char const* const text = wrap(emitter, value, LEVEL_POSTFIX);
    if (is_builtin(node, "from_c_string"))
    {
        return emitted(compound(emitter, type, format(emitter, "{.items = (uint8_t const*)%s, .length = strlen((char const*)%s)}", text, text)), LEVEL_POSTFIX);
    }
    char const* const call = is_builtin(node, "adopt") ? "cx_adopt" : "cx_leak";
    bool const deep = is_builtin(node, "leak") && (result->kind == TYPE_SLICE ? owns(result->target) : result->kind == TYPE_POINTER && owns_inside(result->target));
    if (deep)
    {
        // What it owns is given up with it: counted off, then the view
        char const* const held = is_identifier(text) ? text : hoist(emitter, first->type, value).text;
        prelude_line(emitter, format(emitter, "%s;", release(emitter, first->type, held, true)));
        if (result->kind == TYPE_SLICE)
        {
            return emitted(compound(emitter, type, format(emitter, "{.items = %s.items, .length = %s.length}", held, held)), LEVEL_POSTFIX);
        }
        return emitted(format(emitter, "(%s)%s", type, held), LEVEL_UNARY);
    }
    if (result->kind == TYPE_SLICE)
    {
        return emitted(compound(emitter, type, format(emitter, "{.items = %s(%s.items), .length = %s.length}", call, text, text)), LEVEL_POSTFIX);
    }
    return emitted(format(emitter, "(%s)%s(%s)", type, call, value.text), LEVEL_UNARY);
}

static Emitted emit_builtin(Emitter* const emitter, Node const* const node)
{
    Nodes const* const arguments = &node->as.call.arguments;
    Node const* const first = arguments->items[0];
    if (is_builtin(node, "leak") || is_builtin(node, "slice") || is_builtin(node, "from_c_string") || is_builtin(node, "unchecked") || is_builtin(node, "adopt"))
    {
        return emit_unsafe_builtin(emitter, node);
    }
    if (is_builtin(node, "resize") || is_builtin(node, "copy"))
    {
        Failing failing = emit_allocating(emitter, node, false, false);
        finish_success(emitter, &failing);
        return failing_value(&failing);
    }
    if (is_builtin(node, "free"))
    {
        // Deep: what it owns, then itself (a value that owns: what it owns)
        Emitted value = emit_value(emitter, first);
        Type const* const type = first->type->kind == TYPE_NULLABLE ? first->type->target : first->type;
        bool const by_place = type->kind == TYPE_SLICE || owns_inside(type);
        if (by_place && !is_identifier(value.text))
        {
            value = hoist(emitter, first->type, value);
        }
        return emitted(release(emitter, first->type, wrap(emitter, value, LEVEL_POSTFIX), false), LEVEL_POSTFIX);
    }
    // take(&place), replace(&place, value): the old value out, null or the new one in
    Node const* const operands[2] = {first, arguments->length > 1 ? arguments->items[1] : NULL};
    Emitted results[2] = {0};
    emit_operands(emitter, operands, 2, results);
    char const* const place = temporary(emitter, "place");
    prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, first->type, true, place), results[0].text));
    char const* const old = temporary(emitter, "old");
    prelude_line(emitter, format(emitter, "%s = *%s;", c_declaration(emitter, node->type, true, old), place));
    prelude_line(emitter, format(emitter, "*%s = %s;", place, operands[1] == NULL ? "NULL" : results[1].text));
    return emitted(old, LEVEL_POSTFIX);
}

// Statements

static void flush_prelude(Emitter* const emitter, Text* const prelude)
{
    if (prelude->length > 0)
    {
        text_put(&emitter->out, prelude->data);
    }
    text_free(prelude);
}

static bool is_jump(Node const* const node)
{
    return node->kind == NODE_RETURN || node->kind == NODE_BREAK || node->kind == NODE_CONTINUE;
}

// A block's statements, its value (into target, if one is wanted), then its defers if its end is reached
static void emit_block_body(Emitter* const emitter, Node const* const block, char const* const target)
{
    EmitScope scope = {0};
    push_scope(emitter, &scope);
    Nodes const* const statements = &block->as.block.statements;
    for (size_t index = 0; index < statements->length; index++)
    {
        emit_statement(emitter, statements->items[index]);
    }
    Node const* const value = block->as.block.value;
    if (value != NULL)
    {
        Text prelude = {0};
        emitter->prelude = &prelude;
        Emitted const result = emit_value(emitter, value);
        flush_prelude(emitter, &prelude);
        bool const gives = target != NULL && value->type->kind != TYPE_NEVER && value->type->kind != TYPE_VOID;
        if (gives)
        {
            line(emitter, "%s = %s;", target, result.text);
        }
        else if (result.text != NULL)
        {
            line(emitter, "%s;", result.text);
        }
    }
    if (value != NULL || statements->length == 0 || !is_jump(statements->items[statements->length - 1]))
    {
        EmitScope const* const outer = scope.outer;
        Text prelude = {0};
        emitter->prelude = &prelude;
        emit_defers(emitter, outer, false);
        text_free(&prelude);
    }
    pop_scope(emitter);
}

static void emit_block_into(Emitter* const emitter, Node const* const block, char const* const target)
{
    line(emitter, "{");
    emitter->indent++;
    emit_block_body(emitter, block, target);
    emitter->indent--;
    line(emitter, "}");
}

static void emit_block(Emitter* const emitter, Node const* const block)
{
    emit_block_into(emitter, block, NULL);
}

static char const* c_label(Emitter* const emitter, char const* const base)
{
    char const* name = base;
    for (unsigned count = 2;; count++)
    {
        bool used = false;
        for (size_t index = 0; index < emitter->label_count; index++)
        {
            used = used || strcmp(emitter->labels[index], name) == 0;
        }
        if (!used)
        {
            break;
        }
        name = format(emitter, "%s_%u", base, count);
    }
    grow((void**)&emitter->labels, &emitter->label_capacity, emitter->label_count, sizeof(char const*));
    emitter->labels[emitter->label_count] = name;
    emitter->label_count++;
    return name;
}

static void enter_loop(Emitter* const emitter, EmitLoop* const loop, Token const* const label, bool const continue_needs_goto)
{
    *loop = (EmitLoop){.label = label, .scope = emitter->scopes, .continue_needs_goto = continue_needs_goto, .outer = emitter->loops};
    emitter->loops = loop;
}

static char const* loop_label(Emitter* const emitter, EmitLoop const* const loop, char const* const what)
{
    Token const* const label = loop->label;
    char const* const base = label == NULL ? "cx" : format(emitter, "%.*s", (int)label->length, label->text);
    return c_label(emitter, format(emitter, "%s_%s", base, what));
}

// The end of a loop's body: the label a continue goes to, if one does
static void continue_point(Emitter* const emitter, EmitLoop const* const loop)
{
    if (loop->continue_label != NULL)
    {
        line(emitter, "%s:;", loop->continue_label);
    }
}

static void leave_loop(Emitter* const emitter)
{
    EmitLoop const* const loop = emitter->loops;
    emitter->loops = loop->outer;
    if (loop->break_label != NULL)
    {
        line(emitter, "%s:;", loop->break_label);
    }
}

static void emit_jump(Emitter* const emitter, Node const* const node)
{
    Token const* const label = node->as.jump.label;
    EmitLoop* target = emitter->loops;
    while (label != NULL && (target->label == NULL || target->label->length != label->length || memcmp(target->label->text, label->text, label->length) != 0))
    {
        target = target->outer;
    }
    bool const innermost = target == emitter->loops;
    Text prelude = {0};
    emitter->prelude = &prelude;
    emit_defers(emitter, target->scope, false);
    text_free(&prelude);
    if (node->kind == NODE_BREAK)
    {
        if (innermost)
        {
            line(emitter, "break;");
            return;
        }
        if (target->break_label == NULL)
        {
            target->break_label = loop_label(emitter, target, "break");
        }
        line(emitter, "goto %s;", target->break_label);
        return;
    }
    if (innermost && !target->continue_needs_goto)
    {
        line(emitter, "continue;");
        return;
    }
    if (target->continue_label == NULL)
    {
        target->continue_label = loop_label(emitter, target, "continue");
    }
    line(emitter, "goto %s;", target->continue_label);
}

// A value meant to be stored in a declaration: literals in braces, without a compound literal around them
static Emitted emit_initializer(Emitter* const emitter, Node const* const value)
{
    bool const literal = value->kind == NODE_STRUCT_LITERAL || value->kind == NODE_ARRAY_LITERAL || value->kind == NODE_SLICE || (value->kind == NODE_STRING && value->type->kind == TYPE_SLICE);
    if (!literal)
    {
        return emit_value(emitter, value);
    }
    bool const saved = emitter->in_static;
    emitter->in_static = true;
    Emitted const result = emit_value(emitter, value);
    emitter->in_static = saved;
    return result;
}

static void emit_variable(Emitter* const emitter, Node const* const node)
{
    Symbol const* const symbol = node->symbol;
    if (symbol->kind == SYMBOL_CONSTANT || (symbol->constant.is_known && !symbol->is_addressed))
    {
        return; // its uses have its value
    }
    Text prelude = {0};
    emitter->prelude = &prelude;
    Emitted const value = emit_initializer(emitter, node->as.variable.value);
    flush_prelude(emitter, &prelude);
    char const* const name = c_name(emitter, node->as.variable.name);
    line(emitter, "%s = %s;", c_declaration(emitter, symbol->type, !symbol->is_mutable && !owns_inside(symbol->type), name), value.text);
}

static TokenKind compound_operation(TokenKind const kind)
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

// An assignment as one C expression (no ;), its temporaries in the prelude
// Whether what a place owns is empty, as C: null, no items, or every owning field of a struct empty
static char const* empty_test(Emitter* const emitter, Type const* const type, char const* const place)
{
    if (type->kind == TYPE_SLICE)
    {
        return format(emitter, "%s.items == NULL", place);
    }
    if (type->kind != TYPE_STRUCT)
    {
        return format(emitter, "%s == NULL", place);
    }
    char const* test = NULL;
    for (size_t index = 0; index < type->field_count; index++)
    {
        TypeField const* const field = &type->fields[index];
        if (owns(field->type))
        {
            char const* const part = empty_test(emitter, field->type, format(emitter, "%s.%.*s", place, (int)field->name->length, field->name->text));
            test = test == NULL ? format(emitter, "(%s)", part) : format(emitter, "%s && (%s)", test, part);
        }
    }
    return test == NULL ? "true" : test;
}

static bool assign_frees = false;

void emitter_assign_frees(bool const frees)
{
    assign_frees = frees;
}

static char const* assignment_text(Emitter* const emitter, Node const* const node)
{
    Node const* const target_node = node->as.assignment.target;
    Node const* const value_node = node->as.assignment.value;
    TokenKind const operation = compound_operation(node->as.assignment.operation);
    Type const* const type = target_node->type;
    Emitted target = emit_value(emitter, target_node);
    // The target is evaluated once, and first: through a pointer if it has calls in it, or a compound one
    // would evaluate it twice
    bool const twice = operation != TOKEN_END && type->kind == TYPE_INTEGER && operation != TOKEN_AMPERSAND && operation != TOKEN_BAR && operation != TOKEN_CARET;
    bool const checked = target_node->checks_empty;
    bool const through_pointer = has_effect(target_node) ? has_effect(value_node) || twice || checked : (twice || checked) && strchr(target.text, '(') != NULL;
    if (through_pointer)
    {
        char const* const name = temporary(emitter, "place");
        prelude_line(emitter, format(emitter, "%s = &%s;", c_declaration(emitter, pointer_type(TOKEN_CARET, type), true, name), wrap(emitter, target, LEVEL_UNARY)));
        target = emitted(format(emitter, "*%s", name), LEVEL_UNARY);
    }
    if (checked)
    {
        // An owner going where one may still be: checked empty, or (--assign-frees) what was there freed
        char const* const place = wrap(emitter, target, LEVEL_POSTFIX);
        bool const slice = type->kind == TYPE_SLICE;
        if (assign_frees)
        {
            prelude_line(emitter, format(emitter, "%s;", release(emitter, type, place, false)));
        }
        else
        {
            prelude_line(emitter, format(emitter, "cx_check_empty(%s, %s);", empty_test(emitter, type, place), where(emitter, target_node->position)));
        }
        (void)slice;
    }
    Emitted const value = emit_value(emitter, value_node);
    if (operation == TOKEN_END)
    {
        return format(emitter, "%s = %s", target.text, value.text);
    }
    if (!twice)
    {
        char const* const symbols[] = {[TOKEN_AMPERSAND] = "&=", [TOKEN_BAR] = "|=", [TOKEN_CARET] = "^=", [TOKEN_PLUS] = "+=", [TOKEN_MINUS] = "-=", [TOKEN_STAR] = "*=", [TOKEN_SLASH] = "/="};
        if (operation < sizeof symbols / sizeof symbols[0] && symbols[operation] != NULL)
        {
            return format(emitter, "%s %s %s", target.text, symbols[operation], value.text);
        }
    }
    Emitted const result = arithmetic(emitter, operation, type, target, value_node, value, node->position);
    return format(emitter, "%s = %s", target.text, result.text);
}

static void emit_if_into(Emitter* const emitter, Node const* const node, bool const is_else, char const* const target);

static void emit_if(Emitter* const emitter, Node const* const node, bool const is_else)
{
    emit_if_into(emitter, node, is_else, NULL);
}

// An if whose arms give target its value (null: a statement)
static void emit_if_into(Emitter* const emitter, Node const* const node, bool const is_else, char const* const target)
{
    Text prelude = {0};
    emitter->prelude = &prelude;
    if (is_else)
    {
        emitter->indent++;
    }
    Emitted const condition = emit_value(emitter, node->as.if_statement.condition);
    if (is_else)
    {
        emitter->indent--;
    }
    bool const nested = is_else && prelude.length > 0;
    if (nested)
    {
        line(emitter, "else");
        line(emitter, "{");
        emitter->indent++;
        flush_prelude(emitter, &prelude);
        line(emitter, "if (%s)", condition.text);
    }
    else
    {
        flush_prelude(emitter, &prelude);
        line(emitter, "%sif (%s)", is_else ? "else " : "", condition.text);
    }
    emit_block_into(emitter, node->as.if_statement.then, target);
    Node const* const otherwise = node->as.if_statement.otherwise;
    if (otherwise != NULL && otherwise->kind == NODE_IF)
    {
        emit_if_into(emitter, otherwise, true, target);
    }
    else if (otherwise != NULL)
    {
        line(emitter, "else");
        emit_block_into(emitter, otherwise, target);
    }
    if (nested)
    {
        emitter->indent--;
        line(emitter, "}");
    }
}

static void emit_while(Emitter* const emitter, Node const* const node)
{
    Text prelude = {0};
    emitter->prelude = &prelude;
    emitter->indent++;
    Emitted const condition = emit_value(emitter, node->as.while_statement.condition);
    emitter->indent--;
    EmitLoop loop = {0};
    if (prelude.length == 0)
    {
        text_free(&prelude);
        line(emitter, "while (%s)", condition.text);
        enter_loop(emitter, &loop, node->as.while_statement.label, false);
        line(emitter, "{");
        emitter->indent++;
        emit_block_body(emitter, node->as.while_statement.body, NULL);
        emitter->indent--;
        line(emitter, "}");
        leave_loop(emitter);
        return;
    }
    // The condition needs statements before it: the loop checks its condition inside
    line(emitter, "while (true)");
    line(emitter, "{");
    emitter->indent++;
    flush_prelude(emitter, &prelude);
    line(emitter, "if (!%s)", wrap(emitter, condition, LEVEL_UNARY));
    line(emitter, "{");
    line(emitter, "    break;");
    line(emitter, "}");
    enter_loop(emitter, &loop, node->as.while_statement.label, false);
    emit_block_body(emitter, node->as.while_statement.body, NULL);
    emitter->indent--;
    line(emitter, "}");
    leave_loop(emitter);
}

// A value a loop reads once: a constant or a let as it is, anything else in a temporary
static char const* once(Emitter* const emitter, Node const* const node, Emitted const value, char const* const purpose)
{
    bool const fixed = node->constant.is_known || (node->kind == NODE_NAME && node->symbol != NULL && !node->symbol->is_mutable);
    if (fixed)
    {
        return value.text;
    }
    char const* const name = temporary(emitter, purpose);
    prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, node->type, true, name), value.text));
    return name;
}

// After a loop's head: a block for its temporaries, or none (and the indent back)
static bool open_scope(Emitter* const emitter, Text* const prelude)
{
    emitter->indent--;
    if (prelude->length == 0)
    {
        text_free(prelude);
        return false;
    }
    line(emitter, "{");
    emitter->indent++;
    flush_prelude(emitter, prelude);
    return true;
}

static void emit_for(Emitter* const emitter, Node const* const node)
{
    Node const* const iterable = node->as.for_statement.iterable;
    Node const* const end = node->as.for_statement.end;
    char const* const item = c_name(emitter, node->as.for_statement.item);
    Text prelude = {0};
    emitter->prelude = &prelude;
    EmitLoop loop = {0};
    bool scoped = false;
    emitter->indent++; // the temporaries, if any, go in a block around the loop
    if (end != NULL)
    {
        // A range: its ends evaluated once, in order
        Type const* const type = iterable->type;
        char const* const first = once(emitter, iterable, emit_value(emitter, iterable), "start");
        char const* const last = once(emitter, end, emit_value(emitter, end), "end");
        scoped = open_scope(emitter, &prelude);
        char const* const c = c_type(emitter, type);
        if (node->as.for_statement.closed)
        {
            // a..=b: up to b itself, so the loop stops at b before stepping past it (b may be the type's last value)
            bool const reversed = node->as.for_statement.reversed;
            Node const* const stop = reversed ? iterable : end;
            bool const spare = stop->constant.is_known && (reversed ? stop->constant.integer > integer_minimum(type) : stop->constant.integer < integer_maximum(type));
            // An end at the type's own limit leaves no test to write (gcc would call it always true)
            bool const limit = stop->constant.is_known && (reversed ? stop->constant.integer == integer_minimum(type) : stop->constant.integer == integer_maximum(type));
            char const* const test = limit ? "" : format(emitter, reversed ? " %s >= %s" : " %s <= %s", item, reversed ? first : last);
            line(emitter, "for (%s %s = %s;%s; %s%s)", c, item, reversed ? last : first, test, item, reversed ? "--" : "++");
            enter_loop(emitter, &loop, node->as.for_statement.label, !spare);
            line(emitter, "{");
            emitter->indent++;
            emit_block_body(emitter, node->as.for_statement.body, NULL);
            if (!spare)
            {
                continue_point(emitter, &loop);
                line(emitter, "if (%s == %s)", item, reversed ? first : last);
                line(emitter, "{");
                line(emitter, "    break;");
                line(emitter, "}");
            }
            emitter->indent--;
            line(emitter, "}");
            leave_loop(emitter);
            if (scoped)
            {
                emitter->indent--;
                line(emitter, "}");
            }
            return;
        }
        if (!node->as.for_statement.reversed)
        {
            line(emitter, "for (%s %s = %s; %s < %s; %s++)", c, item, first, item, last, item);
            enter_loop(emitter, &loop, node->as.for_statement.label, false);
            line(emitter, "{");
        }
        else
        {
            bool const idiom = !type->is_signed || (iterable->constant.is_known && iterable->constant.integer > integer_minimum(type));
            if (idiom)
            {
                line(emitter, "for (%s %s = %s; %s-- > %s;)", c, item, last, item, first);
                enter_loop(emitter, &loop, node->as.for_statement.label, false);
                line(emitter, "{");
            }
            else
            {
                char const* const counter = temporary(emitter, "next");
                line(emitter, "for (%s %s = %s; %s > %s;)", c, counter, last, counter, first);
                enter_loop(emitter, &loop, node->as.for_statement.label, false);
                line(emitter, "{");
                line(emitter, "    %s const %s = --%s;", c, item, counter);
            }
        }
    }
    else
    {
        // A slice or an array: each item, by value, or through a pointer (for ^item)
        Emitted const value = emit_value(emitter, iterable);
        Type const* const type = iterable->type;
        char const* items = NULL;
        char const* length = NULL;
        if (type->kind == TYPE_ARRAY)
        {
            char const* base = value.text;
            if (!is_simple(iterable))
            {
                char const* const name = temporary(emitter, "array");
                prelude_line(emitter, format(emitter, "%s = &%s;", c_declaration(emitter, pointer_type(TOKEN_CARET, type), true, name), wrap(emitter, value, LEVEL_UNARY)));
                base = format(emitter, "(*%s)", name);
            }
            items = format(emitter, "%s.items", base);
            length = format(emitter, "%llu", (unsigned long long)type->length);
        }
        else
        {
            char const* const slice = once(emitter, iterable, value, "items");
            items = format(emitter, "%s.items", slice);
            length = format(emitter, "%s.length", slice);
        }
        scoped = open_scope(emitter, &prelude);
        Token const* const index_name = node->as.for_statement.index;
        char const* const index = index_name != NULL ? c_name(emitter, index_name) : format(emitter, "cx_%s_index", item);
        line(emitter, "for (size_t %s = 0; %s < %s; %s++)", index, index, length, index);
        enter_loop(emitter, &loop, node->as.for_statement.label, false);
        line(emitter, "{");
        Type const* const item_type = node->symbol->type;
        if (node->as.for_statement.writes)
        {
            line(emitter, "    %s = &%s[%s];", c_declaration(emitter, item_type, true, item), items, index);
        }
        else
        {
            line(emitter, "    %s = %s[%s];", c_declaration(emitter, item_type, true, item), items, index);
        }
    }
    emitter->indent++;
    emit_block_body(emitter, node->as.for_statement.body, NULL);
    continue_point(emitter, &loop);
    emitter->indent--;
    line(emitter, "}");
    leave_loop(emitter);
    if (scoped)
    {
        emitter->indent--;
        line(emitter, "}");
    }
}

// The plain way out of a function: void, 0 from main, success from a function that fails
static char const* plain_return(Emitter const* const emitter)
{
    if (emitter->in_main)
    {
        return "return 0;";
    }
    return emitter->fails != NULL ? "return cx_success;" : "return;";
}

static void emit_return(Emitter* const emitter, Node const* const node)
{
    Node const* const value_node = node->as.return_statement.value;
    Text prelude = {0};
    emitter->prelude = &prelude;
    if (value_node == NULL)
    {
        emit_defers(emitter, NULL, false);
        line(emitter, "%s", plain_return(emitter));
        text_free(&prelude);
        return;
    }
    Emitted value = emit_value(emitter, value_node);
    flush_prelude(emitter, &prelude);
    emitter->prelude = &prelude;
    if (value_node->type->kind == TYPE_ERROR)
    {
        emit_error_exit(emitter, value.text);
        text_free(&prelude);
        return;
    }
    if (emitter->fails != NULL && !emitter->in_main)
    {
        line(emitter, "*cx_result = %s;", value.text);
        emit_defers(emitter, NULL, false);
        line(emitter, "return cx_success;");
        text_free(&prelude);
        return;
    }
    // The value before the defers run: they may free what it's computed from
    if (has_defers(emitter, NULL, false) && !value_node->constant.is_known)
    {
        char const* const name = temporary(emitter, "result");
        line(emitter, "%s = %s;", c_declaration(emitter, emitter->result, true, name), value.text);
        value = emitted(name, LEVEL_POSTFIX);
    }
    emit_defers(emitter, NULL, false);
    line(emitter, "return %s;", value.text);
    text_free(&prelude);
}

// The condition that one pattern of a match holds: subject is the matched value, simple enough to read again
static char const* pattern_condition(Emitter* const emitter, Node const* const pattern, Type const* const type, char const* const subject)
{
    if (type->kind == TYPE_ENUM)
    {
        char const* const kind = has_data(type) ? format(emitter, "%s.kind", subject) : subject;
        return format(emitter, "%s == %s", kind, case_constant(emitter, type, pattern->as.leaf.token));
    }
    if (type->kind == TYPE_ERROR)
    {
        return format(emitter, "%s == %s", subject, error_constant(emitter, pattern->as.leaf.token));
    }
    if (type->kind == TYPE_SLICE)
    {
        // A string literal: the same length and the same bytes
        Token const* const token = pattern->as.leaf.token;
        size_t const length = token->string.length;
        if (length == 0)
        {
            return format(emitter, "%s.length == 0", subject);
        }
        char const* const literal = string_literal(emitter, emitter->strings + token->string.offset, length);
        return format(emitter, "%s.length == %zu && memcmp(%s.items, %s, %zu) == 0", subject, length, subject, literal, length);
    }
    if (pattern->kind != NODE_PATTERN_RANGE)
    {
        return format(emitter, "%s == %s", subject, emit_value(emitter, pattern).text);
    }
    // a..=b or a..<b; a bound the type has anyway isn't written (gcc would call it always true)
    Node const* const start = pattern->as.pattern_range.start;
    Node const* const end = pattern->as.pattern_range.end;
    bool const closed = pattern->as.pattern_range.closed;
    bool const low = start->constant.integer > integer_minimum(type);
    bool const high = !closed || end->constant.integer < integer_maximum(type);
    char const* const first = format(emitter, "%s >= %s", subject, emit_value(emitter, start).text);
    char const* const last = format(emitter, closed ? "%s <= %s" : "%s < %s", subject, emit_value(emitter, end).text);
    if (low && high)
    {
        return format(emitter, "%s && %s", first, last);
    }
    if (low)
    {
        return first;
    }
    return high ? last : "true";
}

// match: an if for each arm, in order; matched exhaustively, the last arm is the else (its cases in a comment)
// An arm's patterns as one condition on subject: each pattern's, joined with ||
static Emitted arm_condition(Emitter* const emitter, Nodes const* const patterns, Type const* const type, char const* const subject)
{
    if (patterns->length == 1)
    {
        char const* const part = pattern_condition(emitter, patterns->items[0], type, subject);
        if (strcmp(part, "true") == 0)
        {
            return emitted(part, LEVEL_POSTFIX);
        }
        bool const both = strstr(part, " && ") != NULL;
        return (Emitted){.text = part, .level = precedence(both ? TOKEN_AND : TOKEN_EQUAL), .operation = both ? TOKEN_AND : TOKEN_EQUAL};
    }
    Text condition = {0};
    for (size_t item = 0; item < patterns->length; item++)
    {
        Node const* const pattern = patterns->items[item];
        char const* const part = pattern_condition(emitter, pattern, type, subject);
        bool const grouped = strstr(part, "&&") != NULL;
        text_printf(&condition, "%s%s%s%s", item == 0 ? "" : " || ", grouped ? "(" : "", part, grouped ? ")" : "");
    }
    char const* const text = format(emitter, "%s", condition.data);
    text_free(&condition);
    return (Emitted){.text = text, .level = precedence(TOKEN_OR), .operation = TOKEN_OR};
}

static void emit_match(Emitter* const emitter, Node const* const node, char const* const target)
{
    Node const* const value = node->as.match.value;
    Type const* const type = value->type;
    Text prelude = {0};
    emitter->prelude = &prelude;
    Emitted subject = emit_value(emitter, value);
    bool const named = node->as.match.name != NULL;
    if (named)
    {
        line(emitter, "{");
        emitter->indent++;
        flush_prelude(emitter, &prelude);
        char const* const name = c_name(emitter, node->as.match.name);
        line(emitter, "%s = %s;", c_declaration(emitter, type, true, name), subject.text);
        subject = emitted(name, LEVEL_POSTFIX);
    }
    else
    {
        emitter->prelude = &prelude;
        subject = reused(emitter, value, subject);
        flush_prelude(emitter, &prelude);
    }
    char const* const text = wrap(emitter, subject, LEVEL_POSTFIX);
    Nodes const* const arms = &node->as.match.arms;
    for (size_t index = 0; index < arms->length; index++)
    {
        Node const* const arm = arms->items[index];
        bool const last = index + 1 == arms->length;
        Nodes const* const patterns = &arm->as.arm.patterns;
        if (arm->as.arm.is_else || (last && index == 0))
        {
            if (index > 0)
            {
                line(emitter, "else");
            }
            emit_block_into(emitter, arm->as.arm.body, target);
            continue;
        }
        if (last)
        {
            // Every value is matched by now: what's left is this arm's
            Text cases = {0};
            for (size_t item = 0; item < patterns->length; item++)
            {
                Node const* const pattern = patterns->items[item];
                char const* const shown = type->kind == TYPE_ENUM ? case_constant(emitter, type, pattern->as.leaf.token) : NULL;
                if (shown != NULL)
                {
                    text_printf(&cases, "%s%s", item == 0 ? "" : ", ", shown);
                }
            }
            if (cases.length > 0)
            {
                line(emitter, "else // %s", cases.data);
            }
            else
            {
                line(emitter, "else");
            }
            text_free(&cases);
            emit_block_into(emitter, arm->as.arm.body, target);
            continue;
        }
        line(emitter, "%sif (%s)", index == 0 ? "" : "else ", arm_condition(emitter, patterns, type, text).text);
        emit_block_into(emitter, arm->as.arm.body, target);
    }
    if (named)
    {
        emitter->indent--;
        line(emitter, "}");
    }
}

// A value worked out by statements: a temporary, given its value by them in the prelude
static char const* value_temporary(Emitter* const emitter, Type const* const type)
{
    char const* const name = temporary(emitter, "value");
    prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, type, false, name), zero_of(emitter, type)));
    return name;
}

// An arm that is only a value C can compute in place
static bool is_plain_arm(Node const* const arm)
{
    return arm->kind == NODE_BLOCK && arm->as.block.statements.length == 0 && arm->as.block.value != NULL && arm->as.block.value->type->kind != TYPE_NEVER && !has_effect(arm->as.block.value);
}

// if c { a } else { b }: c ? a : b when the arms are only values, else a temporary the arms give their value
// c ? a : b, for arms that are plain values; c ? true : false is c alone
static Emitted choose(Emitter* const emitter, Emitted const condition, Emitted const first, Emitted const second)
{
    if (strcmp(first.text, "true") == 0 && strcmp(second.text, "false") == 0)
    {
        return condition;
    }
    char const* const text = format(emitter, "%s ? %s : %s", wrap(emitter, condition, LEVEL_BINARY), wrap(emitter, first, LEVEL_BINARY), wrap(emitter, second, LEVEL_BINARY));
    return emitted(text, LEVEL_CONDITIONAL);
}

static Emitted emit_if_value(Emitter* const emitter, Node const* const node)
{
    Node const* const then = node->as.if_statement.then;
    Node const* const otherwise = node->as.if_statement.otherwise;
    if (is_plain_arm(then) && is_plain_arm(otherwise))
    {
        Emitted const condition = emit_value(emitter, node->as.if_statement.condition);
        Emitted const first = emit_value(emitter, then->as.block.value);
        Emitted const second = emit_value(emitter, otherwise->as.block.value);
        return choose(emitter, condition, first, second);
    }
    Text* const prelude = emitter->prelude;
    char const* const name = value_temporary(emitter, node->type);
    Text const saved = redirect(emitter);
    emit_if_into(emitter, node, false, name);
    restore(emitter, saved, prelude);
    return emitted(name, LEVEL_POSTFIX);
}

static Emitted emit_match_value(Emitter* const emitter, Node const* const node)
{
    // One arm and else, both plain values: c ? a : b, as an if value
    Nodes const* const arms = &node->as.match.arms;
    bool const choice = arms->length == 2 && !arms->items[0]->as.arm.is_else && arms->items[1]->as.arm.is_else;
    if (choice && node->as.match.name == NULL && is_plain_arm(arms->items[0]->as.arm.body) && is_plain_arm(arms->items[1]->as.arm.body))
    {
        Node const* const value = node->as.match.value;
        Emitted const subject = reused(emitter, value, emit_value(emitter, value));
        Emitted const condition = arm_condition(emitter, &arms->items[0]->as.arm.patterns, value->type, wrap(emitter, subject, LEVEL_POSTFIX));
        Emitted const first = emit_value(emitter, arms->items[0]->as.arm.body->as.block.value);
        Emitted const second = emit_value(emitter, arms->items[1]->as.arm.body->as.block.value);
        return choose(emitter, condition, first, second);
    }
    Text* const prelude = emitter->prelude;
    char const* const name = value_temporary(emitter, node->type);
    Text const saved = redirect(emitter);
    emit_match(emitter, node, name);
    restore(emitter, saved, prelude);
    return emitted(name, LEVEL_POSTFIX);
}

// unsafe { value }: the value as it is, or a block that gives it to a temporary
static Emitted emit_unsafe_value(Emitter* const emitter, Node const* const node)
{
    Node const* const body = node->as.unsafe_block.body;
    if (body->as.block.statements.length == 0)
    {
        return emit_value(emitter, body->as.block.value);
    }
    Text* const prelude = emitter->prelude;
    char const* const name = value_temporary(emitter, node->type);
    Text const saved = redirect(emitter);
    emit_block_into(emitter, body, name);
    restore(emitter, saved, prelude);
    return emitted(name, LEVEL_POSTFIX);
}

// value is case
static Emitted emit_is(Emitter* const emitter, Node const* const node)
{
    Node const* const value = node->as.is_case.value;
    Emitted const result = emit_value(emitter, value);
    Type const* const type = value->type->kind == TYPE_POINTER ? value->type->target : value->type;
    char const* const accessor = value->type->kind == TYPE_POINTER ? "->" : ".";
    char const* const kind = has_data(type) ? format(emitter, "%s%skind", wrap(emitter, result, LEVEL_POSTFIX), accessor) : wrap(emitter, result, LEVEL_BINARY + 3);
    return emitted(format(emitter, "%s == %s", kind, case_constant(emitter, type, node->as.is_case.name)), LEVEL_BINARY + 3);
}

static char const* function_head(Emitter* const emitter, char const* const prefix, Type const* const type, char const* const name, Nodes const* const parameters, bool const context);
static void finish_function(Emitter* const emitter, Node const* const body, Type const* const type);

// A lambda: a function of its own, <function>_lambda_<n>; a closure passes it with a context of pointers to what
// it captures (^ for a var, * for the rest)
static Emitted emit_lambda(Emitter* const emitter, Node const* const node)
{
    Type const* const type = node->type;
    bool const closure = type->is_closure;
    emitter->lambda_count++;
    char const* const name = unique(emitter, format(emitter, "%s_lambda_%zu", emitter->function_name, emitter->lambda_count));
    size_t const count = node->as.function.capture_count;
    char const* const context = count > 0 ? unique(emitter, format(emitter, "%s_context", name)) : NULL;
    if (context != NULL)
    {
        text_printf(&emitter->lifted, "struct %s\n{\n", context);
        for (size_t index = 0; index < count; index++)
        {
            Symbol const* const symbol = node->as.function.captures[index];
            Type const* const pointer = pointer_type(symbol->is_mutable ? TOKEN_CARET : TOKEN_STAR, symbol->type);
            text_printf(&emitter->lifted, "    %s;\n", c_declaration(emitter, pointer, false, c_name(emitter, symbol->name)));
        }
        text_printf(&emitter->lifted, "};\ntypedef struct %s %s;\n\n", context, context);
    }
    // Its function, written apart from the one being written now (what's shared, the types and names, stays)
    Emitter const saved = *emitter;
    emitter->out = (Text){0};
    emitter->prelude = NULL;
    emitter->in_static = false;
    emitter->indent = 0;
    emitter->labels = NULL;
    emitter->label_count = 0;
    emitter->label_capacity = 0;
    emitter->loops = NULL;
    emitter->scopes = NULL;
    emitter->fails = type->fails;
    emitter->result = type->result;
    emitter->in_main = false;
    emitter->lambda = node;
    emitter->literal_depth = 0;
    line(emitter, "%s", function_head(emitter, "static ", type, name, &node->as.function.parameters, closure));
    line(emitter, "{");
    emitter->indent++;
    if (context != NULL)
    {
        line(emitter, "%s const* const cx_captured = cx_context;", context);
    }
    else if (closure)
    {
        line(emitter, "(void)cx_context;");
    }
    mark_unused(emitter, &node->as.function.parameters);
    emit_block_body(emitter, node->as.function.body, NULL);
    finish_function(emitter, node->as.function.body, type);
    emitter->indent--;
    line(emitter, "}");
    Text written = emitter->out;
    free((void*)emitter->labels);
    emitter->out = saved.out;
    emitter->prelude = saved.prelude;
    emitter->indent = saved.indent;
    emitter->labels = saved.labels;
    emitter->label_count = saved.label_count;
    emitter->label_capacity = saved.label_capacity;
    emitter->loops = saved.loops;
    emitter->scopes = saved.scopes;
    emitter->fails = saved.fails;
    emitter->result = saved.result;
    emitter->in_main = saved.in_main;
    emitter->lambda = saved.lambda;
    emitter->literal_depth = saved.literal_depth;
    emitter->in_static = saved.in_static;
    text_printf(&emitter->lifted, "%s\n", written.data);
    text_free(&written);
    if (!closure)
    {
        return emitted(name, LEVEL_POSTFIX);
    }
    if (context == NULL)
    {
        return emitted(compound(emitter, c_type(emitter, type), format(emitter, "{.run = %s, .context = NULL}", name)), LEVEL_POSTFIX);
    }
    Text fields = {0};
    for (size_t index = 0; index < count; index++)
    {
        Symbol const* const symbol = node->as.function.captures[index];
        char const* const field = c_name(emitter, symbol->name);
        // What the lambda being written captures, it passes on as it has it
        char const* const address = is_capture(emitter->lambda, symbol) ? format(emitter, "cx_captured->%s", field) : format(emitter, "&%s", field);
        text_printf(&fields, "%s.%s = %s", index == 0 ? "" : ", ", field, address);
    }
    char const* const body = format(emitter, "{.run = %s, .context = &(%s){%s}}", name, context, fields.data);
    text_free(&fields);
    return emitted(compound(emitter, c_type(emitter, type), body), LEVEL_POSTFIX);
}

static void emit_statement(Emitter* const emitter, Node const* const node)
{
    switch (node->kind)
    {
        case NODE_VARIABLE:
            emit_variable(emitter, node);
            return;
        case NODE_ASSIGNMENT:
        {
            Text prelude = {0};
            emitter->prelude = &prelude;
            char const* const text = assignment_text(emitter, node);
            flush_prelude(emitter, &prelude);
            line(emitter, "%s;", text);
            return;
        }
        case NODE_EXPRESSION_STATEMENT:
        {
            Text prelude = {0};
            emitter->prelude = &prelude;
            Emitted const value = emit_value(emitter, node->as.expression_statement.expression);
            flush_prelude(emitter, &prelude);
            // A value whose work is done already (a try's result, in its temporary) isn't a statement of its own
            if (value.text != NULL && !is_identifier(value.text))
            {
                line(emitter, "%s;", value.text);
            }
            return;
        }
        case NODE_BLOCK:
            emit_block(emitter, node);
            return;
        case NODE_IF:
            emit_if(emitter, node, false);
            return;
        case NODE_WHILE:
            emit_while(emitter, node);
            return;
        case NODE_FOR:
            emit_for(emitter, node);
            return;
        case NODE_LOOP:
        {
            EmitLoop loop = {0};
            line(emitter, "while (true)");
            enter_loop(emitter, &loop, node->as.loop_statement.label, false);
            line(emitter, "{");
            emitter->indent++;
            emit_block_body(emitter, node->as.loop_statement.body, NULL);
            continue_point(emitter, &loop);
            emitter->indent--;
            line(emitter, "}");
            leave_loop(emitter);
            return;
        }
        case NODE_BREAK:
        case NODE_CONTINUE:
            emit_jump(emitter, node);
            return;
        case NODE_RETURN:
            emit_return(emitter, node);
            return;
        case NODE_DEFER:
            add_defer(emitter, (EmitDefer){.body = node->as.defer_statement.body, .text = NULL, .on_error = node->as.defer_statement.on_error});
            return;
        case NODE_MATCH:
            emit_match(emitter, node, NULL);
            return;
        case NODE_UNSAFE:
            emit_block(emitter, node->as.unsafe_block.body);
            return;
        default: report_fatal("internal error: the emitter can't emit this statement");
    }
}

// Declarations

// A parameter the body never reads, as C asks: (void)name;
static void mark_unused(Emitter* const emitter, Nodes const* const parameters)
{
    for (size_t index = 0; index < parameters->length; index++)
    {
        Node const* const parameter = parameters->items[index];
        if (parameter->symbol != NULL && !parameter->symbol->is_used && parameter->as.parameter.name != NULL)
        {
            line(emitter, "(void)%s;", c_name(emitter, parameter->as.parameter.name));
        }
    }
}

static bool is_main(Node const* const node)
{
    return is_named(node->as.function.name, "main");
}

static bool has_return(Node const* const node)
{
    switch (node->kind)
    {
        case NODE_RETURN: return true;
        case NODE_BLOCK:
            for (size_t index = 0; index < node->as.block.statements.length; index++)
            {
                if (has_return(node->as.block.statements.items[index]))
                {
                    return true;
                }
            }
            return false;
        case NODE_IF: return has_return(node->as.if_statement.then) || (node->as.if_statement.otherwise != NULL && has_return(node->as.if_statement.otherwise));
        case NODE_MATCH:
            for (size_t index = 0; index < node->as.match.arms.length; index++)
            {
                if (has_return(node->as.match.arms.items[index]->as.arm.body))
                {
                    return true;
                }
            }
            return false;
        case NODE_UNSAFE: return has_return(node->as.unsafe_block.body);
        case NODE_WHILE: return has_return(node->as.while_statement.body);
        case NODE_FOR: return has_return(node->as.for_statement.body);
        case NODE_LOOP: return has_return(node->as.loop_statement.body);
        default: return false;
    }
}

static char const* signature(Emitter* const emitter, Node const* const node)
{
    Type const* const type = node->symbol->type;
    if (is_main(node))
    {
        return type->parameter_count == 0 ? "int main(void)" : "int main(int const cx_count, char** const cx_arguments)";
    }
    char const* const prefix = node->as.function.is_export || is_shared(node->symbol) ? "" : "static ";
    return function_head(emitter, prefix, type, global_name(emitter, node->symbol), &node->as.function.parameters, false);
}

// A function's C head: one that fails returns its error, and its result through a pointer; a closure's takes its
// context first
static char const* function_head(Emitter* const emitter, char const* const prefix, Type const* const type, char const* const name, Nodes const* const parameters, bool const context)
{
    Text text = {0};
    Type const* const returned = type->fails != NULL ? type->fails : type->result;
    bool const out = type->fails != NULL && type->result->kind != TYPE_VOID;
    char const* const never = type->result->kind == TYPE_NEVER ? "_Noreturn " : "";
    text_printf(&text, "%s%s%s %s(", prefix, never, c_type(emitter, returned), name);
    if (context)
    {
        text_put(&text, parameters->length == 0 && !out ? "void const* const cx_context" : "void const* const cx_context, ");
    }
    if (parameters->length == 0 && !out && !context)
    {
        text_put(&text, "void");
    }
    for (size_t index = 0; index < parameters->length; index++)
    {
        Node const* const parameter = parameters->items[index];
        char const* const parameter_name = c_name(emitter, parameter->as.parameter.name);
        text_printf(&text, "%s%s", index == 0 ? "" : ", ", c_declaration(emitter, type->parameters[index], !parameter->as.parameter.is_mutable && !owns_inside(type->parameters[index]), parameter_name));
    }
    if (out)
    {
        text_printf(&text, "%s%s* const cx_result", parameters->length == 0 ? "" : ", ", c_type(emitter, type->result));
    }
    text_put(&text, ")");
    char const* const result = format(emitter, "%s", text.data);
    text_free(&text);
    return result;
}

// After a body: the way out C needs where Cx's falls off the end
static void finish_function(Emitter* const emitter, Node const* const body, Type const* const type)
{
    Nodes const* const statements = &body->as.block.statements;
    bool const ends_in_return = statements->length > 0 && statements->items[statements->length - 1]->kind == NODE_RETURN;
    if (emitter->in_main && type->result->kind == TYPE_VOID && !ends_in_return)
    {
        line(emitter, "return 0;");
    }
    else if (type->fails != NULL && type->result->kind == TYPE_VOID && !ends_in_return)
    {
        line(emitter, "return cx_success;");
    }
    else if (type->result->kind != TYPE_VOID && type->result->kind != TYPE_NEVER && !has_return(body))
    {
        line(emitter, "cx_unreachable(); // it loops forever: gcc wants a return or this");
    }
}

static void emit_function(Emitter* const emitter, Node const* const node)
{
    emitter->temporaries = 0;
    emitter->label_count = 0;
    emitter->in_main = is_main(node);
    emitter->function_name = emitter->in_main ? "main" : global_name(emitter, node->symbol);
    emitter->lambda_count = 0;
    emitter->fails = node->symbol->type->fails;
    emitter->result = node->symbol->type->result;
    line(emitter, "%s", signature(emitter, node));
    line(emitter, "{");
    emitter->indent++;
    Type const* const type = node->symbol->type;
    if (emitter->in_main && type->parameter_count == 1)
    {
        // main(arguments: [*][*]u8): C's arguments as slices
        Type const* const text_type = slice_type(TOKEN_STAR, builtin.u8);
        char const* const item = c_type(emitter, text_type);
        char const* const name = c_name(emitter, node->as.function.parameters.items[0]->as.parameter.name);
        line(emitter, "%s* const cx_items = malloc(sizeof(%s) * (size_t)cx_count + 1);", item, item);
        line(emitter, "if (cx_items == NULL)");
        line(emitter, "{");
        line(emitter, "    cx_fail(CX_FILE, \"out of memory\");");
        line(emitter, "}");
        line(emitter, "for (int cx_index = 0; cx_index < cx_count; cx_index++)");
        line(emitter, "{");
        line(emitter, "    char const* const cx_argument = cx_arguments[cx_index];");
        line(emitter, "    cx_items[cx_index] = (%s){.items = (uint8_t const*)cx_argument, .length = strlen(cx_argument)};", item);
        line(emitter, "}");
        line(emitter, "%s = {.items = cx_items, .length = (size_t)cx_count};", c_declaration(emitter, type->parameters[0], true, name));
    }
    mark_unused(emitter, &node->as.function.parameters);
    emit_block_body(emitter, node->as.function.body, NULL);
    finish_function(emitter, node->as.function.body, type);
    emitter->indent--;
    line(emitter, "}");
    emitter->in_main = false;
    emitter->fails = NULL;
    emitter->result = NULL;
}

// The generated types, in the order C needs: slices only need their items declared; arrays and structs need
// what they hold by value defined first
static void define(Emitter* const emitter, Type const* const type, Text* const definitions)
{
    if (type->kind != TYPE_ARRAY && type->kind != TYPE_ENUM && !(type->kind == TYPE_STRUCT && !type->is_extern))
    {
        return;
    }
    TypeEntry* entry = find_entry(emitter, type);
    if (entry == NULL)
    {
        entry_name(emitter, type);
        entry = find_entry(emitter, type);
    }
    if (entry->defined)
    {
        return;
    }
    entry->defined = true;
    char const* const name = entry->name;
    if (type->kind == TYPE_ARRAY)
    {
        define(emitter, type->target, definitions);
        text_printf(definitions, "struct %s\n{\n    %s items[%llu];\n};\n\n", name, c_type(emitter, type->target), (unsigned long long)type->length);
        return;
    }
    if (type->kind == TYPE_ENUM)
    {
        // Its kind (an enum written with the plain ones), and a struct with the data of each case in a union
        if (!has_data(type))
        {
            return;
        }
        for (size_t index = 0; index < type->field_count; index++)
        {
            if (type->fields[index].type != NULL)
            {
                define(emitter, type->fields[index].type, definitions);
            }
        }
        text_printf(definitions, "struct %s\n{\n    %sKind kind;\n    union\n    {\n", name, name);
        for (size_t index = 0; index < type->field_count; index++)
        {
            TypeField const* const field = &type->fields[index];
            if (field->type != NULL)
            {
                text_printf(definitions, "        %s;\n", c_declaration(emitter, field->type, false, c_name(emitter, field->name)));
            }
        }
        text_put(definitions, "    };\n};\n\n");
        return;
    }
    for (size_t index = 0; index < type->field_count; index++)
    {
        define(emitter, type->fields[index].type, definitions);
    }
    text_printf(definitions, "struct %s\n{\n", name);
    for (size_t index = 0; index < type->field_count; index++)
    {
        char const* const field = c_name(emitter, type->fields[index].name);
        text_printf(definitions, "    %s;\n", c_declaration(emitter, type->fields[index].type, false, field));
    }
    text_put(definitions, "};\n\n");
}

static void slice_helpers(Emitter* const emitter, Type const* const type, char const* const name, Text* const helpers)
{
    char const* const pointer = c_type(emitter, pointer_type(type->mark, type->target));
    text_printf(helpers, "static inline %s %s_at(%s const slice, size_t const index, char const* const where)\n{\n", pointer, name, name);
    text_put(helpers, "    return &slice.items[cx_check_index(index, slice.length, where)];\n}\n\n");
    text_printf(helpers, "static inline %s %s_of(%s const items, size_t const length, size_t const start, size_t const end, char const* const where)\n{\n", name, name, pointer);
    text_printf(helpers, "    cx_check_slice(start, end, length, where);\n    return (%s){.items = items + start, .length = end - start};\n}\n\n", name);
}

// Whether the program has errors: a set, or a function that fails
static bool emits_errors(Node const* const* const files, size_t const file_count)
{
    for (size_t file = 0; file < file_count; file++)
    {
        Nodes const* const declarations = &files[file]->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const declaration = declarations->items[index];
            bool const set = declaration->kind == NODE_TYPE_DECLARATION && declaration->symbol->type->kind == TYPE_ERROR;
            bool const fails = declaration->kind == NODE_FUNCTION && declaration->symbol->type->fails != NULL;
            if (set || fails)
            {
                return true;
            }
        }
    }
    return false;
}

// Whether main fails: then it needs the errors' names
static bool main_fails(Node const* const file)
{
    Nodes const* const declarations = &file->as.file.declarations;
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_FUNCTION && is_main(declaration) && declaration->symbol->type->fails != NULL)
        {
            return true;
        }
    }
    return false;
}

// What an error out of main is called, and the report (in the root's C)
static void emit_report(Emitter* const emitter, Text* const result)
{
    text_put(result, "\nstatic char const* const cx_error_names[] = {\"\"");
    for (size_t index = 0; index < emitter->error_count; index++)
    {
        text_printf(result, ", \"%.*s\"", (int)emitter->errors[index]->length, emitter->errors[index]->text);
    }
    text_put(result, "};\n\n// An error out of main: its name, and the program fails\nstatic int cx_report(cx_error const error)\n{\n");
    text_put(result, "    fflush(stdout);\n    fprintf(stderr, \"error: %s\\n\", cx_error_names[error]);\n    return 1;\n}\n");
}

// One enum for every error (0 is success), each set a name for it; and, with report, what an error out of main
// is called
static void emit_errors(Emitter* const emitter, Node const* const* const files, size_t const file_count, bool const report, Text* const result)
{
    text_put(result, "enum cx_error\n{\n    cx_success,\n");
    for (size_t index = 0; index < emitter->error_count; index++)
    {
        text_printf(result, "    %s,\n", error_constant(emitter, emitter->errors[index]));
    }
    text_put(result, "};\ntypedef enum cx_error cx_error;\n");
    for (size_t file = 0; file < file_count; file++)
    {
        Nodes const* const declarations = &files[file]->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const declaration = declarations->items[index];
            if (declaration->kind == NODE_TYPE_DECLARATION && declaration->symbol->type->kind == TYPE_ERROR)
            {
                text_printf(result, "typedef cx_error %s;\n", c_type(emitter, declaration->symbol->type));
            }
        }
    }
    if (report && main_fails(files[0]))
    {
        emit_report(emitter, result);
    }
    text_put(result, "\n");
}

// enum Color { Color_red, Color_green = 4 }; and an enum with data's kind, enum TokenKind { Token_number, ... }
static void emit_enum(Emitter* const emitter, Node const* const declaration, Text* const result)
{
    Type const* const type = declaration->symbol->type;
    Nodes const* const cases = &declaration->as.type_declaration.type->as.enum_type.cases;
    char const* const name = c_type(emitter, type);
    char const* const enum_name = has_data(type) ? format(emitter, "%sKind", name) : name;
    text_printf(result, "enum %s\n{\n", enum_name);
    for (size_t index = 0; index < type->field_count; index++)
    {
        char const* const constant = case_constant(emitter, type, type->fields[index].name);
        if (cases->items[index]->as.enum_case.value != NULL)
        {
            text_printf(result, "    %s = %lld,\n", constant, (long long)type->fields[index].value);
        }
        else
        {
            text_printf(result, "    %s,\n", constant);
        }
    }
    text_printf(result, "};\ntypedef enum %s %s;\n\n", enum_name, enum_name);
}

// The C of the files: opening (for a single file: what it's generated from and cx.h), the extern blocks'
// headers, the errors, the enums and the generated types in the order C needs, then prototypes, globals, the
// lambdas and the functions (empty for cx.h's types). report: main's errors' names go here.
static char const* assemble(Emitter* const emitter, Node const* const* const files, size_t const file_count, char const* const opening, bool const report, Text const* const prototypes, Text const* const globals, Text const* const lifted, Text const* const out)
{
    Text definitions = {0};
    Text helpers = {0};
    Text functions = {0};
    Text slices = {0};
    // Each pass may name more types (a field's slice, a slice's items): until none is new
    size_t done = 0;
    size_t conversions_done = 0;
    while (done < emitter->entry_count || conversions_done < emitter->conversion_count)
    {
        for (; done < emitter->entry_count; done++)
        {
            Type const* const type = emitter->entries[done].type;
            char const* const name = emitter->entries[done].name;
            if (type->kind == TYPE_SLICE)
            {
                char const* const pointer = c_type(emitter, pointer_type(type->mark, type->target));
                text_printf(&slices, "struct %s\n{\n    %s items;\n    size_t length;\n};\n\n", name, pointer);
                slice_helpers(emitter, type, name, &helpers);
            }
            else if (type->kind == TYPE_FUNCTION)
            {
                // A function that fails returns its error, its result through a pointer; a closure's takes its context
                Text parameters = {0};
                if (type->is_closure)
                {
                    text_put(&parameters, "void const*");
                }
                for (size_t index = 0; index < type->parameter_count; index++)
                {
                    text_printf(&parameters, "%s%s", index == 0 && !type->is_closure ? "" : ", ", c_type(emitter, type->parameters[index]));
                }
                if (type->fails != NULL && type->result->kind != TYPE_VOID)
                {
                    text_printf(&parameters, "%s%s*", parameters.length == 0 ? "" : ", ", c_type(emitter, type->result));
                }
                char const* const returned = c_type(emitter, type->fails != NULL ? type->fails : type->result);
                char const* const list = parameters.length == 0 ? "void" : parameters.data;
                if (type->is_closure)
                {
                    text_printf(&functions, "struct %s\n{\n    %s (*run)(%s);\n    void const* context;\n};\n\n", name, returned, list);
                }
                else
                {
                    text_printf(&functions, "typedef %s (*%s)(%s);\n", returned, name, list);
                }
                text_free(&parameters);
            }
            else
            {
                define(emitter, type, &definitions);
            }
        }
        for (; conversions_done < emitter->conversion_count; conversions_done++)
        {
            Conversion const* const conversion = &emitter->conversions[conversions_done];
            char const* const to = c_type(emitter, conversion->to);
            char const* const from = c_type(emitter, conversion->from);
            char const* const pointer = c_type(emitter, pointer_type(conversion->to->mark, conversion->to->target));
            text_printf(&helpers, "static inline %s %s(%s const slice)\n{\n    return (%s){.items = (%s)slice.items, .length = slice.length};\n}\n\n", to, conversion->name, from, to, pointer);
        }
    }
    if (emitter->release_prototypes.length > 0)
    {
        text_put(&helpers, emitter->release_prototypes.data);
        text_put(&helpers, "\n");
        text_put(&helpers, emitter->release_bodies.data);
    }
    Text result = {0};
    text_put(&result, opening);
    for (size_t file = 0; file < file_count; file++)
    {
        Nodes const* const declarations = &files[file]->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const declaration = declarations->items[index];
            if (declaration->kind == NODE_EXTERN)
            {
                Token const* const header = declaration->as.extern_block.header;
                text_printf(&result, "#include \"%.*s\"\n", (int)header->string.length, emitter->strings + header->string.offset);
            }
        }
    }
    text_put(&result, "\n");
    if (emitter->error_count > 1 || emits_errors(files, file_count))
    {
        emit_errors(emitter, files, file_count, report, &result);
    }
    // Enums first: C can't declare them ahead
    for (size_t file = 0; file < file_count; file++)
    {
        Nodes const* const declarations = &files[file]->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const declaration = declarations->items[index];
            if (declaration->kind == NODE_TYPE_DECLARATION && declaration->symbol->type->kind == TYPE_ENUM && declaration->as.type_declaration.type->kind == NODE_ENUM_TYPE)
            {
                emit_enum(emitter, declaration, &result);
            }
        }
    }
    bool any_forward = false;
    for (size_t index = 0; index < emitter->entry_count; index++)
    {
        Type const* const type = emitter->entries[index].type;
        bool const is_struct = type->kind == TYPE_SLICE || type->kind == TYPE_ARRAY || type->kind == TYPE_STRUCT || (type->kind == TYPE_ENUM && has_data(type)) || (type->kind == TYPE_FUNCTION && type->is_closure);
        if (is_struct)
        {
            text_printf(&result, "typedef struct %s %s;\n", emitter->entries[index].name, emitter->entries[index].name);
            any_forward = true;
        }
    }
    Text const* const parts[] = {&functions, &slices, &definitions, &helpers, prototypes, globals, lifted};
    bool previous = any_forward;
    for (size_t index = 0; index < sizeof parts / sizeof parts[0]; index++)
    {
        if (parts[index]->length == 0)
        {
            continue;
        }
        if (previous)
        {
            text_put(&result, "\n");
        }
        text_put(&result, parts[index]->data);
        // Parts that end in a blank line already have one
        previous = parts[index]->data[parts[index]->length - 2] != '\n';
    }
    if (previous && out->length > 0)
    {
        text_put(&result, "\n");
    }
    text_put(&result, out->data == NULL ? "" : out->data);
    text_free(&definitions);
    text_free(&helpers);
    text_free(&functions);
    text_free(&slices);
    return result.data;
}

// Before any function: the program's names (generated ones keep clear of them), its errors (out_of_memory
// first, then each set's, in the program's order) and its structs and enums (each after what it holds)
static void begin(Emitter* const emitter, Node const* const* const files, size_t const file_count)
{
    for (size_t file = 0; file < file_count; file++)
    {
        Nodes const* const declarations = &files[file]->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const declaration = declarations->items[index];
            if (declaration->kind == NODE_TYPE_DECLARATION)
            {
                take(emitter, declared_name(emitter, declaration->symbol->type == NULL ? builtin.void_type : declaration->symbol->type, declaration->as.type_declaration.name));
            }
            if (declaration->kind == NODE_FUNCTION)
            {
                take(emitter, global_name(emitter, declaration->symbol));
            }
            if (declaration->kind == NODE_VARIABLE && is_macro_constant(declaration->symbol))
            {
                char const* const macro = macro_name(emitter, declaration->symbol);
                grow((void**)&emitter->macros, &emitter->macro_capacity, emitter->macro_count, sizeof(char const*));
                emitter->macros[emitter->macro_count] = macro;
                emitter->macro_count++;
                take(emitter, macro);
            }
        }
    }
    note_errors(emitter, builtin.out_of_memory);
    for (size_t file = 0; file < file_count; file++)
    {
        Nodes const* const declarations = &files[file]->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const declaration = declarations->items[index];
            if (declaration->kind == NODE_TYPE_DECLARATION && declaration->symbol->type->kind == TYPE_ERROR)
            {
                note_errors(emitter, declaration->symbol->type);
            }
            if (declaration->kind == NODE_FUNCTION)
            {
                note_errors(emitter, declaration->symbol->type->fails);
            }
        }
    }
    for (size_t file = 0; file < file_count; file++)
    {
        Nodes const* const declarations = &files[file]->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const declaration = declarations->items[index];
            TypeKind const declared = declaration->kind == NODE_TYPE_DECLARATION ? declaration->symbol->type->kind : TYPE_VOID;
            bool const written = declaration->kind == NODE_TYPE_DECLARATION && declaration->as.type_declaration.type != NULL && (declaration->as.type_declaration.type->kind == NODE_STRUCT_TYPE || declaration->as.type_declaration.type->kind == NODE_ENUM_TYPE);
            if ((declared == TYPE_STRUCT || declared == TYPE_ENUM) && written) // an alias names one declared elsewhere
            {
                Type const* const type = declaration->symbol->type;
                grow((void**)&emitter->entries, &emitter->entry_capacity, emitter->entry_count, sizeof(TypeEntry));
                emitter->entries[emitter->entry_count] = (TypeEntry){.type = type, .name = declared_name(emitter, type, declaration->as.type_declaration.name), .defined = false};
                emitter->entry_count++;
            }
        }
    }
}

// A module's prototypes and globals: the shared ones (pub, outside the root) go to its header as well, with
// extern; its functions go to emitter->out
static void emit_module(Emitter* const emitter, Node const* const file, Text* const prototypes, Text* const globals, Text* const header)
{
    Nodes const* const declarations = &file->as.file.declarations;
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_FUNCTION && !is_main(declaration))
        {
            text_printf(is_shared(declaration->symbol) ? header : prototypes, "%s;\n", signature(emitter, declaration));
        }
        if (declaration->kind == NODE_VARIABLE && is_macro_constant(declaration->symbol))
        {
            Symbol const* const symbol = declaration->symbol;
            text_printf(is_shared(symbol) ? header : globals, "#define %s %s\n", macro_name(emitter, symbol), macro_value(emitter, symbol));
        }
        bool const stored = declaration->kind == NODE_VARIABLE && declaration->symbol->kind == SYMBOL_VARIABLE;
        if (stored && (!declaration->symbol->constant.is_known || declaration->symbol->is_addressed))
        {
            Symbol const* const symbol = declaration->symbol;
            Text prelude = {0};
            emitter->prelude = &prelude;
            emitter->in_static = true;
            Emitted value = emit_value(emitter, declaration->as.variable.value);
            emitter->in_static = false;
            text_free(&prelude);
            if (is_macro_constant(symbol))
            {
                value = emitted(macro_name(emitter, symbol), LEVEL_POSTFIX); // a constant with storage: &limit
            }
            char const* const name = global_name(emitter, symbol);
            char const* const declared = c_declaration(emitter, symbol->type, !symbol->is_mutable, name);
            if (is_shared(symbol))
            {
                text_printf(header, "extern %s;\n", declared);
                text_printf(globals, "%s = %s;\n", declared, value.text);
            }
            else
            {
                text_printf(globals, "static %s = %s;\n", declared, value.text);
            }
        }
    }
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_FUNCTION)
        {
            if (emitter->out.length > 0)
            {
                text_put(&emitter->out, "\n");
            }
            emit_function(emitter, declaration);
        }
    }
}

static void finish(Emitter* const emitter)
{
    text_free(&emitter->out);
    text_free(&emitter->lifted);
    free(emitter->entries);
    free(emitter->macros);
    free(emitter->conversions);
    free((void*)emitter->taken);
    free((void*)emitter->labels);
    free((void*)emitter->errors);
    free(emitter->adapters);
    free((void*)emitter->releases);
    text_free(&emitter->release_prototypes);
    text_free(&emitter->release_bodies);
}

static char* copied(char const* const text)
{
    char* const result = allocate(strlen(text) + 1);
    strcpy(result, text);
    return result;
}

// A module's declarations as C sees them: its generic ones left out, the copies the checker made of them added
static Node const* with_copies(Arena* const arena, Node const* const file, Nodes const* const instances)
{
    Node* const combined = arena_allocate(arena, sizeof(Node));
    *combined = *file;
    combined->as.file.declarations = (Nodes){0};
    Nodes const* const declarations = &file->as.file.declarations;
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node* const declaration = declarations->items[index];
        bool const generic = (declaration->kind == NODE_TYPE_DECLARATION && declaration->as.type_declaration.generic_count > 0) || (declaration->kind == NODE_FUNCTION && declaration->as.function.generic_count > 0);
        if (!generic)
        {
            nodes_push(arena, &combined->as.file.declarations, declaration);
        }
    }
    for (size_t index = 0; instances != NULL && index < instances->length; index++)
    {
        Node* const copy = instances->items[index];
        bool const alias = copy->kind == NODE_TYPE_DECLARATION && copy->symbol->type != NULL && copy->symbol->type->origin == NULL;
        if (!alias)
        {
            nodes_push(arena, &combined->as.file.declarations, copy); // an alias's copy is only the type it names
        }
    }
    return combined;
}

char* emit(Node const* const given, Nodes const* const instances, char const* const source_path, char const* const strings, Arena* const arena)
{
    Emitter emitter = {.arena = arena, .strings = strings};
    Node const* const file = with_copies(arena, given, instances);
    begin(&emitter, &file, 1);
    Text prototypes = {0};
    Text globals = {0};
    emit_module(&emitter, file, &prototypes, &globals, &prototypes);
    char const* const opening = format(&emitter, "// Generated by cx from %s: edit that file, not this one.\n#define CX_FILE %s\n#include \"cx.h\"\n", source_path, string_literal(&emitter, source_path, strlen(source_path)));
    char const* const assembled = assemble(&emitter, &file, 1, opening, true, &prototypes, &globals, &emitter.lifted, &emitter.out);
    char* const result = copied(assembled);
    free((void*)assembled);
    text_free(&prototypes);
    text_free(&globals);
    finish(&emitter);
    return result;
}

// ../ for each folder a module is in, so its includes find files from the output's folder
static char const* up(Emitter* const emitter, Module const* const module)
{
    char const* text = "";
    for (char const* at = module->relative; *at != '\0'; at++)
    {
        text = *at == '/' ? format(emitter, "%s../", text) : text;
    }
    return text;
}

static void add_output(Outputs* const outputs, char const* const path, char* const text)
{
    outputs->files = reallocate(outputs->files, (outputs->count + 1) * sizeof(Output));
    outputs->files[outputs->count] = (Output){.path = copied(path), .text = text};
    outputs->count++;
}

// What sits between a module's parts: a blank line
static void put_part(Text* const result, Text const* const part)
{
    if (part->length > 0)
    {
        text_put(result, "\n");
        text_put(result, part->data);
    }
}

Outputs emit_program(Program const* const program, Arena* const arena)
{
    Emitter emitter = {.arena = arena, .strings = program->strings};
    Node const** const files = allocate(program->count * sizeof(Node const*));
    for (size_t index = 0; index < program->count; index++)
    {
        files[index] = with_copies(arena, program->modules[index]->file, &program->modules[index]->instances);
    }
    begin(&emitter, files, program->count);
    Outputs outputs = {0};
    Text* const codes = allocate(program->count * sizeof(Text));
    for (size_t index = 0; index < program->count; index++)
    {
        Module const* const module = program->modules[index];
        Text prototypes = {0};
        Text globals = {0};
        Text header = {0};
        emit_module(&emitter, files[index], &prototypes, &globals, &header);
        // The .c: its file, cx.h, its own header and its uses'; the root has main's report
        char const* const path = string_literal(&emitter, module->path, strlen(module->path));
        Text code = {0};
        text_printf(&code, "// Generated by cx from %s: edit that file, not this one.\n", module->path);
        text_printf(&code, "%s#define CX_FILE %s\n#include \"%scx.h\"\n", module->is_root ? "" : "#define CX_MODULE\n", path, up(&emitter, module));
        if (!module->is_root)
        {
            text_printf(&code, "#include \"%s%s.h\"\n", up(&emitter, module), module->relative);
        }
        Nodes const* const declarations = &module->file->as.file.declarations;
        for (size_t declaration = 0; declaration < declarations->length; declaration++)
        {
            Node const* const use = declarations->items[declaration];
            if (use->kind == NODE_USE)
            {
                Module const* const used = program_find(program, use->as.use.path, use->as.use.path_length);
                text_printf(&code, "#include \"%s%s.h\"\n", up(&emitter, module), used->relative);
            }
            if (use->kind == NODE_EXTERN)
            {
                Token const* const included = use->as.extern_block.header;
                text_printf(&code, "#include \"%.*s\"\n", (int)included->string.length, emitter.strings + included->string.offset);
            }
        }
        Text report = {0};
        if (module->is_root && main_fails(module->file))
        {
            emit_report(&emitter, &report);
            report.length--; // its first blank line is put_part's
            memmove(report.data, report.data + 1, report.length + 1);
        }
        put_part(&code, &report);
        put_part(&code, &prototypes);
        put_part(&code, &globals);
        put_part(&code, &emitter.lifted);
        put_part(&code, &emitter.out);
        codes[index] = code;
        if (!module->is_root)
        {
            // The .h: what other modules see
            char* const guard = (char*)format(&emitter, "CX_%s_H", module_prefix(&emitter, module));
            for (char* at = guard; *at != '\0'; at++)
            {
                *at = (char)(*at >= 'a' && *at <= 'z' ? *at - 'a' + 'A' : *at);
            }
            Text text = {0};
            text_printf(&text, "// Generated by cx from %s: edit that file, not this one.\n#ifndef %s\n#define %s\n\n#include \"%scx.h\"\n", module->path, guard, guard, up(&emitter, module));
            put_part(&text, &header);
            text_printf(&text, "\n#endif\n");
            add_output(&outputs, format(&emitter, "%s.h", module->relative), text.data);
        }
        text_free(&report);
        text_free(&prototypes);
        text_free(&globals);
        text_free(&header);
        text_free(&emitter.lifted);
        text_free(&emitter.out);
        emitter.adapter_count = 0; // each module has its own (they're static)
    }
    // cx.h: the runtime, then every type of the program (they need every module's functions emitted first)
    Text empty = {0};
    char const* const opening = format(&emitter, "%s\n// The program's types, shared by its modules\n#ifndef CX_PROGRAM_H\n#define CX_PROGRAM_H\n\n", runtime_header);
    char const* const types = assemble(&emitter, files, program->count, opening, false, &empty, &empty, &empty, &empty);
    Text header = {0};
    text_put(&header, types);
    text_put(&header, "#endif\n");
    free((void*)types);
    add_output(&outputs, "cx.h", header.data);
    for (size_t index = 0; index < program->count; index++)
    {
        add_output(&outputs, format(&emitter, "%s.c", program->modules[index]->relative), codes[index].data);
    }
    free(codes);
    free(files);
    finish(&emitter);
    return outputs;
}

void outputs_free(Outputs* const outputs)
{
    for (size_t index = 0; index < outputs->count; index++)
    {
        free(outputs->files[index].path);
        free(outputs->files[index].text);
    }
    free(outputs->files);
}
