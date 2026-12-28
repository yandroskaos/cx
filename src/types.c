#include "types.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

BuiltinTypes builtin = {0};

static Arena* type_arena = NULL;

// Every built-in type, by name; the C sizes are this machine's (the transpiler runs where its C is compiled)
struct BuiltinEntry
{
    char const* name;
    char const* c_name;
    TypeKind kind;
    bool is_signed;
    unsigned bits;
    Type const* type;
};
typedef struct BuiltinEntry BuiltinEntry;

static BuiltinEntry builtins[] = {
    {.name = "i8", .c_name = "int8_t", .kind = TYPE_INTEGER, .is_signed = true, .bits = 8},
    {.name = "i16", .c_name = "int16_t", .kind = TYPE_INTEGER, .is_signed = true, .bits = 16},
    {.name = "i32", .c_name = "int32_t", .kind = TYPE_INTEGER, .is_signed = true, .bits = 32},
    {.name = "i64", .c_name = "int64_t", .kind = TYPE_INTEGER, .is_signed = true, .bits = 64},
    {.name = "u8", .c_name = "uint8_t", .kind = TYPE_INTEGER, .is_signed = false, .bits = 8},
    {.name = "u16", .c_name = "uint16_t", .kind = TYPE_INTEGER, .is_signed = false, .bits = 16},
    {.name = "u32", .c_name = "uint32_t", .kind = TYPE_INTEGER, .is_signed = false, .bits = 32},
    {.name = "u64", .c_name = "uint64_t", .kind = TYPE_INTEGER, .is_signed = false, .bits = 64},
    {.name = "isize", .c_name = "ptrdiff_t", .kind = TYPE_INTEGER, .is_signed = true, .bits = sizeof(void*) * CHAR_BIT},
    {.name = "usize", .c_name = "size_t", .kind = TYPE_INTEGER, .is_signed = false, .bits = sizeof(void*) * CHAR_BIT},
    {.name = "f32", .c_name = "float", .kind = TYPE_FLOAT, .is_signed = true, .bits = 32},
    {.name = "f64", .c_name = "double", .kind = TYPE_FLOAT, .is_signed = true, .bits = 64},
    {.name = "bool", .c_name = "bool", .kind = TYPE_BOOL},
    {.name = "void", .c_name = "void", .kind = TYPE_VOID},
    {.name = "never", .c_name = "void", .kind = TYPE_NEVER},
    {.name = "c_char", .c_name = "char", .kind = TYPE_INTEGER, .is_signed = CHAR_MIN < 0, .bits = CHAR_BIT},
    {.name = "c_schar", .c_name = "signed char", .kind = TYPE_INTEGER, .is_signed = true, .bits = CHAR_BIT},
    {.name = "c_uchar", .c_name = "unsigned char", .kind = TYPE_INTEGER, .is_signed = false, .bits = CHAR_BIT},
    {.name = "c_short", .c_name = "short", .kind = TYPE_INTEGER, .is_signed = true, .bits = sizeof(short) * CHAR_BIT},
    {.name = "c_ushort", .c_name = "unsigned short", .kind = TYPE_INTEGER, .is_signed = false, .bits = sizeof(short) * CHAR_BIT},
    {.name = "c_int", .c_name = "int", .kind = TYPE_INTEGER, .is_signed = true, .bits = sizeof(int) * CHAR_BIT},
    {.name = "c_uint", .c_name = "unsigned", .kind = TYPE_INTEGER, .is_signed = false, .bits = sizeof(int) * CHAR_BIT},
    {.name = "c_long", .c_name = "long", .kind = TYPE_INTEGER, .is_signed = true, .bits = sizeof(long) * CHAR_BIT},
    {.name = "c_ulong", .c_name = "unsigned long", .kind = TYPE_INTEGER, .is_signed = false, .bits = sizeof(long) * CHAR_BIT},
    {.name = "c_longlong", .c_name = "long long", .kind = TYPE_INTEGER, .is_signed = true, .bits = sizeof(long long) * CHAR_BIT},
    {.name = "c_ulonglong", .c_name = "unsigned long long", .kind = TYPE_INTEGER, .is_signed = false, .bits = sizeof(long long) * CHAR_BIT},
    {.name = "c_double", .c_name = "double", .kind = TYPE_FLOAT, .is_signed = true, .bits = 64},
};

