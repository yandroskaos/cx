// The emitter (see emitter.h). Each expression becomes a C expression; what C would evaluate in another order
// (two operands with calls in them) or more than once goes first into temporaries, in a prelude written before
// the statement. Checks C can't skip call the runtime's helpers with the Cx position; checks the checker settled
// (a constant index into an array, a constant divisor) leave plain C.
#include "emitter.h"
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
    bool in_static; // a global's initializer: braces, no compound literals
    size_t literal_depth; // inside a struct or array literal: zeros written in full, as gcc asks
};
typedef struct Emitter Emitter;

static Emitted emit_value(Emitter* const emitter, Node const* const node);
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
    return keep ? text : format(emitter, "%s_", text);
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

static char const* mark_prefix(TokenKind const mark)
{
    switch (mark)
    {
        case TOKEN_CARET: return "Mut_";
        case TOKEN_AT: return "Own_";
        default: return "Ref_";
    }
}

static char const* mangle(Emitter* const emitter, Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_POINTER:
            return format(emitter, "%s%s", mark_prefix(type->mark), mangle(emitter, type->target));
        case TYPE_NULLABLE: return format(emitter, "Opt_%s", mangle(emitter, type->target));
        case TYPE_SLICE:
            return format(emitter, "%s%s", type->mark == TOKEN_CARET ? "SliceMut_" : "Slice_", mangle(emitter, type->target));
        case TYPE_ARRAY: return format(emitter, "Array%llu_%s", (unsigned long long)type->length, mangle(emitter, type->target));
        case TYPE_FUNCTION:
        {
            char const* name = "Fn";
            for (size_t index = 0; index < type->parameter_count; index++)
            {
                name = format(emitter, "%s_%s", name, mangle(emitter, type->parameters[index]));
            }
            if (type->result->kind != TYPE_VOID)
            {
                name = format(emitter, "%s_to_%s", name, mangle(emitter, type->result));
            }
            return name;
        }
        default: return type->name;
    }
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
        case TYPE_STRUCT:
        case TYPE_OPAQUE:
        {
            TypeEntry const* const found = find_entry(emitter, type);
            return found != NULL ? found->name : type->name;
        }
        case TYPE_POINTER: return format(emitter, "%s%s", c_type(emitter, type->target), type->mark == TOKEN_STAR ? " const*" : "*");
        case TYPE_ERROR:
            return type->declaration == NULL ? "cx_error" : c_name(emitter, type->declaration->as.type_declaration.name);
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
    switch (node->kind)
    {
        case NODE_CALL:
        case NODE_NEW:
        case NODE_TRY:
        case NODE_CATCH: return true;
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
    if (precedence(operation) == 10 || precedence(operation) == 9)
    {
        return infix(emitter, operation, results[0], results[1]);
    }
    return arithmetic(emitter, operation, node->type, results[0], operands[1], results[1], node->position);
}

static Emitted emit_unary(Emitter* const emitter, Node const* const node)
{
    Node const* const operand = node->as.unary.operand;
    Emitted const value = emit_value(emitter, operand);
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
    text_printf(&text, "%s(", wrap(emitter, results[0], LEVEL_POSTFIX));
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
            __int128 const last = end == NULL ? (__int128)sequence->length : end->constant.integer;
            char const* const pointer = first == 0 ? items : format(emitter, "%s + %lld", items, (long long)first);
            char const* const body = format(emitter, "{.items = %s, .length = %lld}", pointer, (long long)(last - first));
            return emitted(compound(emitter, name, body), LEVEL_POSTFIX);
        }
    }
    else
    {
        if (start == NULL && end == NULL && base->type == node->type)
        {
            return slice;
        }
        if (!is_simple(base))
        {
            slice = hoist(emitter, base->type, slice);
        }
        items = format(emitter, "%s.items", wrap(emitter, slice, LEVEL_POSTFIX));
        length = format(emitter, "%s.length", wrap(emitter, slice, LEVEL_POSTFIX));
    }
    char const* const first = start == NULL ? "0" : results[1].text;
    char const* const last = end == NULL ? length : results[2].text;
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
    if (fields->length == 0)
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
    char const* const body = format(emitter, "%s", text.data);
    text_free(&text);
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
static Emitted emit_string(Emitter* const emitter, Node const* const node, Type const* const type)
{
    if (node->kind == NODE_NAME)
    {
        return emit_string(emitter, node->symbol->declaration->as.variable.value, type);
    }
    Token const* const token = node->as.leaf.token;
    char const* const literal = string_literal(emitter, emitter->strings + token->string.offset, token->string.length);
    if (type->kind != TYPE_SLICE)
    {
        return emitted(literal, LEVEL_POSTFIX);
    }
    char const* const body = format(emitter, "{.items = (uint8_t const*)%s, .length = %zu}", literal, token->string.length);
    return emitted(compound(emitter, c_type(emitter, type), body), LEVEL_POSTFIX);
}

