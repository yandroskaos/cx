// Cx's types. Each is made once, so two types are the same exactly when their pointers are: structs and opaque
// types by their declaration, the others by their shape.
#ifndef CX_TYPES_H
#define CX_TYPES_H

#include "arena.h"
#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Node;

enum TypeKind
{
    TYPE_VOID, // only behind a pointer, and as "returns nothing"
    TYPE_BOOL,
    TYPE_INTEGER,
    TYPE_FLOAT,
    TYPE_UNTYPED_INTEGER, // a literal or constant integer, until its use gives it a type
    TYPE_UNTYPED_FLOAT,
    TYPE_UNTYPED_STRING, // a string literal: [*]u8, or *c_char where that's expected
    TYPE_NULL,           // null, until its use gives it a ? type
    TYPE_POINTER,
    TYPE_NULLABLE, // ? and a pointer
    TYPE_SLICE,
    TYPE_ARRAY,
    TYPE_STRUCT,
    TYPE_OPAQUE, // a C type known only by name: only behind pointers
    TYPE_FUNCTION,
    TYPE_ERROR, // an error set: error { ... }
    TYPE_ENUM,  // a plain enum, or a sum type: its cases are its fields (type null for a case without data)
    TYPE_NEVER, // what a function that doesn't return gives, and an arm that leaves: fits any type
    TYPE_GENERIC, // a generic function's name, before a call tells its type arguments
};
typedef enum TypeKind TypeKind;

struct Type;
typedef struct Type Type;

struct TypeField
{
    Token const* name;
    Type const* type;
    __int128 value; // an enum's case: its number
};
typedef struct TypeField TypeField;

struct Type
{
    TypeKind kind;
    char const* name;   // the Cx name of a named type (i32, Counts, c_int)
    char const* c_name; // its C name (int32_t, Counts, int)
    // TYPE_INTEGER and TYPE_FLOAT
    bool is_signed;
    unsigned bits;
    // TYPE_POINTER and TYPE_SLICE: TOKEN_STAR reads, TOKEN_CARET writes, TOKEN_AT owns
    TokenKind mark;
    // TYPE_POINTER, TYPE_NULLABLE, TYPE_SLICE and TYPE_ARRAY: what it points to or holds
    Type const* target;
    // TYPE_ARRAY
    uint64_t length;
    // TYPE_STRUCT and TYPE_ENUM (filled once its declaration is checked) and TYPE_OPAQUE
    struct Node const* declaration;
    TypeField* fields;
    size_t field_count;
    bool is_extern; // declared in an extern block: C defines it
    // TYPE_FUNCTION
    Type const** parameters;
    size_t parameter_count;
    Type const* result; // TYPE_VOID: returns nothing
    bool is_variadic;
    Type const* fails; // the error set it can fail with, or null
    bool is_closure;   // closure(...): a function and its context
    // TYPE_ERROR: its names, those of the sets it includes too (filled once its declaration is checked)
    Token const** error_names;
    size_t error_count;
    // A copy of a generic struct or enum (List<i32>): the generic's symbol, and its type arguments
    struct Symbol const* origin;
    Type const** arguments;
    size_t argument_count;
};

// The built-in types, made by types_initialize
struct BuiltinTypes
{
    Type const* void_type;
    Type const* bool_type;
    Type const* isize;
    Type const* usize;
    Type const* u8;
    Type const* u64;
    Type const* f64;
    Type const* c_char;
    Type const* untyped_integer;
    Type const* untyped_float;
    Type const* untyped_string;
    Type const* null_type;
    Type const* never;
    Type const* out_of_memory; // the error set of try new and try resize: error { out_of_memory }
};
typedef struct BuiltinTypes BuiltinTypes;

extern BuiltinTypes builtin;

void types_initialize(Arena* const arena);

// A built-in type by its Cx name (i32, usize, c_int, bool...), or null
Type const* builtin_type(char const* const name, size_t const length);

Type const* pointer_type(TokenKind const mark, Type const* const target);
Type const* nullable_type(Type const* const target);
Type const* slice_type(TokenKind const mark, Type const* const item);
Type const* array_type(uint64_t const length, Type const* const item);
Type const* function_type(Type const** const parameters, size_t const count, Type const* const result, bool const is_variadic, Type const* const fails);
Type const* closure_type(Type const** const parameters, size_t const count, Type const* const result, Type const* const fails);
Type* named_type(TypeKind const kind, Token const* const name, struct Node const* const declaration);

bool is_untyped(Type const* const type);
bool is_numeric(Type const* const type); // integers and floats, typed or not
bool is_integer(Type const* const type); // typed or not

// Whether an enum has a case with data (a sum type, not a plain C enum)
bool has_data(Type const* const type);

// Whether a value of the type owns memory, and so is linear: @T, [@]T, ?@T, and structs and enums with such a
// field or case
bool owns(Type const* const type);

// Whether every name of the error set part is in whole
bool error_includes(Type const* const whole, Type const* const part);
bool error_has(Type const* const set, Token const* const name);

// The smallest and largest values of an integer type
__int128 integer_minimum(Type const* const type);
__int128 integer_maximum(Type const* const type);

// The type as Cx writes it, into buffer
void type_describe(Type const* const type, char* const buffer, size_t const size);

// A type in a C name: i32, Ref_u8, Slice_lexer_Token, List_i32 (copies of generics, and generated types)
char const* type_mangle(Type const* const type);

#endif