enum
{
    BUILTIN_COUNT = sizeof builtins / sizeof builtins[0]
};

// Composite types made so far, to give the same one back for the same shape
struct TypeList
{
    Type const** items;
    size_t length;
    size_t capacity;
};
typedef struct TypeList TypeList;

static TypeList made = {0};

static Type* new_type(TypeKind const kind)
{
    Type* const type = arena_allocate(type_arena, sizeof(Type));
    type->kind = kind;
    return type;
}

static Type const* remember(Type const* const type)
{
    if (made.length == made.capacity)
    {
        size_t const capacity = made.capacity == 0 ? 64 : made.capacity * 2;
        Type const** const items = arena_allocate(type_arena, capacity * sizeof(Type const*));
        if (made.length > 0)
        {
            memcpy(items, made.items, made.length * sizeof(Type const*));
        }
        made.items = items;
        made.capacity = capacity;
    }
    made.items[made.length] = type;
    made.length++;
    return type;
}

void types_initialize(Arena* const arena)
{
    type_arena = arena;
    made = (TypeList){0};
    for (size_t index = 0; index < BUILTIN_COUNT; index++)
    {
        BuiltinEntry* const entry = &builtins[index];
        Type* const type = new_type(entry->kind);
        type->name = entry->name;
        type->c_name = entry->c_name;
        type->is_signed = entry->is_signed;
        type->bits = entry->bits;
        entry->type = type;
    }
    builtin.void_type = builtin_type("void", 4);
    builtin.bool_type = builtin_type("bool", 4);
    builtin.isize = builtin_type("isize", 5);
    builtin.usize = builtin_type("usize", 5);
    builtin.u8 = builtin_type("u8", 2);
    builtin.u64 = builtin_type("u64", 3);
    builtin.f64 = builtin_type("f64", 3);
    builtin.c_char = builtin_type("c_char", 6);
    builtin.never = builtin_type("never", 5);
    Type* const untyped_integer = new_type(TYPE_UNTYPED_INTEGER);
    untyped_integer->name = "untyped integer";
    builtin.untyped_integer = untyped_integer;
    Type* const untyped_float = new_type(TYPE_UNTYPED_FLOAT);
    untyped_float->name = "untyped float";
    builtin.untyped_float = untyped_float;
    Type* const untyped_string = new_type(TYPE_UNTYPED_STRING);
    untyped_string->name = "untyped string";
    builtin.untyped_string = untyped_string;
    Type* const null_type = new_type(TYPE_NULL);
    null_type->name = "null";
    builtin.null_type = null_type;
    static Token const out_of_memory_name = {.kind = TOKEN_IDENTIFIER, .text = "out_of_memory", .length = 13};
    static Token const* out_of_memory_names[] = {&out_of_memory_name};
    Type* const out_of_memory = new_type(TYPE_ERROR);
    out_of_memory->name = "error { out_of_memory }";
    out_of_memory->error_names = out_of_memory_names;
    out_of_memory->error_count = 1;
    builtin.out_of_memory = out_of_memory;
}

Type const* builtin_type(char const* const name, size_t const length)
{
    for (size_t index = 0; index < BUILTIN_COUNT; index++)
    {
        if (strlen(builtins[index].name) == length && memcmp(builtins[index].name, name, length) == 0)
        {
            return builtins[index].type;
        }
    }
    return NULL;
}

Type const* pointer_type(TokenKind const mark, Type const* const target)
{
    for (size_t index = 0; index < made.length; index++)
    {
        Type const* const type = made.items[index];
        if (type->kind == TYPE_POINTER && type->mark == mark && type->target == target)
        {
            return type;
        }
    }
    Type* const type = new_type(TYPE_POINTER);
    type->mark = mark;
    type->target = target;
    return remember(type);
}

Type const* nullable_type(Type const* const target)
{
    for (size_t index = 0; index < made.length; index++)
    {
        Type const* const type = made.items[index];
        if (type->kind == TYPE_NULLABLE && type->target == target)
        {
            return type;
        }
    }
    Type* const type = new_type(TYPE_NULLABLE);
    type->target = target;
    return remember(type);
}

Type const* slice_type(TokenKind const mark, Type const* const item)
{
    for (size_t index = 0; index < made.length; index++)
    {
        Type const* const type = made.items[index];
        if (type->kind == TYPE_SLICE && type->mark == mark && type->target == item)
        {
            return type;
        }
    }
    Type* const type = new_type(TYPE_SLICE);
    type->mark = mark;
    type->target = item;
    return remember(type);
}

