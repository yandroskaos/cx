// The checker (see checker.h). Three passes over the file: collect every global name (so order doesn't matter),
// resolve types and signatures, then check globals' values and functions' bodies. Untyped literals keep their
// exact value (128 bits) until their use gives them a type, which they must fit.
#include "checker.h"
#include "report.h"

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

struct Loop;
typedef struct Loop Loop;

struct Loop
{
    Token const* label;
    Loop* outer;
};

struct Checker
{
    Arena* arena;
    char const* strings;
    Scope* globals;
    Scope* scope;
    Type const* result; // the result of the function being checked
    Loop* loops;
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

_Noreturn static void not_yet(Position const position, char const* const what, int const milestone)
{
    report_error(position, "%s: not until milestone %d", what, milestone);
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

// A new name in the current scope: no shadowing, so it mustn't be visible already
static Symbol* declare(Checker* const checker, SymbolKind const kind, Token const* const name, Node* const declaration)
{
    if (builtin_type(name->text, name->length) != NULL)
    {
        report_error(name->position, "%.*s is a built-in type's name", (int)name->length, name->text);
    }
    Symbol const* const existing = lookup(checker, name);
    if (existing != NULL)
    {
        report_error(name->position, "%.*s is already declared (line %zu): Cx has no shadowing", (int)name->length, name->text, existing->name->position.line);
    }
    Symbol* const symbol = arena_allocate(checker->arena, sizeof(Symbol));
    symbol->kind = kind;
    symbol->name = name;
    symbol->declaration = declaration;
    symbol->is_global = checker->scope == checker->globals;
    symbol->next = checker->scope->symbols;
    checker->scope->symbols = symbol;
    if (declaration != NULL)
    {
        declaration->symbol = symbol;
    }
    return symbol;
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
    Node const* const declaration = symbol->declaration;
    Nodes const* const fields = &declaration->as.type_declaration.type->as.struct_type.fields;
    Type* const writable = (Type*)type;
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
        writable->fields[index] = (TypeField){.name = field->as.field.name, .type = field_type};
        writable->field_count = index + 1;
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
    if (type->kind == TYPE_STRUCT)
    {
        complete_struct(checker, type);
    }
    if (type->kind == TYPE_ARRAY)
    {
        require_value_type(checker, type->target, position);
    }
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
    symbol->resolution = RESOLUTION_UNDER_WAY;
    Scope* const saved = checker->scope;
    checker->scope = checker->globals;
    symbol->type = resolve_type(checker, symbol->declaration->as.type_declaration.type);
    checker->scope = saved;
    symbol->resolution = RESOLUTION_DONE;
    return symbol->type;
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

static Type const* resolve_type(Checker* const checker, Node* const node)
{
    switch (node->kind)
    {
        case NODE_TYPE_NAME:
        {
            Token const* const name = node->as.type_name.name;
            Type const* const builtin_found = builtin_type(name->text, name->length);
            if (builtin_found != NULL)
            {
                return builtin_found;
            }
            Symbol* const symbol = lookup(checker, name);
            if (symbol == NULL)
            {
                report_error(node->position, "unknown type %.*s", (int)name->length, name->text);
            }
            if (symbol->kind != SYMBOL_TYPE)
            {
                report_error(node->position, "%.*s isn't a type", (int)name->length, name->text);
            }
            node->symbol = symbol;
            if (symbol->type == NULL)
            {
                return resolve_alias(checker, symbol);
            }
            return symbol->type;
        }
        case NODE_POINTER_TYPE:
        {
            if (node->as.pointer_type.mark == TOKEN_AT)
            {
                not_yet(node->position, "owners (@)", 2);
            }
            Type const* const target = resolve_type(checker, node->as.pointer_type.target);
            return pointer_type(node->as.pointer_type.mark, target);
        }
        case NODE_NULLABLE_TYPE:
        {
            Type const* const target = resolve_type(checker, node->as.nullable_type.target);
            if (target->kind != TYPE_POINTER && target->kind != TYPE_FUNCTION)
            {
                report_error(node->position, "? goes on a pointer or a function (a slice is never null: it's empty)");
            }
            return nullable_type(target);
        }
        case NODE_SLICE_TYPE:
        {
            if (node->as.slice_type.mark == TOKEN_AT)
            {
                not_yet(node->position, "owners ([@])", 2);
            }
            Type const* const item = resolve_type(checker, node->as.slice_type.item);
            require_value_type(checker, item, node->as.slice_type.item->position);
            return slice_type(node->as.slice_type.mark, item);
        }
        case NODE_ARRAY_TYPE:
        {
            uint64_t const length = constant_length(checker, node->as.array_type.length);
            Type const* const item = resolve_type(checker, node->as.array_type.item);
            require_value_type(checker, item, node->as.array_type.item->position);
            return array_type(length, item);
        }
        case NODE_STRUCT_TYPE:
            report_error(node->position, "a struct is declared on its own: type Name = struct { ... };");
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
            Type const* result = builtin.void_type;
            if (node->as.function_type.result != NULL)
            {
                result = resolve_type(checker, node->as.function_type.result);
                require_value_type(checker, result, node->as.function_type.result->position);
            }
            return function_type(types, parameters->length, result, false);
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

static bool mark_narrows(TokenKind const from, TokenKind const to)
{
    return from == to || (from == TOKEN_CARET && to == TOKEN_STAR);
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

// A typed value used where to is expected, with no as: the same type, a narrower mark (^ to *), a pointer to
// void at the top, or a pointer where a ? pointer is expected
static bool converts(Type const* const from, Type const* const to)
{
    if (from == to)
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
    return false;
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
    if (from == target)
    {
        return;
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
            break;
    }
    report_error(node->position, "expected %s, found %s", describe(target, wanted), describe(from, found));
}

static Type const* check_operand(Checker* const checker, Node* const node, Type const* const expected)
{
    check_expression(checker, node, expected);
    require_value(node);
    return node->type;
}

static void check_value(Checker* const checker, Node* const node, Type const* const target)
{
    check_operand(checker, node, target);
    convert(node, target);
}

// Places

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
            return (Place){.is_place = true, .is_writable = node->as.unary.operand->type->mark == TOKEN_CARET, .root = NULL, .why_read_only = "writing through a pointer needs a ^"};
        case NODE_FIELD_ACCESS:
        {
            Type const* const base = node->as.field_access.value->type;
            if (base->kind == TYPE_POINTER)
            {
                return (Place){.is_place = base->target->kind == TYPE_STRUCT, .is_writable = base->mark == TOKEN_CARET, .root = NULL, .why_read_only = "writing through a pointer needs a ^"};
            }
            if (base->kind == TYPE_STRUCT)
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
                return (Place){.is_place = true, .is_writable = base->mark == TOKEN_CARET, .root = NULL, .why_read_only = "writing an item needs a [^] slice"};
            }
            if (base->kind == TYPE_POINTER)
            {
                return (Place){.is_place = true, .is_writable = base->mark == TOKEN_CARET, .root = NULL, .why_read_only = "writing through a pointer needs a ^"};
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

static Type const* check_name(Checker* const checker, Node* const node);

static Type const* check_binary(Checker* const checker, Node* const node, Type const* const expected)
{
    TokenKind const operation = node->as.binary.operation;
    Node* const left = node->as.binary.left;
    Node* const right = node->as.binary.right;
    char first[TEXT_SIZE] = {0};
    char second[TEXT_SIZE] = {0};
    if (operation == TOKEN_AND || operation == TOKEN_OR)
    {
        check_value(checker, left, builtin.bool_type);
        check_value(checker, right, builtin.bool_type);
        node->type = builtin.bool_type;
        if (left->constant.is_known && right->constant.is_known)
        {
            bool const value = operation == TOKEN_AND ? left->constant.integer && right->constant.integer : left->constant.integer || right->constant.integer;
            node->constant = (Constant){.is_known = true, .integer = value};
        }
        return node->type;
    }
    Type const* const hint = expected != NULL && is_numeric(expected) && !is_comparison(operation) ? expected : NULL;
    Type const* left_type = check_operand(checker, left, hint);
    Type const* right_type = check_operand(checker, right, operation == TOKEN_SHIFT_LEFT || operation == TOKEN_SHIFT_RIGHT ? NULL : hint);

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
        TypeKind const kind = operand->kind;
        fits = is_numeric(operand) || kind == TYPE_BOOL || kind == TYPE_POINTER || kind == TYPE_NULLABLE || kind == TYPE_FUNCTION;
        if (kind == TYPE_SLICE)
        {
            report_error(node->position, "slices have no ==: compare their contents with equal, their places with .items");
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
                not_yet(node->position, "null checks (using a ? pointer)", 2);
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
            return node->type;
        }
        case TOKEN_AMPERSAND:
        {
            Type const* const type = check_operand(checker, operand, NULL);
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
            return node->type;
        }
        default:
            report_error(node->position, "unknown operator");
    }
}

static Type const* check_call(Checker* const checker, Node* const node)
{
    Node* const callee = node->as.call.callee;
    Type const* const type = check_operand(checker, callee, NULL);
    char text[TEXT_SIZE] = {0};
    if (type->kind == TYPE_NULLABLE)
    {
        not_yet(node->position, "null checks (calling a ? function)", 2);
    }
    if (type->kind != TYPE_FUNCTION)
    {
        report_error(node->position, "%s isn't a function: it can't be called", describe(type, text));
    }
    Nodes const* const arguments = &node->as.call.arguments;
    if (arguments->length < type->parameter_count || (arguments->length > type->parameter_count && !type->is_variadic))
    {
        report_error(node->position, "this takes %s%zu argument%s, not %zu", type->is_variadic ? "at least " : "", type->parameter_count, type->parameter_count == 1 ? "" : "s", arguments->length);
    }
    for (size_t index = 0; index < arguments->length; index++)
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
                break;
            default:
                report_error(argument->position, "only numbers and pointers go through ..., not %s", describe(passed, text));
        }
    }
    node->type = type->result;
    return node->type;
}

static Type const* check_field_access(Checker* const checker, Node* const node)
{
    Type const* const base = check_operand(checker, node->as.field_access.value, NULL);
    Token const* const name = node->as.field_access.name;
    char text[TEXT_SIZE] = {0};
    if (base->kind == TYPE_NULLABLE)
    {
        not_yet(node->position, "null checks (reaching through a ? pointer)", 2);
    }
    Type const* const type = base->kind == TYPE_POINTER ? base->target : base;
    if (type->kind == TYPE_STRUCT)
    {
        complete_struct(checker, type);
        for (size_t index = 0; index < type->field_count; index++)
        {
            if (same_name(type->fields[index].name, name))
            {
                node->type = type->fields[index].type;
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
        node->type = pointer_type(type->mark, type->target);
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
        not_yet(node->position, "null checks (indexing through a ? pointer)", 2);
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
    return node->type;
}

static Type const* check_slice(Checker* const checker, Node* const node)
{
    Node* const value = node->as.slice.value;
    Type const* const base = check_operand(checker, value, NULL);
    Type const* const type = indexed(node, base);
    TokenKind mark = TOKEN_STAR;
    if (base->kind == TYPE_SLICE)
    {
        mark = base->mark;
    }
    else if (base->kind == TYPE_POINTER)
    {
        mark = base->mark;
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
        check_index_constant(end, type, true);
    }
    if (start != NULL && end != NULL && start->constant.is_known && end->constant.is_known && start->constant.integer > end->constant.integer)
    {
        report_error(node->position, "a slice's start comes before its end");
    }
    node->type = slice_type(mark, type->target);
    return node->type;
}

static Type const* check_cast(Checker* const checker, Node* const node)
{
    Type const* const target = resolve_type(checker, node->as.cast.type);
    Node* const value = node->as.cast.value;
    Type const* const type = check_operand(checker, value, NULL);
    char from[TEXT_SIZE] = {0};
    char to[TEXT_SIZE] = {0};
    node->type = target;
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
    if (numbers || from_bool)
    {
        return target;
    }
    if (target->kind == TYPE_BOOL && is_numeric(type))
    {
        report_error(node->position, "a number doesn't become a bool: compare it (x != 0)");
    }
    if ((type->kind == TYPE_POINTER || type->kind == TYPE_NULLABLE) && (target->kind == TYPE_POINTER || target->kind == TYPE_NULLABLE))
    {
        not_yet(node->position, "pointer casts (unsafe)", 3);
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
    Token const* const name = node->as.struct_literal.type_name;
    Symbol* const symbol = lookup(checker, name);
    if (symbol == NULL || symbol->kind != SYMBOL_TYPE)
    {
        report_error(node->position, "unknown type %.*s", (int)name->length, name->text);
    }
    Type const* const type = symbol->type == NULL ? resolve_alias(checker, symbol) : symbol->type;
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
    node->type = type;
    return type;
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

static Type const* check_name(Checker* const checker, Node* const node)
{
    Token const* const name = node->as.leaf.token;
    Symbol* const symbol = lookup(checker, name);
    if (symbol == NULL)
    {
        report_error(node->position, "unknown name %.*s", (int)name->length, name->text);
    }
    node->symbol = symbol;
    switch (symbol->kind)
    {
        case SYMBOL_TYPE:
            report_error(node->position, "%.*s is a type, not a value", (int)name->length, name->text);
        case SYMBOL_FUNCTION:
            node->type = symbol->type;
            return node->type;
        case SYMBOL_VARIABLE:
        case SYMBOL_CONSTANT:
            if (symbol->is_global && !symbol->is_extern)
            {
                resolve_global(checker, symbol);
            }
            node->type = symbol->type;
            if (symbol->kind == SYMBOL_CONSTANT)
            {
                node->constant = symbol->constant;
            }
            return node->type;
    }
    return NULL;
}

static Type const* check_expression(Checker* const checker, Node* const node, Type const* const expected)
{
    switch (node->kind)
    {
        case NODE_NAME: return check_name(checker, node);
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
        case NODE_CALL: return check_call(checker, node);
        case NODE_INDEX: return check_index(checker, node);
        case NODE_SLICE: return check_slice(checker, node);
        case NODE_FIELD_ACCESS: return check_field_access(checker, node);
        case NODE_STRUCT_LITERAL: return check_struct_literal(checker, node);
        case NODE_ARRAY_LITERAL: return check_array_literal(checker, node, expected);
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

// let, var, x: T = v, x := v: the symbol's kind and type (a let of an untyped constant stays a constant)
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
        symbol->type = type;
    }
    symbol->is_mutable = is_mutable;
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
    Scope* const saved_scope = checker->scope;
    Type const* const saved_result = checker->result;
    Loop* const saved_loops = checker->loops;
    checker->scope = checker->globals;
    check_variable(checker, symbol->declaration, symbol);
    checker->scope = saved_scope;
    checker->result = saved_result;
    checker->loops = saved_loops;
    symbol->resolution = RESOLUTION_DONE;
}

static Type const* function_signature(Checker* const checker, Node const* const node)
{
    if (node->as.function.fails != NULL)
    {
        not_yet(node->as.function.fails->position, "errors (fails)", 2);
    }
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
    Type const* result = builtin.void_type;
    if (node->as.function.result != NULL)
    {
        result = resolve_type(checker, node->as.function.result);
        require_value_type(checker, result, node->as.function.result->position);
    }
    return function_type(types, parameters->length, result, node->as.function.is_variadic);
}

// Statements

static void check_block(Checker* const checker, Node* const block)
{
    push_scope(checker);
    for (size_t index = 0; index < block->as.block.statements.length; index++)
    {
        check_statement(checker, block->as.block.statements.items[index]);
    }
    pop_scope(checker);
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
        default: return TOKEN_END;
    }
}

static void check_assignment(Checker* const checker, Node* const node)
{
    Node* const target = node->as.assignment.target;
    Node* const value = node->as.assignment.value;
    Type const* const type = check_operand(checker, target, NULL);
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
        return;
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

static void check_condition(Checker* const checker, Node* const condition)
{
    Type const* const type = check_operand(checker, condition, builtin.bool_type);
    if (type != builtin.bool_type)
    {
        char text[TEXT_SIZE] = {0};
        report_error(condition->position, "a condition is a bool, not %s: compare it (x != 0)", describe(type, text));
    }
}

static void enter_loop(Checker* const checker, Loop* const loop, Token const* const label)
{
    for (Loop const* outer = checker->loops; outer != NULL && label != NULL; outer = outer->outer)
    {
        if (outer->label != NULL && same_name(outer->label, label))
        {
            report_error(label->position, "a loop around this one is already labelled %.*s", (int)label->length, label->text);
        }
    }
    loop->label = label;
    loop->outer = checker->loops;
    checker->loops = loop;
}

static void leave_loop(Checker* const checker)
{
    checker->loops = checker->loops->outer;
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
        // A range: the index takes its type from the ends (untyped ends: isize)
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
            convert(iterable, builtin.isize);
            convert(end, builtin.isize);
        }
        else if (is_untyped(start_type))
        {
            convert(iterable, end_type);
        }
        else if (is_untyped(end_type))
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
        item_type = type->target;
        if (node->as.for_statement.writes)
        {
            bool const writable = type->kind == TYPE_SLICE ? type->mark == TOKEN_CARET : place_of(iterable).is_writable;
            if (!writable)
            {
                report_error(node->position, "for ^item writes the items: it needs a [^] slice, or a var array");
            }
            item_type = pointer_type(TOKEN_CARET, item_type);
        }
    }
    Loop loop = {0};
    enter_loop(checker, &loop, node->as.for_statement.label);
    push_scope(checker);
    if (index_name != NULL)
    {
        Symbol* const index = declare(checker, SYMBOL_VARIABLE, index_name, NULL);
        index->type = builtin.usize;
    }
    Symbol* const item = declare(checker, SYMBOL_VARIABLE, item_name, NULL);
    item->type = item_type;
    node->symbol = item;
    check_block(checker, node->as.for_statement.body);
    pop_scope(checker);
    leave_loop(checker);
}

static void check_jump(Checker const* const checker, Node const* const node)
{
    char const* const word = node->kind == NODE_BREAK ? "break" : "continue";
    if (checker->loops == NULL)
    {
        report_error(node->position, "%s is only inside a loop", word);
    }
    Token const* const label = node->as.jump.label;
    if (label == NULL)
    {
        return;
    }
    for (Loop const* loop = checker->loops; loop != NULL; loop = loop->outer)
    {
        if (loop->label != NULL && same_name(loop->label, label))
        {
            return;
        }
    }
    report_error(label->position, "no loop around this %s is labelled %.*s", word, (int)label->length, label->text);
}

static void check_statement(Checker* const checker, Node* const node)
{
    switch (node->kind)
    {
        case NODE_VARIABLE:
        {
            // The value first: the name isn't visible in its own value
            Symbol scratch = {.kind = SYMBOL_VARIABLE, .name = node->as.variable.name, .declaration = node};
            check_variable(checker, node, &scratch);
            Symbol* const symbol = declare(checker, scratch.kind, node->as.variable.name, node);
            symbol->type = scratch.type;
            symbol->constant = scratch.constant;
            symbol->is_mutable = scratch.is_mutable;
            symbol->resolution = RESOLUTION_DONE;
            return;
        }
        case NODE_ASSIGNMENT:
            check_assignment(checker, node);
            return;
        case NODE_EXPRESSION_STATEMENT:
        {
            Node* const expression = node->as.expression_statement.expression;
            if (expression->kind != NODE_CALL)
            {
                report_error(expression->position, "this does nothing: only a call stands as a statement");
            }
            check_expression(checker, expression, NULL);
            return;
        }
        case NODE_BLOCK:
            check_block(checker, node);
            return;
        case NODE_IF:
            check_condition(checker, node->as.if_statement.condition);
            check_block(checker, node->as.if_statement.then);
            if (node->as.if_statement.otherwise != NULL)
            {
                check_statement(checker, node->as.if_statement.otherwise);
            }
            return;
        case NODE_WHILE:
        {
            check_condition(checker, node->as.while_statement.condition);
            Loop loop = {0};
            enter_loop(checker, &loop, node->as.while_statement.label);
            check_block(checker, node->as.while_statement.body);
            if (node->as.while_statement.step != NULL)
            {
                check_statement(checker, node->as.while_statement.step);
            }
            leave_loop(checker);
            return;
        }
        case NODE_FOR:
            check_for(checker, node);
            return;
        case NODE_LOOP:
        {
            Loop loop = {0};
            enter_loop(checker, &loop, node->as.loop_statement.label);
            check_block(checker, node->as.loop_statement.body);
            leave_loop(checker);
            return;
        }
        case NODE_BREAK:
        case NODE_CONTINUE:
            check_jump(checker, node);
            return;
        case NODE_RETURN:
        {
            Node* const value = node->as.return_statement.value;
            if (checker->result->kind == TYPE_VOID)
            {
                if (value != NULL)
                {
                    report_error(value->position, "this function returns nothing (it has no ->)");
                }
                return;
            }
            if (value == NULL)
            {
                char text[TEXT_SIZE] = {0};
                report_error(node->position, "this function returns %s: return a value", describe(checker->result, text));
            }
            check_value(checker, value, checker->result);
            Symbol const* const view = local_view(value);
            if (view != NULL)
            {
                report_error(value->position, "a pointer or a slice into the local %.*s can't leave its function", (int)view->name->length, view->name->text);
            }
            return;
        }
        case NODE_DEFER:
            not_yet(node->position, "defer", 2);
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
        case NODE_BLOCK:
            for (size_t index = 0; index < node->as.block.statements.length; index++)
            {
                if (always_returns(node->as.block.statements.items[index]))
                {
                    return true;
                }
            }
            return false;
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
        report_error(node->position, "main is fn main(), or fn main(arguments: [*][*]u8), with no result or -> u8");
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
    checker->result = type->result;
    checker->loops = NULL;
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
    }
    check_block(checker, node->as.function.body);
    pop_scope(checker);
    if (type->result->kind != TYPE_VOID && !always_returns(node->as.function.body))
    {
        report_error(node->as.function.name->position, "%.*s can reach its end without returning a value", (int)node->as.function.name->length, node->as.function.name->text);
    }
    checker->result = NULL;
}

// The passes

static void collect(Checker* const checker, Node* const declaration, bool const in_extern)
{
    switch (declaration->kind)
    {
        case NODE_TYPE_DECLARATION:
        {
            Symbol* const symbol = declare(checker, SYMBOL_TYPE, declaration->as.type_declaration.name, declaration);
            symbol->is_extern = in_extern;
            Node const* const type = declaration->as.type_declaration.type;
            if (type == NULL)
            {
                symbol->type = named_type(TYPE_OPAQUE, declaration->as.type_declaration.name, declaration);
                symbol->resolution = RESOLUTION_DONE;
            }
            else if (type->kind == NODE_STRUCT_TYPE)
            {
                Type* const made = named_type(TYPE_STRUCT, declaration->as.type_declaration.name, declaration);
                made->is_extern = in_extern;
                symbol->type = made;
            }
            return;
        }
        case NODE_FUNCTION:
        {
            Symbol* const symbol = declare(checker, SYMBOL_FUNCTION, declaration->as.function.name, declaration);
            symbol->is_extern = in_extern;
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
            not_yet(declaration->position, "modules (use)", 3);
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

void check(Node* const file, Arena* const arena, char const* const strings)
{
    Scope* const globals = arena_allocate(arena, sizeof(Scope));
    Checker checker = {.arena = arena, .strings = strings, .globals = globals, .scope = globals, .result = NULL, .loops = NULL};
    Nodes const* const declarations = &file->as.file.declarations;
    for (size_t index = 0; index < declarations->length; index++)
    {
        collect(&checker, declarations->items[index], false);
    }
    for (size_t index = 0; index < declarations->length; index++)
    {
        resolve(&checker, declarations->items[index]);
    }
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node* const declaration = declarations->items[index];
        if (declaration->kind == NODE_VARIABLE)
        {
            resolve_global(&checker, declaration->symbol);
        }
    }
    for (size_t index = 0; index < declarations->length; index++)
    {
        Node* const declaration = declarations->items[index];
        if (declaration->kind == NODE_FUNCTION)
        {
            check_function(&checker, declaration);
        }
    }
}
