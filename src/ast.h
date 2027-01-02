// The tree the parser builds: one Node per declaration, type, statement and expression. Each kind has its own
// struct in Node.as; names and literals point at their tokens.
#ifndef CX_AST_H
#define CX_AST_H

#include "arena.h"
#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>

struct Module; // program.h

struct Node;
typedef struct Node Node;
struct Type;
struct Symbol;

// A constant expression's value, worked out by the checker: integers exactly (bool as 0 or 1), floats as double
struct Constant
{
    bool is_known;
    __int128 integer;
    double number;
};
typedef struct Constant Constant;

struct Nodes
{
    Node** items;
    size_t length;
    size_t capacity;
};
typedef struct Nodes Nodes;

enum NodeKind
{
    // Declarations
    NODE_FILE,
    NODE_USE,
    NODE_TYPE_DECLARATION,
    NODE_FUNCTION,
    NODE_VARIABLE, // globals, locals, and extern constants
    NODE_EXTERN,
    NODE_PARAMETER,
    NODE_FIELD,

    // Types
    NODE_TYPE_NAME,
    NODE_POINTER_TYPE,
    NODE_NULLABLE_TYPE,
    NODE_SLICE_TYPE,
    NODE_ARRAY_TYPE,
    NODE_STRUCT_TYPE,
    NODE_FUNCTION_TYPE,
    NODE_ERROR_TYPE, // error { a, b, ..Other }
    NODE_ENUM_TYPE,  // enum { a; b: T; c = 1; }
    NODE_ENUM_CASE,

    // Statements
    NODE_BLOCK,
    NODE_IF,
    NODE_WHILE,
    NODE_FOR,
    NODE_LOOP,
    NODE_BREAK,
    NODE_CONTINUE,
    NODE_RETURN,
    NODE_DEFER,
    NODE_UNSAFE,    // unsafe { ... }: a statement, or an expression giving its block's value
    NODE_MATCH,     // a statement, or an expression
    NODE_MATCH_ARM, // patterns (or else) and a block
    NODE_ASSIGNMENT,
    NODE_EXPRESSION_STATEMENT,

    // Expressions
    NODE_NAME,
    NODE_INTEGER,
    NODE_FLOAT,
    NODE_CHARACTER,
    NODE_STRING,
    NODE_BOOLEAN,
    NODE_NULL,
    NODE_UNARY,
    NODE_BINARY,
    NODE_CAST,
    NODE_CALL,
    NODE_INDEX,
    NODE_SLICE,
    NODE_FIELD_ACCESS,
    NODE_STRUCT_LITERAL,
    NODE_FIELD_VALUE,
    NODE_ARRAY_LITERAL,
    NODE_NEW,   // new T { ... }, new [n]T
    NODE_TRY,   // try value
    NODE_CATCH, // value catch fallback, value catch name { ... }
    NODE_IS,    // value is case
    NODE_LAMBDA, // fn(...) -> T { ... } written in place
    NODE_PATTERN_RANGE, // a..b in a match arm
};
typedef enum NodeKind NodeKind;

struct Node
{
    NodeKind kind;
    Position position;
    bool parenthesized; // an expression written in ( ): exempt from the rules about mixing operators
    bool non_negative;  // a signed integer place known not negative here (if x >= 0): it converts to unsigned
    // Filled by the checker
    struct Type const* type; // an expression's type, after the conversion its use asked for
    struct Type const* converted_from; // its type before that conversion, if one changed it
    struct Symbol* symbol;   // what a name refers to; a declaration's own symbol
    Constant constant;       // a constant expression's value
    struct Type const* failure; // the error set a call or a new can fail with, under try or catch
    bool moves_out;             // an owner moved out of a field or an item: the place is left empty (null, [])
    bool checks_empty;          // an assignment's target that owns, not known empty: checked when the program runs
    union
    {
        struct
        {
            Nodes declarations;
        } file;
        struct
        {
            Token const* path; // its names, path_length of them: use vm.heap;
            size_t path_length;
        } use;
        struct
        {
            Token const* name;
            Node* type; // null for an opaque extern type
            bool is_public;
            Token const** generics; // type List<T> = ...: its type parameters
            size_t generic_count;
            size_t first_token; // where it starts (pub included): a generic one is parsed again for each copy
        } type_declaration;
        struct
        {
            Token const* name;
            Token const** generics; // fn push<T>(...): its type parameters
            size_t generic_count;
            size_t first_token; // where it starts (pub included): a generic one is parsed again for each copy
            Nodes parameters;
            Node* result; // null: returns nothing
            Node* fails;  // null: can't fail
            Node* body;   // null in an extern block
            bool is_public;
            bool is_export;
            bool is_variadic; // ... after the parameters (extern only)
            bool is_unsafe;   // unsafe fn: called only inside unsafe
            struct Symbol** captures; // a lambda: the locals from outside it that it uses, by reference
            size_t capture_count;
        } function; // also a lambda's (no name)
        struct
        {
            Token const* name;
            Node* type;  // null: inferred
            Node* value; // null in an extern block
            bool is_mutable; // var
            bool is_public;
        } variable;
        struct
        {
            Token const* header;
            Nodes declarations;
        } extern_block;
        struct
        {
            Token const* name; // null in a function type without names
            Node* type;
            bool is_mutable;
        } parameter;
        struct
        {
            Token const* name;
            Node* type;
        } field;