Type const* array_type(uint64_t const length, Type const* const item)
{
    for (size_t index = 0; index < made.length; index++)
    {
        Type const* const type = made.items[index];
        if (type->kind == TYPE_ARRAY && type->length == length && type->target == item)
        {
            return type;
        }
    }
    Type* const type = new_type(TYPE_ARRAY);
    type->length = length;
    type->target = item;
    return remember(type);
}

static Type const* make_function(Type const** const parameters, size_t const count, Type const* const result, bool const is_variadic, Type const* const fails, bool const is_closure)
{
    for (size_t index = 0; index < made.length; index++)
    {
        Type const* const type = made.items[index];
        bool const fits = type->kind == TYPE_FUNCTION && type->parameter_count == count && type->result == result && type->is_variadic == is_variadic && type->fails == fails && type->is_closure == is_closure;
        if (!fits)
        {
            continue;
        }
        bool same = true;
        for (size_t parameter = 0; parameter < count; parameter++)
        {
            same = same && type->parameters[parameter] == parameters[parameter];
        }
        if (same)
        {
            return type;
        }
    }
    Type* const type = new_type(TYPE_FUNCTION);
    Type const** const copy = arena_allocate(type_arena, (count == 0 ? 1 : count) * sizeof(Type const*));
    for (size_t parameter = 0; parameter < count; parameter++)
    {
        copy[parameter] = parameters[parameter];
    }
    type->parameters = copy;
    type->parameter_count = count;
    type->result = result;
    type->is_variadic = is_variadic;
    type->fails = fails;
    type->is_closure = is_closure;
    return remember(type);
}

Type const* function_type(Type const** const parameters, size_t const count, Type const* const result, bool const is_variadic, Type const* const fails)
{
    return make_function(parameters, count, result, is_variadic, fails, false);
}

Type const* closure_type(Type const** const parameters, size_t const count, Type const* const result, Type const* const fails)
{
    return make_function(parameters, count, result, false, fails, true);
}

bool has_data(Type const* const type)
{
    for (size_t index = 0; type->kind == TYPE_ENUM && index < type->field_count; index++)
    {
        if (type->fields[index].type != NULL)
        {
            return true;
        }
    }
    return false;
}

Type* named_type(TypeKind const kind, Token const* const name, struct Node const* const declaration)
{
    Type* const type = new_type(kind);
    char* const text = arena_allocate(type_arena, name->length + 1);
    memcpy(text, name->text, name->length);
    type->name = text;
    type->c_name = text;
    type->declaration = declaration;
    return type;
}

bool owns(Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_POINTER:
        case TYPE_SLICE: return type->mark == TOKEN_AT;
        case TYPE_NULLABLE: return owns(type->target);
        case TYPE_ARRAY: return owns(type->target);
        case TYPE_STRUCT:
        case TYPE_ENUM:
            for (size_t index = 0; index < type->field_count; index++)
            {
                if (type->fields[index].type != NULL && owns(type->fields[index].type))
                {
                    return true;
                }
            }
            return false;
        default: return false;
    }
}

bool error_has(Type const* const set, Token const* const name)
{
    for (size_t index = 0; index < set->error_count; index++)
    {
        Token const* const member = set->error_names[index];
        if (member->length == name->length && memcmp(member->text, name->text, name->length) == 0)
        {
            return true;
        }
    }
    return false;
}

bool error_includes(Type const* const whole, Type const* const part)
{
    for (size_t index = 0; index < part->error_count; index++)
    {
        if (!error_has(whole, part->error_names[index]))
        {
            return false;
        }
    }
    return true;
}

bool is_untyped(Type const* const type)
{
    return type->kind == TYPE_UNTYPED_INTEGER || type->kind == TYPE_UNTYPED_FLOAT || type->kind == TYPE_UNTYPED_STRING || type->kind == TYPE_NULL;
}

bool is_numeric(Type const* const type)
{
    return type->kind == TYPE_INTEGER || type->kind == TYPE_FLOAT || type->kind == TYPE_UNTYPED_INTEGER || type->kind == TYPE_UNTYPED_FLOAT;
}

bool is_integer(Type const* const type)
{
    return type->kind == TYPE_INTEGER || type->kind == TYPE_UNTYPED_INTEGER;
}

