// The lexer: Cx source to tokens. A whole file at once, into a growing array; the first error stops it.
#ifndef CX_LEXER_H
#define CX_LEXER_H

#include "report.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum TokenKind
{
    TOKEN_END,
    TOKEN_IDENTIFIER,
    TOKEN_INTEGER,   // value in .integer
    TOKEN_FLOAT,     // value in .number
    TOKEN_CHARACTER, // an untyped integer: value in .integer
    TOKEN_STRING,    // the decoded bytes in .string (also a run of \\ lines)

    // Keywords
    TOKEN_AS,
    TOKEN_BREAK,
    TOKEN_CATCH,
    TOKEN_CONTINUE,
    TOKEN_DEFER,
    TOKEN_ELSE,
    TOKEN_ENUM,
    TOKEN_ERRDEFER,
    TOKEN_EXTERN,
    TOKEN_FALSE,
    TOKEN_FN,
    TOKEN_FOR,
    TOKEN_IF,
    TOKEN_IS,
    TOKEN_LET,
    TOKEN_LOOP,
    TOKEN_MATCH,
    TOKEN_NULL,
    TOKEN_PUB,
    TOKEN_RETURN,
    TOKEN_STRUCT,
    TOKEN_TRUE,
    TOKEN_TRY,
    TOKEN_UNSAFE,
    TOKEN_VAR,
    TOKEN_WHILE,

    // Punctuation and operators
    TOKEN_PLUS,                // +
    TOKEN_MINUS,               // -
    TOKEN_STAR,                // *
    TOKEN_SLASH,               // /
    TOKEN_PERCENT,             // %
    TOKEN_AS_WRAP, // as%
    TOKEN_PLUS_WRAP,           // +%
    TOKEN_MINUS_WRAP,          // -%
    TOKEN_STAR_WRAP,           // *%
    TOKEN_AMPERSAND,           // &
    TOKEN_BAR,                 // |
    TOKEN_CARET,               // ^
    TOKEN_TILDE,               // ~
    TOKEN_BANG,                // !
    TOKEN_SHIFT_LEFT,          // <<
    TOKEN_SHIFT_RIGHT,         // >>
    TOKEN_AND,                 // &&
    TOKEN_OR,                  // ||
    TOKEN_EQUAL,               // ==
    TOKEN_NOT_EQUAL,           // !=
    TOKEN_LESS,                // <
    TOKEN_LESS_EQUAL,          // <=
    TOKEN_GREATER,             // >
    TOKEN_GREATER_EQUAL,       // >=
    TOKEN_ASSIGN,              // =
    TOKEN_PLUS_ASSIGN,         // +=
    TOKEN_MINUS_ASSIGN,        // -=
    TOKEN_STAR_ASSIGN,         // *=
    TOKEN_SLASH_ASSIGN,        // /=
    TOKEN_PERCENT_ASSIGN,      // %=
    TOKEN_AMPERSAND_ASSIGN,    // &=
    TOKEN_BAR_ASSIGN,          // |=
    TOKEN_CARET_ASSIGN,        // ^=
    TOKEN_SHIFT_LEFT_ASSIGN,   // <<=
    TOKEN_SHIFT_RIGHT_ASSIGN,
    TOKEN_PLUS_WRAP_ASSIGN,
    TOKEN_MINUS_WRAP_ASSIGN,
    TOKEN_STAR_WRAP_ASSIGN,  // >>=
    TOKEN_ARROW,               // ->
    TOKEN_DOT,                 // .
    TOKEN_RANGE,               // ..
    TOKEN_RANGE_OPEN,          // ..<
    TOKEN_RANGE_CLOSED,        // ..=
    TOKEN_ELLIPSIS,            // ...
    TOKEN_COMMA,               // ,
    TOKEN_SEMICOLON,           // ;
    TOKEN_COLON,               // :
    TOKEN_QUESTION,            // ?
    TOKEN_AT,                  // @
    TOKEN_LEFT_PARENTHESIS,    // (
    TOKEN_RIGHT_PARENTHESIS,   // )
    TOKEN_LEFT_BRACE,          // {
    TOKEN_RIGHT_BRACE,         // }
    TOKEN_LEFT_BRACKET,        // [
    TOKEN_RIGHT_BRACKET,       // ]

    TOKEN_KIND_COUNT
};
typedef enum TokenKind TokenKind;

// The bytes of a string literal, decoded (escapes resolved), in the lexer's string store
struct StringBytes
{
    size_t offset; // into Tokens.strings
    size_t length;
};
typedef struct StringBytes StringBytes;

struct Token
{
    TokenKind kind;
    Position position;
    char const* text; // where it starts in the source
    size_t length;    // its length in the source, in bytes
    unsigned __int128 integer;
    double number;
    StringBytes string;
};
typedef struct Token Token;

// Every token of a file, the last one TOKEN_END, and the bytes of its string literals
struct Tokens
{
    Token* items;
    size_t length;
    size_t capacity;
    char* strings;
    size_t strings_length;
    size_t strings_capacity;
};
typedef struct Tokens Tokens;

// Reads the whole of source (length bytes, not necessarily zero-terminated); stops at the first error
Tokens lex(char const* const file, char const* const source, size_t const length);
void tokens_free(Tokens* const tokens);

// "identifier", "integer", ... for the kinds with a value; the token's spelling ("let", "+=") for the others
char const* token_kind_name(TokenKind const kind);

#endif