        struct
        {
            Token const* name;
            Token const** modules; // lexer.Token: the modules' names before it
            size_t module_count;
            Nodes arguments; // List<i32>: its type arguments
        } type_name;
        struct
        {
            TokenKind mark; // TOKEN_STAR reads, TOKEN_CARET writes, TOKEN_AT owns
            Node* target;
        } pointer_type;
        struct
        {
            Node* target;
        } nullable_type;
        struct
        {
            TokenKind mark;
            Node* item;
        } slice_type;
        struct
        {
            Node* length;
            Node* item;
        } array_type;
        struct
        {
            Nodes fields;
        } struct_type;
        struct
        {
            Nodes parameters;
            Node* result;
            Node* fails;
            bool is_closure; // closure(...): with a context
        } function_type;
        struct
        {
            Nodes cases;
        } enum_type;
        struct
        {
            Token const* name;
            Node* type;  // null: no data
            Node* value; // null: the next number (a plain enum's = 1)
        } enum_case;

        struct
        {
            Nodes statements;
            Node* value; // the last expression, without its ;: the block's value
        } block;
        struct
        {
            Node* body;
        } unsafe_block;
        struct
        {
            Node* value;
            Token const* name; // match name := value
            Nodes arms;
        } match;
        struct
        {
            Nodes patterns; // empty for else
            bool is_else;
            Node* body;
        } arm;
        struct
        {
            Node* value;
            Token const* name;
        } is_case;
        struct
        {
            Node* start;
            Node* end;
            bool closed; // a..=b takes b; a..<b leaves it out
        } pattern_range;
        struct
        {
            Node* condition;
            Node* then;      // a block
            Node* otherwise; // null, a block, or an if
        } if_statement;
        struct
        {
            Node* condition;
            Token const* label;
            Node* body;
        } while_statement;
        struct
        {
            Token const* index; // null unless "for i, value in"
            Token const* item;
            bool writes;        // for ^item
            Node* iterable;     // a slice, or a range's start
            Node* end;          // a range's end, null for a slice
            bool closed;        // a..=b: b is in
            bool reversed;
            Token const* label;
            Node* body;
        } for_statement;
        struct
        {
            Token const* label;
            Node* body;
        } loop_statement;
        struct
        {
            Token const* label; // null: the innermost loop
        } jump;
        struct
        {
            Node* value; // null: returns nothing
        } return_statement;
        struct
        {
            Node* body;
            bool on_error; // errdefer
        } defer_statement;
        struct
        {
            TokenKind operation; // TOKEN_ASSIGN, TOKEN_PLUS_ASSIGN, ...
            Node* target;
            Node* value;
        } assignment;
        struct
        {
            Node* expression;
        } expression_statement;

        struct
        {
            Token const* token;    // a name or a literal
            struct Module* module; // a name reached through its module (lexer.next): that module
        } leaf;
        struct
        {
            TokenKind operation;
            Node* operand;
        } unary;
        struct
        {
            TokenKind operation;
            Node* left;
            Node* right;
        } binary;
        struct
        {
            Node* value;
            Node* type;
            bool wraps; // as%: cuts bits, unchecked
        } cast;
        struct
        {
            Node* callee;
            Nodes arguments;
        } call;
        struct
        {
            Node* value;
            Node* index;
        } index;
        struct
        {
            Node* value;
            Node* start; // null: from 0
            Node* end;   // null: to the length
            bool closed; // s[a..=b]: b is in
        } slice;
        struct
        {
            Node* value;
            Token const* name;
        } field_access;
        struct
        {
            Token const** path; // the names before {: Type, module.Type, Type.case, module.Type.case
            size_t path_length;
            Nodes arguments;    // List<i32> { ... }: the type arguments, after the path's first generic_at names
            size_t generic_at;
            Token const* type_name; // the checker's reading of the path: the type's name
            Token const* case_name; // and an enum's case whose data has fields (Expr.binary { ... })
            Nodes fields;           // field values
            bool zero_rest; // .. at the end
        } struct_literal;
        struct
        {
            Token const* name;
            Node* value;
        } field_value;
        struct
        {
            Nodes items;
            bool zero_rest;
        } array_literal;
        struct
        {
            Nodes names;    // NODE_NAME leaves
            Nodes includes; // NODE_TYPE_NAME: ..Other
        } error_type;
        struct
        {
            Node* value;  // a struct literal, or null for new [n]T
            Node* length; // new [n]T
            Node* item;
        } new_value;
        struct
        {
            Node* value;
        } try_value;
        struct
        {
            Node* value;
            Token const* name; // null for catch fallback
            Node* fallback;    // a value, or the block when there's a name
        } catch_value;
    } as;
};

Node* node_new(Arena* const arena, NodeKind const kind, Position const position);
void nodes_push(Arena* const arena, Nodes* const nodes, Node* const node);

// Values as cx --tokens and cx --tree print them: an exact integer; bytes as a Cx string literal
void print_integer(unsigned __int128 value);
void print_string_bytes(char const* const bytes, size_t const length);

// The tree, indented, one node per line (for cx --tree and cx --check, and their tests); strings give string
// literals' bytes. Once checked, an expression's line ends with its type (and a constant's value).
void tree_print(Node const* const node, char const* const strings);

#endif