__int128 integer_minimum(Type const* const type)
{
    if (!type->is_signed)
    {
        return 0;
    }
    return -((__int128)1 << (type->bits - 1));
}

__int128 integer_maximum(Type const* const type)
{
    if (type->is_signed)
    {
        return ((__int128)1 << (type->bits - 1)) - 1;
    }
    return ((__int128)1 << type->bits) - 1;
}

// Text written into a buffer of a given size, cut short (never past it) when it doesn't fit
struct Writer
{
    char* buffer;
    size_t size;
    size_t used;
};
typedef struct Writer Writer;

static void write_text(Writer* const writer, char const* const text)
{
    size_t const length = strlen(text);
    size_t const room = writer->size - 1 - writer->used;
    size_t const count = length < room ? length : room;
    memcpy(writer->buffer + writer->used, text, count);
    writer->used += count;
    writer->buffer[writer->used] = '\0';
}

static void describe_into(Type const* const type, Writer* const writer)
{
    switch (type->kind)
    {
        case TYPE_POINTER:
            write_text(writer, token_kind_name(type->mark));
            describe_into(type->target, writer);
            return;
        case TYPE_NULLABLE:
            write_text(writer, "?");
            describe_into(type->target, writer);
            return;
        case TYPE_SLICE:
            write_text(writer, "[");
            write_text(writer, token_kind_name(type->mark));
            write_text(writer, "]");
            describe_into(type->target, writer);
            return;
        case TYPE_ARRAY:
        {
            char length[32] = {0};
            snprintf(length, sizeof length, "[%llu]", (unsigned long long)type->length);
            write_text(writer, length);
            describe_into(type->target, writer);
            return;
        }
        case TYPE_FUNCTION:
            write_text(writer, type->is_closure ? "closure(" : "fn(");
            for (size_t index = 0; index < type->parameter_count; index++)
            {
                if (index > 0)
                {
                    write_text(writer, ", ");
                }
                describe_into(type->parameters[index], writer);
            }
            if (type->is_variadic)
            {
                write_text(writer, type->parameter_count > 0 ? ", ..." : "...");
            }
            write_text(writer, ")");
            if (type->result->kind != TYPE_VOID)
            {
                write_text(writer, " -> ");
                describe_into(type->result, writer);
            }
            if (type->fails != NULL)
            {
                write_text(writer, " fails ");
                describe_into(type->fails, writer);
            }
            return;
        default:
            write_text(writer, type->name);
            return;
    }
}

void type_describe(Type const* const type, char* const buffer, size_t const size)
{
    Writer writer = {.buffer = buffer, .size = size, .used = 0};
    buffer[0] = '\0';
    describe_into(type, &writer);
}

static char const* joined(char const* const first, char const* const second)
{
    size_t const length = strlen(first) + strlen(second);
    char* const text = arena_allocate(type_arena, length + 1);
    strcpy(text, first);
    strcat(text, second);
    return text;
}

char const* type_mangle(Type const* const type)
{
    switch (type->kind)
    {
        case TYPE_POINTER: return joined(type->mark == TOKEN_CARET ? "Mut_" : type->mark == TOKEN_AT ? "Own_"
                                                                                                     : "Ref_",
                                         type_mangle(type->target));
        case TYPE_NULLABLE: return joined("Opt_", type_mangle(type->target));
        case TYPE_SLICE: return joined(type->mark == TOKEN_CARET ? "SliceMut_" : "Slice_", type_mangle(type->target));
        case TYPE_ARRAY:
        {
            char prefix[32] = {0};
            snprintf(prefix, sizeof prefix, "Array%llu_", (unsigned long long)type->length);
            return joined(prefix, type_mangle(type->target));
        }
        case TYPE_FUNCTION:
        {
            char const* name = type->is_closure ? "Closure" : "Fn";
            for (size_t index = 0; index < type->parameter_count; index++)
            {
                name = joined(joined(name, "_"), type_mangle(type->parameters[index]));
            }
            if (type->result->kind != TYPE_VOID)
            {
                name = joined(joined(name, "_to_"), type_mangle(type->result));
            }
            return type->fails != NULL ? joined(name, "_fails") : name;
        }
        case TYPE_STRUCT:
        case TYPE_ENUM:
        case TYPE_OPAQUE:
        case TYPE_ERROR: return type->c_name;
        default: return type->name;
    }
}