static Emitted emit_try(Emitter* const emitter, Node const* const node);
static Emitted emit_catch(Emitter* const emitter, Node const* const node);
static Emitted emit_new_value(Emitter* const emitter, Node const* const node);
static Emitted emit_builtin(Emitter* const emitter, Node const* const node);
static bool is_builtin(Node const* const call, char const* const name);
static char const* error_constant(Emitter* const emitter, Token const* const name);

static Emitted emit_raw(Emitter* const emitter, Node const* const node)
{
    TypeKind const kind = node->type->kind;
    if (node->constant.is_known && (kind == TYPE_INTEGER || kind == TYPE_FLOAT || kind == TYPE_BOOL))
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
            return emitted(c_name(emitter, node->as.leaf.token), LEVEL_POSTFIX);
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
            return emit_call_with(emitter, node, NULL);
        case NODE_NEW: return emit_new_value(emitter, node);
        case NODE_TRY: return emit_try(emitter, node);
        case NODE_CATCH: return emit_catch(emitter, node);
        case NODE_INDEX: return emit_index(emitter, node);
        case NODE_SLICE: return emit_slice(emitter, node);
        case NODE_FIELD_ACCESS: return emit_field_access(emitter, node);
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
static Emitted emit_value(Emitter* const emitter, Node const* const node)
{
    Emitted const value = emit_raw(emitter, node);
    Type const* const from = node->converted_from;
    Type const* const to = node->type;
    if (from == NULL || is_untyped(from) || from->kind == TYPE_NULL || from->kind == TYPE_ERROR || from == to)
    {
        return value;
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
        Node const* const operands[2] = {first, arguments->items[1]};
        Emitted results[2] = {0};
        emit_operands(emitter, operands, 2, results);
        char const* const old = temporary(emitter, "old");
        prelude_line(emitter, format(emitter, "%s = %s;", c_declaration(emitter, first->type, true, old), results[0].text));
        char const* const count = once(emitter, arguments->items[1], results[1], "length");
        char const* const c_item = c_type(emitter, type->target);
        char const* const items = temporary(emitter, "items");
        prelude_line(emitter, format(emitter, "%s* const %s = %sresize(%s.items, %s.length, %s, %s%s);", c_item, items, prefix, old, old, count, item_size(emitter, type), suffix));
        result.failed = handled ? format(emitter, "%s == NULL", items) : NULL;
        result.value = slice_value(emitter, type, items, count, reassigned);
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
    Failing failing = emit_failing(emitter, node->as.catch_value.value, name == NULL);
    Text* const prelude = emitter->prelude;
    prelude_line(emitter, format(emitter, "if (%s)", failing.failed));
    prelude_line(emitter, "{");
    Text const saved = redirect(emitter);
    emitter->indent++;
    if (name != NULL)
    {
        Type const* const set = node->as.catch_value.value->failure;
        line(emitter, "%s = %s;", c_declaration(emitter, set, true, c_name(emitter, name)), failing.error);
        EmitScope scope = {0};
        push_scope(emitter, &scope);
        for (size_t index = 0; index < fallback->as.block.statements.length; index++)
        {
            emit_statement(emitter, fallback->as.block.statements.items[index]);
        }
        pop_scope(emitter);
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
    if (name == NULL && failing.success.length > 0)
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
static Emitted emit_builtin(Emitter* const emitter, Node const* const node)
{
    Nodes const* const arguments = &node->as.call.arguments;
    Node const* const first = arguments->items[0];
    if (is_builtin(node, "resize") || is_builtin(node, "copy"))
    {
        Failing failing = emit_allocating(emitter, node, false, false);
        finish_success(emitter, &failing);
        return failing_value(&failing);
    }
    if (is_builtin(node, "free"))
    {
        Emitted const value = emit_value(emitter, first);
        Type const* const type = first->type->kind == TYPE_NULLABLE ? first->type->target : first->type;
        if (type->kind == TYPE_SLICE)
        {
            return emitted(format(emitter, "cx_free(%s.items)", wrap(emitter, value, LEVEL_POSTFIX)), LEVEL_POSTFIX);
        }
        return emitted(format(emitter, "cx_free(%s)", value.text), LEVEL_POSTFIX);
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

// A block's statements, then its defers if its end is reached
static void emit_block_body(Emitter* const emitter, Node const* const block)
{
    EmitScope scope = {0};
    push_scope(emitter, &scope);
    Nodes const* const statements = &block->as.block.statements;
    for (size_t index = 0; index < statements->length; index++)
    {
        emit_statement(emitter, statements->items[index]);
    }
    if (statements->length == 0 || !is_jump(statements->items[statements->length - 1]))
    {
        EmitScope const* const outer = scope.outer;
        Text prelude = {0};
        emitter->prelude = &prelude;
        emit_defers(emitter, outer, false);
        text_free(&prelude);
    }
    pop_scope(emitter);
}

static void emit_block(Emitter* const emitter, Node const* const block)
{
    line(emitter, "{");
    emitter->indent++;
    emit_block_body(emitter, block);
    emitter->indent--;
    line(emitter, "}");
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
    if (symbol->kind == SYMBOL_CONSTANT)
    {
        return; // its uses have its value
    }
    Text prelude = {0};
    emitter->prelude = &prelude;
    Emitted const value = emit_initializer(emitter, node->as.variable.value);
    flush_prelude(emitter, &prelude);
    char const* const name = c_name(emitter, node->as.variable.name);
    line(emitter, "%s = %s;", c_declaration(emitter, symbol->type, !symbol->is_mutable, name), value.text);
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
        default: return TOKEN_END;
    }
}

// An assignment as one C expression (no ;), its temporaries in the prelude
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
    bool const through_pointer = has_effect(target_node) ? has_effect(value_node) || twice : twice && !is_simple(target_node);
    if (through_pointer)
    {
        char const* const name = temporary(emitter, "place");
        prelude_line(emitter, format(emitter, "%s = &%s;", c_declaration(emitter, pointer_type(TOKEN_CARET, type), true, name), wrap(emitter, target, LEVEL_UNARY)));
        target = emitted(format(emitter, "*%s", name), LEVEL_UNARY);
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

static void emit_if(Emitter* const emitter, Node const* const node, bool const is_else)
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
    emit_block(emitter, node->as.if_statement.then);
    Node const* const otherwise = node->as.if_statement.otherwise;
    if (otherwise != NULL && otherwise->kind == NODE_IF)
    {
        emit_if(emitter, otherwise, true);
    }
    else if (otherwise != NULL)
    {
        line(emitter, "else");
        emit_block(emitter, otherwise);
    }
    if (nested)
    {
        emitter->indent--;
        line(emitter, "}");
    }
}

// A step as one line, or null if it needs more (a prelude)
static char const* step_text(Emitter* const emitter, Node const* const step)
{
    Text prelude = {0};
    emitter->prelude = &prelude;
    char const* text = NULL;
    if (step->kind == NODE_ASSIGNMENT)
    {
        text = assignment_text(emitter, step);
    }
    else
    {
        text = emit_value(emitter, step->as.expression_statement.expression).text;
    }
    bool const simple = prelude.length == 0;
    text_free(&prelude);
    return simple ? text : NULL;
}

static void emit_while(Emitter* const emitter, Node const* const node)
{
    Node const* const step = node->as.while_statement.step;
    Text prelude = {0};
    emitter->prelude = &prelude;
    emitter->indent++;
    Emitted const condition = emit_value(emitter, node->as.while_statement.condition);
    emitter->indent--;
    size_t const saved_temporaries = emitter->temporaries;
    char const* const step_line = step == NULL ? NULL : step_text(emitter, step);
    emitter->temporaries = saved_temporaries;
    EmitLoop loop = {0};
    if (prelude.length == 0 && (step == NULL || step_line != NULL))
    {
        text_free(&prelude);
        if (step == NULL)
        {
            line(emitter, "while (%s)", condition.text);
        }
        else
        {
            line(emitter, "for (; %s; %s)", condition.text, step_line);
        }
        enter_loop(emitter, &loop, node->as.while_statement.label, false);
        line(emitter, "{");
        emitter->indent++;
        emit_block_body(emitter, node->as.while_statement.body);
        continue_point(emitter, &loop);
        emitter->indent--;
        line(emitter, "}");
        leave_loop(emitter);
        return;
    }
    // The condition needs statements before it, or the step does: the loop checks its condition inside
    line(emitter, "while (true)");
    line(emitter, "{");
    emitter->indent++;
    flush_prelude(emitter, &prelude);
    line(emitter, "if (!%s)", wrap(emitter, condition, LEVEL_UNARY));
    line(emitter, "{");
    line(emitter, "    break;");
    line(emitter, "}");
    enter_loop(emitter, &loop, node->as.while_statement.label, step != NULL);
    emit_block_body(emitter, node->as.while_statement.body);
    continue_point(emitter, &loop);
    if (step != NULL)
    {
        emit_statement(emitter, step);
    }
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
    emit_block_body(emitter, node->as.for_statement.body);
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
            if (value.text != NULL)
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
            emit_block_body(emitter, node->as.loop_statement.body);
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
        default: report_fatal("internal error: the emitter can't emit this statement");
    }
}

// Declarations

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
    Text text = {0};
    bool const exported = node->as.function.is_export;
    // A function that fails returns its error, and its result through a pointer
    Type const* const returned = type->fails != NULL ? type->fails : type->result;
    bool const out = type->fails != NULL && type->result->kind != TYPE_VOID;
    text_printf(&text, "%s%s %s(", exported ? "" : "static ", c_type(emitter, returned), c_name(emitter, node->as.function.name));
    Nodes const* const parameters = &node->as.function.parameters;
    if (parameters->length == 0 && !out)
    {
        text_put(&text, "void");
    }
    for (size_t index = 0; index < parameters->length; index++)
    {
        Node const* const parameter = parameters->items[index];
        char const* const name = c_name(emitter, parameter->as.parameter.name);
        text_printf(&text, "%s%s", index == 0 ? "" : ", ", c_declaration(emitter, type->parameters[index], !parameter->as.parameter.is_mutable, name));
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

static void emit_function(Emitter* const emitter, Node const* const node)
{
    emitter->temporaries = 0;
    emitter->label_count = 0;
    emitter->in_main = is_main(node);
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
    emit_block_body(emitter, node->as.function.body);
    Nodes const* const statements = &node->as.function.body->as.block.statements;
    bool const ends_in_return = statements->length > 0 && statements->items[statements->length - 1]->kind == NODE_RETURN;
    if (emitter->in_main && type->result->kind == TYPE_VOID && !ends_in_return)
    {
        line(emitter, "return 0;");
    }
    else if (type->fails != NULL && type->result->kind == TYPE_VOID && !ends_in_return)
    {
        line(emitter, "return cx_success;");
    }
    else if (type->result->kind != TYPE_VOID && !has_return(node->as.function.body))
    {
        line(emitter, "cx_unreachable(); // it loops forever: gcc wants a return or this");
    }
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
    if (type->kind != TYPE_ARRAY && !(type->kind == TYPE_STRUCT && !type->is_extern))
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
static bool emits_errors(Node const* const file)
{
    Nodes const* const declarations = &file->as.file.declarations;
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
    return false;
}

// One enum for every error (0 is success), each set a name for it; and for main, what an error is called
static void emit_errors(Emitter* const emitter, Node const* const file, Text* const result)
{
    text_put(result, "enum cx_error\n{\n    cx_success,\n");
    for (size_t index = 0; index < emitter->error_count; index++)
    {
        text_printf(result, "    %s,\n", error_constant(emitter, emitter->errors[index]));
    }
    text_put(result, "};\ntypedef enum cx_error cx_error;\n");
    Nodes const* const declarations = &file->as.file.declarations;
    bool main_fails = false;
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_TYPE_DECLARATION && declaration->symbol->type->kind == TYPE_ERROR)
        {
            text_printf(result, "typedef cx_error %s;\n", c_name(emitter, declaration->as.type_declaration.name));
        }
        if (declaration->kind == NODE_FUNCTION && is_main(declaration) && declaration->symbol->type->fails != NULL)
        {
            main_fails = true;
        }
    }
    if (main_fails)
    {
        text_put(result, "\nstatic char const* const cx_error_names[] = {\"\"");
        for (size_t index = 0; index < emitter->error_count; index++)
        {
            text_printf(result, ", \"%.*s\"", (int)emitter->errors[index]->length, emitter->errors[index]->text);
        }
        text_put(result, "};\n\n// An error out of main: its name, and the program fails\nstatic int cx_report(cx_error const error)\n{\n");
        text_put(result, "    fflush(stdout);\n    fprintf(stderr, \"error: %s\\n\", cx_error_names[error]);\n    return 1;\n}\n");
    }
    text_put(result, "\n");
}

static char const* assemble(Emitter* const emitter, Node const* const file, char const* const source_path, Text const* const prototypes, Text const* const globals)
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
                Text parameters = {0};
                for (size_t index = 0; index < type->parameter_count; index++)
                {
                    text_printf(&parameters, "%s%s", index == 0 ? "" : ", ", c_type(emitter, type->parameters[index]));
                }
                text_printf(&functions, "typedef %s (*%s)(%s);\n", c_type(emitter, type->result), name, type->parameter_count == 0 ? "void" : parameters.data);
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
    Text result = {0};
    text_printf(&result, "// Generated by cx from %s: edit that file, not this one.\n#define CX_FILE %s\n#include \"cx.h\"\n", source_path, string_literal(emitter, source_path, strlen(source_path)));
    Nodes const* const declarations = &file->as.file.declarations;
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_EXTERN)
        {
            Token const* const header = declaration->as.extern_block.header;
            text_printf(&result, "#include \"%.*s\"\n", (int)header->string.length, emitter->strings + header->string.offset);
        }
    }
    text_put(&result, "\n");
    if (emitter->error_count > 1 || emits_errors(file))
    {
        emit_errors(emitter, file, &result);
    }
    bool any_forward = false;
    for (size_t index = 0; index < emitter->entry_count; index++)
    {
        Type const* const type = emitter->entries[index].type;
        if (type->kind == TYPE_SLICE || type->kind == TYPE_ARRAY || type->kind == TYPE_STRUCT)
        {
            text_printf(&result, "typedef struct %s %s;\n", emitter->entries[index].name, emitter->entries[index].name);
            any_forward = true;
        }
    }
    Text const* const parts[] = {&functions, &slices, &definitions, &helpers, prototypes, globals};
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
    if (previous)
    {
        text_put(&result, "\n");
    }
    text_put(&result, emitter->out.data == NULL ? "" : emitter->out.data);
    text_free(&definitions);
    text_free(&helpers);
    text_free(&functions);
    text_free(&slices);
    return result.data;
}

char* emit(Node const* const file, char const* const source_path, char const* const strings, Arena* const arena)
{
    Emitter emitter = {.arena = arena, .strings = strings};
    Nodes const* const declarations = &file->as.file.declarations;
    // The program's names first: generated ones keep clear of them
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_TYPE_DECLARATION)
        {
            take(&emitter, c_name(&emitter, declaration->as.type_declaration.name));
        }
        if (declaration->kind == NODE_FUNCTION)
        {
            take(&emitter, c_name(&emitter, declaration->as.function.name));
        }
    }
    // The errors: out_of_memory first, then each set's, in the program's order
    note_errors(&emitter, builtin.out_of_memory);
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_TYPE_DECLARATION && declaration->symbol->type->kind == TYPE_ERROR)
        {
            note_errors(&emitter, declaration->symbol->type);
        }
        if (declaration->kind == NODE_FUNCTION)
        {
            note_errors(&emitter, declaration->symbol->type->fails);
        }
    }
    // The structs, in the program's order (each after what it holds)
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_TYPE_DECLARATION && declaration->symbol->type->kind == TYPE_STRUCT)
        {
            Type const* const type = declaration->symbol->type;
            grow((void**)&emitter.entries, &emitter.entry_capacity, emitter.entry_count, sizeof(TypeEntry));
            emitter.entries[emitter.entry_count] = (TypeEntry){.type = type, .name = c_name(&emitter, declaration->as.type_declaration.name), .defined = false};
            emitter.entry_count++;
        }
    }
    Text prototypes = {0};
    Text globals = {0};
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_FUNCTION && !is_main(declaration))
        {
            text_printf(&prototypes, "%s;\n", signature(&emitter, declaration));
        }
        if (declaration->kind == NODE_VARIABLE && declaration->symbol->kind == SYMBOL_VARIABLE)
        {
            Symbol const* const symbol = declaration->symbol;
            Text prelude = {0};
            emitter.prelude = &prelude;
            emitter.in_static = true;
            Emitted const value = emit_value(&emitter, declaration->as.variable.value);
            emitter.in_static = false;
            text_free(&prelude);
            char const* const name = c_name(&emitter, declaration->as.variable.name);
            text_printf(&globals, "static %s = %s;\n", c_declaration(&emitter, symbol->type, !symbol->is_mutable, name), value.text);
        }
    }
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node const* const declaration = declarations->items[index];
        if (declaration->kind == NODE_FUNCTION)
        {
            if (emitter.out.length > 0)
            {
                text_put(&emitter.out, "\n");
            }
            emit_function(&emitter, declaration);
        }
    }
    char const* const assembled = assemble(&emitter, file, source_path, &prototypes, &globals);
    char* const result = allocate(strlen(assembled) + 1);
    strcpy(result, assembled);
    free((void*)assembled);
    text_free(&prototypes);
    text_free(&globals);
    text_free(&emitter.out);
    free(emitter.entries);
    free(emitter.conversions);
    free((void*)emitter.taken);
    free((void*)emitter.labels);
    free((void*)emitter.errors);
    return result;
}
